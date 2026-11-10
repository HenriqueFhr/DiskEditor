// ---------------------------------------------------------------------------
// src/ui/painel_escalonador_cpu.cpp  -  CAMADA 4: painel da camada 0
//
// Escalonamento de PROCESSOS sobre a CPU (slide 10), ao lado do escalonador de
// E/S: o painel "Escalonador de E/S" mostra as politicas aplicadas a
// requisicoes de disco; este as aplica a processos com rajadas de CPU e de
// E/S, com o diagrama de Gantt desenhado em barras.
//
// Tudo aqui e SIMULACAO deterministica (escalonarCpu): as cargas sao as de
// demonstracao. A carga medida sobre uma imagem e produzida pelo comando
// `disco-cli cpu <imagem> --medir`.
//
// Custo de desenho: a simulacao so e refeita quando um parametro muda, e o
// tamanho da carga e fixo e pequeno - nao cresce com o disco.
// ---------------------------------------------------------------------------
#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "disco/nucleo/escalonador_cpu.hpp"
#include "disco/ui/painel.hpp"

namespace disco::ui {
namespace {

constexpr ImGuiTableFlags kFlagsDeTabela = ImGuiTableFlags_Borders |
                                           ImGuiTableFlags_RowBg |
                                           ImGuiTableFlags_SizingStretchProp;

[[nodiscard]] ImU32 corDoProcesso(int i) {
    const float matiz = static_cast<float>((i * 37) % 360) / 360.0f;
    return ImColor::HSV(matiz, 0.55f, 0.80f);
}

class PainelDeEscalonadorDeCpu final : public Painel {
public:
    [[nodiscard]] const char* titulo() const override { return "Escalonador de CPU"; }
    [[nodiscard]] GrupoDePainel grupo() const override { return GrupoDePainel::Concorrencia; }

    void desenhar(Sessao&) override {
        bool mudou = !calculado_;

        const auto cargas = nomesDasCargasDeDemonstracao();
        if (ImGui::BeginCombo("carga", cargas[static_cast<std::size_t>(carga_)].c_str())) {
            for (int i = 0; i < static_cast<int>(cargas.size()); ++i) {
                if (ImGui::Selectable(cargas[static_cast<std::size_t>(i)].c_str(), i == carga_)) {
                    carga_ = i;
                    mudou = true;
                }
            }
            ImGui::EndCombo();
        }

        const auto politicas = todasAsPoliticasDeCpu();
        if (ImGui::BeginCombo("politica", nomeDaPoliticaDeCpu(cfg_.politica))) {
            for (const auto p : politicas) {
                if (ImGui::Selectable(nomeDaPoliticaDeCpu(p), p == cfg_.politica)) {
                    cfg_.politica = p;
                    mudou = true;
                }
            }
            ImGui::EndCombo();
        }

        int quantum = static_cast<int>(cfg_.quantum);
        if (ImGui::SliderInt("quantum (u.t.)", &quantum, 1, 20)) {
            cfg_.quantum = static_cast<std::uint32_t>(quantum);
            mudou = true;
        }
        int troca = static_cast<int>(cfg_.custoDaTrocaDeContexto);
        if (ImGui::SliderInt("custo da troca de contexto", &troca, 0, 3)) {
            cfg_.custoDaTrocaDeContexto = static_cast<std::uint32_t>(troca);
            mudou = true;
        }
        mudou |= ImGui::Checkbox("envelhecimento", &cfg_.envelhecimento);
        if (cfg_.envelhecimento) {
            ImGui::SameLine();
            int intervalo = static_cast<int>(cfg_.intervaloDeEnvelhecimento);
            ImGui::SetNextItemWidth(120.0f);
            if (ImGui::SliderInt("a cada (u.t.)", &intervalo, 1, 10)) {
                cfg_.intervaloDeEnvelhecimento = static_cast<std::uint32_t>(intervalo);
                mudou = true;
            }
        }
        mudou |= ImGui::SliderInt("acrescimo ao sair da espera", &cfg_.acrescimoAoSairDaEspera, 0, 3);

        if (mudou) recalcular();

        ImGui::Separator();
        if (!erro_.empty()) {
            ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.45f, 1.0f), "%s", erro_.c_str());
            return;
        }
        ImGui::TextDisabled("simulacao deterministica; menor numero = maior prioridade");
        desenharGantt(resultado_);
        desenharTabela(resultado_);
        desenharComparacao();
    }

private:
    void recalcular() {
        calculado_ = true;
        erro_.clear();
        try {
            const auto carga =
                cargaDeDemonstracao(nomesDasCargasDeDemonstracao()[static_cast<std::size_t>(carga_)]);
            resultado_ = escalonarCpu(carga, cfg_);
            comparacao_.clear();
            for (const auto p : todasAsPoliticasDeCpu()) {
                auto c = cfg_;
                c.politica = p;
                comparacao_.push_back(escalonarCpu(carga, c));
            }
        } catch (const std::exception& e) {
            erro_ = e.what();
        }
    }

