// ---------------------------------------------------------------------------
// src/ui/painel_particoes.cpp  -  CAMADA 4: painel da camada 2
//
// A tabela de particoes do alvo, com o que nenhuma API de arquivo entrega: os
// dois CRC32 da GPT conferidos byte a byte, a comparacao com a copia de
// seguranca no fim do disco, e o espaco que nao pertence a nenhuma particao.
//
// Tres fatos da ementa aparecem nesta tela:
//
//  * as LACUNAS entre particoes sao a FRAGMENTACAO EXTERNA da unidade de
//    gerencia de memoria, aplicada ao meio fisico: espaco livre que existe mas
//    nao serve, porque nao esta contiguo onde se precisa;
//  * o ALINHAMENTO de 1 MiB (2048 setores) e a ligacao entre a unidade de
//    sistemas embarcados e a de gerencia de dispositivos: um inicio
//    desalinhado obriga o FTL da memoria flash a ler e regravar um bloco de
//    apagamento inteiro a cada escrita;
//  * o byte de tipo do MBR e o GUID da GPT sao DECLARATORIOS. O palpite
//    mostrado vem do conteudo do setor de boot, nao do tipo declarado.
//
// Clicar numa particao leva o editor hexadecimal ao setor de boot dela: e a
// forma de conferir, nos bytes, o que a tabela afirma.
// ---------------------------------------------------------------------------
#include "imgui.h"

#include <cstdio>
#include <string>

#include "disco/ui/painel.hpp"

namespace disco::ui {
namespace {

constexpr ImVec4 kCorAviso(0.95f, 0.70f, 0.30f, 1.0f);
constexpr ImVec4 kCorErro(0.95f, 0.45f, 0.40f, 1.0f);
constexpr ImVec4 kCorOk(0.45f, 0.85f, 0.45f, 1.0f);
constexpr ImVec4 kCorDestaque(0.55f, 0.75f, 0.95f, 1.0f);

/// Setores de um bloco de apagamento de 1 MiB, com setor logico de 512 bytes.
/// E o alinhamento que toda ferramenta de particionamento moderna respeita.
constexpr std::uint64_t kSetoresPorMiB = 2048;

constexpr ImGuiTableFlags kFlagsDeTabela = ImGuiTableFlags_Borders |
                                           ImGuiTableFlags_RowBg |
                                           ImGuiTableFlags_SizingStretchProp;

[[nodiscard]] ImVec4 corDaGravidade(AchadoDaTabela::Gravidade g) {
    switch (g) {
        case AchadoDaTabela::Gravidade::Informacao: return kCorDestaque;
        case AchadoDaTabela::Gravidade::Aviso:      return kCorAviso;
        case AchadoDaTabela::Gravidade::Erro:       return kCorErro;
    }
    return kCorDestaque;
}

[[nodiscard]] const char* textoDaGravidade(AchadoDaTabela::Gravidade g) {
    switch (g) {
        case AchadoDaTabela::Gravidade::Informacao: return "info";
        case AchadoDaTabela::Gravidade::Aviso:      return "AVISO";
        case AchadoDaTabela::Gravidade::Erro:       return "ERRO";
    }
    return "";
}

class PainelDeParticoes final : public Painel {
public:
    [[nodiscard]] const char* titulo() const override { return "Particoes"; }
    [[nodiscard]] GrupoDePainel grupo() const override {
        return GrupoDePainel::Particoes;
    }
    [[nodiscard]] bool visivelPorPadrao() const override { return true; }
    [[nodiscard]] bool disponivel(const Sessao& sessao) const override {
        return sessao.abertoAlgumAlvo();
    }

