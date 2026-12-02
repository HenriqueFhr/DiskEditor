// ---------------------------------------------------------------------------
// tests/gui/teste_gui_disco_fisico.cpp  -  a GUI escrevendo num DISCO FISICO
//
// O caminho de escrita da interface grafica, sem a interface: a MESMA classe
// `Sessao` da GUI (compilada de src/ui/sessao.cpp) e, em cada passo, o MESMO
// codigo que o botao executa:
//
//   "abrir" com "liberar escrita"   -> Sessao::abrirDiscoFisico(caminho, true)
//   "montar" da particao            -> Sessao::montarParticao(n)
//   "gravar no disco" (hexadecimal) -> o corpo de painel_hexadecimal::gravar
//   "desfazer a ultima"+"restaurar" -> o corpo de painel_desfazer (pedido +
//                                      RegistroDeDesfazer::desfazer)
//
// Por que assim: a GUI precisa rodar como administrador para abrir um disco
// fisico, e o Windows (UIPI) nao deixa um processo sem elevacao clicar numa
// janela elevada - a automacao por cliques e impossivel por desenho. A parte
// visual (botoes, modais de confirmacao) foi conferida na tela sobre .img em
// 01/12/2026; este teste cobre o que esta POR TRAS dos botoes, no hardware.
//
// NAO entra no ctest: exige administrador e um disco de teste.
//
//   teste_gui_disco_fisico.exe \\.\PhysicalDrive1 <lba livre> <particao>
//
// Grava 1 byte no LBA dado (area livre!) e desfaz; tenta gravar na FAT1 e no
// disco do sistema (tem de ser recusado). Sai com o numero de falhas.
// ---------------------------------------------------------------------------
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>
#include <vector>

#include "disco/ui/painel.hpp"

