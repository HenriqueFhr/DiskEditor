// ---------------------------------------------------------------------------
// src/cli/comandos_editar.cpp  -  editar, desfazer e registro
//
// A edicao hexadecimal do disco cru, e o journal que a torna reversivel:
//
//      editar     grava bytes num setor, mostrando antes e depois e pedindo
//                 confirmacao; a escrita passa pelo RegistroDeDesfazer, que
//                 guarda o conteudo anterior, rele o setor e confere
//      desfazer   devolve ao disco o conteudo anterior de uma escrita (a
//                 ultima, uma pelo id, ou todas), e confere byte a byte
//      registro   lista as anotacoes do journal e o estado atual de cada uma
//      gravar     grava num ARQUIVO pelo caminho (\PASTA\NOTAS.TXT), no lugar:
//                 o sistema de arquivos traduz o offset do arquivo para os
//                 clusters e LBAs, e a escrita desce pela mesma pilha (com o
//                 mesmo journal) que o `editar`
//
// O registro fica, por padrao, ao lado da imagem: "<alvo>.desfazer.txt". Um
// journal e de UM volume; um arquivo unico para todos os alvos permitiria
// desfazer numa imagem a escrita feita em outra.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "disco/cli/comando.hpp"
#include "disco/dispositivo/busca.hpp"
#include "disco/nucleo/diario.hpp"

