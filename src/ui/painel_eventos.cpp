// ---------------------------------------------------------------------------
// src/ui/painel_eventos.cpp  -  CAMADA 4: painel da camada 0
//
// O vetor de tratadores de eventos (slide 05), que ate 01/12/2026 so existia
// na linha de comando (`disco-cli eventos`).
//
// O que o painel mostra e deixa fazer:
//
//  * o VETOR: para cada numero de evento, a classe (excecao sincrona ou
//    interrupcao assincrona), se e mascaravel, a prioridade e a rotina
//    instalada; a mascara de cada mascaravel e editavel ali mesmo;
//  * SINALIZAR qualquer evento a mao. Uma excecao e tratada na hora; uma
//    interrupcao fica PENDENTE ate a proxima "fronteira de instrucao" - o
//    botao que chama `atenderPendentes`, como a CPU que so olha o pino de
//    interrupcao entre uma instrucao e a seguinte;
//  * a SECAO SEM INTERRUPCOES (o CLI/STI): adia os mascaraveis, e o Ctrl-Break
//    e a remocao do dispositivo, que nao sao mascaraveis, passam mesmo assim;
//  * a DEMONSTRACAO do `eventos --demonstrar`, com o mesmo roteiro: o
//    temporizador chega primeiro e e atendido por ultimo, por prioridade;
//  * a VARREDURA do alvo aberto, que transforma os defeitos ja relatados
//    pelas camadas 2 e 3 (CRC da GPT, fixup, assinatura) em excecoes;
//  * o REGISTRO, com os cinco passos do slide de cada evento tratado.
//
// E a mesma analogia em modo usuario da CLI: nao ha IDT nem desvio da CPU
// (os limites estao no fim de vetor_de_eventos.hpp).
//
// Custo de desenho: o vetor tem 10 entradas; o registro e mostrado com rolagem
// e com o teto que o proprio despachante aplica. A varredura roda na thread
// da interface, com o teto de registros MFT baixo, sobre o alvo ja aberto.
// ---------------------------------------------------------------------------
#include "imgui.h"

#include <array>
#include <cstdio>
#include <exception>
#include <memory>
#include <string>
#include <vector>

#include "disco/arquivos/sondas_de_eventos.hpp"
#include "disco/dispositivo/dispositivo_observado.hpp"
#include "disco/nucleo/vetor_de_eventos.hpp"
#include "disco/ui/painel.hpp"

namespace disco::ui {
namespace {

constexpr ImVec4 kCorOk(0.45f, 0.85f, 0.45f, 1.0f);
constexpr ImVec4 kCorAviso(0.95f, 0.70f, 0.30f, 1.0f);
constexpr ImVec4 kCorErro(0.95f, 0.45f, 0.40f, 1.0f);
constexpr ImVec4 kCorApagado(0.55f, 0.55f, 0.58f, 1.0f);

constexpr ImGuiTableFlags kFlagsDeTabela = ImGuiTableFlags_Borders |
                                           ImGuiTableFlags_RowBg |
                                           ImGuiTableFlags_SizingStretchProp;

[[nodiscard]] ImVec4 corDoDesfecho(RegistroDeEvento::Desfecho d) {
    switch (d) {
        case RegistroDeEvento::Desfecho::Tratado:    return kCorOk;
        case RegistroDeEvento::Desfecho::Adiado:     return kCorAviso;
        case RegistroDeEvento::Desfecho::Descartado: return kCorApagado;
        case RegistroDeEvento::Desfecho::Recusado:   return kCorErro;
    }
    return kCorApagado;
}

class PainelDeEventos final : public Painel {
public:
    PainelDeEventos() : d_(std::make_unique<DespachanteDeEventos>()) {}

    [[nodiscard]] const char* titulo() const override { return "Vetor de eventos"; }
    [[nodiscard]] GrupoDePainel grupo() const override { return GrupoDePainel::Concorrencia; }

    void desenhar(Sessao& sessao) override {
        ImGui::TextWrapped(
            "Slide 05: o vetor guarda, para cada numero de evento, a rotina que o "
            "trata. Excecoes (sincronas) nascem da propria operacao e sao tratadas na "
            "hora; interrupcoes (assincronas) vem de fora e esperam a proxima fronteira "
            "de instrucao. Analogia em modo usuario: nao ha IDT nem desvio da CPU.");

        desenharControles(sessao);
        ImGui::Separator();
        desenharVetor();
        ImGui::Separator();
        desenharRegistro();
        ImGui::Separator();
        desenharContadores();
    }

private:
    std::unique_ptr<DespachanteDeEventos> d_;
    bool secaoSemInterrupcoes_{false};
    std::array<ModoDeMascara, kTamanhoDoVetor> mascaraAntesDaSecao_{};
    std::vector<std::string> mensagens_;
    bool mensagemEhErro_{false};