namespace {

int falhas = 0;
void conferir(const char* descricao, bool ok) {
    std::printf("%s %s\n", ok ? "OK    " : "FALHOU", descricao);
    std::fflush(stdout);
    if (!ok) ++falhas;
}

/// O corpo de painel_hexadecimal::gravar, para uma alteracao de 1 byte.
/// Devolve a mensagem de recusa, vazia se gravou.
std::string gravarComoAGui(disco::ui::Sessao& sessao, disco::Lba lba, std::size_t offset,
                           std::byte valor) {
    try {
        auto trava = sessao.trava();
        disco::Dispositivo* dispositivo = sessao.dispositivo();
        if (dispositivo == nullptr) return "sem dispositivo";
        auto setor = dispositivo->ler(lba, 1, disco::Prioridade::Interativa);
        setor[offset] = valor;
        dispositivo->escreverSetores(lba, 1, setor, disco::Prioridade::Interativa);
        dispositivo->sincronizar();
        return {};
    } catch (const std::exception& e) {
        sessao.relatarErro(e.what());
        return e.what();
    }
}

std::vector<std::byte> lerSetor(disco::ui::Sessao& sessao, disco::Lba lba) {
    auto trava = sessao.trava();
    return sessao.dispositivo()->ler(lba, 1, disco::Prioridade::Interativa);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "uso: teste_gui_disco_fisico <\\\\.\\PhysicalDriveN> <lba livre> <particao>\n");
        return 2;
    }
    const std::string alvo = argv[1];
    const auto lba = static_cast<disco::Lba>(std::strtoull(argv[2], nullptr, 10));
    const int particao = std::atoi(argv[3]);

    try {
        disco::ui::Sessao sessao;

        // ---------------------------------------- "abrir" + "liberar escrita"
        sessao.abrirDiscoFisico(alvo, true);
        const auto erroAoAbrir = sessao.consumirErro();
        const auto info = sessao.infoDoAlvo();
        conferir("a GUI abre o disco fisico com a escrita liberada",
                 info.has_value() && !info->somenteLeitura && erroAoAbrir.empty());
        if (!erroAoAbrir.empty()) std::printf("       erro: %s\n", erroAoAbrir.c_str());
        {
            auto trava = sessao.trava();
            const auto* reg = sessao.desfazer();
            conferir("o registro de desfazer da GUI e o de %ProgramData% e nao esta bloqueado",
                     reg != nullptr && reg->bloqueio().empty() &&
                         reg->arquivoDoRegistro().find("ProgramData") != std::string::npos);
        }

        // ---------------- uma SEGUNDA abertura para escrita, com a 1a viva
        // Antes, a segunda pulava o volume em silencio e a escrita saia
        // depois "Access is denied". Agora tem de ser recusada na abertura.
        {
            bool recusou = false;
            try {
                auto outro = disco::abrirDiscoFisico(alvo, true);
            } catch (const std::exception&) {
                recusou = true;
            }
            conferir("uma 2a abertura para escrita, com a 1a viva, e RECUSADA (volume em uso)",
                     recusou);
        }

        // ------------- "abrir" DE NOVO, sem "fechar alvo" (ensaio de 01/12)
        sessao.abrirDiscoFisico(alvo, true);
        const auto erroAoReabrir = sessao.consumirErro();
        conferir("reabrir o mesmo disco sem fechar antes mantem a escrita liberada",
                 erroAoReabrir.empty() && sessao.infoDoAlvo().has_value() &&
                     !sessao.infoDoAlvo()->somenteLeitura);
        if (!erroAoReabrir.empty()) std::printf("       erro: %s\n", erroAoReabrir.c_str());

        // ------------------------------------------------------- "montar"
        sessao.montarParticao(particao);
        const auto volume = sessao.infoDoVolume();
        conferir("a GUI monta a particao (estruturas vitais entram na protecao)",
                 volume.has_value() && sessao.consumirErro().empty());

        // ------------------------------------- "gravar no disco" (hexadecimal)
        const auto antes = lerSetor(sessao, lba);
        std::size_t anotacoesAntes = 0;
        {
            auto trava = sessao.trava();
            anotacoesAntes = sessao.desfazer()->quantidadeDeAnotacoes();
        }
        const std::byte novo = antes[0] == std::byte{0xAB} ? std::byte{0xCD} : std::byte{0xAB};
        const auto recusa = gravarComoAGui(sessao, lba, 0, novo);
        conferir("\"gravar no disco\" grava 1 byte na area livre do disco fisico", recusa.empty());
        if (!recusa.empty()) std::printf("       recusa: %s\n", recusa.c_str());
        const auto depois = lerSetor(sessao, lba);
        conferir("a releitura mostra o byte novo", depois[0] == novo);
        disco::AnotacaoDeEscrita anotacao;
        {
            auto trava = sessao.trava();
            const auto anotacoes = sessao.desfazer()->anotacoes();
            conferir("a gravacao virou UMA anotacao no registro, verificada",
                     anotacoes.size() == anotacoesAntes + 1 && anotacoes.back().verificada);
            if (!anotacoes.empty()) anotacao = anotacoes.back();
        }

        // ------------------------------------- gravar numa estrutura vital
        if (volume) {
            disco::Lba fat1 = 0;
            for (const auto& e : volume->estruturas) {
                if (e.nome.rfind("FAT1", 0) == 0 || e.nome == "MFT" || e.nome.rfind("$MFT", 0) == 0) {
                    fat1 = e.primeiroSetor;
                    break;
                }
            }
            const auto tabela = sessao.tabelaDeParticoes();
            disco::Lba base = 0;
            if (tabela) {
                if (const auto p = tabela->particaoNumero(particao)) base = p->primeiroSetor;
            }
            if (fat1 != 0) {
                const auto r = gravarComoAGui(sessao, base + fat1, 0, std::byte{0x00});
                conferir("\"gravar no disco\" na FAT1/MFT e RECUSADO (a GUI mostra GRAVACAO RECUSADA)",
                         !r.empty());
            }
        }
        const auto r0 = gravarComoAGui(sessao, 0, 446, std::byte{0x00});
        conferir("\"gravar no disco\" no setor 0 (tabela de particoes) e RECUSADO", !r0.empty());

        // ------------------------- "desfazer a ultima" -> modal -> "restaurar"
        {
            auto trava = sessao.trava();
            disco::RegistroDeDesfazer& r = *sessao.desfazer();
            // prepararPedido do painel: le o disco agora e confere com o "depois".
            const auto noDisco = r.ler(anotacao.primeiroSetor, anotacao.quantidadeDeSetores,
                                       disco::Prioridade::Interativa);
            conferir("o modal de desfazer ve o disco igual ao 'depois' (botao restaurar habilitado)",
                     noDisco == anotacao.depois);
            conferir("\"restaurar\" desfaz a anotacao", r.desfazer(anotacao.id));
        }
        conferir("o setor voltou, byte a byte, ao que era", lerSetor(sessao, lba) == antes);

        sessao.fechar();
        conferir("a GUI fecha o alvo (solta a trava dos volumes)", !sessao.abertoAlgumAlvo());

        // ------------------------------------------- disco do sistema
        disco::ui::Sessao sistema;
        sistema.abrirDiscoFisico("\\\\.\\PhysicalDrive0", true);
        const auto aviso = sistema.consumirErro();
        const auto infoSistema = sistema.infoDoAlvo();
        conferir("o disco do sistema abre SO PARA LEITURA mesmo pedindo escrita",
                 infoSistema.has_value() && infoSistema->somenteLeitura &&
                     aviso.find("disco do sistema") != std::string::npos);
        const auto rs = gravarComoAGui(sistema, 2048, 0, std::byte{0x00});
        conferir("\"gravar no disco\" no disco do sistema e RECUSADO", !rs.empty());
    } catch (const std::exception& e) {
        std::printf("FALHOU excecao: %s\n", e.what());
        ++falhas;
    }

    std::printf("\n== resultado: %d falha(s)\n", falhas);
    return falhas;
}
