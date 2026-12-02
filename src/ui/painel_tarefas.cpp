// ---------------------------------------------------------------------------
// src/ui/painel_tarefas.cpp  -  CAMADA 4: painel da camada 0
//
// O gerenciador de tarefas por dentro: o PCB de cada tarefa, as listas de
// prontos e de espera, a linha de tempo das transicoes de estado e a ocupacao
// do pool.
//
// Nada aqui e simulado. As tarefas listadas sao as que realmente constroem o
// mapa de ocupacao e varrem a tabela de arquivos; os campos mostrados sao os
// campos do descritor que o nucleo de apoio mantem. O que a unidade de
// processos chama de PCB esta, campo a campo, na tabela de baixo:
//
//      identificacao      id, nome, pai (a arvore de processos)
//      estado             nova, pronta, execucao, espera, bloqueada, suspensa
//      escalonamento      prioridade estatica e dinamica (envelhecimento)
//      contabilidade      tempo em execucao, em espera de E/S, na fila de prontos
//      perfil             CPU-bound x I/O-bound, MEDIDO e nao declarado
//      quotas             setores lidos (contexto de software)
//
// O interruptor monotarefa x multitarefa executa o MESMO trabalho com o mesmo
// codigo, mudando so o paralelismo: a ocupacao do pool medida nas duas
// posicoes e o que reproduz a comparacao de cerca de 30% contra cerca de 90%
// do slide de sistemas multiprogramaveis.
// ---------------------------------------------------------------------------
#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <string>
#include <vector>

#include "disco/ui/painel.hpp"

namespace disco::ui {
namespace {

constexpr ImVec4 kCorOk(0.45f, 0.85f, 0.45f, 1.0f);
constexpr ImVec4 kCorAviso(0.95f, 0.70f, 0.30f, 1.0f);
constexpr ImVec4 kCorDestaque(0.55f, 0.75f, 0.95f, 1.0f);
constexpr ImVec4 kCorApagado(0.55f, 0.55f, 0.58f, 1.0f);

constexpr ImGuiTableFlags kFlagsDeTabela = ImGuiTableFlags_Borders |
                                           ImGuiTableFlags_RowBg |
                                           ImGuiTableFlags_SizingStretchProp;

/// Quantos setores cada tarefa da carga de demonstracao le. E um numero FIXO,
/// e nao uma fracao do disco: a carga serve para medir ocupacao do pool, nao
/// para varrer o alvo.
// 32 MiB por tarefa (128 MiB as quatro): num pendrive USB 2.0 a carga dura
// alguns segundos, o bastante para SUSPENDER, RETOMAR e CANCELAR na tela. Com
// os 1 MiB de antes, ela terminava em milissegundos, antes do clique.
constexpr std::uint64_t kSetoresDaCarga = 65536;
constexpr int kTarefasDaCarga = 4;

[[nodiscard]] const char* nomeDoPerfil(PerfilDaTarefa p) {
    switch (p) {
        case PerfilDaTarefa::Indefinido: return "indefinido";
        case PerfilDaTarefa::CpuBound:   return "CPU-bound";
        case PerfilDaTarefa::IoBound:    return "I/O-bound";
    }
    return "?";
}

[[nodiscard]] ImVec4 corDoEstado(EstadoDaTarefa e) {
    switch (e) {
        case EstadoDaTarefa::Execucao:  return kCorOk;
        case EstadoDaTarefa::Pronta:    return kCorDestaque;
        case EstadoDaTarefa::Espera:    return kCorAviso;
        case EstadoDaTarefa::Bloqueada: return ImVec4(0.95f, 0.45f, 0.40f, 1.0f);
        case EstadoDaTarefa::Suspensa:  return kCorAviso;
        case EstadoDaTarefa::Nova:      return kCorApagado;
        case EstadoDaTarefa::Terminada: return kCorApagado;
    }
    return kCorApagado;
}

class PainelDeTarefas final : public Painel {
public:
    [[nodiscard]] const char* titulo() const override { return "Tarefas"; }
    [[nodiscard]] GrupoDePainel grupo() const override {
        return GrupoDePainel::Concorrencia;
    }

