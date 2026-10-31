// ---------------------------------------------------------------------------
// src/ui/painel_escalonador.cpp  -  CAMADA 4: painel da camada 1
//
// O escalonador de requisicoes de E/S, com os numeros da unidade de
// escalonamento medidos sobre o alvo real:
//
//      fila de prontos          a fila de requisicoes ainda nao atendidas
//      turnaround               da chegada ao termino de cada requisicao
//      espera                   turnaround menos o tempo de servico
//      preempcao                perda da vez por fim de quantum (circular)
//      starvation               maior espera observada na fila
//      deslocamento do cabecote a metrica que separa FCFS de SSTF e de SCAN
//
// O botao "comparar politicas" e o que esta tela tem de mais valioso: ele
// reexecuta a sequencia de requisicoes JA REGISTRADA sob cada politica, sem
// tocar no disco, e monta a tabela FCFS x SJF x Circular x Prioridade x SSTF x
// SCAN x C-SCAN do slide - com os numeros do alvo que esta aberto, e nao com
// um exemplo inventado.
//
// Custo de desenho: as estatisticas e a fila atual tem tamanho limitado por
// configuracao (`historicoMaximo`), nao pelo tamanho do disco. A comparacao
// roda sobre o historico em memoria e nao le setor algum.
// ---------------------------------------------------------------------------
#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <string>
#include <vector>

#include "disco/ui/painel.hpp"

namespace disco::ui {
namespace {

constexpr ImVec4 kCorOk(0.45f, 0.85f, 0.45f, 1.0f);
constexpr ImVec4 kCorAviso(0.95f, 0.70f, 0.30f, 1.0f);
constexpr ImVec4 kCorDestaque(0.55f, 0.75f, 0.95f, 1.0f);

constexpr ImGuiTableFlags kFlagsDeTabela = ImGuiTableFlags_Borders |
                                           ImGuiTableFlags_RowBg |
                                           ImGuiTableFlags_SizingStretchProp;

/// As politicas na ordem dos slides: primeiro as de processo, depois as de
/// disco, que entram no relatorio como extensao do mesmo tema.
constexpr PoliticaDeEscalonamento kPoliticas[] = {
    PoliticaDeEscalonamento::Fcfs,
    PoliticaDeEscalonamento::Sjf,
    PoliticaDeEscalonamento::Circular,
    PoliticaDeEscalonamento::Prioridade,
    PoliticaDeEscalonamento::MultiplasFilas,
    PoliticaDeEscalonamento::MultiplasFilasRealimentadas,
    PoliticaDeEscalonamento::Sstf,
    PoliticaDeEscalonamento::Scan,
    PoliticaDeEscalonamento::CScan,
};

[[nodiscard]] const char* nomeDaPrioridade(Prioridade p) {
    switch (p) {
        case Prioridade::Interativa: return "interativa";
        case Prioridade::Normal:     return "normal";
        case Prioridade::Lote:       return "lote";
    }
    return "?";
}

class PainelDeEscalonador final : public Painel {
public:
    [[nodiscard]] const char* titulo() const override { return "Escalonador de E/S"; }
    [[nodiscard]] GrupoDePainel grupo() const override {
        return GrupoDePainel::Dispositivo;
    }
    [[nodiscard]] bool visivelPorPadrao() const override { return true; }
    [[nodiscard]] bool disponivel(const Sessao& sessao) const override {
        return sessao.abertoAlgumAlvo();
    }

    void desenhar(Sessao& sessao) override {
        // Retrato sob trava, desenho fora dela.
        EstatisticasDeEscalonamento estatisticas;
        std::vector<RequisicaoNaFila> fila;
        std::vector<RequisicaoAtendida> historico;
        EscalonadorDeIO::Config config;
        Lba cabecote = 0;
        bool temEscalonador = false;
        {
            auto trava = sessao.trava();
            EscalonadorDeIO* escalonador = sessao.escalonador();
            if (escalonador != nullptr) {
                estatisticas = escalonador->estatisticas();
                fila = escalonador->filaAtual();
                historico = escalonador->historico();
                config = escalonador->config();
                cabecote = escalonador->posicaoDoCabecote();
                temEscalonador = true;
            }
        }

        if (!temEscalonador) {
            ImGui::TextDisabled("nenhum alvo aberto - o escalonador faz parte da"
                                " pilha de dispositivos");
            return;
        }

        desenharControles(sessao, config, cabecote);
        ImGui::Separator();
        desenharMetricas(estatisticas);
        ImGui::Separator();
        desenharComparacao(sessao, historico, cabecote);
        ImGui::Separator();
        desenharFila(sessao, fila);
        desenharHistorico(sessao, historico);
    }

private:
    std::vector<EscalonadorDeIO::Comparacao> comparacao_;
    std::size_t requisicoesComparadas_{0};
    Lba cabecoteDaComparacao_{0};
    bool comparou_{false};

