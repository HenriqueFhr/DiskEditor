// ---------------------------------------------------------------------------
// src/ui/painel_desfazer.cpp  -  CAMADA 4: painel da camada 1
//
// O registro de desfazer e as faixas protegidas.
//
// Duas coisas da ementa estao nesta tela:
//
//  * cada anotacao e um registro de JOURNAL: antes de gravar, o conteudo
//    original e lido e guardado com data, LBA e origem; depois de gravar, o
//    setor e relido e comparado. E a mesma tecnica de journaling que o
//    programa inspeciona no $LogFile do NTFS, usada pelo proprio programa;
//  * a lista de faixas protegidas e a MATRIZ DE BITS DE PROTECAO R/W da
//    unidade de gerencia de memoria, aplicada a faixas de LBA em vez de
//    paginas. Quem recusa a escrita e a camada 1, nao esta tela: a interface
//    apenas mostra qual faixa recusaria o quê.
//
// Custo de desenho: a lista de anotacoes tem teto por configuracao
// (`limiteDeAnotacoes`), e o hexdump mostrado e o das linhas que de fato
// mudaram, com limite. Nada aqui cresce com o tamanho do disco.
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
constexpr ImVec4 kCorErro(0.95f, 0.45f, 0.40f, 1.0f);
constexpr ImVec4 kCorApagado(0.55f, 0.55f, 0.58f, 1.0f);
constexpr ImVec4 kCorAlterado(0.98f, 0.75f, 0.30f, 1.0f);

constexpr ImGuiTableFlags kFlagsDeTabela = ImGuiTableFlags_Borders |
                                           ImGuiTableFlags_RowBg |
                                           ImGuiTableFlags_SizingStretchProp;

constexpr std::size_t kBytesPorLinha = 16;
/// Teto de linhas do hexdump: uma anotacao pode cobrir muitos setores, e o que
/// interessa e ver o que mudou, nao rolar kilobytes.
constexpr std::size_t kLinhasMaximas = 24;

class PainelDeDesfazer final : public Painel {
public:
    [[nodiscard]] const char* titulo() const override { return "Desfazer e protecao"; }
    [[nodiscard]] GrupoDePainel grupo() const override {
        return GrupoDePainel::Dispositivo;
    }
    [[nodiscard]] bool disponivel(const Sessao& sessao) const override {
        return sessao.abertoAlgumAlvo();
    }

    void desenhar(Sessao& sessao) override {
        // Retrato sob trava, desenho fora dela.
        std::vector<AnotacaoDeEscrita> anotacoes;
        std::vector<FaixaProtegida> faixas;
        bool temRegistro = false;
        {
            auto trava = sessao.trava();
            RegistroDeDesfazer* registro = sessao.desfazer();
            if (registro != nullptr) {
                anotacoes = registro->anotacoes();
                faixas = registro->faixasProtegidas();
                temRegistro = true;
            }
        }

        if (!temRegistro) {
            ImGui::TextDisabled("nenhum alvo aberto - o registro de desfazer faz"
                                " parte da pilha de dispositivos");
            return;
        }

        desenharAcoes(sessao, anotacoes);
        ImGui::Separator();
        desenharAnotacoes(sessao, anotacoes);
        desenharDetalhe(anotacoes);
        ImGui::Separator();
        desenharFaixas(sessao, faixas);
    }

private:
    std::uint64_t selecionada_{0};
    int idDigitado_{0};
    std::string ultimaMensagem_;
    bool ultimaMensagemEhErro_{false};

