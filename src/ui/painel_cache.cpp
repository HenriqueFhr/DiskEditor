// ---------------------------------------------------------------------------
// src/ui/painel_cache.cpp  -  CAMADA 4: painel da camada 1
//
// O cache de setores visto como MEMORIA VIRTUAL, que e o que ele e:
//
//      bloco de setores        <->  pagina
//      moldura do cache        <->  frame da memoria principal
//      tabela de molduras      <->  ETP (tabela de paginas), com os bits de
//                                   validade, modificacao (dirty) e referencia
//      bloco pedido e ausente  <->  FALTA DE PAGINA (page fault)
//      moldura escolhida       <->  algoritmo de SUBSTITUICAO
//      moldura modificada      <->  page out (escrita de volta)
//
// A tabela de molduras deste painel nao e um desenho de slide: e a estrutura
// real que atende toda leitura do programa, mostrada como ela esta neste
// instante. O seletor de politica troca o algoritmo em tempo de execucao, o
// que permite comparar FIFO, LRU, NRU, LFU e segunda chance sobre a MESMA
// sequencia de referencias - basta zerar as estatisticas, repetir a navegacao
// e comparar a taxa de acerto.
//
// Custo de desenho: a tabela de molduras tem tamanho FIXO (configuracao do
// cache), nao proporcional ao disco. Por isso ela pode ser lida a cada quadro
// sem violar a regra 5 da arquitetura.
// ---------------------------------------------------------------------------
#include "imgui.h"

#include <cstdio>
#include <vector>

#include "disco/ui/painel.hpp"

namespace disco::ui {
namespace {

constexpr ImVec4 kCorOk(0.45f, 0.85f, 0.45f, 1.0f);
constexpr ImVec4 kCorAviso(0.95f, 0.70f, 0.30f, 1.0f);
constexpr ImVec4 kCorApagado(0.45f, 0.45f, 0.48f, 1.0f);

constexpr ImGuiTableFlags kFlagsDeTabela = ImGuiTableFlags_Borders |
                                           ImGuiTableFlags_RowBg |
                                           ImGuiTableFlags_SizingStretchProp;

/// As politicas na ordem em que os slides as apresentam.
constexpr PoliticaDeSubstituicao kPoliticas[] = {
    PoliticaDeSubstituicao::Aleatoria, PoliticaDeSubstituicao::Fifo,
    PoliticaDeSubstituicao::Lru,       PoliticaDeSubstituicao::Nru,
    PoliticaDeSubstituicao::Lfu,       PoliticaDeSubstituicao::SegundaChance,
};

/// O que cada politica usa para escolher a vitima. E a coluna que liga o nome
/// do slide ao campo que a tabela de molduras mostra ao lado.
[[nodiscard]] const char* criterioDaPolitica(PoliticaDeSubstituicao p) {
    switch (p) {
        case PoliticaDeSubstituicao::Aleatoria:
            return "sorteio: nao usa informacao alguma da moldura";
        case PoliticaDeSubstituicao::Fifo:
            return "ordem de entrada: a moldura mais antiga sai, mesmo se muito usada";
        case PoliticaDeSubstituicao::Lru:
            return "coluna 'ultimo acesso': sai a menos recentemente usada";
        case PoliticaDeSubstituicao::Nru:
            return "bits R e M: prefere vitima nao referenciada e nao modificada";
        case PoliticaDeSubstituicao::Lfu:
            return "coluna 'acessos': sai a menos frequentemente usada";
        case PoliticaDeSubstituicao::SegundaChance:
            return "FIFO com bit R: quem foi referenciado ganha uma volta do relogio";
    }
    return "";
}

class PainelDeCache final : public Painel {
public:
    [[nodiscard]] const char* titulo() const override { return "Cache de setores"; }
    [[nodiscard]] GrupoDePainel grupo() const override {
        return GrupoDePainel::Dispositivo;
    }
    [[nodiscard]] bool visivelPorPadrao() const override { return true; }
    [[nodiscard]] bool disponivel(const Sessao& sessao) const override {
        return sessao.abertoAlgumAlvo();
    }