    void desenhar(Sessao& sessao) override {
        const auto estatisticas = sessao.tarefas().estatisticas();
        const auto tarefas = sessao.tarefas().tarefas();
        const auto prontos = sessao.tarefas().filaDeProntos();
        const auto espera = sessao.tarefas().filaDeEspera();
        const auto eventos = sessao.tarefas().eventos();

        desenharModo(sessao, estatisticas);
        ImGui::Separator();
        desenharResumo(estatisticas);
        ImGui::Separator();
        desenharTabela(sessao, tarefas);
        desenharFilas(tarefas, prontos, espera);
        ImGui::Separator();
        desenharLinhaDeTempo(eventos);
    }

private:
    std::uint64_t selecionada_{0};

    // -----------------------------------------------------------------------
    void desenharModo(Sessao& sessao, const EstatisticasDeTarefas& e) {
        ImGui::SeparatorText("Monotarefa x multitarefa - a ocupacao do slide 05");

        bool mono = sessao.tarefas().modoMonotarefa();
        if (ImGui::Checkbox("modo monotarefa (uma tarefa de cada vez)", &mono)) {
            sessao.tarefas().definirModoMonotarefa(mono);
            sessao.tarefas().zerarEstatisticas();
        }
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(
                "Mesmo codigo, mesmo trabalho, so o paralelismo muda.\n"
                "Ligado: uma tarefa por vez, e o pool fica parado sempre que\n"
                "a tarefa da vez esta esperando E/S - a ocupacao cai.\n"
                "Desligado: outra tarefa ocupa o processador nesse intervalo.\n"
                "A comparacao das duas ocupacoes e o numero do slide.");
            ImGui::EndTooltip();
        }

        ImGui::SameLine();
        if (ImGui::Button("zerar medidas")) sessao.tarefas().zerarEstatisticas();

        const float ocupacao = static_cast<float>(e.ocupacaoDoPool);
        ImGui::Text("ocupacao do pool");
        ImGui::SameLine(190.0f);
        char texto[64];
        std::snprintf(texto, sizeof texto, "%.1f%% em %.0f ms", 100.0 * e.ocupacaoDoPool,
                      e.tempoTotalMs);
        ImGui::ProgressBar(ocupacao < 0.0f ? 0.0f : (ocupacao > 1.0f ? 1.0f : ocupacao),
                           ImVec2(320.0f, 0.0f), texto);
        ImGui::TextDisabled("tempo das threads em EXECUCAO sobre o tempo total:"
                            " monoprogramavel fica perto de 30%%, multiprogramavel"
                            " perto de 90%%");