    void desenhar(Sessao& sessao) override {
        const auto info = sessao.infoDoAlvo();
        const auto tabela = sessao.tabelaDeParticoes();
        if (!info || !tabela) {
            ImGui::TextDisabled("nenhum alvo aberto - abra uma imagem ou um disco"
                                " no painel Dispositivo");
            return;
        }

        const std::size_t bps = info->bytesPorSetorLogico;

        desenharResumo(*tabela, *info);
        if (tabela->gpt) desenharConferenciaDaGpt(sessao, *tabela->gpt);
        desenharTabela(sessao, *tabela, bps);
        desenharAlinhamento(*tabela);
        desenharLacunas(sessao, *tabela, bps);
        desenharAchados(sessao, *tabela);
    }

private:
    // -----------------------------------------------------------------------
    static void desenharResumo(const TabelaDeParticoes& tabela,
                               const InfoDispositivo& info) {
        ImGui::SeparatorText("Esquema de particionamento");
        campo("formato", "%s", nomeDoFormato(tabela.formato));
        campo("assinatura 0x55AA", "%s",
              tabela.assinaturaMbrValida ? "presente no deslocamento 510" : "AUSENTE");
        campo("assinatura do disco", "%08X  (NT disk signature)",
              tabela.assinaturaDoDisco);
        campo("codigo de inicializacao", "%zu bytes no setor 0",
              tabela.codigoDeInicializacao.size());

        if (tabela.temMbrProtetor) {
            ImGui::TextWrapped(
                "MBR PROTETOR presente (tipo 0xEE). Ele existe para que uma "
                "ferramenta antiga veja o disco inteiro como ocupado e nao o "
                "reparticione; a tabela verdadeira e a GPT.");
        }

        const std::uint64_t total = info.totalDeSetores;
        const std::uint64_t ocupados = tabela.setoresOcupadosPorParticoes();
        if (total > 0) {
            campo("ocupacao", "%s de %s (%.2f%%) em %zu particao(oes)",
                  tamanhoLegivel(ocupados * static_cast<std::uint64_t>(
                                                info.bytesPorSetorLogico)).c_str(),
                  tamanhoLegivel(info.tamanhoEmBytes()).c_str(),
                  100.0 * static_cast<double>(ocupados) / static_cast<double>(total),
                  tabela.particoes.size());
        }
    }

    // -----------------------------------------------------------------------
    /// Os dois CRC32 da GPT. E o que a distingue do MBR: a tabela se
    /// autovalida, e por isso um unico byte alterado e detectavel.
    static void desenharConferenciaDaGpt(Sessao& sessao, const ConferenciaDaGpt& g) {
        ImGui::SeparatorText("GPT - cabecalho, CRC32 e copia de seguranca");

        ImGui::Text("%-22s", "assinatura EFI PART");
        ImGui::SameLine(190.0f);
        ImGui::TextColored(g.assinaturaValida ? kCorOk : kCorErro, "%s",
                           g.assinaturaValida ? "valida" : "INVALIDA");

        campo("revisao", "%u.%u", g.revisao >> 16, g.revisao & 0xFFFFu);
        campo("tamanho do cabecalho", "%u bytes", g.tamanhoDoCabecalho);
        campo("GUID do disco", "%s", g.guidDoDisco.texto().c_str());
        campo("setores usaveis", "%llu a %llu",
              static_cast<unsigned long long>(g.primeiroSetorUsavel),
              static_cast<unsigned long long>(g.ultimoSetorUsavel));
        campo("entradas reservadas", "%u de %u bytes cada", g.entradasReservadas,
              g.bytesPorEntrada);

        if (ImGui::BeginTable("gpt-crc", 4, kFlagsDeTabela)) {
            ImGui::TableSetupColumn("campo");
            ImGui::TableSetupColumn("lido do disco");
            ImGui::TableSetupColumn("calculado aqui");
            ImGui::TableSetupColumn("veredito");
            ImGui::TableHeadersRow();

            linhaDeCrc("CRC32 do cabecalho", g.crcDoCabecalhoLido,
                       g.crcDoCabecalhoCalculado, g.crcDoCabecalhoConfere);
            linhaDeCrc("CRC32 das entradas", g.crcDasEntradasLido,
                       g.crcDasEntradasCalculado, g.crcDasEntradasConfere);
            ImGui::EndTable();
        }

        ImGui::Text("%-22s", "copia de seguranca");
        ImGui::SameLine(190.0f);
        if (!g.copiaDeSegurancaPresente) {
            ImGui::TextColored(kCorAviso, "ausente");
        } else if (g.copiaDeSegurancaConfere) {
            ImGui::TextColored(kCorOk, "presente e igual a primaria (LBA %llu)",
                               static_cast<unsigned long long>(g.lbaDaCopia));
        } else {
            ImGui::TextColored(kCorErro, "presente, porem DIVERGENTE (LBA %llu)",
                               static_cast<unsigned long long>(g.lbaDaCopia));
        }

        if (g.copiaDeSegurancaPresente) {
            ImGui::SameLine();
            if (ImGui::SmallButton("ver a copia no hexadecimal")) {
                sessao.irParaSetor(g.lbaDaCopia);
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("ver o cabecalho primario")) sessao.irParaSetor(1);

        ImGui::TextWrapped(
            "O CRC32 e calculado aqui sobre os mesmos bytes que o firmware UEFI "
            "usaria, com o campo de CRC zerado durante a conta - e por isso que "
            "'lido' e 'calculado' podem ser comparados. Divergencia significa "
            "tabela alterada por fora ou midia com defeito.");
    }

    static void linhaDeCrc(const char* nome, std::uint32_t lido,
                           std::uint32_t calculado, bool confere) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(nome);
        ImGui::TableNextColumn();
        ImGui::Text("%08X", lido);
        ImGui::TableNextColumn();
        ImGui::Text("%08X", calculado);
        ImGui::TableNextColumn();
        ImGui::TextColored(confere ? kCorOk : kCorErro, "%s",
                           confere ? "confere" : "NAO CONFERE");
    }