    void desenhar(Sessao& sessao) override {
        // Retrato sob trava, desenho fora dela: enquanto esta tela desenha,
        // uma tarefa de varredura pode estar enchendo o cache.
        EstatisticasDeCache estatisticas;
        std::vector<MolduraDeCache> molduras;
        CacheDeSetores::Config config;
        bool temCache = false;
        {
            auto trava = sessao.trava();
            CacheDeSetores* cache = sessao.cache();
            if (cache != nullptr) {
                estatisticas = cache->estatisticas();
                molduras = cache->molduras();
                config = cache->config();
                temCache = true;
            }
        }

        if (!temCache) {
            ImGui::TextDisabled("nenhum alvo aberto - o cache faz parte da pilha de"
                                " dispositivos, e so existe com um alvo aberto");
            return;
        }

        desenharControles(sessao, config);
        ImGui::Separator();
        desenharMetricas(estatisticas, config);
        ImGui::Separator();
        desenharTabelaDeMolduras(sessao, molduras, config);
    }

private:
    bool mostrarSoValidas_{true};

    // -----------------------------------------------------------------------
    void desenharControles(Sessao& sessao, const CacheDeSetores::Config& config) {
        ImGui::SeparatorText("Algoritmo de substituicao (trocavel em execucao)");

        int atual = 0;
        for (int i = 0; i < static_cast<int>(std::size(kPoliticas)); ++i) {
            if (kPoliticas[i] == config.substituicao) atual = i;
        }

        ImGui::SetNextItemWidth(220.0f);
        if (ImGui::BeginCombo("politica",
                              nomeDaPolitica(kPoliticas[atual]).c_str())) {
            for (int i = 0; i < static_cast<int>(std::size(kPoliticas)); ++i) {
                const bool escolhida = (i == atual);
                if (ImGui::Selectable(nomeDaPolitica(kPoliticas[i]).c_str(),
                                      escolhida)) {
                    trocar(sessao, kPoliticas[i]);
                }
                if (ImGui::BeginItemTooltip()) {
                    ImGui::TextUnformatted(criterioDaPolitica(kPoliticas[i]));
                    ImGui::EndTooltip();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", criterioDaPolitica(config.substituicao));

        if (ImGui::Button("zerar estatisticas")) {
            auto trava = sessao.trava();
            if (CacheDeSetores* cache = sessao.cache(); cache != nullptr) {
                cache->zerarEstatisticas();
            }
        }
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(
                "Para comparar as politicas: zere, repita a mesma navegacao\n"
                "(os mesmos setores, na mesma ordem) e compare a taxa de\n"
                "acerto e o numero de substituicoes. A sequencia de\n"
                "referencias e a mesma; so o algoritmo muda.");
            ImGui::EndTooltip();
        }
        ImGui::SameLine();
        if (ImGui::Button("esvaziar o cache")) {
            auto trava = sessao.trava();
            if (CacheDeSetores* cache = sessao.cache(); cache != nullptr) {
                // Esvaziar grava as molduras modificadas antes de descartar:
                // e o page out forcado de todas as paginas sujas.
                cache->esvaziar();
            }
        }
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(
                "Invalida todas as molduras (e grava as modificadas). A\n"
                "proxima leitura de cada bloco volta a ser falta de pagina.");
            ImGui::EndTooltip();
        }

        ImGui::Text("bloco = %zu setores (%s)   |   %zu molduras   |   cache de %s",
                    config.setoresPorBloco,
                    tamanhoLegivel(config.setoresPorBloco * 512).c_str(),
                    config.molduras,
                    tamanhoLegivel(static_cast<std::uint64_t>(config.molduras) *
                                   config.setoresPorBloco * 512).c_str());
        ImGui::Text("politica de escrita: %s",
                    config.escrita == PoliticaDeEscrita::WriteThrough
                        ? "write-through (grava no cache e no meio na mesma operacao)"
                        : "preguicosa (grava na substituicao ou em sincronizar)");
    }

    static void trocar(Sessao& sessao, PoliticaDeSubstituicao nova) {
        auto trava = sessao.trava();
        if (CacheDeSetores* cache = sessao.cache(); cache != nullptr) {
            cache->trocarPolitica(nova);
        }
    }

    // -----------------------------------------------------------------------
    static void desenharMetricas(const EstatisticasDeCache& e,
                                 const CacheDeSetores::Config& config) {
        ImGui::SeparatorText("Metricas - os numeros da unidade de memoria virtual");

        if (ImGui::BeginTable("metricas", 3, kFlagsDeTabela)) {
            ImGui::TableSetupColumn("medida");
            ImGui::TableSetupColumn("valor");
            ImGui::TableSetupColumn("o que e, no slide",
                                    ImGuiTableColumnFlags_WidthStretch, 2.2f);
            ImGui::TableHeadersRow();

            linha("consultas", "%llu", "referencias a blocos feitas ao cache",
                  static_cast<unsigned long long>(e.consultas));
            linha("acertos", "%llu", "bloco encontrado em moldura valida",
                  static_cast<unsigned long long>(e.acertos));
            linha("faltas", "%llu", "FALTA DE PAGINA: ida obrigatoria ao meio fisico",
                  static_cast<unsigned long long>(e.faltas));
            linha("substituicoes", "%llu",
                  "moldura tomada de outro bloco por falta de moldura livre",
                  static_cast<unsigned long long>(e.substituicoes));
            linha("escritas de volta", "%llu",
                  "PAGE OUT: a vitima estava modificada e teve de ser gravada",
                  static_cast<unsigned long long>(e.escritasDeVolta));
            linha("blocos lidos do meio", "%llu", "quantas idas ao disco de fato",
                  static_cast<unsigned long long>(e.blocosLidosDoMeio));
            linha("molduras ocupadas", "%zu de %zu",
                  "quanto da memoria do cache esta em uso", e.moldurasOcupadas,
                  e.molduras != 0 ? e.molduras : config.molduras);

            // Taxa de acerto em destaque: e o numero que distingue uma
            // politica da outra sobre a mesma sequencia de referencias.
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted("taxa de acerto");
            ImGui::TableNextColumn();
            const double taxa = e.taxaDeAcerto();
            ImGui::TextColored(taxa >= 0.5 ? kCorOk : kCorAviso, "%.2f%%",
                               100.0 * taxa);
            ImGui::TableNextColumn();
            ImGui::TextWrapped("acertos / consultas - a medida de eficacia do cache");

            linha("bytes servidos do cache", "%s",
                  "trafego que NAO foi ao meio fisico",
                  tamanhoLegivel(e.bytesServidosDoCache).c_str());
            linha("bytes lidos do meio", "%s",
                  "trafego que foi ao meio fisico de verdade",
                  tamanhoLegivel(e.bytesLidosDoMeio).c_str());
            linha("conjunto de trabalho", "%zu bloco(s)",
                  "blocos distintos referenciados: estimativa do working set",
                  e.blocosDistintosReferenciados);

            ImGui::EndTable();
        }

        const std::uint64_t totalDeBytes = e.bytesServidosDoCache + e.bytesLidosDoMeio;
        if (totalDeBytes > 0) {
            const float fracao = static_cast<float>(
                static_cast<double>(e.bytesServidosDoCache) /
                static_cast<double>(totalDeBytes));
            char texto[96];
            std::snprintf(texto, sizeof texto, "%.1f%% dos bytes vieram do cache",
                          100.0 * static_cast<double>(fracao));
            ImGui::ProgressBar(fracao, ImVec2(320.0f, 0.0f), texto);
        }

        if (e.blocosDistintosReferenciados > config.molduras) {
            ImGui::TextColored(
                kCorAviso,
                "o conjunto de trabalho (%zu blocos) e maior que o numero de"
                " molduras (%zu): substituicao garantida",
                e.blocosDistintosReferenciados, config.molduras);
            ImGui::TextWrapped(
                "E o criterio dos slides: quando o conjunto de trabalho nao cabe "
                "nas molduras disponiveis, a taxa de falta de pagina sobe por "
                "mais inteligente que seja a politica de substituicao.");
        }
    }

    template <typename... Args>
    static void linha(const char* medida, const char* formato,
                      const char* explicacao, Args... args) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(medida);
        ImGui::TableNextColumn();
        ImGui::Text(formato, args...);
        ImGui::TableNextColumn();
        ImGui::TextWrapped("%s", explicacao);
    }

