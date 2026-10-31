// ---------------------------------------------------------------------------
// src/ui/painel_travas.cpp  -  CAMADA 4: painel da camada 0
//
// Impasse (deadlock) sobre recursos que existem de verdade no programa.
//
// Os recursos travaveis sao os da edicao de um arquivo: o volume, a tabela de
// arquivos (FAT ou MFT), o indice de diretorio, o mapa de ocupacao, a area de
// dados, o registro de desfazer e a tabela de molduras do cache. Duas tarefas
// que os pecam em ordens diferentes satisfazem as quatro condicoes de Coffman,
// e o impasse acontece - nao em exemplo, no proprio programa.
//
// Esta tela mostra, lado a lado:
//
//   * o GRAFO DE ALOCACAO, desenhado com ImDrawList: tarefas e recursos como
//     nos, aresta recurso -> tarefa para o alocado e tarefa -> recurso para o
//     requisitado, em cores distintas;
//   * as QUATRO CONDICOES DE COFFMAN conferidas uma a uma no estado atual;
//   * os passos da REDUCAO DE GRAFO, que e o metodo de deteccao do slide;
//   * a PREVENCAO por ordem total de aquisicao, que pode ser ligada e
//     desligada para mostrar causa e remedio na mesma tela;
//   * a tabela P / T / M do BANQUEIRO, com o veredito seguro / nao seguro e a
//     sequencia segura que serve de prova.
//
// Sobre o banqueiro: a `Sessao` nao expoe um `Banqueiro` compartilhado, e por
// isso este painel mantem o seu proprio, com um cenario de quotas montado
// aqui. O algoritmo exercitado e o da camada 0, sem copia nem simulacao.
// ---------------------------------------------------------------------------
#include "imgui.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "disco/ui/painel.hpp"
#include "disco/nucleo/gerenciador_travas.hpp"

namespace disco::ui {
namespace {

constexpr ImVec4 kCorOk(0.45f, 0.85f, 0.45f, 1.0f);
constexpr ImVec4 kCorAviso(0.95f, 0.70f, 0.30f, 1.0f);
constexpr ImVec4 kCorErro(0.95f, 0.45f, 0.40f, 1.0f);
constexpr ImVec4 kCorDestaque(0.55f, 0.75f, 0.95f, 1.0f);

/// Cores das arestas. Alocado e requisitado precisam ser distinguiveis de
/// relance: e a diferenca entre "tem" e "quer", que e o que faz o ciclo.
constexpr ImVec4 kCorAlocado(0.45f, 0.85f, 0.55f, 1.0f);
constexpr ImVec4 kCorRequisitado(0.98f, 0.70f, 0.30f, 1.0f);

constexpr ImGuiTableFlags kFlagsDeTabela = ImGuiTableFlags_Borders |
                                           ImGuiTableFlags_RowBg |
                                           ImGuiTableFlags_SizingStretchProp;

/// Todos os recursos travaveis, na ordem total de aquisicao.
constexpr Recurso kRecursos[] = {
    Recurso::Volume,            Recurso::TabelaDeArquivos,
    Recurso::IndiceDeDiretorio, Recurso::MapaDeOcupacao,
    Recurso::AreaDeDados,       Recurso::RegistroDeDesfazerR,
    Recurso::CacheDeSetoresR,
};

constexpr int kQuantidadeDeContaveis = static_cast<int>(RecursoContavel::Contagem);

/// Quotas iniciais do cenario do banqueiro. Numeros pequenos de proposito: a
/// tabela P/T/M so ensina algo se couber na tela e puder ser conferida a mao.
constexpr int kDisponivelInicial[kQuantidadeDeContaveis] = {10, 5, 3};

class PainelDeTravas final : public Painel {
public:
    [[nodiscard]] const char* titulo() const override { return "Travas e impasses"; }
    [[nodiscard]] GrupoDePainel grupo() const override {
        return GrupoDePainel::Concorrencia;
    }