        if (ImGui::Button("gerar carga de leitura")) gerarCarga(sessao);
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(
                "Submete quatro tarefas que leem setores do alvo em pontos\n"
                "diferentes. Cada uma passa a maior parte do tempo em ESPERA\n"
                "de E/S - sao tarefas I/O-bound -, e por isso a diferenca\n"
                "entre monotarefa e multitarefa aparece na ocupacao.\n"
                "A leitura e limitada: um numero fixo de setores, nao o disco.");
            ImGui::EndTooltip();
        }
        ImGui::SameLine();
        if (ImGui::Button("cancelar todas")) sessao.tarefas().cancelarTudo();
        ImGui::SameLine();
        if (ImGui::Button("limpar terminadas")) {
            sessao.tarefas().removerTerminadas();
            selecionada_ = 0;
        }
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(
                "Tira da lista as tarefas ja terminadas: o descritor (PCB) e\n"
                "liberado, como no fim da destruicao de um processo. As que\n"
                "ainda rodam ficam. 'zerar medidas' so zera os numeros.");
            ImGui::EndTooltip();
        }
    }

    /// Carga de demonstracao. O corpo roda como tarefa, nunca no desenho.
    static void gerarCarga(Sessao& sessao) {
        Dispositivo* dispositivo = nullptr;
        std::uint64_t total = 0;
        {
            auto trava = sessao.trava();
            dispositivo = sessao.dispositivo();
            if (dispositivo != nullptr) total = dispositivo->totalDeSetores();
        }
        if (dispositivo == nullptr || total == 0) {
            sessao.relatarErro("nenhum alvo aberto: a carga de leitura precisa de"
                               " um dispositivo");
            return;
        }

        for (int i = 0; i < kTarefasDaCarga; ++i) {
            // Cada tarefa comeca num ponto diferente do alvo, para que o
            // escalonador de E/S receba pedidos distantes entre si e o
            // deslocamento do cabecote tenha o que mostrar.
            const std::uint64_t inicio =
                total / static_cast<std::uint64_t>(kTarefasDaCarga) *
                static_cast<std::uint64_t>(i);
            char nome[48];
            std::snprintf(nome, sizeof nome, "leitura de demonstracao %d", i + 1);

            sessao.tarefas().submeter(
                nome,
                [dispositivo, inicio, total](ContextoDeTarefa& ctx) {
                    const std::uint64_t fim =
                        std::min(inicio + kSetoresDaCarga, total);
                    for (std::uint64_t lba = inicio; lba < fim; lba += 8) {
                        if (ctx.cancelada()) return;
                        try {
                            ContextoDeTarefa::EmEspera espera(ctx, "lendo setores");
                            (void)dispositivo->ler(lba, 8, Prioridade::Lote);
                            ctx.contarSetoresLidos(8);
                        } catch (const std::exception&) {
                            // Setor ilegivel nao interrompe a medida: a carga
                            // existe para medir ocupacao, nao para validar o
                            // meio.
                        }
                        ctx.relatarProgresso(lba - inicio + 8, fim - inicio);
                    }
                },
                0);
        }
    }

    // -----------------------------------------------------------------------
    static void desenharResumo(const EstatisticasDeTarefas& e) {
        if (ImGui::BeginTable("resumo-tarefas", 6, kFlagsDeTabela)) {
            ImGui::TableSetupColumn("threads do pool");
            ImGui::TableSetupColumn("criadas");
            ImGui::TableSetupColumn("terminadas");
            ImGui::TableSetupColumn("prontas / execucao");
            ImGui::TableSetupColumn("espera / bloqueadas");
            ImGui::TableSetupColumn("trocas de contexto / preempcoes");
            ImGui::TableHeadersRow();

            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("%zu", e.threadsDoPool);
            ImGui::TableNextColumn();
            ImGui::Text("%zu", e.tarefasCriadas);
            ImGui::TableNextColumn();
            ImGui::Text("%zu", e.tarefasTerminadas);
            ImGui::TableNextColumn();
            ImGui::Text("%zu / %zu", e.tarefasProntas, e.tarefasEmExecucao);
            ImGui::TableNextColumn();
            ImGui::Text("%zu / %zu", e.tarefasEmEspera, e.tarefasBloqueadas);
            ImGui::TableNextColumn();
            ImGui::Text("%llu / %llu",
                        static_cast<unsigned long long>(e.trocasDeContexto),
                        static_cast<unsigned long long>(e.preempcoes));
            ImGui::EndTable();
        }
    }

    // -----------------------------------------------------------------------
    /// A tabela de descritores: o PCB dos slides, campo a campo.
    void desenharTabela(Sessao& sessao, const std::vector<RetratoDaTarefa>& tarefas) {
        ImGui::SeparatorText("Descritores de tarefa (PCB)");
        if (tarefas.empty()) {
            ImGui::TextDisabled("nenhuma tarefa - construa o mapa de ocupacao ou"
                                " gere a carga de leitura acima");
            return;
        }

        if (ImGui::BeginTable("tarefas", 12,
                              kFlagsDeTabela | ImGuiTableFlags_ScrollY |
                                  ImGuiTableFlags_Resizable,
                              ImVec2(0.0f, 240.0f))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("id");
            ImGui::TableSetupColumn("nome", ImGuiTableColumnFlags_WidthStretch, 2.0f);
            ImGui::TableSetupColumn("pai");
            ImGui::TableSetupColumn("estado");
            ImGui::TableSetupColumn("prio est./din.");
            ImGui::TableSetupColumn("perfil medido");
            ImGui::TableSetupColumn("proc. (ms)");
            ImGui::TableSetupColumn("espera E/S (ms)");
            ImGui::TableSetupColumn("fila prontos (ms)");
            ImGui::TableSetupColumn("preemp. / trocas");
            ImGui::TableSetupColumn("setores lidos");
            ImGui::TableSetupColumn("progresso");
            ImGui::TableHeadersRow();

            for (const auto& t : tarefas) {
                ImGui::TableNextRow();
                if (t.id == selecionada_) {
                    ImGui::TableSetBgColor(
                        ImGuiTableBgTarget_RowBg0,
                        ImGui::GetColorU32(ImVec4(0.18f, 0.24f, 0.32f, 1.0f)));
                }

                ImGui::TableNextColumn();
                ImGui::PushID(static_cast<int>(t.id));
                char rotulo[32];
                std::snprintf(rotulo, sizeof rotulo, "%llu",
                              static_cast<unsigned long long>(t.id));
                if (ImGui::SmallButton(rotulo)) selecionada_ = t.id;
                ImGui::PopID();

                ImGui::TableNextColumn();
                ImGui::TextUnformatted(t.nome.c_str());
                if (!t.mensagem.empty() && ImGui::BeginItemTooltip()) {
                    ImGui::TextUnformatted(t.mensagem.c_str());
                    ImGui::EndTooltip();
                }
                ImGui::TableNextColumn();
                if (t.idDoPai != 0) {
                    ImGui::Text("%llu", static_cast<unsigned long long>(t.idDoPai));
                } else {
                    ImGui::TextDisabled("-");
                }
                ImGui::TableNextColumn();
                ImGui::TextColored(corDoEstado(t.estado), "%s", nomeDoEstado(t.estado));
                ImGui::TableNextColumn();
                ImGui::Text("%d / %d", t.prioridadeEstatica, t.prioridadeDinamica);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(nomeDoPerfil(t.perfil));
                if (ImGui::BeginItemTooltip()) {
                    ImGui::TextUnformatted(
                        "Classificacao MEDIDA pela proporcao entre tempo de\n"
                        "processamento e tempo de espera de E/S, nao declarada\n"
                        "pela tarefa. Varredura de disco e I/O-bound.");
                    ImGui::EndTooltip();
                }
                ImGui::TableNextColumn();
                ImGui::Text("%.1f", t.tempoDeProcessamentoMs);
                ImGui::TableNextColumn();
                ImGui::Text("%.1f", t.tempoDeEsperaDeIoMs);
                ImGui::TableNextColumn();
                ImGui::Text("%.1f", t.tempoNaFilaDeProntosMs);
                ImGui::TableNextColumn();
                ImGui::Text("%u / %u", t.preempcoes, t.trocasDeContexto);
                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(t.setoresLidos));
                ImGui::TableNextColumn();
                ImGui::ProgressBar(static_cast<float>(t.fracaoConcluida),
                                   ImVec2(-1.0f, 0.0f));
            }
            ImGui::EndTable();
        }

        desenharAcoes(sessao, tarefas);
    }

    void desenharAcoes(Sessao& sessao, const std::vector<RetratoDaTarefa>& tarefas) {
        const RetratoDaTarefa* escolhida = nullptr;
        for (const auto& t : tarefas) {
            if (t.id == selecionada_) escolhida = &t;
        }

        if (escolhida == nullptr) {
            ImGui::TextDisabled("clique no id de uma tarefa para suspender, retomar"
                                " ou cancelar");
            return;
        }

        ImGui::Text("tarefa %llu  -  %s  -  %s  -  turnaround %.1f ms",
                    static_cast<unsigned long long>(escolhida->id),
                    escolhida->nome.c_str(), nomeDoEstado(escolhida->estado),
                    escolhida->turnaroundMs);

        const bool terminada = escolhida->estado == EstadoDaTarefa::Terminada;
        if (terminada) ImGui::BeginDisabled();
        if (ImGui::Button("suspender")) sessao.tarefas().suspender(selecionada_);
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(
                "Suspensa e diferente de bloqueada: a suspensao vem de FORA\n"
                "(o usuario pausou), o bloqueio vem de DENTRO (a tarefa pediu\n"
                "E/S ou uma trava). Sao dois estados distintos nos slides, e\n"
                "sao dois estados distintos no descritor.");
            ImGui::EndTooltip();
        }
        ImGui::SameLine();
        if (ImGui::Button("retomar")) sessao.tarefas().retomar(selecionada_);
        ImGui::SameLine();
        if (ImGui::Button("cancelar")) sessao.tarefas().cancelar(selecionada_);
        if (terminada) ImGui::EndDisabled();
    }

    // -----------------------------------------------------------------------
    /// As listas de prontos e de espera, na ordem em que o gerenciador as
    /// mantem. Sao as listas encadeadas de PCB dos slides.
    static void desenharFilas(const std::vector<RetratoDaTarefa>& tarefas,
                              const std::vector<std::uint64_t>& prontos,
                              const std::vector<std::uint64_t>& espera) {
        ImGui::SeparatorText("Listas de prontos e de espera");

        const auto nomeDe = [&tarefas](std::uint64_t id) -> const char* {
            for (const auto& t : tarefas) {
                if (t.id == id) return t.nome.c_str();
            }
            return "(desconhecida)";
        };

        ImGui::TextUnformatted("prontos:");
        ImGui::SameLine();
        if (prontos.empty()) {
            ImGui::TextDisabled("(vazia)");
        } else {
            for (std::size_t i = 0; i < prontos.size(); ++i) {
                if (i > 0) ImGui::SameLine();
                ImGui::TextColored(kCorDestaque, "%llu:%s",
                                   static_cast<unsigned long long>(prontos[i]),
                                   nomeDe(prontos[i]));
            }
        }

        ImGui::TextUnformatted("espera :");
        ImGui::SameLine();
        if (espera.empty()) {
            ImGui::TextDisabled("(vazia)");
        } else {
            for (std::size_t i = 0; i < espera.size(); ++i) {
                if (i > 0) ImGui::SameLine();
                ImGui::TextColored(kCorAviso, "%llu:%s",
                                   static_cast<unsigned long long>(espera[i]),
                                   nomeDe(espera[i]));
            }
        }

        ImGui::TextDisabled("a lista de prontos esta na ordem de dispatch"
                            " (prioridade dinamica decrescente)");
    }

    // -----------------------------------------------------------------------
    /// A linha de tempo de transicoes, com o nome que os slides dao a cada
    /// uma. E o diagrama de estados, escrito pelo proprio nucleo enquanto
    /// trabalha.
    static void desenharLinhaDeTempo(const std::vector<EventoDaTarefa>& eventos) {
        ImGui::SeparatorText("Linha de tempo das transicoes de estado");
        if (eventos.empty()) {
            ImGui::TextDisabled("nenhum evento registrado");
            return;
        }

        ImGui::Text("%zu evento(s) registrados, do mais recente para o mais antigo",
                    eventos.size());

        if (ImGui::BeginTable("eventos", 6,
                              kFlagsDeTabela | ImGuiTableFlags_ScrollY,
                              ImVec2(0.0f, 220.0f))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("instante (ms)");
            ImGui::TableSetupColumn("tarefa");
            ImGui::TableSetupColumn("transicao");
            ImGui::TableSetupColumn("de");
            ImGui::TableSetupColumn("para");
            ImGui::TableSetupColumn("detalhe", ImGuiTableColumnFlags_WidthStretch, 1.8f);
            ImGui::TableHeadersRow();

            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(eventos.size()));
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const std::size_t indice =
                        eventos.size() - 1 - static_cast<std::size_t>(i);
                    const auto& ev = eventos[indice];

                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::Text("%.1f", ev.instanteMs);
                    ImGui::TableNextColumn();
                    ImGui::Text("%llu:%s",
                                static_cast<unsigned long long>(ev.idDaTarefa),
                                ev.nomeDaTarefa.c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextColored(kCorDestaque, "%s",
                                       nomeDaTransicao(ev.transicao));
                    ImGui::TableNextColumn();
                    ImGui::TextColored(corDoEstado(ev.de), "%s", nomeDoEstado(ev.de));
                    ImGui::TableNextColumn();
                    ImGui::TextColored(corDoEstado(ev.para), "%s",
                                       nomeDoEstado(ev.para));
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(ev.detalhe.c_str());
                }
            }
            clipper.End();
            ImGui::EndTable();
        }

        ImGui::TextDisabled("dispatch = pronta para execucao;  timerunout = fim de"
                            " quantum;  wakeup = fim da espera de E/S");
    }
};

const RegistraPainel<PainelDeTarefas> registro;

}  // namespace
}  // namespace disco::ui