    // -----------------------------------------------------------------------
    /// A tabela de molduras: a ETP dos slides, com os tres bits visiveis.
    void desenharTabelaDeMolduras(Sessao& sessao,
                                  const std::vector<MolduraDeCache>& molduras,
                                  const CacheDeSetores::Config& config) {
        ImGui::SeparatorText("Tabela de molduras - a ETP (tabela de paginas)");
        ImGui::Checkbox("mostrar somente molduras validas", &mostrarSoValidas_);
        ImGui::SameLine();
        ImGui::TextDisabled("V = bit de validade, M = bit de modificacao (dirty),"
                            " R = bit de referencia");

        // Indices das linhas a mostrar, resolvidos antes da tabela: o
        // ImGuiListClipper precisa de um numero de linhas conhecido.
        std::vector<std::size_t> visiveis;
        visiveis.reserve(molduras.size());
        for (std::size_t i = 0; i < molduras.size(); ++i) {
            if (!mostrarSoValidas_ || molduras[i].valida) visiveis.push_back(i);
        }

        ImGui::Text("%zu de %zu moldura(s) mostradas", visiveis.size(),
                    molduras.size());

        if (visiveis.empty()) {
            ImGui::TextDisabled("nenhuma moldura valida ainda: o cache esta vazio,"
                                " e a primeira leitura sera falta de pagina");
            return;
        }

        if (ImGui::BeginTable("molduras", 8,
                              kFlagsDeTabela | ImGuiTableFlags_ScrollY,
                              ImVec2(0.0f, 320.0f))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("moldura");
            ImGui::TableSetupColumn("V");
            ImGui::TableSetupColumn("M");
            ImGui::TableSetupColumn("R");
            ImGui::TableSetupColumn("bloco residente (LBA inicial)");
            ImGui::TableSetupColumn("acessos (LFU)");
            ImGui::TableSetupColumn("ultimo acesso (LRU)");
            ImGui::TableSetupColumn("ir");
            ImGui::TableHeadersRow();

            // Clipper: desenha so as linhas visiveis na rolagem. Sem ele, mil
            // molduras produzem mil linhas de geometria por quadro.
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(visiveis.size()));
            while (clipper.Step()) {
                for (int linhaDaTela = clipper.DisplayStart;
                     linhaDaTela < clipper.DisplayEnd; ++linhaDaTela) {
                    const auto indice = visiveis[static_cast<std::size_t>(linhaDaTela)];
                    desenharMoldura(sessao, molduras[indice], config);
                }
            }
            clipper.End();
            ImGui::EndTable();
        }