    // -----------------------------------------------------------------------
    void desenharAcoes(Sessao& sessao,
                       const std::vector<AnotacaoDeEscrita>& anotacoes) {
        ImGui::SeparatorText("Desfazer");

        std::size_t pendentes = 0;
        for (const auto& a : anotacoes) {
            if (!a.desfeita) ++pendentes;
        }

        ImGui::Text("%zu anotacao(oes) no registro, %zu ainda nao desfeita(s)",
                    anotacoes.size(), pendentes);

        const bool semPendentes = (pendentes == 0);
        if (semPendentes) ImGui::BeginDisabled();
        if (ImGui::Button("desfazer a ultima")) {
            comRegistro(sessao, [this](RegistroDeDesfazer& r) {
                const auto desfeita = r.desfazerUltima();
                if (desfeita) {
                    relatar("desfeita a anotacao " + std::to_string(desfeita->id) +
                                " (LBA " + std::to_string(desfeita->primeiroSetor) +
                                ")",
                            false);
                } else {
                    relatar("nada a desfazer", true);
                }
            });
        }
        if (semPendentes) ImGui::EndDisabled();

        ImGui::SameLine();
        ImGui::SetNextItemWidth(110.0f);
        ImGui::InputInt("id", &idDigitado_);
        ImGui::SameLine();
        if (ImGui::Button("desfazer pelo id")) {
            const auto id = static_cast<std::uint64_t>(std::max(0, idDigitado_));
            comRegistro(sessao, [this, id](RegistroDeDesfazer& r) {
                // Uma chamada so: `desfazer` tem efeito, e chama-la duas vezes
                // para formar a mensagem desfaria duas anotacoes.
                const bool feito = r.desfazer(id);
                relatar(feito ? "anotacao " + std::to_string(id) + " desfeita"
                              : "anotacao " + std::to_string(id) +
                                    " nao encontrada ou ja desfeita",
                        !feito);
            });
        }
        ImGui::SameLine();
        if (ImGui::Button("verificar a selecionada")) {
            const std::uint64_t id = selecionada_;
            comRegistro(sessao, [this, id](RegistroDeDesfazer& r) {
                // Verificar e reler o disco e comparar com o que a anotacao
                // diz que ficou gravado: e a conferencia pos-gravacao da
                // secao de seguranca da escrita.
                const ResultadoDeVerificacao v = r.verificar(id);
                relatar(v.mensagem.empty()
                            ? (v.confere ? "o disco confere com a anotacao"
                                         : "DIVERGENCIA no byte " +
                                               std::to_string(v.primeiroByteDivergente))
                            : v.mensagem,
                        !v.confere);
            });
        }
        ImGui::SameLine();
        if (ImGui::Button("salvar o registro em arquivo")) {
            comRegistro(sessao, [this](RegistroDeDesfazer& r) {
                // Sem arquivo configurado, salvarRegistro() nao grava nada.
                // Antes este botao anunciava sucesso mesmo assim.
                if (r.arquivoDoRegistro().empty()) {
                    relatar("este alvo mantem o registro so em memoria (disco "
                            "fisico): nada foi gravado em arquivo",
                            true);
                    return;
                }
                if (r.quantidadeDeAnotacoes() == 0) {
                    relatar("nenhuma escrita registrada: nao ha o que salvar", false);
                    return;
                }
                r.salvarRegistro();
                relatar("registro salvo em " + r.arquivoDoRegistro() +
                            ": ele sobrevive ao fechamento do programa, como um "
                            "journal de verdade",
                        false);
            });
        }

        if (!ultimaMensagem_.empty()) {
            ImGui::TextColored(ultimaMensagemEhErro_ ? kCorErro : kCorOk, "%s",
                               ultimaMensagem_.c_str());
        }
    }

    void relatar(std::string mensagem, bool erro) {
        ultimaMensagem_ = std::move(mensagem);
        ultimaMensagemEhErro_ = erro;
    }

    template <typename F>
    void comRegistro(Sessao& sessao, F&& acao) {
        try {
            auto trava = sessao.trava();
            RegistroDeDesfazer* registro = sessao.desfazer();
            if (registro == nullptr) return;
            acao(*registro);
        } catch (const std::exception& e) {
            relatar(e.what(), true);
        }
    }