    // -----------------------------------------------------------------------
    void desenharControles(Sessao& sessao, const EscalonadorDeIO::Config& config,
                           Lba cabecote) {
        ImGui::SeparatorText("Politica e quantum (trocaveis em execucao)");

        int atual = 0;
        for (int i = 0; i < static_cast<int>(std::size(kPoliticas)); ++i) {
            if (kPoliticas[i] == config.politica) atual = i;
        }

        ImGui::SetNextItemWidth(280.0f);
        if (ImGui::BeginCombo("politica",
                              nomeDoEscalonamento(kPoliticas[atual]).c_str())) {
            for (int i = 0; i < static_cast<int>(std::size(kPoliticas)); ++i) {
                if (ImGui::Selectable(nomeDoEscalonamento(kPoliticas[i]).c_str(),
                                      i == atual)) {
                    auto trava = sessao.trava();
                    if (EscalonadorDeIO* e = sessao.escalonador(); e != nullptr) {
                        e->trocarPolitica(kPoliticas[i]);
                    }
                }
                if (ImGui::BeginItemTooltip()) {
                    ImGui::Text("%s", escalonamentoEhPreemptivo(kPoliticas[i])
                                          ? "preemptiva: usa quantum"
                                          : "nao preemptiva: a requisicao vai ate o fim");
                    ImGui::EndTooltip();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::TextColored(escalonamentoEhPreemptivo(config.politica) ? kCorAviso
                                                                     : kCorOk,
                           "%s", escalonamentoEhPreemptivo(config.politica)
                                     ? "PREEMPTIVA"
                                     : "nao preemptiva");

        int quantum = static_cast<int>(config.quantumEmSetores);
        ImGui::SetNextItemWidth(160.0f);
        if (ImGui::InputInt("quantum (setores)", &quantum, 8, 64,
                            ImGuiInputTextFlags_EnterReturnsTrue)) {
            auto trava = sessao.trava();
            if (EscalonadorDeIO* e = sessao.escalonador(); e != nullptr) {
                e->ajustarQuantum(static_cast<std::size_t>(std::max(1, quantum)));
            }
        }
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(
                "O trade-off do slide, em setores: quantum pequeno melhora o\n"
                "tempo de resposta e aumenta o overhead de troca de contexto;\n"
                "quantum grande faz o contrario. Os contadores de preempcao e\n"
                "de troca de contexto abaixo mostram o preco escolhido.");
            ImGui::EndTooltip();
        }

        ImGui::Text("servidoras: %zu   |   envelhecimento: %s   |   posicao do"
                    " cabecote: LBA %llu",
                    config.servidoras, config.envelhecimento ? "ligado" : "desligado",
                    static_cast<unsigned long long>(cabecote));
        if (config.envelhecimento) {
            ImGui::TextDisabled("envelhecimento ligado: a prioridade de quem espera"
                                " sobe com o tempo, o que e o remedio dos slides"
                                " contra starvation");
        }

        if (ImGui::Button("zerar estatisticas")) {
            auto trava = sessao.trava();
            if (EscalonadorDeIO* e = sessao.escalonador(); e != nullptr) {
                e->zerarEstatisticas();
            }
            comparou_ = false;
            comparacao_.clear();
        }
    }

    // -----------------------------------------------------------------------
    static void desenharMetricas(const EstatisticasDeEscalonamento& e) {
        ImGui::SeparatorText("Metricas medidas");

        if (ImGui::BeginTable("metricas-escalonador", 4, kFlagsDeTabela)) {
            ImGui::TableSetupColumn("medida");
            ImGui::TableSetupColumn("media");
            ImGui::TableSetupColumn("maximo");
            ImGui::TableSetupColumn("o que e", ImGuiTableColumnFlags_WidthStretch, 2.0f);
            ImGui::TableHeadersRow();

            linhaDupla("turnaround (ms)", e.turnaroundMedioMs, e.turnaroundMaximoMs,
                       "da chegada na fila ao termino: a definicao do slide");
            linhaDupla("espera (ms)", e.esperaMediaMs, e.esperaMaximaMs,
                       "tempo parado na fila antes de ser atendida");
            ImGui::EndTable();
        }

        if (ImGui::BeginTable("contadores", 3, kFlagsDeTabela)) {
            ImGui::TableSetupColumn("contador");
            ImGui::TableSetupColumn("valor");
            ImGui::TableSetupColumn("o que e", ImGuiTableColumnFlags_WidthStretch, 2.0f);
            ImGui::TableHeadersRow();

            linha("requisicoes atendidas", "%llu", "trabalho concluido",
                  static_cast<unsigned long long>(e.requisicoes));
            linha("setores transferidos", "%llu", "volume de dados movido",
                  static_cast<unsigned long long>(e.setoresTransferidos));
            linha("deslocamento total", "%llu setor(es)",
                  "soma dos saltos de LBA: o 'caminho andado' pelo cabecote",
                  static_cast<unsigned long long>(e.deslocamentoTotalDoCabecote));
            linha("deslocamento medio", "%.1f setor(es)",
                  "por requisicao: a metrica que separa FCFS de SSTF e de SCAN",
                  e.deslocamentoMedio());
            linha("throughput", "%.1f req/s", "requisicoes atendidas por segundo",
                  e.throughput());
            linha("preempcoes", "%llu",
                  "vezes em que uma requisicao perdeu a vez por fim de quantum",
                  static_cast<unsigned long long>(e.preempcoes));
            linha("trocas de contexto", "%llu",
                  "o custo da preempcao: trabalho gasto em trocar, nao em servir",
                  static_cast<unsigned long long>(e.trocasDeContexto));
            linha("fila agora", "%zu", "requisicoes esperando neste instante",
                  e.tamanhoAtualDaFila);
            linha("maior fila observada", "%zu",
                  "pico de concorrencia por E/S desde o inicio",
                  e.maiorFilaObservada);

            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted("maior espera na fila");
            ImGui::TableNextColumn();
            ImGui::TextColored(e.maiorEsperaNaFila > 0 ? kCorAviso : kCorOk, "%llu",
                               static_cast<unsigned long long>(e.maiorEsperaNaFila));
            ImGui::TableNextColumn();
            ImGui::TextWrapped("quantas vezes a requisicao mais preterida foi"
                               " passada para tras: e o indicio de STARVATION");
            ImGui::EndTable();
        }
    }

    static void linhaDupla(const char* medida, double media, double maximo,
                           const char* explicacao) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(medida);
        ImGui::TableNextColumn();
        ImGui::Text("%.3f", media);
        ImGui::TableNextColumn();
        ImGui::Text("%.3f", maximo);
        ImGui::TableNextColumn();
        ImGui::TextWrapped("%s", explicacao);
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
    /// A tabela do slide, com os numeros do alvo real. A comparacao e feita
    /// sobre a sequencia JA ATENDIDA: nenhum setor e lido de novo, e por isso
    /// ela pode ser disparada por um clique sem virar tarefa.
    void desenharComparacao(Sessao& sessao,
                            const std::vector<RequisicaoAtendida>& historico,
                            Lba cabecote) {
        ImGui::SeparatorText("Comparacao de politicas sobre a mesma sequencia");

        const bool semHistorico = historico.empty();
        if (semHistorico) ImGui::BeginDisabled();
        if (ImGui::Button("comparar politicas")) {
            auto trava = sessao.trava();
            if (EscalonadorDeIO* e = sessao.escalonador(); e != nullptr) {
                // `compararPoliticas` reexecuta a sequencia em memoria, sem
                // tocar no disco: o custo e proporcional ao historico, que tem
                // teto por configuracao.
                comparacao_ = e->compararPoliticas(historico, cabecote);
                requisicoesComparadas_ = historico.size();
                cabecoteDaComparacao_ = cabecote;
                comparou_ = true;
            }
        }
        if (semHistorico) ImGui::EndDisabled();

        if (semHistorico) {
            ImGui::SameLine();
            ImGui::TextDisabled("sem historico: navegue pelo disco (ou construa o"
                                " mapa de ocupacao) para gerar requisicoes");
            return;
        }

        ImGui::SameLine();
        ImGui::TextDisabled("%zu requisicao(oes) no historico", historico.size());

        if (!comparou_) {
            ImGui::TextWrapped(
                "A comparacao reexecuta a MESMA sequencia de requisicoes sob cada "
                "politica, sem tocar no disco. E a tabela do slide de "
                "escalonamento, calculada com o trafego que este programa "
                "realmente gerou neste alvo.");
            return;
        }

        ImGui::Text("sequencia de %zu requisicao(oes), cabecote inicial no LBA %llu",
                    requisicoesComparadas_,
                    static_cast<unsigned long long>(cabecoteDaComparacao_));

        // Destaca o melhor de cada coluna: e o que torna a tabela uma
        // conclusao, e nao uma lista de numeros.
        std::uint64_t melhorDeslocamento = 0;
        double melhorTurnaround = 0.0;
        double melhorEsperaMaxima = 0.0;
        bool primeiro = true;
        for (const auto& c : comparacao_) {
            if (primeiro) {
                melhorDeslocamento = c.deslocamentoTotal;
                melhorTurnaround = c.turnaroundMedio;
                melhorEsperaMaxima = c.esperaMaxima;
                primeiro = false;
                continue;
            }
            melhorDeslocamento = std::min(melhorDeslocamento, c.deslocamentoTotal);
            melhorTurnaround = std::min(melhorTurnaround, c.turnaroundMedio);
            melhorEsperaMaxima = std::min(melhorEsperaMaxima, c.esperaMaxima);
        }

        if (ImGui::BeginTable("comparacao", 6, kFlagsDeTabela)) {
            ImGui::TableSetupColumn("politica");
            ImGui::TableSetupColumn("tipo");
            ImGui::TableSetupColumn("deslocamento do cabecote");
            ImGui::TableSetupColumn("turnaround medio");
            ImGui::TableSetupColumn("espera media");
            ImGui::TableSetupColumn("espera maxima (starvation)");
            ImGui::TableHeadersRow();

            for (const auto& c : comparacao_) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(nomeDoEscalonamento(c.politica).c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(escalonamentoEhPreemptivo(c.politica)
                                           ? "preemptiva"
                                           : "nao preemptiva");

                ImGui::TableNextColumn();
                corDoMelhor(c.deslocamentoTotal == melhorDeslocamento);
                ImGui::Text("%llu setor(es)",
                            static_cast<unsigned long long>(c.deslocamentoTotal));
                ImGui::PopStyleColor();

                ImGui::TableNextColumn();
                corDoMelhor(c.turnaroundMedio <= melhorTurnaround);
                ImGui::Text("%.3f ms", c.turnaroundMedio);
                ImGui::PopStyleColor();

                ImGui::TableNextColumn();
                ImGui::Text("%.3f ms", c.esperaMedia);

                ImGui::TableNextColumn();
                corDoMelhor(c.esperaMaxima <= melhorEsperaMaxima);
                ImGui::Text("%.3f ms", c.esperaMaxima);
                ImGui::PopStyleColor();
            }
            ImGui::EndTable();
        }

        ImGui::TextWrapped(
            "Leitura da tabela: as politicas de disco (SSTF, SCAN, C-SCAN) tendem "
            "a ganhar na coluna de deslocamento, porque e exatamente isso que "
            "elas minimizam - e perdem na coluna de espera maxima, porque "
            "atender sempre o vizinho mais proximo deixa o pedido distante para "
            "tras. FCFS e o oposto: o pior deslocamento e a maior justica. Nao "
            "existe politica melhor em todas as colunas, e esse e o ponto do "
            "slide.");
    }

    static void corDoMelhor(bool melhor) {
        ImGui::PushStyleColor(ImGuiCol_Text,
                              melhor ? kCorOk
                                     : ImGui::GetStyleColorVec4(ImGuiCol_Text));
    }

    // -----------------------------------------------------------------------
    static void desenharFila(Sessao& sessao,
                             const std::vector<RequisicaoNaFila>& fila) {
        ImGui::SeparatorText("Fila de prontos (requisicoes esperando)");
        if (fila.empty()) {
            ImGui::TextDisabled("fila vazia - o escalonador so tem fila quando ha"
                                " concorrencia, e e o gerenciador de tarefas que"
                                " a produz");
            return;
        }

        if (ImGui::BeginTable("fila", 7, kFlagsDeTabela | ImGuiTableFlags_ScrollY,
                              ImVec2(0.0f, 140.0f))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("id");
            ImGui::TableSetupColumn("LBA");
            ImGui::TableSetupColumn("setores");
            ImGui::TableSetupColumn("tipo");
            ImGui::TableSetupColumn("prioridade");
            ImGui::TableSetupColumn("esperando ha (ms)");
            ImGui::TableSetupColumn("tarefa");
            ImGui::TableHeadersRow();

            for (const auto& r : fila) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(static_cast<int>(r.id));
                char rotulo[32];
                std::snprintf(rotulo, sizeof rotulo, "%llu",
                              static_cast<unsigned long long>(r.id));
                if (ImGui::SmallButton(rotulo)) sessao.irParaSetor(r.inicio);
                ImGui::PopID();
                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(r.inicio));
                ImGui::TableNextColumn();
                ImGui::Text("%zu", r.quantidadeDeSetores);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(r.escrita ? "escrita" : "leitura");
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(nomeDaPrioridade(r.prioridade));
                ImGui::TableNextColumn();
                ImGui::Text("%.1f", r.esperandoHaMs);
                ImGui::TableNextColumn();
                ImGui::Text("%s (fila %d)", r.tarefa.c_str(), r.filaDeOrigem);
            }
            ImGui::EndTable();
        }
    }