        ImGui::TextWrapped(
            "Cada linha e uma moldura de %s. O 'bloco residente' e o numero da "
            "pagina que esta carregada nela. Os tres bits sao os mesmos da ETP "
            "dos slides, e sao exatamente o que as politicas NRU e segunda "
            "chance consultam para escolher a vitima.",
            tamanhoLegivel(config.setoresPorBloco * 512).c_str());
    }

    static void desenharMoldura(Sessao& sessao, const MolduraDeCache& m,
                                const CacheDeSetores::Config& config) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::Text("%zu", m.indice);

        ImGui::TableNextColumn();
        bit(m.valida, kCorOk);
        ImGui::TableNextColumn();
        bit(m.modificada, kCorAviso);
        ImGui::TableNextColumn();
        bit(m.referenciada, kCorOk);

        ImGui::TableNextColumn();
        if (m.valida) {
            const std::uint64_t bloco =
                config.setoresPorBloco != 0 ? m.primeiroSetor / config.setoresPorBloco
                                            : 0;
            ImGui::Text("bloco %llu  (LBA %llu a %llu)",
                        static_cast<unsigned long long>(bloco),
                        static_cast<unsigned long long>(m.primeiroSetor),
                        static_cast<unsigned long long>(
                            m.primeiroSetor + config.setoresPorBloco - 1));
        } else {
            ImGui::TextColored(kCorApagado, "(livre)");
        }

        ImGui::TableNextColumn();
        ImGui::Text("%llu", static_cast<unsigned long long>(m.acessos));
        ImGui::TableNextColumn();
        ImGui::Text("%llu", static_cast<unsigned long long>(m.ultimoAcesso));

        ImGui::TableNextColumn();
        if (m.valida) {
            ImGui::PushID(static_cast<int>(m.indice));
            if (ImGui::SmallButton("ver")) sessao.irParaSetor(m.primeiroSetor);
            ImGui::PopID();
        }
    }

    static void bit(bool ligado, const ImVec4& cor) {
        if (ligado) {
            ImGui::TextColored(cor, "1");
        } else {
            ImGui::TextColored(kCorApagado, "0");
        }
    }
};

const RegistraPainel<PainelDeCache> registro;

}  // namespace
}  // namespace disco::ui