    static void desenharGantt(const ResultadoDeEscalonamento& r) {
        if (r.gantt.empty()) return;
        ImGui::TextUnformatted("Diagrama de Gantt");
        const float largura = std::max(200.0f, ImGui::GetContentRegionAvail().x - 10.0f);
        const float altura = 26.0f;
        const float escala = largura / static_cast<float>(r.gantt.back().fim);
        ImDrawList* desenho = ImGui::GetWindowDrawList();
        const ImVec2 origem = ImGui::GetCursorScreenPos();

        for (const auto& t : r.gantt) {
            const ImVec2 a(origem.x + static_cast<float>(t.inicio) * escala, origem.y);
            const ImVec2 b(origem.x + static_cast<float>(t.fim) * escala, origem.y + altura);
            ImU32 cor = IM_COL32(70, 70, 70, 255);           // ociosa
            const char* rotulo = "";
            if (t.processo == TrechoDeGantt::kTroca) {
                cor = IM_COL32(150, 60, 60, 255);
            } else if (t.processo >= 0) {
                cor = corDoProcesso(t.processo);
                rotulo = r.processos[static_cast<std::size_t>(t.processo)].nome.c_str();
            }
            desenho->AddRectFilled(a, b, cor);
            desenho->AddRect(a, b, IM_COL32(20, 20, 20, 255));
            const ImVec2 tamanho = ImGui::CalcTextSize(rotulo);
            if (tamanho.x + 4.0f < b.x - a.x) {
                desenho->AddText(ImVec2(a.x + 3.0f, a.y + (altura - tamanho.y) * 0.5f),
                                 IM_COL32(0, 0, 0, 255), rotulo);
            }
            char numero[16];
            std::snprintf(numero, sizeof numero, "%u", t.inicio);
            desenho->AddText(ImVec2(a.x, b.y + 2.0f), IM_COL32(200, 200, 200, 255), numero);
        }
        char fim[16];
        std::snprintf(fim, sizeof fim, "%u", r.gantt.back().fim);
        desenho->AddText(ImVec2(origem.x + largura - ImGui::CalcTextSize(fim).x, origem.y + altura + 2.0f),
                         IM_COL32(200, 200, 200, 255), fim);
        ImGui::Dummy(ImVec2(largura, altura + ImGui::GetTextLineHeight() + 6.0f));
        ImGui::TextDisabled("cinza = CPU ociosa; vermelho = troca de contexto");
    }

    static void desenharTabela(const ResultadoDeEscalonamento& r) {
        if (!ImGui::BeginTable("metricas", 9, kFlagsDeTabela)) return;
        for (const char* c : {"processo", "chegada", "termino", "CPU", "E/S", "turnaround",
                              "espera", "resposta", "espera max"}) {
            ImGui::TableSetupColumn(c);
        }
        ImGui::TableHeadersRow();
        for (const auto& m : r.processos) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextUnformatted(m.nome.c_str());
            for (const auto v : {m.chegada, m.termino, m.tempoDeCpu, m.tempoDeEs, m.turnaround,
                                 m.espera, m.resposta, m.maiorEsperaContinua}) {
                ImGui::TableNextColumn(); ImGui::Text("%u", v);
            }
        }
        ImGui::EndTable();
        ImGui::Text("medias: turnaround %.2f  espera %.2f  resposta %.2f", r.turnaroundMedio,
                    r.esperaMedia, r.respostaMedia);
        ImGui::Text("utilizacao %.1f%%  throughput %.4f proc/u.t.  trocas %u  preempcoes %u",
                    100.0 * r.utilizacao(), r.throughput(), r.trocasDeContexto, r.preempcoes);
    }

    void desenharComparacao() const {
        if (!ImGui::CollapsingHeader("Comparar todas as politicas")) return;
        if (!ImGui::BeginTable("comparacao", 7, kFlagsDeTabela)) return;
        for (const char* c : {"politica", "turnaround", "espera", "resposta", "trocas",
                              "preempcoes", "utilizacao"}) {
            ImGui::TableSetupColumn(c);
        }
        ImGui::TableHeadersRow();
        for (const auto& r : comparacao_) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextUnformatted(nomeDaPoliticaDeCpu(r.politica));
            ImGui::TableNextColumn(); ImGui::Text("%.2f", r.turnaroundMedio);
            ImGui::TableNextColumn(); ImGui::Text("%.2f", r.esperaMedia);
            ImGui::TableNextColumn(); ImGui::Text("%.2f", r.respostaMedia);
            ImGui::TableNextColumn(); ImGui::Text("%u", r.trocasDeContexto);
            ImGui::TableNextColumn(); ImGui::Text("%u", r.preempcoes);
            ImGui::TableNextColumn(); ImGui::Text("%.1f%%", 100.0 * r.utilizacao());
        }
        ImGui::EndTable();
    }

    ConfigDoEscalonadorDeCpu cfg_;
    int carga_{0};
    bool calculado_{false};
    std::string erro_;
    ResultadoDeEscalonamento resultado_;
    std::vector<ResultadoDeEscalonamento> comparacao_;
};

const RegistraPainel<PainelDeEscalonadorDeCpu> registro;

}  // namespace
}  // namespace disco::ui