    void desenhar(Sessao& sessao) override {
        const auto grafo = sessao.travas().grafoDeAlocacao();
        const auto diagnostico = sessao.travas().detectar();

        desenharControles(sessao, diagnostico);
        ImGui::Separator();
        desenharGrafo(grafo, diagnostico);
        ImGui::Separator();
        desenharCoffman(diagnostico);
        desenharReducao(diagnostico);
        ImGui::Separator();
        desenharArestas(grafo);
        ImGui::Separator();
        desenharBanqueiro(sessao);
    }

private:
    std::unique_ptr<Banqueiro> banqueiro_;
    std::vector<std::uint64_t> tarefasDoBanqueiro_;
    VereditoDoBanqueiro ultimoVeredito_;
    bool temVeredito_{false};
    std::string ultimaMensagem_;

    // -----------------------------------------------------------------------
    void desenharControles(Sessao& sessao, const DiagnosticoDeImpasse& d) {
        ImGui::SeparatorText("Prevencao, deteccao e correcao");

        bool prevencao = sessao.travas().prevencaoAtiva();
        if (ImGui::Checkbox("prevenir por ordem total de aquisicao", &prevencao)) {
            sessao.travas().definirPrevencao(prevencao);
        }
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(
                "A quarta via do slide: atacar a ESPERA CIRCULAR.\n"
                "Com a prevencao ligada, pedir um recurso de ordem menor ou\n"
                "igual a de um ja detido e recusado com excecao - o ciclo fica\n"
                "impossivel de montar, e o impasse nunca ocorre.\n"
                "Desligada, o impasse pode acontecer e a deteccao o encontra.");
            ImGui::EndTooltip();
        }

        ImGui::SameLine();
        ImGui::TextColored(prevencao ? kCorOk : kCorAviso, "%s",
                           prevencao ? "ciclo impossivel por construcao"
                                     : "impasse POSSIVEL");

        ImGui::Text("estado:");
        ImGui::SameLine();
        if (d.haImpasse) {
            ImGui::TextColored(kCorErro, "IMPASSE DETECTADO - %zu tarefa(s) presa(s)",
                               d.tarefasEmImpasse.size());
        } else {
            ImGui::TextColored(kCorOk, "nenhum impasse no grafo atual");
        }

        if (ImGui::Button("provocar impasse (demonstracao)")) provocarImpasse(sessao);
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(
                "Submete duas tarefas que pedem o volume e a area de dados em\n"
                "ORDENS OPOSTAS, com um intervalo no meio para garantir que\n"
                "cada uma pegue o primeiro recurso antes de pedir o segundo.\n"
                "Com a prevencao ligada, a segunda tarefa e recusada antes de\n"
                "bloquear. Com a prevencao desligada, as duas se bloqueiam.");
            ImGui::EndTooltip();
        }
        ImGui::SameLine();
        if (ImGui::Button("corrigir impasse")) {
            const auto vitima = sessao.travas().corrigirImpasse();
            if (vitima) {
                ultimaMensagem_ = "vitima escolhida: tarefa " +
                                  std::to_string(*vitima) +
                                  " (a de menor custo, isto e, a que tinha menos"
                                  " trabalho investido)";
            } else {
                ultimaMensagem_ = "nada a corrigir: nenhum ciclo no grafo";
            }
        }
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(
                "Correcao do slide: liberar os recursos da vitima de MENOR\n"
                "CUSTO, medido pelo trabalho ja investido (quantos recursos\n"
                "ela detem e por quanto tempo). A vitima recebe excecao no\n"
                "ponto em que pediu, e as demais seguem.");
            ImGui::EndTooltip();
        }

        if (!ultimaMensagem_.empty()) {
            ImGui::TextColored(kCorDestaque, "%s", ultimaMensagem_.c_str());
        }