    void relatar(std::vector<std::string> linhas, bool erro = false) {
        mensagens_ = std::move(linhas);
        mensagemEhErro_ = erro;
    }

    void reiniciar() {
        d_ = std::make_unique<DespachanteDeEventos>();
        secaoSemInterrupcoes_ = false;
    }

    void sinalizar(TipoDeEvento t, const std::string& origem) {
        d_->sinalizar(Evento{t, origem, "sinalizado pelo painel", std::nullopt});
    }

    // -----------------------------------------------------------------------
    void desenharControles(Sessao& sessao) {
        ImGui::SeparatorText("Fronteira de instrucao e mascara");

        if (ImGui::Button("fronteira de instrucao")) {
            const std::size_t atendidos = d_->atenderPendentes();
            relatar({"fronteira de instrucao: " + std::to_string(atendidos) +
                     " atendido(s), " + std::to_string(d_->pendentes()) + " pendente(s)"});
        }
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted("atende os pendentes em ordem de prioridade - o ponto em "
                                   "que a CPU olha o pino de interrupcao");
            ImGui::EndTooltip();
        }
        ImGui::SameLine();
        ImGui::TextColored(d_->pendentes() > 0 ? kCorAviso : kCorApagado, "%zu pendente(s)",
                           d_->pendentes());

        ImGui::SameLine();
        bool secao = secaoSemInterrupcoes_;
        if (ImGui::Checkbox("secao sem interrupcoes (CLI)", &secao)) {
            if (secao) {
                // O que SecaoSemInterrupcoes faz no escopo de uma funcao, aqui
                // entre dois cliques: guarda a mascara e adia os mascaraveis.
                mascaraAntesDaSecao_ = d_->registradorDeMascara();
                for (const auto& e : d_->vetor()) {
                    if (e.mascaravel) d_->mascarar(e.tipo, ModoDeMascara::Adiar);
                }
                relatar({"CLI: os mascaraveis passam a ser adiados; Ctrl-Break e remocao "
                         "do dispositivo nao sao mascaraveis"});
            } else {
                d_->restaurarMascara(mascaraAntesDaSecao_);
                relatar({"STI: a mascara anterior volta; os adiados esperam a proxima "
                         "fronteira"});
            }
            secaoSemInterrupcoes_ = secao;
        }

        if (ImGui::Button("demonstracao")) demonstrar();
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted("o mesmo roteiro de 'disco-cli eventos --demonstrar'");
            ImGui::EndTooltip();
        }
        ImGui::SameLine();
        const bool temAlvo = sessao.abertoAlgumAlvo();
        if (!temAlvo) ImGui::BeginDisabled();
        if (ImGui::Button("varrer o alvo aberto")) varrer(sessao);
        if (!temAlvo) ImGui::EndDisabled();
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted("percorre tabela de particoes e volumes; cada defeito ja "
                                   "relatado vira uma excecao no vetor");
            ImGui::EndTooltip();
        }
        ImGui::SameLine();
        if (ImGui::Button("limpar registro")) {
            d_->limparRegistro();
            mensagens_.clear();
        }
        ImGui::SameLine();
        if (ImGui::Button("reiniciar vetor")) {
            reiniciar();
            relatar({"vetor com as rotinas padrao e mascara toda habilitada"});
        }