    // -----------------------------------------------------------------------
    void desenharTabela(Sessao& sessao, const TabelaDeParticoes& tabela,
                        std::size_t bps) {
        ImGui::SeparatorText("Particoes");
        if (tabela.particoes.empty()) {
            ImGui::TextDisabled("nenhuma particao - o alvo pode ser um volume solto"
                                " (midia 'superfloppy')");
            return;
        }

        const int montada = sessao.particaoMontada();

        if (ImGui::BeginTable("particoes", 9, kFlagsDeTabela |
                                                  ImGuiTableFlags_ScrollY,
                              ImVec2(0.0f, 190.0f))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("n");
            ImGui::TableSetupColumn("inicio (LBA)");
            ImGui::TableSetupColumn("fim (LBA)");
            ImGui::TableSetupColumn("setores");
            ImGui::TableSetupColumn("tamanho");
            ImGui::TableSetupColumn("tipo declarado");
            ImGui::TableSetupColumn("sist. arq. (pelo boot)");
            ImGui::TableSetupColumn("nome");
            ImGui::TableSetupColumn("1 MiB");
            ImGui::TableHeadersRow();

            for (const auto& p : tabela.particoes) {
                ImGui::TableNextRow();
                if (p.numero == montada) {
                    ImGui::TableSetBgColor(
                        ImGuiTableBgTarget_RowBg0,
                        ImGui::GetColorU32(ImVec4(0.18f, 0.30f, 0.20f, 1.0f)));
                }

                ImGui::TableNextColumn();
                ImGui::PushID(p.numero);
                // Clicar leva o editor hexadecimal ao setor de boot: e ali que
                // esta a resposta verdadeira sobre o sistema de arquivos.
                char rotulo[32];
                std::snprintf(rotulo, sizeof rotulo, "%d##ir", p.numero);
                if (ImGui::SmallButton(rotulo)) sessao.irParaSetor(p.primeiroSetor);
                if (ImGui::BeginItemTooltip()) {
                    ImGui::Text("levar o editor hexadecimal ao setor de boot da"
                                " particao %d (LBA %llu)",
                                p.numero,
                                static_cast<unsigned long long>(p.primeiroSetor));
                    ImGui::EndTooltip();
                }
                ImGui::PopID();

                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(p.primeiroSetor));
                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(p.ultimoSetor));
                ImGui::TableNextColumn();
                ImGui::Text("%llu",
                            static_cast<unsigned long long>(p.quantidadeDeSetores));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(tamanhoLegivel(p.tamanhoEmBytes(bps)).c_str());

                ImGui::TableNextColumn();
                ImGui::TextUnformatted(p.tipoLegivel.c_str());
                if (ImGui::BeginItemTooltip()) {
                    if (!p.tipoGuid.nulo()) {
                        ImGui::Text("GUID do tipo: %s", p.tipoGuid.texto().c_str());
                        ImGui::Text("GUID unico .: %s", p.guidUnico.texto().c_str());
                        ImGui::Text("atributos ..: %016llX%s%s",
                                    static_cast<unsigned long long>(p.atributosGpt),
                                    p.somenteLeituraPorAtributo ? "  somente leitura"
                                                                : "",
                                    p.ocultaPorAtributo ? "  oculta" : "");
                    } else {
                        ImGui::Text("byte de tipo do MBR: 0x%02X", p.tipoMbr);
                        if (p.ativa) ImGui::TextUnformatted("marcada como ativa (0x80)");
                        if (p.estendida) ImGui::TextUnformatted("particao estendida");
                        if (p.numeroDoPaiEstendido != 0) {
                            ImGui::Text("logica dentro da estendida %d",
                                        p.numeroDoPaiEstendido);
                        }
                    }
                    ImGui::TextUnformatted(
                        "O tipo declarado pode mentir: quem decide e o setor de boot.");
                    ImGui::EndTooltip();
                }

                ImGui::TableNextColumn();
                ImGui::TextUnformatted(nomeDoPalpite(p.palpite));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(p.nome.empty() ? "-" : p.nome.c_str());

                ImGui::TableNextColumn();
                const bool alinhada = p.alinhadaEm(kSetoresPorMiB);
                ImGui::TextColored(alinhada ? kCorOk : kCorAviso, "%s",
                                   alinhada ? "sim" : "NAO");
            }
            ImGui::EndTable();
        }
    }