    static void desenharHistorico(Sessao& sessao,
                                  const std::vector<RequisicaoAtendida>& historico) {
        ImGui::SeparatorText("Historico de requisicoes atendidas");
        if (historico.empty()) {
            ImGui::TextDisabled("nenhuma requisicao atendida ainda");
            return;
        }

        if (ImGui::BeginTable("historico", 8,
                              kFlagsDeTabela | ImGuiTableFlags_ScrollY,
                              ImVec2(0.0f, 220.0f))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("id");
            ImGui::TableSetupColumn("LBA");
            ImGui::TableSetupColumn("setores");
            ImGui::TableSetupColumn("tipo");
            ImGui::TableSetupColumn("deslocamento");
            ImGui::TableSetupColumn("espera (ms)");
            ImGui::TableSetupColumn("turnaround (ms)");
            ImGui::TableSetupColumn("preempcoes / preterida");
            ImGui::TableHeadersRow();

            // As ultimas requisicoes primeiro: e o que interessa olhar.
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(historico.size()));
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const std::size_t indice =
                        historico.size() - 1 - static_cast<std::size_t>(i);
                    const auto& r = historico[indice];

                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::PushID(static_cast<int>(r.id));
                    char rotulo[32];
                    std::snprintf(rotulo, sizeof rotulo, "%llu",
                                  static_cast<unsigned long long>(r.id));
                    if (ImGui::SmallButton(rotulo)) sessao.irParaSetor(r.inicio);
                    ImGui::PopID();
                    ImGui::TableNextColumn();
                    ImGui::Text("%llu", static_cast<unsigned long long>(r.inicio));
                    ImGui::TableNextColumn();
                    ImGui::Text("%zu", r.quantidadeDeSetores);
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(r.escrita ? "escrita" : "leitura");
                    ImGui::TableNextColumn();
                    ImGui::Text("%llu", static_cast<unsigned long long>(
                                            r.deslocamentoDoCabecote));
                    ImGui::TableNextColumn();
                    ImGui::Text("%.3f", r.esperaMs());
                    ImGui::TableNextColumn();
                    ImGui::Text("%.3f", r.turnaroundMs());
                    ImGui::TableNextColumn();
                    if (r.esperasNaFila > 0) {
                        ImGui::TextColored(kCorAviso, "%u / %u", r.preempcoes,
                                           r.esperasNaFila);
                    } else {
                        ImGui::Text("%u / %u", r.preempcoes, r.esperasNaFila);
                    }
                }
            }
            clipper.End();
            ImGui::EndTable();
        }

        ImGui::TextColored(kCorDestaque,
                           "cada linha e uma chamada de sistema que levou a thread"
                           " chamadora de EXECUCAO para ESPERA e de volta a PRONTA");
    }
};

const RegistraPainel<PainelDeEscalonador> registro;

}  // namespace
}  // namespace disco::ui