namespace disco::cli {
namespace {

/// Os argumentos com o arquivo do registro decidido: o que o usuario deu em
/// --registro, ou o padrao ao lado do alvo.
[[nodiscard]] Argumentos comRegistro(const Argumentos& args) {
    Argumentos a = args;
    if (!a.temOpcao("registro") && !a.posicionais.empty()) {
        a.opcoes["registro"] = caminhoPadraoDoRegistro(a.posicionais[0]);
    }
    return a;
}

[[nodiscard]] bool registroExiste(const Argumentos& a) {
    std::error_code erro;
    return std::filesystem::exists(a.opcao("registro"), erro);
}

void exigirEscrita(const Argumentos& args, const char* comando) {
    if (args.temOpcao("escrita")) return;
    throw EscritaNegada(
        std::string(comando) +
        " grava no alvo e exige --escrita. Sem ela o alvo e aberto somente para "
        "leitura, e nenhuma camada do programa chega a tentar a gravacao.");
}

/// Os pedacos da linha de comando ("DE AD", "BEEF") viram bytes pela mesma
/// regra da busca (`bytesDoHexadecimal`, em busca.hpp).
[[nodiscard]] std::vector<std::byte> bytesDoTexto(const std::vector<std::string>& pedacos) {
    std::string junto;
    for (const auto& p : pedacos) junto += p + " ";
    return bytesDoHexadecimal(junto);
}

/// Imprime so as linhas de 16 bytes que contem alguma diferenca entre `antes`
/// e `depois`, nas duas versoes, com marcas sob os bytes alterados. Um setor
/// inteiro tem 32 linhas; a edicao de 4 bytes mexe em uma.
void imprimirDiferenca(const std::vector<std::byte>& antes, const std::vector<std::byte>& depois,
                       std::uint64_t offsetBase, const char* rotuloAntes = "antes",
                       const char* rotuloDepois = "depois") {
    constexpr std::size_t kLargura = 16;
    constexpr std::size_t kMaximoDeLinhas = 16;

    std::set<std::size_t> linhas;
    const auto n = std::min(antes.size(), depois.size());
    for (std::size_t i = 0; i < n; ++i) {
        if (antes[i] != depois[i]) linhas.insert(i / kLargura);
    }
    if (linhas.empty()) {
        std::printf("  (nenhum byte difere)\n");
        return;
    }

    const auto fatia = [&](const std::vector<std::byte>& v, std::size_t linha) {
        const auto inicio = linha * kLargura;
        const auto fim = std::min(v.size(), inicio + kLargura);
        return std::vector<std::byte>(v.begin() + static_cast<std::ptrdiff_t>(inicio),
                                      v.begin() + static_cast<std::ptrdiff_t>(fim));
    };

    for (const bool ehDepois : {false, true}) {
        const char* rotulo = ehDepois ? rotuloDepois : rotuloAntes;
        std::printf("  %s\n", rotulo);
        std::size_t impressas = 0;
        std::size_t anterior = 0;
        for (const auto linha : linhas) {
            if (impressas == kMaximoDeLinhas) {
                std::printf("  ... mais %zu linha(s) alterada(s)\n", linhas.size() - impressas);
                break;
            }
            if (impressas > 0 && linha != anterior + 1) std::printf("  ...\n");
            const auto texto = formatarHexdump(fatia(ehDepois ? depois : antes, linha),
                                               offsetBase + linha * kLargura, kLargura);
            std::printf("  %s", texto.c_str());
            if (ehDepois) {
                // Marca sob cada byte alterado: 12 colunas de deslocamento, 3
                // por byte e o espaco extra do meio da linha.
                std::string marca(12 + kLargura * 3 + 1, ' ');
                for (std::size_t j = 0; j < kLargura; ++j) {
                    const auto i = linha * kLargura + j;
                    if (i < n && antes[i] != depois[i]) {
                        const auto col = 12 + j * 3 + (j >= kLargura / 2 ? 1 : 0);
                        marca[col] = '^';
                        marca[col + 1] = '^';
                    }
                }
                while (!marca.empty() && marca.back() == ' ') marca.pop_back();
                std::printf("  %s\n", marca.c_str());
            }
            anterior = linha;
            ++impressas;
        }
    }
}

[[nodiscard]] std::size_t contarDiferencas(const std::vector<std::byte>& a,
                                           const std::vector<std::byte>& b) {
    std::size_t d = a.size() > b.size() ? a.size() - b.size() : b.size() - a.size();
    for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
        if (a[i] != b[i]) ++d;
    }
    return d;
}

[[nodiscard]] bool confirmar(const Argumentos& args, const char* pergunta) {
    if (args.temOpcao("sim")) {
        std::printf("%s [s/N] s (--sim)\n", pergunta);
        return true;
    }
    std::printf("%s [s/N] ", pergunta);
    std::fflush(stdout);
    std::string resposta;
    if (!std::getline(std::cin, resposta)) {
        std::printf("\n");
        return false;
    }
    // O console do Windows e o pipe do PowerShell entregam "s\r"; um pipe
    // pode ainda trazer a marca de ordem de bytes do UTF-8 no inicio.
    while (!resposta.empty() && std::isspace(static_cast<unsigned char>(resposta.back()))) {
        resposta.pop_back();
    }
    if (resposta.rfind("\xEF\xBB\xBF", 0) == 0) resposta.erase(0, 3);
    while (!resposta.empty() && std::isspace(static_cast<unsigned char>(resposta.front()))) {
        resposta.erase(0, 1);
    }
    return resposta == "s" || resposta == "S" || resposta == "sim";
}

// ===========================================================================
// editar
// ===========================================================================

int comandoEditar(const Argumentos& argsOriginais) {
    if (argsOriginais.posicionais.size() < 4) {
        throw std::invalid_argument(
            "uso: editar <alvo> <lba> <offset> <bytes em hex> --escrita [--sim] [--particao=N]");
    }
    exigirEscrita(argsOriginais, "editar");
    const auto args = comRegistro(argsOriginais);

    const auto lba = static_cast<Lba>(Argumentos::numero(args.posicionais[1]));
    const auto offset = static_cast<std::uint64_t>(Argumentos::numero(args.posicionais[2]));
    const auto novos = bytesDoTexto(
        std::vector<std::string>(args.posicionais.begin() + 3, args.posicionais.end()));

    const auto pilha = abrirAlvo(args);
    if (pilha.desfazer == nullptr) {
        throw std::runtime_error("a pilha montada nao tem registro de desfazer: a escrita nao "
                                 "seria reversivel, e por isso nao e feita");
    }
    // A tabela de particoes e protegida SEMPRE, com ou sem --particao: sem
    // isto, `editar disco.img 0 ...` gravava no MBR sem recusa nenhuma, embora
    // a GUI ja o protegesse. A lista de faixas e a mesma da GUI (camada 2).
    for (auto& faixa : faixasDoParticionamento(lerTabelaDeParticoes(*pilha.topo),
                                               pilha.topo->totalDeSetores())) {
        pilha.desfazer->protegerFaixa(std::move(faixa));
    }
    // Com --particao, o sistema de arquivos e montado so para que as suas
    // estruturas vitais entrem na tabela de protecao da camada 1.
    if (args.temOpcao("particao") || args.temOpcao("p")) {
        (void)montarDaLinhaDeComando(args, pilha);
    }
    if (registroExiste(args)) pilha.desfazer->carregarRegistro();

    const auto bps = pilha.topo->bytesPorSetor();
    const std::uint64_t inicioEmBytes = lba * bps + offset;
    const Lba primeiro = inicioEmBytes / bps;
    const Lba ultimo = (inicioEmBytes + novos.size() - 1) / bps;
    const auto quantidade = static_cast<std::size_t>(ultimo - primeiro + 1);
    if (ultimo >= pilha.topo->totalDeSetores()) {
        throw std::out_of_range("a edicao passa do fim do alvo (" +
                                std::to_string(pilha.topo->totalDeSetores()) + " setores)");
    }

    const auto antes = pilha.topo->ler(primeiro, quantidade, Prioridade::Interativa);
    auto depois = antes;
    const auto deslocNoBloco = static_cast<std::size_t>(inicioEmBytes - primeiro * bps);
    std::copy(novos.begin(), novos.end(),
              depois.begin() + static_cast<std::ptrdiff_t>(deslocNoBloco));

    std::printf("EDITAR - %zu byte(s) a partir do LBA %llu, offset %llu\n", novos.size(),
                static_cast<unsigned long long>(lba), static_cast<unsigned long long>(offset));
    std::printf("  setores afetados ......... %llu a %llu (%zu)\n",
                static_cast<unsigned long long>(primeiro), static_cast<unsigned long long>(ultimo),
                quantidade);
    std::printf("  offset absoluto .......... %llu (0x%llX)\n",
                static_cast<unsigned long long>(inicioEmBytes),
                static_cast<unsigned long long>(inicioEmBytes));
    std::printf("  bytes que mudam .......... %zu\n", contarDiferencas(antes, depois));
    std::printf("  registro de desfazer ..... %s\n", args.opcao("registro").c_str());

    // A protecao e conferida ANTES de perguntar: nao faz sentido pedir
    // confirmacao de uma escrita que a camada 1 vai recusar.
    if (const auto faixa = pilha.desfazer->protecaoQueImpede(primeiro, quantidade)) {
        std::printf(
            "\nRECUSADO: os setores %llu a %llu sobrepoem a faixa protegida [%llu, %llu)\n"
            "  motivo ................... %s\n"
            "Os bits de protecao da faixa negam a escrita, como o bit W de uma\n"
            "pagina somente leitura: a tentativa e recusada pela camada 1, nao\n"
            "apenas desaconselhada na tela. Nada foi gravado.\n",
            static_cast<unsigned long long>(primeiro), static_cast<unsigned long long>(ultimo),
            static_cast<unsigned long long>(faixa->primeiroSetor),
            static_cast<unsigned long long>(faixa->primeiroSetor + faixa->quantidadeDeSetores),
            faixa->motivo.c_str());
        return 3;
    }

    if (contarDiferencas(antes, depois) == 0) {
        std::printf("\nOs bytes informados ja sao os que estao no disco: nada a gravar, e\n"
                    "nenhuma anotacao e criada.\n");
        return 0;
    }

    std::printf("\n");
    imprimirDiferenca(antes, depois, primeiro * bps);
    std::printf("\n");

    if (!confirmar(args, "confirma a gravacao?")) {
        std::printf("cancelado: nada foi gravado.\n");
        return 1;
    }

    // A gravacao desce pela pilha inteira: o registro de desfazer le o
    // conteudo anterior, grava, rele e compara; o cache e o escalonador vem
    // depois. E a unica porta de escrita do programa.
    pilha.topo->escreverFaixa(inicioEmBytes, novos, Prioridade::Interativa);
    pilha.topo->sincronizar();

    // A conferencia final vai direto ao meio fisico, por baixo do cache: o
    // que se quer provar e que o byte chegou a imagem, nao a uma moldura.
    const auto noMeio = pilha.meio->ler(primeiro, quantidade, Prioridade::Interativa);
    const auto divergentes = contarDiferencas(noMeio, depois);

    const auto anotacoes = pilha.desfazer->anotacoes();
    if (anotacoes.empty()) {
        throw std::runtime_error("a escrita foi feita mas nao ha anotacao no registro");
    }
    const auto& a = anotacoes.back();
    pilha.desfazer->salvarRegistro();

    std::printf("\ngravado.\n");
    std::printf("  anotacao ................. %llu, %s\n", static_cast<unsigned long long>(a.id),
                a.instante.c_str());
    std::printf("  verificada pelo registro . %s\n", a.verificada ? "sim (releitura confere)" : "nao");
    std::printf("  releitura do meio fisico . %zu bytes, %zu divergente(s)\n", noMeio.size(),
                divergentes);
    std::printf("  bytes alterados anotados . %zu\n", a.bytesAlterados().size());
    std::printf("  para desfazer ............ disco-cli desfazer %s --escrita --id=%llu\n",
                args.posicionais[0].c_str(), static_cast<unsigned long long>(a.id));

    std::printf(
        "\nO que o numero significa. Antes de gravar, o setor inteiro foi lido e\n"
        "guardado no registro, com o conteudo novo ao lado: e um JOURNAL, a mesma\n"
        "tecnica que o NTFS usa no $LogFile. A gravacao e seguida de releitura e\n"
        "comparacao; zero divergentes significa que o meio tem exatamente o que\n"
        "foi pedido. A edicao de poucos bytes custou %zu setor(es) inteiro(s),\n"
        "porque o setor e a menor unidade que o disco transfere (slide 14).\n",
        quantidade);
    return divergentes == 0 ? 0 : 2;
}

// ===========================================================================
// desfazer
// ===========================================================================

int comandoDesfazer(const Argumentos& argsOriginais) {
    if (argsOriginais.posicionais.empty()) {
        throw std::invalid_argument("uso: desfazer <alvo> --escrita [--tudo | --id=N] [--forcar]");
    }
    exigirEscrita(argsOriginais, "desfazer");
    const auto args = comRegistro(argsOriginais);
    if (!registroExiste(args)) {
        throw std::runtime_error("nao ha registro de desfazer em '" + args.opcao("registro") +
                                 "': nenhuma escrita deste alvo foi anotada");
    }

    const auto pilha = abrirAlvo(args);
    if (pilha.desfazer == nullptr) {
        throw std::runtime_error("a pilha montada nao tem registro de desfazer");
    }
    pilha.desfazer->carregarRegistro();
    const auto anotacoes = pilha.desfazer->anotacoes();

    // Quais desfazer, da mais recente para a mais antiga. Se duas escritas
    // tocaram o mesmo setor, so essa ordem reconstroi o conteudo inicial.
    std::vector<AnotacaoDeEscrita> alvo;
    if (args.temOpcao("id")) {
        const auto id = static_cast<std::uint64_t>(args.opcaoNumero("id", 0));
        const auto it = std::find_if(anotacoes.begin(), anotacoes.end(),
                                     [id](const AnotacaoDeEscrita& a) { return a.id == id; });
        if (it == anotacoes.end()) {
            throw std::invalid_argument("nao ha anotacao " + std::to_string(id) +
                                        " (veja 'registro')");
        }
        if (it->desfeita) {
            std::printf("a anotacao %llu ja foi desfeita.\n", static_cast<unsigned long long>(id));
            return 0;
        }
        alvo.push_back(*it);
    } else {
        for (auto it = anotacoes.rbegin(); it != anotacoes.rend(); ++it) {
            if (it->desfeita) continue;
            alvo.push_back(*it);
            if (!args.temOpcao("tudo")) break;
        }
    }
    if (alvo.empty()) {
        std::printf("nenhuma escrita pendente de desfazer em %s.\n", args.opcao("registro").c_str());
        return 0;
    }

    std::printf("DESFAZER - %zu escrita(s), da mais recente para a mais antiga\n", alvo.size());
    std::printf("  registro ................. %s\n", args.opcao("registro").c_str());

    // As faixas vitais entram na tabela de protecao so para AVISAR: o desfazer
    // grava por baixo delas de proposito (restaurar a tabela de particoes nao
    // pode ser recusado justamente por ela ser vital). Mas um registro editado
    // a mao tambem passaria por baixo, e por isso quem confirma precisa saber
    // que aquela restauracao toca uma estrutura vital.
    try {
        for (auto& faixa : faixasDoParticionamento(lerTabelaDeParticoes(*pilha.topo),
                                                   pilha.topo->totalDeSetores())) {
            pilha.desfazer->protegerFaixa(std::move(faixa));
        }
        if (args.temOpcao("particao") || args.temOpcao("p")) {
            (void)montarDaLinhaDeComando(args, pilha);
        }
    } catch (const ErroDeEstrutura&) {
        // Sem tabela ou volume legivel nao ha faixa a avisar; o desfazer segue.
    }

    const auto bps = pilha.topo->bytesPorSetor();
    std::size_t feitas = 0;
    std::size_t canceladas = 0;
    std::size_t bytesConferidos = 0;
    std::size_t divergentesTotais = 0;
    for (const auto& a : alvo) {
        std::printf("\nanotacao %llu - %s - LBA %llu, %zu setor(es), %zu byte(s) alterado(s)\n",
                    static_cast<unsigned long long>(a.id), a.instante.c_str(),
                    static_cast<unsigned long long>(a.primeiroSetor), a.quantidadeDeSetores,
                    a.bytesAlterados().size());

        // O disco ainda esta como a escrita o deixou? Se nao, alguem gravou
        // por cima depois, e restaurar o "antes" apagaria essa outra escrita.
        const auto estado = pilha.desfazer->verificar(a.id);
        if (!estado.confere && !args.temOpcao("forcar")) {
            std::printf(
                "  RECUSADO: %s.\n"
                "  O conteudo atual nao e o que esta escrita deixou; restaura-lo agora\n"
                "  desfaria tambem o que foi gravado depois. Use --forcar para insistir.\n",
                estado.mensagem.c_str());
            continue;
        }

        const auto atual = pilha.meio->ler(a.primeiroSetor, a.quantidadeDeSetores,
                                           Prioridade::Interativa);
        imprimirDiferenca(atual, a.antes, a.primeiroSetor * bps, "no disco agora",
                          "restaurado do registro");

        if (const auto faixa =
                pilha.desfazer->protecaoQueImpede(a.primeiroSetor, a.quantidadeDeSetores)) {
            std::printf(
                "  ATENCAO: esta restauracao grava na faixa protegida [%llu, %llu) - %s.\n"
                "  O desfazer passa por baixo da protecao (e o rollback do journal), entao\n"
                "  confira os bytes acima: se o registro foi editado fora do programa, e\n"
                "  aqui que a estrutura vital seria sobrescrita.\n",
                static_cast<unsigned long long>(faixa->primeiroSetor),
                static_cast<unsigned long long>(faixa->primeiroSetor +
                                                faixa->quantidadeDeSetores),
                faixa->motivo.c_str());
        }

        // A mesma confirmacao do `editar`: o desfazer tambem grava no disco, e
        // o conteudo que ele grava vem de um ARQUIVO, nao do programa. Ver o
        // antes e depois e o que impede um registro adulterado de ser aplicado
        // as cegas.
        if (!confirmar(args, "  confirma a restauracao desta anotacao?")) {
            std::printf("  cancelado: nada foi gravado para esta anotacao.\n");
            diario::info("desfazer", "anotacao " + std::to_string(a.id) +
                                         " cancelada na confirmacao do usuario");
            ++canceladas;
            continue;
        }

        if (!pilha.desfazer->desfazer(a.id, args.temOpcao("forcar"))) {
            std::printf("  o registro nao desfez a anotacao %llu\n",
                        static_cast<unsigned long long>(a.id));
            continue;
        }
        ++feitas;

        // Conferencia byte a byte, no meio fisico, contra o conteudo anterior
        // guardado no journal.
        const auto restaurado = pilha.meio->ler(a.primeiroSetor, a.quantidadeDeSetores,
                                                Prioridade::Interativa);
        const auto divergentes = contarDiferencas(restaurado, a.antes);
        bytesConferidos += restaurado.size();
        divergentesTotais += divergentes;
        const auto depois = pilha.desfazer->verificar(a.id);
        std::printf("  restaurado: %zu bytes conferidos no meio fisico, %zu divergente(s)\n",
                    restaurado.size(), divergentes);
        std::printf("  registro: %s\n", depois.mensagem.c_str());
    }
    pilha.desfazer->salvarRegistro();

    std::printf("\nresumo: %zu de %zu desfeita(s), %zu cancelada(s); %zu bytes conferidos, "
                "%zu divergente(s)\n",
                feitas, alvo.size(), canceladas, bytesConferidos, divergentesTotais);
    std::printf(
        "\nO que o numero significa. Desfazer e o ROLLBACK do journal: o conteudo\n"
        "anterior de cada setor, guardado antes da gravacao, volta ao disco, da\n"
        "escrita mais recente para a mais antiga. Zero divergentes significa que\n"
        "o setor voltou a ser, byte a byte, o que era antes da edicao. A recusa\n"
        "quando o disco mudou por fora e a mesma cautela de um journal real, que\n"
        "so reaplica ou desfaz transacoes cujo estado ele reconhece.\n");
    if (divergentesTotais != 0) return 2;
    if (feitas == alvo.size()) return 0;
    // Tudo o que nao foi feito foi cancelado pelo usuario: e o mesmo codigo do
    // `editar` cancelado. Qualquer outra falta (recusa, anotacao nao desfeita)
    // continua sendo 2.
    return feitas + canceladas == alvo.size() ? 1 : 2;
}

// ===========================================================================
// registro
// ===========================================================================

int comandoRegistro(const Argumentos& argsOriginais) {
    if (argsOriginais.posicionais.empty()) {
        throw std::invalid_argument("uso: registro <alvo> [--registro=arquivo] [--id=N]");
    }
    auto args = comRegistro(argsOriginais);
    args.opcoes.erase("escrita");   // listar nunca grava
    if (!registroExiste(args)) {
        std::printf("nao ha registro de desfazer em '%s': nenhuma escrita deste alvo foi "
                    "anotada.\n",
                    args.opcao("registro").c_str());
        return 0;
    }

    const auto pilha = abrirAlvo(args);
    if (pilha.desfazer == nullptr) {
        throw std::runtime_error("a pilha montada nao tem registro de desfazer");
    }
    pilha.desfazer->carregarRegistro();
    const auto anotacoes = pilha.desfazer->anotacoes();

    std::printf("REGISTRO DE DESFAZER - %s\n", args.opcao("registro").c_str());
    std::printf("  %4s  %-19s %10s %4s %6s %4s %4s  %s\n", "id", "instante", "LBA", "set.",
                "bytes", "ver.", "desf", "estado atual do disco");
    std::printf("  %s\n", std::string(96, '-').c_str());
    std::size_t pendentes = 0;
    for (const auto& a : anotacoes) {
        const auto estado = pilha.desfazer->verificar(a.id);
        if (!a.desfeita) ++pendentes;
        std::printf("  %4llu  %-19.19s %10llu %4zu %6zu %4s %4s  %s\n",
                    static_cast<unsigned long long>(a.id), a.instante.c_str(),
                    static_cast<unsigned long long>(a.primeiroSetor), a.quantidadeDeSetores,
                    a.bytesAlterados().size(), a.verificada ? "sim" : "nao",
                    a.desfeita ? "sim" : "nao", estado.mensagem.c_str());
    }
    std::printf("  %s\n", std::string(96, '-').c_str());
    std::printf("  %zu anotacao(oes), %zu pendente(s) de desfazer\n", anotacoes.size(), pendentes);

    if (args.temOpcao("id")) {
        const auto id = static_cast<std::uint64_t>(args.opcaoNumero("id", 0));
        for (const auto& a : anotacoes) {
            if (a.id != id) continue;
            std::printf("\nanotacao %llu, origem '%s'\n", static_cast<unsigned long long>(id),
                        a.origem.c_str());
            imprimirDiferenca(a.antes, a.depois,
                              a.primeiroSetor * pilha.topo->bytesPorSetor());
        }
    }

    std::printf(
        "\nO que o numero significa. Cada linha e uma transacao do journal: onde\n"
        "foi gravado, quantos bytes mudaram, se a releitura confirmou a gravacao\n"
        "e se ja foi desfeita. A ultima coluna e conferida agora, relendo o disco:\n"
        "e a diferenca entre o que o registro afirma e o que o meio contem.\n");
    return 0;
}

// ===========================================================================
// gravar
// ===========================================================================

int comandoGravar(const Argumentos& argsOriginais) {
    if (argsOriginais.posicionais.size() < 2) {
        throw std::invalid_argument(
            "uso: gravar <alvo> <caminho no volume> (--texto=TEXTO | <bytes em hex> | "
            "--de=arquivo-local) [--offset=N] [--particao=N] --escrita [--sim]");
    }
    exigirEscrita(argsOriginais, "gravar");
    const auto args = comRegistro(argsOriginais);
    const std::string caminho = args.posicionais[1];

    // O que gravar: texto, bytes em hexadecimal ou o conteudo de um arquivo
    // local. O arquivo local e so LIDO; quem e escrito e o arquivo DENTRO do
    // volume.
    std::vector<std::byte> dados;
    std::string origemDosDados;
    if (args.temOpcao("texto")) {
        // "--texto" sem valor chega como "1": sem esta conferencia, o comando
        // gravaria o caractere '1' no arquivo.
        if (args.opcaoSemValor("texto")) {
            throw std::invalid_argument("--texto precisa de um valor: --texto=\"novo conteudo\"");
        }
        const std::string texto = args.opcao("texto");
        dados.assign(reinterpret_cast<const std::byte*>(texto.data()),
                     reinterpret_cast<const std::byte*>(texto.data()) + texto.size());
        origemDosDados = "texto";
    } else if (args.temOpcao("de")) {
        std::ifstream local(args.opcao("de"), std::ios::binary);
        if (!local) throw std::runtime_error("nao foi possivel ler '" + args.opcao("de") + "'");
        const std::vector<char> bruto((std::istreambuf_iterator<char>(local)),
                                      std::istreambuf_iterator<char>());
        dados.assign(reinterpret_cast<const std::byte*>(bruto.data()),
                     reinterpret_cast<const std::byte*>(bruto.data()) + bruto.size());
        origemDosDados = "arquivo local '" + args.opcao("de") + "'";
    } else if (args.posicionais.size() >= 3) {
        dados = bytesDoTexto(
            std::vector<std::string>(args.posicionais.begin() + 2, args.posicionais.end()));
        origemDosDados = "bytes em hexadecimal";
    }
    if (dados.empty()) {
        throw std::invalid_argument("nada a gravar: use --texto=TEXTO, bytes em hex ou --de=arquivo");
    }
    // Negativo e recusado aqui: convertido para 64 bits sem sinal, -2 virava
    // 18446744073709551614, a soma offset + tamanho dava a volta e passava
    // pelas conferencias - o comando dizia "gravado" sem gravar nada.
    const long long offsetPedido = args.opcaoNumero("offset", 0);
    if (offsetPedido < 0) {
        throw std::invalid_argument("--offset nao pode ser negativo (" +
                                    std::to_string(offsetPedido) + ")");
    }
    const auto offset = static_cast<std::uint64_t>(offsetPedido);

    const auto pilha = abrirAlvo(args);
    if (pilha.desfazer == nullptr) {
        throw std::runtime_error("a pilha montada nao tem registro de desfazer: a escrita nao "
                                 "seria reversivel, e por isso nao e feita");
    }
    // As mesmas protecoes do `editar`: tabela de particoes sempre, e as
    // estruturas vitais do sistema de arquivos, que a montagem declara.
    for (auto& faixa : faixasDoParticionamento(lerTabelaDeParticoes(*pilha.topo),
                                               pilha.topo->totalDeSetores())) {
        pilha.desfazer->protegerFaixa(std::move(faixa));
    }
    const auto volume = montarDaLinhaDeComando(args, pilha);
    if (registroExiste(args)) pilha.desfazer->carregarRegistro();
    SistemaDeArquivos& fs = *volume.sistema;

    const auto entrada = fs.localizar(caminho);
    if (!entrada) {
        throw ErroDeEstrutura("'" + caminho + "' nao existe no volume (veja 'ls')");
    }
    if (entrada->ehDiretorio) {
        throw std::invalid_argument("'" + caminho + "' e um diretorio: grava-se num arquivo");
    }

    // Escrita no lugar: nao pode passar do espaco ALOCADO (o sistema de
    // arquivos tambem recusa, mas aqui a recusa vem antes da confirmacao, com
    // codigo 2 - o 3 e so para faixa protegida).
    // Escrito sem somar offset + tamanho, que poderia estourar 64 bits.
    if (!entrada->residente && (offset > entrada->tamanhoAlocadoEmBytes ||
                                dados.size() > entrada->tamanhoAlocadoEmBytes - offset)) {
        throw std::out_of_range(
            "a gravacao (byte " + std::to_string(offset) + " + " +
            std::to_string(dados.size()) + " bytes) passa do espaco alocado de '" +
            entrada->caminho + "' (" + std::to_string(entrada->tamanhoAlocadoEmBytes) +
            " bytes): crescer o arquivo exigiria alocar cluster novo, o que o programa "
            "nao faz");
    }

    // O que muda DENTRO do tamanho do arquivo aparece ao le-lo; o que passar
    // do tamanho, mas couber no ultimo cluster, vai para o SLACK.
    const std::uint64_t tamanho = entrada->tamanhoEmBytes;
    const std::size_t dentro =
        offset < tamanho
            ? static_cast<std::size_t>(std::min<std::uint64_t>(dados.size(), tamanho - offset))
            : 0;
    const auto antes = dentro > 0 ? fs.ler(*entrada, offset, dentro) : std::vector<std::byte>{};
    const std::vector<std::byte> depois(dados.begin(),
                                        dados.begin() + static_cast<std::ptrdiff_t>(dentro));

    // Onde isso cai no disco: offset do arquivo -> cluster -> LBA. E a
    // traducao de endereco logico para fisico que o sistema de arquivos faz.
    const auto bpc = static_cast<std::uint64_t>(fs.info().bytesPorCluster);
    Lba baseDaParticao = 0;
    if (volume.numeroDaParticao != 0) {
        if (const auto p = lerTabelaDeParticoes(*pilha.topo).particaoNumero(volume.numeroDaParticao)) {
            baseDaParticao = p->primeiroSetor;
        }
    }

    std::printf("GRAVAR - %zu byte(s) em '%s', a partir do byte %llu do arquivo\n", dados.size(),
                entrada->caminho.c_str(), static_cast<unsigned long long>(offset));
    std::printf("  origem dos dados ......... %s\n", origemDosDados.c_str());
    std::printf("  tamanho do arquivo ....... %llu bytes (%llu alocados)\n",
                static_cast<unsigned long long>(tamanho),
                static_cast<unsigned long long>(entrada->tamanhoAlocadoEmBytes));
    if (!entrada->residente && bpc != 0) {
        const auto clusters = fs.clustersDe(*entrada);
        const auto primeiro = static_cast<std::size_t>(offset / bpc);
        const auto ultimo = static_cast<std::size_t>((offset + dados.size() - 1) / bpc);
        for (std::size_t i = primeiro; i <= ultimo && i < clusters.size(); ++i) {
            const Lba lbaNoVolume = fs.lbaDoCluster(clusters[i]);
            std::printf("  cluster %zu do arquivo ..... cluster %llu do volume -> LBA %llu "
                        "(LBA %llu do disco)\n",
                        i, static_cast<unsigned long long>(clusters[i]),
                        static_cast<unsigned long long>(lbaNoVolume),
                        static_cast<unsigned long long>(lbaNoVolume + baseDaParticao));
        }
    } else if (entrada->residente) {
        std::printf("  conteudo RESIDENTE: fica dentro do registro MFT, que e estrutura "
                    "protegida\n");
    }
    std::printf("  registro de desfazer ..... %s\n", args.opcao("registro").c_str());

    if (dentro == dados.size() && contarDiferencas(antes, depois) == 0) {
        std::printf("\nO arquivo ja tem esses bytes nessa posicao: nada a gravar.\n");
        return 0;
    }
    if (dentro > 0) {
        std::printf("\n");
        imprimirDiferenca(antes, depois, offset, "no arquivo agora", "depois de gravar");
    }
    if (dentro < dados.size()) {
        std::printf(
            "\n  %zu byte(s) passam do tamanho do arquivo e vao para o SLACK do ultimo\n"
            "  cluster: ficam no disco, mas NAO aparecem ao ler o arquivo, porque o\n"
            "  tamanho na entrada de diretorio continua %llu.\n",
            dados.size() - dentro, static_cast<unsigned long long>(tamanho));
    }
    std::printf("\n");

    if (!confirmar(args, "confirma a gravacao no arquivo?")) {
        std::printf("cancelado: nada foi gravado.\n");
        return 1;
    }

    std::uint64_t maiorIdAntes = 0;
    for (const auto& a : pilha.desfazer->anotacoes()) maiorIdAntes = std::max(maiorIdAntes, a.id);

    try {
        fs.escrever(*entrada, offset, dados);
        pilha.topo->sincronizar();
    } catch (const EscritaNegada& e) {
        std::printf("RECUSADO: %s\nNada foi gravado.\n", e.what());
        return 3;
    }

    // A conferencia relendo PELO SISTEMA DE ARQUIVOS: o que se quer provar e
    // que o arquivo, lido do jeito normal, mostra o conteudo novo.
    const auto relido = dentro > 0 ? fs.ler(*entrada, offset, dentro) : std::vector<std::byte>{};
    const auto divergentes = contarDiferencas(relido, depois);
    pilha.desfazer->salvarRegistro();

    std::printf("gravado.\n");
    std::string ids;
    for (const auto& a : pilha.desfazer->anotacoes()) {
        if (a.id <= maiorIdAntes) continue;
        std::printf("  anotacao %llu ............. LBA %llu, %zu setor(es), %s\n",
                    static_cast<unsigned long long>(a.id),
                    static_cast<unsigned long long>(a.primeiroSetor), a.quantidadeDeSetores,
                    a.verificada ? "releitura confere" : "SEM releitura");
        ids += (ids.empty() ? "" : ", ") + std::to_string(a.id);
    }
    std::printf("  relido pelo arquivo ...... %zu byte(s), %zu divergente(s)\n", relido.size(),
                divergentes);
    // Uma linha por anotacao, com --id. `--tudo` desfaria TAMBEM escritas
    // anteriores sem relacao com esta gravacao.
    for (const auto& a : pilha.desfazer->anotacoes()) {
        if (a.id <= maiorIdAntes) continue;
        std::printf("  para desfazer ............ disco-cli desfazer %s --escrita --id=%llu\n",
                    args.posicionais[0].c_str(), static_cast<unsigned long long>(a.id));
    }
    std::printf(
        "\nO que o numero significa. O programa nao escolheu os setores: pediu ao\n"
        "sistema de arquivos 'o byte %llu do arquivo', e ele traduziu para cluster\n"
        "e LBA - a mesma traducao de endereco logico para fisico da memoria\n"
        "virtual. A escrita e NO LUGAR: o tamanho do arquivo e a sua cadeia de\n"
        "clusters nao mudam, porque crescer exigiria alocar cluster e atualizar\n"
        "FAT, diretorio e espaco livre juntos - uma transacao que, sem journal do\n"
        "proprio sistema de arquivos, deixaria o volume inconsistente numa queda.\n",
        static_cast<unsigned long long>(offset));
    diario::info("gravar", args.posicionais[0] + ": " + std::to_string(dados.size()) +
                               " byte(s) em '" + entrada->caminho + "' a partir do byte " +
                               std::to_string(offset) + ", anotacao(oes) " + ids);
    return divergentes == 0 ? 0 : 2;
}

const RegistraComando regGravar{{
    "gravar",
    "grava num arquivo do volume pelo caminho, no lugar, com confirmacao e registro de desfazer",
    "gravar <alvo> <caminho> (--texto=TEXTO | <bytes em hex> | --de=arquivo-local) "
    "[--offset=N] [--particao=N] --escrita [--sim]",
    comandoGravar,
}};

const RegistraComando regEditar{{
    "editar",
    "edicao hexadecimal de setor, com confirmacao e registro de desfazer",
    "editar <alvo> <lba> <offset> <bytes em hex> --escrita [--sim] [--particao=N]",
    comandoEditar,
}};

const RegistraComando regDesfazer{{
    "desfazer",
    "devolve ao disco o conteudo anterior de uma escrita registrada",
    "desfazer <alvo> --escrita [--tudo | --id=N] [--forcar] [--sim] [--particao=N]",
    comandoDesfazer,
}};

const RegistraComando regRegistro{{
    "registro",
    "lista as anotacoes do registro de desfazer e o estado atual de cada uma",
    "registro <alvo> [--registro=arquivo] [--id=N]",
    comandoRegistro,
}};

}  // namespace
}  // namespace disco::cli