    // -----------------------------------------------------------------------
    /// Alinhamento ao bloco de apagamento da memoria flash, particao por
    /// particao. Com setor de 512 bytes, 2048 setores sao 1 MiB.
    static void desenharAlinhamento(const TabelaDeParticoes& tabela) {
        if (tabela.particoes.empty()) return;

        ImGui::SeparatorText("Alinhamento de 1 MiB (bloco de apagamento da flash)");
        if (ImGui::BeginTable("alinhamento", 4, kFlagsDeTabela)) {
            ImGui::TableSetupColumn("n");
            ImGui::TableSetupColumn("primeiro setor");
            ImGui::TableSetupColumn("LBA % 2048");
            ImGui::TableSetupColumn("alinhada");
            ImGui::TableHeadersRow();

            for (const auto& p : tabela.particoes) {
                const std::uint64_t resto = p.primeiroSetor % kSetoresPorMiB;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("%d", p.numero);
                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(p.primeiroSetor));
                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(resto));
                ImGui::TableNextColumn();
                ImGui::TextColored(resto == 0 ? kCorOk : kCorAviso, "%s",
                                   resto == 0 ? "sim" : "NAO");
            }
            ImGui::EndTable();
        }

        ImGui::TextWrapped(
            "Uma particao que nao comeca em multiplo de 2048 setores desalinha "
            "todos os clusters dela em relacao ao bloco de apagamento da memoria "
            "flash. Cada escrita de um cluster passa a atingir dois blocos "
            "fisicos, e o FTL precisa ler, alterar e regravar os dois - e o mesmo "
            "fenomeno de leitura-modificacao-escrita que a camada 1 faz em "
            "software para um pedido desalinhado, aqui pago em desgaste da midia.");
    }

    // -----------------------------------------------------------------------
    /// As lacunas sao a fragmentacao externa do meio: espaco livre que nao
    /// pertence a particao alguma e, por nao ser contiguo onde se precisa, nao
    /// pode ser usado sem reparticionar.
    static void desenharLacunas(Sessao& sessao, const TabelaDeParticoes& tabela,
                                std::size_t bps) {
        ImGui::SeparatorText("Espaco fora de qualquer particao"
                             " (fragmentacao externa do meio)");
        if (tabela.lacunas.empty()) {
            ImGui::TextDisabled("nenhuma lacuna: as particoes cobrem todo o"
                                " espaco utilizavel");
            return;
        }

        if (ImGui::BeginTable("lacunas", 5, kFlagsDeTabela)) {
            ImGui::TableSetupColumn("ir");
            ImGui::TableSetupColumn("primeiro setor");
            ImGui::TableSetupColumn("setores");
            ImGui::TableSetupColumn("tamanho");
            ImGui::TableSetupColumn("motivo");
            ImGui::TableHeadersRow();

            int indice = 0;
            for (const auto& l : tabela.lacunas) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(indice++);
                if (ImGui::SmallButton("ver")) sessao.irParaSetor(l.primeiroSetor);
                ImGui::PopID();
                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(l.primeiroSetor));
                ImGui::TableNextColumn();
                ImGui::Text("%llu",
                            static_cast<unsigned long long>(l.quantidadeDeSetores));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(
                    tamanhoLegivel(l.quantidadeDeSetores *
                                   static_cast<std::uint64_t>(bps)).c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(l.motivo.c_str());
            }
            ImGui::EndTable();
        }

        campo("total em lacunas", "%s em %zu lacuna(s)",
              tamanhoLegivel(tabela.setoresEmLacunas() *
                             static_cast<std::uint64_t>(bps)).c_str(),
              tabela.lacunas.size());
        ImGui::TextWrapped(
            "Somadas, essas lacunas podem dar muitos megabytes livres - e ainda "
            "assim nao cabe nelas uma particao nova de tamanho util, porque o "
            "espaco esta picado. E a definicao de fragmentacao externa dos "
            "slides, com o disco no lugar da memoria principal.");
    }

    // -----------------------------------------------------------------------
    static void desenharAchados(Sessao& sessao, const TabelaDeParticoes& tabela) {
        if (tabela.achados.empty()) return;

        ImGui::SeparatorText("Achados na tabela");
        ImGui::TextDisabled("estrutura invalida nao interrompe a leitura: o programa"
                            " relata e segue, para que um disco corrompido tambem"
                            " seja inspecionavel");

        if (ImGui::BeginTable("achados", 4, kFlagsDeTabela)) {
            ImGui::TableSetupColumn("gravidade");
            ImGui::TableSetupColumn("setor");
            ImGui::TableSetupColumn("mensagem");
            ImGui::TableSetupColumn("ir");
            ImGui::TableHeadersRow();

            int indice = 0;
            for (const auto& a : tabela.achados) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextColored(corDaGravidade(a.gravidade), "%s",
                                   textoDaGravidade(a.gravidade));
                ImGui::TableNextColumn();
                ImGui::Text("%llu",
                            static_cast<unsigned long long>(a.setorEnvolvido));
                ImGui::TableNextColumn();
                ImGui::TextWrapped("%s", a.mensagem.c_str());
                ImGui::TableNextColumn();
                ImGui::PushID(indice++);
                if (ImGui::SmallButton("ver")) sessao.irParaSetor(a.setorEnvolvido);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }

    // -----------------------------------------------------------------------
    /// Rotulo alinhado seguido do valor, o mesmo formato dos demais paineis.
    template <typename... Args>
    static void campo(const char* rotulo, const char* formato, Args... args) {
        ImGui::Text("%-22s", rotulo);
        ImGui::SameLine(190.0f);
        ImGui::Text(formato, args...);
    }
};

const RegistraPainel<PainelDeParticoes> registro;

}  // namespace
}  // namespace disco::ui