        ImGui::TextDisabled("a deteccao periodica tambem roda sozinha, e corrige o"
                            " impasse quando a espera passa do limite configurado");
    }

    /// As duas tarefas que montam a espera circular. Os `sleep_for` existem
    /// para tornar a corrida deterministica: sem eles, a primeira tarefa
    /// poderia pegar os dois recursos antes de a segunda comecar, e nao haveria
    /// impasse nenhum para mostrar.
    static void provocarImpasse(Sessao& sessao) {
        // Ponteiro, e nao referencia capturada: o corpo da tarefa roda em
        // outra thread, e o gerenciador vive na sessao, que sobrevive as
        // tarefas por construcao (toda troca de alvo cancela e espera).
        GerenciadorDeTravas* travas = &sessao.travas();

        const auto corpo = [travas](Recurso primeiro, Recurso segundo) {
            return [travas, primeiro, segundo](ContextoDeTarefa& ctx) {
                try {
                    auto guardaA = travas->adquirir(ctx.id(), primeiro,
                                                    ModoDeTrava::Exclusivo);
                    ctx.relatarMensagem(std::string("detem ") +
                                        nomeDoRecurso(primeiro) + ", vai pedir " +
                                        nomeDoRecurso(segundo));
                    std::this_thread::sleep_for(std::chrono::milliseconds(400));
                    if (ctx.cancelada()) return;

                    ContextoDeTarefa::EmEspera espera(ctx, nomeDoRecurso(segundo));
                    auto guardaB = travas->adquirir(ctx.id(), segundo,
                                                    ModoDeTrava::Exclusivo);
                    ctx.relatarMensagem("obteve os dois recursos");
                    std::this_thread::sleep_for(std::chrono::milliseconds(600));
                } catch (const OrdemDeTravasViolada& e) {
                    ctx.relatarMensagem(std::string("prevencao recusou: ") + e.what());
                } catch (const ImpasseDetectado& e) {
                    ctx.relatarMensagem(std::string("escolhida como vitima: ") +
                                        e.what());
                } catch (const std::exception& e) {
                    ctx.relatarMensagem(e.what());
                }
            };
        };

        // Ordem crescente numa, decrescente na outra: e a receita da espera
        // circular dos slides.
        sessao.tarefas().submeter("impasse: volume -> dados",
                                  corpo(Recurso::Volume, Recurso::AreaDeDados), 1);
        sessao.tarefas().submeter("impasse: dados -> volume",
                                  corpo(Recurso::AreaDeDados, Recurso::Volume), 1);
    }

    // -----------------------------------------------------------------------
    /// O grafo de alocacao desenhado a mao: tarefas na coluna da esquerda,
    /// recursos na da direita.
    static void desenharGrafo(const std::vector<ArestaDoGrafo>& arestas,
                              const DiagnosticoDeImpasse& d) {
        ImGui::SeparatorText("Grafo de alocacao de recursos");

        if (arestas.empty()) {
            ImGui::TextDisabled("nenhuma trava detida nem pedida: o grafo esta vazio");
            return;
        }

        // Tarefas distintas, na ordem em que aparecem.
        std::vector<std::uint64_t> tarefas;
        std::map<std::uint64_t, std::string> nomes;
        for (const auto& a : arestas) {
            if (std::find(tarefas.begin(), tarefas.end(), a.idDaTarefa) ==
                tarefas.end()) {
                tarefas.push_back(a.idDaTarefa);
            }
            nomes[a.idDaTarefa] = a.nomeDaTarefa;
        }

        const float alturaDaLinha = 34.0f;
        const auto linhas = std::max(tarefas.size(), std::size(kRecursos));
        const float altura = static_cast<float>(linhas) * alturaDaLinha + 20.0f;

        if (!ImGui::BeginChild("grafo", ImVec2(0.0f, altura),
                               ImGuiChildFlags_Borders)) {
            ImGui::EndChild();
            return;
        }

        const ImVec2 origem = ImGui::GetCursorScreenPos();
        ImDrawList* desenho = ImGui::GetWindowDrawList();

        const float colunaDeTarefas = origem.x + 90.0f;
        const float colunaDeRecursos = origem.x + 420.0f;
        const float raio = 11.0f;

        // Posicao de cada no, para ligar as arestas depois.
        std::map<std::uint64_t, ImVec2> pontoDaTarefa;
        std::map<int, ImVec2> pontoDoRecurso;

        for (std::size_t i = 0; i < tarefas.size(); ++i) {
            const ImVec2 centro(colunaDeTarefas,
                                origem.y + 14.0f + static_cast<float>(i) * alturaDaLinha);
            pontoDaTarefa[tarefas[i]] = centro;

            const bool presa = std::find(d.tarefasEmImpasse.begin(),
                                         d.tarefasEmImpasse.end(),
                                         tarefas[i]) != d.tarefasEmImpasse.end();
            // Tarefa como CIRCULO, recurso como QUADRADO: e a convencao do
            // slide, e e o que permite ler o ciclo de relance.
            desenho->AddCircleFilled(centro, raio,
                                     ImGui::GetColorU32(presa ? kCorErro
                                                              : kCorDestaque));
            char rotulo[96];
            std::snprintf(rotulo, sizeof rotulo, "T%llu %s",
                          static_cast<unsigned long long>(tarefas[i]),
                          nomes[tarefas[i]].c_str());
            desenho->AddText(ImVec2(origem.x + 2.0f, centro.y - raio - 1.0f),
                             ImGui::GetColorU32(ImGuiCol_Text), rotulo);
        }

        for (std::size_t i = 0; i < std::size(kRecursos); ++i) {
            const ImVec2 centro(colunaDeRecursos,
                                origem.y + 14.0f + static_cast<float>(i) * alturaDaLinha);
            pontoDoRecurso[static_cast<int>(kRecursos[i])] = centro;
            desenho->AddRectFilled(ImVec2(centro.x - raio, centro.y - raio),
                                   ImVec2(centro.x + raio, centro.y + raio),
                                   ImGui::GetColorU32(ImVec4(0.55f, 0.55f, 0.62f, 1.0f)));
            char rotulo[96];
            std::snprintf(rotulo, sizeof rotulo, "%d. %s",
                          ordemDoRecurso(kRecursos[i]), nomeDoRecurso(kRecursos[i]));
            desenho->AddText(ImVec2(centro.x + raio + 6.0f, centro.y - 7.0f),
                             ImGui::GetColorU32(ImGuiCol_Text), rotulo);
        }

        for (const auto& a : arestas) {
            const auto deTarefa = pontoDaTarefa.find(a.idDaTarefa);
            const auto deRecurso = pontoDoRecurso.find(static_cast<int>(a.recurso));
            if (deTarefa == pontoDaTarefa.end() ||
                deRecurso == pontoDoRecurso.end()) {
                continue;
            }

            // Alocado: a seta sai do RECURSO e chega na TAREFA. Requisitado: o
            // contrario. A direcao e o que fecha (ou nao) o ciclo.
            const ImVec2 inicio = a.alocado ? deRecurso->second : deTarefa->second;
            const ImVec2 fim = a.alocado ? deTarefa->second : deRecurso->second;
            const ImU32 cor =
                ImGui::GetColorU32(a.alocado ? kCorAlocado : kCorRequisitado);
            desenharSeta(desenho, inicio, fim, cor, raio);
        }

        ImGui::EndChild();

        ImGui::TextColored(kCorAlocado, "---> alocado (recurso -> tarefa)");
        ImGui::SameLine();
        ImGui::TextColored(kCorRequisitado, "   ---> requisitado (tarefa -> recurso)");
        ImGui::SameLine();
        ImGui::TextColored(kCorErro, "   circulo vermelho: tarefa em impasse");
    }

    /// Uma seta reta com ponta, recuada pelo raio dos nos para nao entrar
    /// dentro deles.
    static void desenharSeta(ImDrawList* desenho, const ImVec2& de, const ImVec2& para,
                             ImU32 cor, float raio) {
        const float dx = para.x - de.x;
        const float dy = para.y - de.y;
        const float comprimento = std::sqrt(dx * dx + dy * dy);
        if (comprimento < 1.0f) return;

        const float ux = dx / comprimento;
        const float uy = dy / comprimento;
        const ImVec2 inicio(de.x + ux * raio, de.y + uy * raio);
        const ImVec2 fim(para.x - ux * (raio + 2.0f), para.y - uy * (raio + 2.0f));
        desenho->AddLine(inicio, fim, cor, 1.6f);

        const float lado = 6.0f;
        const ImVec2 a(fim.x - ux * lado - uy * lado * 0.6f,
                       fim.y - uy * lado + ux * lado * 0.6f);
        const ImVec2 b(fim.x - ux * lado + uy * lado * 0.6f,
                       fim.y - uy * lado - ux * lado * 0.6f);
        desenho->AddTriangleFilled(fim, a, b, cor);
    }

    // -----------------------------------------------------------------------
    /// As quatro condicoes, conferidas uma a uma no estado atual. O impasse
    /// exige TODAS as quatro ao mesmo tempo - e e por isso que negar uma
    /// qualquer delas basta para preveni-lo.
    static void desenharCoffman(const DiagnosticoDeImpasse& d) {
        ImGui::SeparatorText("As quatro condicoes de Coffman, uma a uma");

        if (ImGui::BeginTable("coffman", 3, kFlagsDeTabela)) {
            ImGui::TableSetupColumn("condicao");
            ImGui::TableSetupColumn("agora");
            ImGui::TableSetupColumn("o que significa aqui",
                                    ImGuiTableColumnFlags_WidthStretch, 2.4f);
            ImGui::TableHeadersRow();

            condicao("1. exclusao mutua", d.exclusaoMutua,
                     "ha recurso que so admite uma tarefa por vez (modo exclusivo)");
            condicao("2. espera por recurso", d.esperaPorRecurso,
                     "uma tarefa que ja detem um recurso esta esperando por outro"
                     " (hold and wait)");
            condicao("3. nao preempcao", d.naoPreempcao,
                     "nenhum recurso pode ser tomado a forca de quem o detem;"
                     " so quem detem libera");
            condicao("4. espera circular", d.esperaCircular,
                     "existe um ciclo no grafo: cada tarefa espera por algo que a"
                     " proxima detem");
            ImGui::EndTable();
        }

        if (d.haImpasse) {
            ImGui::TextColored(kCorErro,
                               "as quatro condicoes estao satisfeitas ao mesmo"
                               " tempo: por definicao, ha impasse");
        } else {
            ImGui::TextDisabled("falta ao menos uma condicao, e por isso nao ha"
                                " impasse: negar uma qualquer delas basta");
        }

        if (!d.ciclo.empty()) {
            ImGui::Text("ciclo encontrado, alternando tarefa e recurso:");
            for (const auto& a : d.ciclo) {
                ImGui::BulletText("T%llu (%s) %s %s",
                                  static_cast<unsigned long long>(a.idDaTarefa),
                                  a.nomeDaTarefa.c_str(),
                                  a.alocado ? "DETEM" : "espera por",
                                  nomeDoRecurso(a.recurso));
            }
        }
    }

    static void condicao(const char* nome, bool presente, const char* explicacao) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(nome);
        ImGui::TableNextColumn();
        ImGui::TextColored(presente ? kCorAviso : kCorOk, "%s",
                           presente ? "sim" : "nao");
        ImGui::TableNextColumn();
        ImGui::TextWrapped("%s", explicacao);
    }

    // -----------------------------------------------------------------------
    static void desenharReducao(const DiagnosticoDeImpasse& d) {
        ImGui::SeparatorText("Reducao de grafo (o metodo de deteccao do slide)");
        if (d.passosDaReducao.empty()) {
            ImGui::TextDisabled("sem passos a mostrar: o grafo esta vazio");
            return;
        }
        ImGui::TextDisabled("eliminam-se sucessivamente os nos cujas setas so saem"
                            " ou so chegam; o que sobra e irredutivel e esta em"
                            " impasse");
        for (const auto& passo : d.passosDaReducao) {
            ImGui::BulletText("%s", passo.c_str());
        }
    }

    // -----------------------------------------------------------------------
    static void desenharArestas(const std::vector<ArestaDoGrafo>& arestas) {
        ImGui::SeparatorText("Arestas do grafo, em tabela");
        if (arestas.empty()) {
            ImGui::TextDisabled("nenhuma aresta");
            return;
        }

        if (ImGui::BeginTable("arestas", 5, kFlagsDeTabela)) {
            ImGui::TableSetupColumn("tarefa");
            ImGui::TableSetupColumn("recurso");
            ImGui::TableSetupColumn("ordem");
            ImGui::TableSetupColumn("modo");
            ImGui::TableSetupColumn("aresta");
            ImGui::TableHeadersRow();

            for (const auto& a : arestas) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("T%llu %s", static_cast<unsigned long long>(a.idDaTarefa),
                            a.nomeDaTarefa.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(nomeDoRecurso(a.recurso));
                ImGui::TableNextColumn();
                ImGui::Text("%d", ordemDoRecurso(a.recurso));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(a.modo == ModoDeTrava::Exclusivo
                                           ? "exclusivo"
                                           : "compartilhado");
                ImGui::TableNextColumn();
                ImGui::TextColored(a.alocado ? kCorAlocado : kCorRequisitado, "%s",
                                   a.alocado ? "alocado (recurso -> tarefa)"
                                             : "requisitado (tarefa -> recurso)");
            }
            ImGui::EndTable();
        }
    }

    // -----------------------------------------------------------------------
    /// O banqueiro sobre as quotas de recursos CONTAVEIS. Diferente das travas
    /// acima: ali o recurso e unico e indivisivel; aqui ha varias unidades do
    /// mesmo tipo, e a pergunta deixa de ser "ha ciclo?" para ser "este estado
    /// e seguro?".
    void desenharBanqueiro(Sessao& sessao) {
        ImGui::SeparatorText("Algoritmo do banqueiro - tabela P / T / M");

        if (!banqueiro_) {
            ImGui::TextWrapped(
                "O banqueiro controla as quotas de recursos CONTAVEIS do programa: "
                "molduras do cache, buffers de leitura da varredura e descritores "
                "abertos. Ele concede uma quota somente se o estado resultante for "
                "seguro, isto e, se existir uma sequencia em que todas as tarefas "
                "conseguem terminar.");
            if (ImGui::Button("montar o cenario")) montarCenario(sessao);
            return;
        }

        const auto tabela = banqueiro_->tabela();
        const auto disponivel = banqueiro_->disponivel();

        ImGui::TextUnformatted("disponivel agora:");
        for (int i = 0; i < kQuantidadeDeContaveis; ++i) {
            ImGui::SameLine();
            const int valor = i < static_cast<int>(disponivel.size())
                                  ? disponivel[static_cast<std::size_t>(i)]
                                  : 0;
            ImGui::Text("  %s = %d",
                        nomeDoRecursoContavel(static_cast<RecursoContavel>(i)), valor);
        }

        if (ImGui::BeginTable("banqueiro", 1 + 3 * kQuantidadeDeContaveis,
                              kFlagsDeTabela)) {
            ImGui::TableSetupColumn("tarefa");
            for (int i = 0; i < kQuantidadeDeContaveis; ++i) {
                const char* nome =
                    nomeDoRecursoContavel(static_cast<RecursoContavel>(i));
                char rotulo[96];
                std::snprintf(rotulo, sizeof rotulo, "P: possui (%s)", nome);
                ImGui::TableSetupColumn(rotulo);
                std::snprintf(rotulo, sizeof rotulo, "T: total maximo (%s)", nome);
                ImGui::TableSetupColumn(rotulo);
                std::snprintf(rotulo, sizeof rotulo, "M: ainda pode pedir (%s)", nome);
                ImGui::TableSetupColumn(rotulo);
            }
            ImGui::TableHeadersRow();

            for (const auto& l : tabela) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("T%llu %s", static_cast<unsigned long long>(l.idDaTarefa),
                            l.nomeDaTarefa.c_str());
                for (int i = 0; i < kQuantidadeDeContaveis; ++i) {
                    const auto r = static_cast<RecursoContavel>(i);
                    ImGui::TableNextColumn();
                    ImGui::Text("%d", l.possui[i]);
                    ImGui::TableNextColumn();
                    ImGui::Text("%d", l.totalMaximo[i]);
                    ImGui::TableNextColumn();
                    ImGui::Text("%d", l.aindaPodePedir(r));
                }
            }
            ImGui::EndTable();
        }

        ImGui::TextDisabled("P = possui agora, T = total que pode vir a pedir,"
                            " M = T - P (o que ainda pode pedir)");

        desenharPedidos(tabela);

        const auto estado = banqueiro_->avaliarEstado();
        desenharVeredito("estado atual", estado, false);
        if (temVeredito_) desenharVeredito("ultimo pedido", ultimoVeredito_, true);
    }

    void desenharPedidos(const std::vector<LinhaDoBanqueiro>& tabela) {
        for (const auto& l : tabela) {
            ImGui::PushID(static_cast<int>(l.idDaTarefa));
            ImGui::Text("T%llu:", static_cast<unsigned long long>(l.idDaTarefa));
            for (int i = 0; i < kQuantidadeDeContaveis; ++i) {
                const auto r = static_cast<RecursoContavel>(i);
                ImGui::SameLine();
                ImGui::PushID(i);
                char rotulo[64];
                std::snprintf(rotulo, sizeof rotulo, "+1 %s",
                              nomeDoRecursoContavel(r));
                if (ImGui::SmallButton(rotulo)) {
                    ultimoVeredito_ = banqueiro_->pedir(l.idDaTarefa, r, 1);
                    temVeredito_ = true;
                }
                ImGui::SameLine();
                std::snprintf(rotulo, sizeof rotulo, "-1 %s",
                              nomeDoRecursoContavel(r));
                if (ImGui::SmallButton(rotulo) && l.possui[i] > 0) {
                    banqueiro_->devolver(l.idDaTarefa, r, 1);
                }
                ImGui::PopID();
            }
            ImGui::PopID();
        }
    }

    static void desenharVeredito(const char* titulo, const VereditoDoBanqueiro& v,
                                 bool mostrarConcessao) {
        ImGui::Text("%s:", titulo);
        ImGui::SameLine();
        ImGui::TextColored(v.estadoSeguro ? kCorOk : kCorErro, "%s",
                           v.estadoSeguro ? "SEGURO" : "NAO SEGURO");
        if (mostrarConcessao) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", v.concedido ? "(pedido concedido)"
                                                  : "(pedido recusado: concederia um"
                                                    " estado nao seguro)");
        }

        if (!v.sequenciaSegura.empty()) {
            std::string texto = "sequencia segura: ";
            for (std::size_t i = 0; i < v.sequenciaSegura.size(); ++i) {
                if (i > 0) texto += " -> ";
                texto += "T" + std::to_string(v.sequenciaSegura[i]);
            }
            ImGui::TextColored(kCorDestaque, "%s", texto.c_str());
            ImGui::TextDisabled("nessa ordem, cada tarefa consegue o maximo que"
                                " ainda pode pedir e termina: e a prova de que o"
                                " estado e seguro");
        }
        if (!v.explicacao.empty()) ImGui::TextWrapped("%s", v.explicacao.c_str());
    }

    /// Cenario do banqueiro. As tarefas registradas sao as do programa, se
    /// houver alguma; sem tarefa alguma, usa tres nomes fixos, para que a
    /// tabela possa ser estudada mesmo com nada aberto.
    void montarCenario(Sessao& sessao) {
        banqueiro_ = std::make_unique<Banqueiro>(kDisponivelInicial);
        tarefasDoBanqueiro_.clear();
        temVeredito_ = false;

        // Totais maximos diferentes de proposito: com todos iguais, o estado
        // nunca deixa de ser seguro e o algoritmo nao mostra nada.
        const int maximos[3][kQuantidadeDeContaveis] = {
            {7, 3, 2},
            {4, 2, 2},
            {5, 4, 1},
        };
        const char* nomes[3] = {
            "varredura da tabela de arquivos",
            "mapa de ocupacao",
            "editor hexadecimal",
        };

        const auto tarefas = sessao.tarefas().tarefas();
        for (int i = 0; i < 3; ++i) {
            const auto id = static_cast<std::uint64_t>(i + 1);
            std::string nome = nomes[i];
            if (static_cast<std::size_t>(i) < tarefas.size()) {
                nome = tarefas[static_cast<std::size_t>(i)].nome;
            }
            banqueiro_->registrarTarefa(id, nome, maximos[i]);
            tarefasDoBanqueiro_.push_back(id);
        }
    }
};

const RegistraPainel<PainelDeTravas> registro;

}  // namespace
}  // namespace disco::ui