    // -----------------------------------------------------------------------
    void desenharAnotacoes(Sessao& sessao,
                           const std::vector<AnotacaoDeEscrita>& anotacoes) {
        ImGui::SeparatorText("Anotacoes - o journal de escrita do programa");
        if (anotacoes.empty()) {
            ImGui::TextDisabled("nenhuma escrita registrada - o programa esta em"
                                " somente leitura, ou nada foi gravado ainda");
            return;
        }

        if (ImGui::BeginTable("anotacoes", 8,
                              kFlagsDeTabela | ImGuiTableFlags_ScrollY,
                              ImVec2(0.0f, 200.0f))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("id");
            ImGui::TableSetupColumn("data e hora");
            ImGui::TableSetupColumn("LBA");
            ImGui::TableSetupColumn("setores");
            ImGui::TableSetupColumn("origem");
            ImGui::TableSetupColumn("bytes alterados");
            ImGui::TableSetupColumn("verificada");
            ImGui::TableSetupColumn("estado");
            ImGui::TableHeadersRow();

            for (const auto& a : anotacoes) {
                ImGui::TableNextRow();
                if (a.id == selecionada_) {
                    ImGui::TableSetBgColor(
                        ImGuiTableBgTarget_RowBg0,
                        ImGui::GetColorU32(ImVec4(0.18f, 0.24f, 0.32f, 1.0f)));
                }

                ImGui::TableNextColumn();
                ImGui::PushID(static_cast<int>(a.id));
                char rotulo[32];
                std::snprintf(rotulo, sizeof rotulo, "%llu",
                              static_cast<unsigned long long>(a.id));
                if (ImGui::SmallButton(rotulo)) {
                    selecionada_ = a.id;
                    idDigitado_ = static_cast<int>(a.id);
                    sessao.irParaSetor(a.primeiroSetor);
                }
                if (ImGui::BeginItemTooltip()) {
                    ImGui::TextUnformatted("seleciona e leva o editor hexadecimal"
                                           " ao setor alterado");
                    ImGui::EndTooltip();
                }
                ImGui::PopID();

                ImGui::TableNextColumn();
                ImGui::TextUnformatted(a.instante.c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(a.primeiroSetor));
                ImGui::TableNextColumn();
                ImGui::Text("%zu", a.quantidadeDeSetores);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(a.origem.c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%zu", a.bytesAlterados().size());
                ImGui::TableNextColumn();
                ImGui::TextColored(a.verificada ? kCorOk : kCorAviso, "%s",
                                   a.verificada ? "sim" : "nao");
                ImGui::TableNextColumn();
                ImGui::TextColored(a.desfeita ? kCorApagado : kCorOk, "%s",
                                   a.desfeita ? "desfeita" : "em vigor");
            }
            ImGui::EndTable();
        }
    }

    // -----------------------------------------------------------------------
    /// Hexdump de antes e depois, so das linhas em que algo mudou. A
    /// confirmacao da escrita usa a mesma apresentacao, e por isso ela vale
    /// tambem como conferencia depois do fato.
    void desenharDetalhe(const std::vector<AnotacaoDeEscrita>& anotacoes) {
        const AnotacaoDeEscrita* escolhida = nullptr;
        for (const auto& a : anotacoes) {
            if (a.id == selecionada_) escolhida = &a;
        }
        if (escolhida == nullptr) {
            ImGui::TextDisabled("clique no id de uma anotacao para ver o antes e o"
                                " depois");
            return;
        }

        ImGui::SeparatorText("Antes e depois dos bytes que mudaram");

        const auto alterados = escolhida->bytesAlterados();
        ImGui::Text("anotacao %llu  |  LBA %llu  |  %zu setor(es)  |  %zu byte(s)"
                    " diferente(s)  |  origem: %s",
                    static_cast<unsigned long long>(escolhida->id),
                    static_cast<unsigned long long>(escolhida->primeiroSetor),
                    escolhida->quantidadeDeSetores, alterados.size(),
                    escolhida->origem.c_str());

        if (alterados.empty()) {
            ImGui::TextDisabled("nenhum byte diferente: a gravacao pediu o mesmo"
                                " conteudo que ja estava no disco");
            return;
        }

        // Linhas de 16 bytes que contem alguma diferenca, sem repetir.
        std::vector<std::size_t> linhas;
        for (const std::size_t offset : alterados) {
            const std::size_t linha = offset / kBytesPorLinha;
            if (linhas.empty() || linhas.back() != linha) linhas.push_back(linha);
            if (linhas.size() >= kLinhasMaximas) break;
        }

        const std::size_t bps =
            escolhida->quantidadeDeSetores != 0
                ? escolhida->antes.size() / escolhida->quantidadeDeSetores
                : escolhida->antes.size();

        if (ImGui::BeginTable("hexdump", 3, kFlagsDeTabela)) {
            ImGui::TableSetupColumn("offset");
            ImGui::TableSetupColumn("antes");
            ImGui::TableSetupColumn("depois");
            ImGui::TableHeadersRow();

            for (const std::size_t linha : linhas) {
                const std::size_t inicio = linha * kBytesPorLinha;
                ImGui::TableNextRow();

                ImGui::TableNextColumn();
                const std::uint64_t lba =
                    bps != 0 ? escolhida->primeiroSetor + inicio / bps
                             : escolhida->primeiroSetor;
                ImGui::Text("%08zX\nsetor %llu", inicio,
                            static_cast<unsigned long long>(lba));

                ImGui::TableNextColumn();
                desenharLinha(escolhida->antes, escolhida->depois, inicio);
                ImGui::TableNextColumn();
                desenharLinha(escolhida->depois, escolhida->antes, inicio);
            }
            ImGui::EndTable();
        }

        if (alterados.size() > kLinhasMaximas * kBytesPorLinha) {
            ImGui::TextDisabled("(mostrando as primeiras %zu linhas com diferenca)",
                                kLinhasMaximas);
        }
    }

    /// Desenha uma linha de 16 bytes de `dados`, destacando os que diferem de
    /// `outro`. Os dois lados usam a mesma funcao, com os papeis trocados.
    static void desenharLinha(const std::vector<std::byte>& dados,
                              const std::vector<std::byte>& outro,
                              std::size_t inicio) {
        for (std::size_t i = 0; i < kBytesPorLinha; ++i) {
            const std::size_t pos = inicio + i;
            if (i > 0) ImGui::SameLine(0.0f, 0.0f);
            if (pos >= dados.size()) {
                ImGui::TextUnformatted("   ");
                continue;
            }
            const unsigned valor = std::to_integer<unsigned>(dados[pos]);
            const bool diferente = pos >= outro.size() || dados[pos] != outro[pos];
            if (diferente) {
                ImGui::TextColored(kCorAlterado, "%02X ", valor);
            } else if (valor == 0) {
                ImGui::TextColored(kCorApagado, "%02X ", valor);
            } else {
                ImGui::Text("%02X ", valor);
            }
        }
    }

    // -----------------------------------------------------------------------
    /// As faixas protegidas: os bits R/W por faixa de LBA.
    static void desenharFaixas(Sessao& sessao,
                               const std::vector<FaixaProtegida>& faixas) {
        ImGui::SeparatorText("Faixas protegidas - os bits de protecao R/W por"
                             " faixa de LBA");

        if (faixas.empty()) {
            ImGui::TextDisabled("nenhuma faixa protegida: monte uma particao para"
                                " que o sistema de arquivos declare as estruturas"
                                " vitais dele");
            return;
        }

        if (ImGui::BeginTable("faixas", 6,
                              kFlagsDeTabela | ImGuiTableFlags_ScrollY,
                              ImVec2(0.0f, 200.0f))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("ir");
            ImGui::TableSetupColumn("primeiro setor");
            ImGui::TableSetupColumn("setores");
            ImGui::TableSetupColumn("R");
            ImGui::TableSetupColumn("W");
            ImGui::TableSetupColumn("motivo", ImGuiTableColumnFlags_WidthStretch, 2.0f);
            ImGui::TableHeadersRow();

            int indice = 0;
            for (const auto& f : faixas) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(indice++);
                if (ImGui::SmallButton("ver")) sessao.irParaSetor(f.primeiroSetor);
                ImGui::PopID();
                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(f.primeiroSetor));
                ImGui::TableNextColumn();
                ImGui::Text("%llu",
                            static_cast<unsigned long long>(f.quantidadeDeSetores));
                ImGui::TableNextColumn();
                ImGui::TextColored(f.leituraPermitida ? kCorOk : kCorErro, "%s",
                                   f.leituraPermitida ? "1" : "0");
                ImGui::TableNextColumn();
                ImGui::TextColored(f.escritaPermitida ? kCorOk : kCorErro, "%s",
                                   f.escritaPermitida ? "1" : "0");
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(f.motivo.c_str());
            }
            ImGui::EndTable();
        }

        ImGui::TextWrapped(
            "Cada linha e um par (faixa, permissao), e e exatamente a matriz de "
            "bits de protecao da unidade de gerencia de memoria - com faixas de "
            "LBA no lugar de paginas. Uma escrita que caia numa faixa com W = 0 e "
            "RECUSADA pela camada 1, com excecao, antes de chegar ao meio fisico. "
            "A interface nao tem como contornar isso, e e esse o ponto: a regra "
            "esta na montagem da pilha de dispositivos, nao na disciplina de quem "
            "chama.");
    }
};

const RegistraPainel<PainelDeDesfazer> registro;

}  // namespace
}  // namespace disco::ui