        for (const auto& linha : mensagens_) {
            ImGui::TextColored(mensagemEhErro_ ? kCorErro : kCorOk, "%s", linha.c_str());
        }
    }

    // -----------------------------------------------------------------------
    void desenharVetor() {
        ImGui::SeparatorText("Vetor de tratadores");
        if (!ImGui::BeginTable("vetor", 8, kFlagsDeTabela)) return;
        ImGui::TableSetupColumn("n");
        ImGui::TableSetupColumn("evento");
        ImGui::TableSetupColumn("classe");
        ImGui::TableSetupColumn("mascaravel");
        ImGui::TableSetupColumn("prioridade");
        ImGui::TableSetupColumn("rotina", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("mascara");
        ImGui::TableSetupColumn("");
        ImGui::TableHeadersRow();

        for (const auto& e : d_->vetor()) {
            ImGui::PushID(static_cast<int>(e.tipo));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("%u", static_cast<unsigned>(e.tipo));
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(nomeDoTipo(e.tipo));
            ImGui::TableNextColumn();
            // Textos curtos: o painel abre com 760 px para 8 colunas. A
            // explicacao longa fica na dica.
            ImGui::TextUnformatted(e.classe == ClasseDeEvento::Sincrono ? "excecao"
                                                                        : "interrupcao");
            if (ImGui::BeginItemTooltip()) {
                ImGui::TextUnformatted(e.classe == ClasseDeEvento::Sincrono
                                           ? "sincrono: nasce da propria operacao e e tratado "
                                             "na hora"
                                           : "assincrono: vem de fora e espera a proxima "
                                             "fronteira de instrucao");
                ImGui::EndTooltip();
            }
            ImGui::TableNextColumn();
            if (e.mascaravel) {
                ImGui::TextUnformatted("sim");
            } else {
                ImGui::TextColored(kCorAviso, "%s",
                                   e.classe == ClasseDeEvento::Sincrono ? "nao" : "NMI");
            }
            ImGui::TableNextColumn();
            ImGui::Text("%d", e.prioridade);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(e.rotina.c_str());

            ImGui::TableNextColumn();
            const ModoDeMascara atual = d_->mascara(e.tipo);
            if (e.mascaravel) {
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::BeginCombo("##mascara", nomeDoModo(atual))) {
                    for (const auto modo : {ModoDeMascara::Habilitado, ModoDeMascara::Adiar,
                                            ModoDeMascara::Descartar}) {
                        if (ImGui::Selectable(nomeDoModo(modo), modo == atual)) {
                            if (modo == ModoDeMascara::Habilitado) {
                                d_->desmascarar(e.tipo);
                            } else {
                                d_->mascarar(e.tipo, modo);
                            }
                        }
                    }
                    ImGui::EndCombo();
                }
            } else {
                ImGui::TextDisabled("%s", nomeDoModo(atual));
            }

            ImGui::TableNextColumn();
            if (ImGui::SmallButton("sinalizar")) {
                sinalizar(e.tipo, "painel");
                relatar({std::string(nomeDoTipo(e.tipo)) +
                         (e.classe == ClasseDeEvento::Sincrono
                              ? ": excecao tratada na hora"
                              : ": interrupcao registrada; e atendida na proxima fronteira "
                                "de instrucao (se a mascara deixar)")});
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    // -----------------------------------------------------------------------
    void desenharRegistro() {
        const auto registro = d_->registro();
        ImGui::SeparatorText("Registro de eventos");
        if (registro.empty()) {
            ImGui::TextDisabled("nenhum evento - sinalize um, rode a demonstracao ou varra "
                                "o alvo aberto");
            return;
        }
        if (!ImGui::BeginTable("registro", 6,
                               kFlagsDeTabela | ImGuiTableFlags_ScrollY,
                               ImVec2(0.0f, 260.0f))) {
            return;
        }
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#");
        ImGui::TableSetupColumn("evento");
        ImGui::TableSetupColumn("desfecho");
        ImGui::TableSetupColumn("atendido em");
        ImGui::TableSetupColumn("LBA");
        ImGui::TableSetupColumn("origem e os passos do tratamento",
                                ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableHeadersRow();

        for (const auto& r : registro) {
            ImGui::PushID(static_cast<int>(r.sequencia));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("%*s%llu", r.profundidade * 2, "",
                        static_cast<unsigned long long>(r.sequencia));
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(nomeDoTipo(r.evento.tipo));
            ImGui::TableNextColumn();
            ImGui::TextColored(corDoDesfecho(r.desfecho), "%s", nomeDoDesfecho(r.desfecho));
            ImGui::TableNextColumn();
            if (r.ordemDeAtendimento != 0) {
                ImGui::Text("%llu.o", static_cast<unsigned long long>(r.ordemDeAtendimento));
            } else {
                ImGui::TextDisabled("-");
            }
            ImGui::TableNextColumn();
            if (r.evento.setor) {
                ImGui::Text("%llu", static_cast<unsigned long long>(*r.evento.setor));
            } else {
                ImGui::TextDisabled("-");
            }
            ImGui::TableNextColumn();
            const std::string origem = r.evento.origem + ": " + r.evento.detalhe;
            if (r.passos.empty()) {
                ImGui::TextWrapped("%s", origem.c_str());
            } else if (ImGui::TreeNode("passos", "%s", origem.c_str())) {
                for (const auto& p : r.passos) ImGui::BulletText("%s", p.c_str());
                if (!r.resposta.empty()) ImGui::TextColored(kCorOk, "%s", r.resposta.c_str());
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    // -----------------------------------------------------------------------
    void desenharContadores() {
        ImGui::SeparatorText("Contadores por tipo");
        if (!ImGui::BeginTable("contadores", 5, kFlagsDeTabela)) return;
        ImGui::TableSetupColumn("evento");
        ImGui::TableSetupColumn("sinalizados");
        ImGui::TableSetupColumn("tratados");
        ImGui::TableSetupColumn("adiados");
        ImGui::TableSetupColumn("descartados");
        ImGui::TableHeadersRow();
        for (const auto& e : d_->vetor()) {
            const auto c = d_->contadores(e.tipo);
            if (c.sinalizados == 0) continue;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(nomeDoTipo(e.tipo));
            for (const auto v : {c.sinalizados, c.tratados, c.adiados, c.descartados}) {
                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(v));
            }
        }
        ImGui::EndTable();
    }

    // -----------------------------------------------------------------------
    /// O roteiro de `disco-cli eventos --demonstrar`, passo a passo.
    void demonstrar() {
        reiniciar();
        std::vector<std::string> l;
        const auto chega = [&](TipoDeEvento t) { sinalizar(t, "demonstracao"); };
        const auto fronteira = [&] {
            const std::size_t atendidos = d_->atenderPendentes();
            l.push_back("   fronteira de instrucao: " + std::to_string(atendidos) +
                        " atendido(s), " + std::to_string(d_->pendentes()) + " pendente(s)");
        };
        l.push_back("1. secao sem interrupcoes (CLI): os mascaraveis passam a ser adiados");
        {
            SecaoSemInterrupcoes sem(*d_);
            l.push_back("2. chegam, nesta ordem: temporizador, Ctrl-C, Ctrl-C");
            chega(TipoDeEvento::Temporizador);
            chega(TipoDeEvento::InterrupcaoDoUsuario);
            chega(TipoDeEvento::InterrupcaoDoUsuario);
            fronteira();
            l.push_back("3. chega Ctrl-Break (NAO mascaravel)");
            chega(TipoDeEvento::InterrupcaoForcada);
            fronteira();
            l.push_back("4. chega a remocao do dispositivo, ainda dentro da secao");
            chega(TipoDeEvento::RemocaoDoDispositivo);
        }
        l.push_back("5. fim da secao (STI): a mascara anterior volta");
        fronteira();
        l.push_back("ordem esperada: Ctrl-Break (na secao, e NMI); depois remocao, Ctrl-C, "
                    "Ctrl-C e o temporizador - que chegou primeiro, mas tem a menor "
                    "prioridade. Confira a coluna 'atendido em'.");
        relatar(std::move(l));
    }

    /// Varre o alvo aberto com o despachante observando as falhas. O
    /// dispositivo e da sessao: o ponteiro compartilhado montado aqui NAO e
    /// dono (construtor de aliasing com dono vazio), e a trava da sessao fica
    /// segura durante a varredura inteira.
    void varrer(Sessao& sessao) {
        try {
            auto trava = sessao.trava();
            Dispositivo* bruto = sessao.dispositivo();
            if (bruto == nullptr) return;
            const DispositivoPtr naoDono(DispositivoPtr{}, bruto);
            auto observado = observarDispositivo(naoDono, *d_);
            OpcoesDaVarredura opcoes;
            opcoes.limiteDeRegistrosMft = 64;
            const auto relato = varrerComEventos(observado, *d_, opcoes);
            std::vector<std::string> l;
            l.push_back("varredura de " + bruto->info().descricao + ": " +
                        std::to_string(relato.estruturasExaminadas) +
                        " estrutura(s) examinada(s)" +
                        (relato.interrompida ? ", INTERROMPIDA: " + relato.motivoDaInterrupcao
                                             : ""));
            for (const auto& p : relato.passos) l.push_back("  " + p);
            relatar(std::move(l));
        } catch (const std::exception& e) {
            relatar({std::string("varredura: ") + e.what()}, true);
        }
    }
};

const RegistraPainel<PainelDeEventos> registro;

}  // namespace
}  // namespace disco::ui
