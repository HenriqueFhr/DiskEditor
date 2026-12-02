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
//    apenas mostra qual faixa recusaria o que.
//
// Custo de desenho: a lista de anotacoes tem teto por configuracao
// (`limiteDeAnotacoes`), e o hexdump mostrado e o das linhas que de fato
// mudaram, com limite. Nada aqui cresce com o tamanho do disco.
// ---------------------------------------------------------------------------
#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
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
        std::string bloqueio;
        bool temRegistro = false;
        {
            auto trava = sessao.trava();
            RegistroDeDesfazer* registro = sessao.desfazer();
            if (registro != nullptr) {
                anotacoes = registro->anotacoes();
                faixas = registro->faixasProtegidas();
                bloqueio = registro->bloqueio();
                temRegistro = true;
            }
        }

        if (!temRegistro) {
            ImGui::TextDisabled("nenhum alvo aberto - o registro de desfazer faz"
                                " parte da pilha de dispositivos");
            return;
        }

        if (!bloqueio.empty()) {
            // O registro existe e foi recusado ao abrir o alvo: a leitura
            // segue, mas toda escrita e todo desfazer sao recusados pela
            // camada 1 ate o arquivo ser resolvido.
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(kCorErro,
                               "ESCRITA BLOQUEADA - o registro de desfazer nao pode ser usado: %s",
                               bloqueio.c_str());
            ImGui::TextWrapped(
                "O arquivo do registro nao foi alterado. Corrija-o ou mova-o para outro "
                "lugar e abra o alvo de novo. Escrever sem registro tornaria a escrita "
                "irreversivel, e sobrescreve-lo apagaria o que ainda desse para "
                "recuperar dele.");
            ImGui::PopTextWrapPos();
            ImGui::Separator();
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

        // Os dois botoes de desfazer NAO restauram direto: preparam um pedido,
        // que abre a confirmacao com o antes e depois. O conteudo que o
        // desfazer grava vem do arquivo do registro, e um arquivo pode ter sido
        // editado fora do programa; quem confirma ve exatamente o que volta ao
        // disco, e se aquilo cai numa estrutura vital.
        const bool semPendentes = (pendentes == 0);
        if (semPendentes) ImGui::BeginDisabled();
        if (ImGui::Button("desfazer a ultima")) {
            std::uint64_t ultima = 0;
            for (auto it = anotacoes.rbegin(); it != anotacoes.rend(); ++it) {
                if (!it->desfeita) {
                    ultima = it->id;
                    break;
                }
            }
            prepararPedido(sessao, ultima);
        }
        if (semPendentes) ImGui::EndDisabled();

        ImGui::SameLine();
        ImGui::SetNextItemWidth(110.0f);
        ImGui::InputInt("id", &idDigitado_);
        ImGui::SameLine();
        if (ImGui::Button("desfazer pelo id")) {
            prepararPedido(sessao, static_cast<std::uint64_t>(std::max(0, idDigitado_)));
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

        ImGui::SameLine();
        if (ImGui::Button("ver o arquivo do registro")) {
            comRegistro(sessao, [this](RegistroDeDesfazer& r) { abrirVisualizador(r); });
        }
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(
                "Mostra o arquivo do registro de desfazer, como esta no disco,\n"
                "SO PARA LEITURA. No disco fisico ele fica numa pasta que so\n"
                "administradores leem: o Bloco de notas, aberto sem elevacao,\n"
                "recebe 'acesso negado' - e a protecao funcionando. Este\n"
                "programa ja roda como administrador, e por isso consegue ler.");
            ImGui::EndTooltip();
        }

        if (!ultimaMensagem_.empty()) {
            ImGui::TextColored(ultimaMensagemEhErro_ ? kCorErro : kCorOk, "%s",
                               ultimaMensagem_.c_str());
        }

        if (pedido_) desenharConfirmacao(sessao);
        if (mostrandoArquivo_) desenharVisualizador(sessao);
    }

    // -----------------------------------------------------------------------
    // O arquivo do registro, so para leitura. Ninguem edita por aqui: editar o
    // registro e justamente o que a pasta protegida existe para impedir.
    bool mostrandoArquivo_{false};
    std::string caminhoDoArquivo_;
    std::string conteudoDoArquivo_;

    void abrirVisualizador(const RegistroDeDesfazer& r) {
        caminhoDoArquivo_ = r.arquivoDoRegistro();
        conteudoDoArquivo_.clear();
        mostrandoArquivo_ = true;
        if (caminhoDoArquivo_.empty()) {
            conteudoDoArquivo_ = "(este alvo mantem o registro so em memoria)";
            return;
        }
        std::error_code erro;
        if (!std::filesystem::exists(caminhoDoArquivo_, erro)) {
            conteudoDoArquivo_ =
                "(o arquivo ainda nao existe: ele e criado na primeira gravacao, ANTES de o "
                "setor mudar - e o write-ahead do journal)";
            return;
        }
        std::ifstream entrada(caminhoDoArquivo_, std::ios::binary);
        if (!entrada) {
            conteudoDoArquivo_ = "(nao foi possivel abrir o arquivo para leitura)";
            return;
        }
        // Um teto, para um registro enorme nao travar a janela.
        constexpr std::size_t kTeto = 4u * 1024u * 1024u;
        conteudoDoArquivo_.assign(std::istreambuf_iterator<char>(entrada),
                                  std::istreambuf_iterator<char>());
        if (conteudoDoArquivo_.size() > kTeto) {
            conteudoDoArquivo_.resize(kTeto);
            conteudoDoArquivo_ += "\n... (cortado em 4 MiB)";
        }
    }

    void desenharVisualizador(Sessao& sessao) {
        // Modal, como o "confirmar desfazer": uma janela solta aberta de
        // dentro de um painel ancorado nao aparecia na frente do arranjo.
        constexpr const char* kTitulo = "Registro de desfazer - arquivo (somente leitura)";
        if (!ImGui::IsPopupOpen(kTitulo)) ImGui::OpenPopup(kTitulo);
        const ImVec2 tela = ImGui::GetMainViewport()->WorkSize;
        ImGui::SetNextWindowSize(ImVec2(tela.x * 0.7f, tela.y * 0.7f), ImGuiCond_Appearing);
        if (!ImGui::BeginPopupModal(kTitulo, &mostrandoArquivo_)) return;
        ImGui::TextUnformatted(caminhoDoArquivo_.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("recarregar")) {
            comRegistro(sessao, [this](RegistroDeDesfazer& r) { abrirVisualizador(r); });
        }
        ImGui::TextDisabled(
            "Cada ANOTACAO e uma escrita: LBA, quantos setores, se a releitura conferiu "
            "(VERIFICADA), se ja foi desfeita (DESFEITA) e os bytes ANTES e DEPOIS, em "
            "hexadecimal. E texto de proposito: o registro pode ser lido e anexado ao "
            "relatorio. So administradores o leem e gravam.");
        ImGui::InputTextMultiline("##conteudo-do-registro", conteudoDoArquivo_.data(),
                                  conteudoDoArquivo_.size() + 1,
                                  ImVec2(-1.0f, -ImGui::GetFrameHeightWithSpacing()),
                                  ImGuiInputTextFlags_ReadOnly);
        if (ImGui::Button("fechar", ImVec2(120.0f, 0.0f))) {
            mostrandoArquivo_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // -----------------------------------------------------------------------
    /// O que o desfazer vai gravar, lido ANTES de perguntar: o conteudo atual
    /// do disco, o conteudo que volta do registro e a faixa vital tocada.
    struct PedidoDeDesfazer {
        std::uint64_t id{0};
        Lba primeiroSetor{0};
        std::size_t quantidadeDeSetores{0};
        std::vector<std::byte> noDisco;
        std::vector<std::byte> restaurado;
        bool discoConfere{false};
        std::string faixaVital;
    };
    std::optional<PedidoDeDesfazer> pedido_;

    void prepararPedido(Sessao& sessao, std::uint64_t id) {
        comRegistro(sessao, [this, id](RegistroDeDesfazer& r) {
            const auto anotacoes = r.anotacoes();
            const auto it = std::find_if(anotacoes.begin(), anotacoes.end(),
                                         [id](const AnotacaoDeEscrita& a) {
                                             return a.id == id && !a.desfeita;
                                         });
            if (id == 0 || it == anotacoes.end()) {
                relatar("anotacao " + std::to_string(id) + " nao encontrada ou ja desfeita",
                        true);
                return;
            }
            PedidoDeDesfazer p;
            p.id = id;
            p.primeiroSetor = it->primeiroSetor;
            p.quantidadeDeSetores = it->quantidadeDeSetores;
            p.noDisco = r.ler(it->primeiroSetor, it->quantidadeDeSetores,
                              Prioridade::Interativa);
            p.restaurado = it->antes;
            p.discoConfere = (p.noDisco == it->depois);
            if (const auto faixa =
                    r.protecaoQueImpede(it->primeiroSetor, it->quantidadeDeSetores)) {
                p.faixaVital = faixa->motivo.empty() ? "estrutura vital" : faixa->motivo;
            }
            pedido_ = std::move(p);
        });
    }

    void desenharConfirmacao(Sessao& sessao) {
        ImGui::OpenPopup("confirmar desfazer");
        if (!ImGui::BeginPopupModal("confirmar desfazer", nullptr,
                                    ImGuiWindowFlags_AlwaysAutoResize)) {
            return;
        }
        const PedidoDeDesfazer& p = *pedido_;

        ImGui::Text("anotacao %llu  |  LBA %llu  |  %zu setor(es)",
                    static_cast<unsigned long long>(p.id),
                    static_cast<unsigned long long>(p.primeiroSetor), p.quantidadeDeSetores);
        ImGui::TextWrapped(
            "O desfazer regrava os setores com o conteudo guardado no arquivo do "
            "registro. Confira abaixo o que esta no disco agora e o que vai voltar.");

        if (!p.faixaVital.empty()) {
            ImGui::TextColored(kCorAviso,
                               "ATENCAO: esta restauracao grava numa faixa protegida (%s).",
                               p.faixaVital.c_str());
            ImGui::TextWrapped(
                "O desfazer passa por baixo da protecao de proposito - e o rollback "
                "do journal. Se o registro foi editado fora do programa, e aqui que a "
                "estrutura vital seria sobrescrita.");
        }

        // Linhas de 16 bytes em que o disco atual e o conteudo restaurado
        // diferem, com o mesmo teto do detalhe.
        std::vector<std::size_t> linhas;
        const std::size_t n = std::min(p.noDisco.size(), p.restaurado.size());
        for (std::size_t i = 0; i < n && linhas.size() < kLinhasMaximas; ++i) {
            if (p.noDisco[i] == p.restaurado[i]) continue;
            const std::size_t linha = i / kBytesPorLinha;
            if (linhas.empty() || linhas.back() != linha) linhas.push_back(linha);
        }
        if (linhas.empty()) {
            ImGui::TextDisabled("nenhum byte muda: o disco ja tem o conteudo anterior");
        } else if (ImGui::BeginTable("restauracao", 3, kFlagsDeTabela)) {
            ImGui::TableSetupColumn("offset");
            ImGui::TableSetupColumn("no disco agora");
            ImGui::TableSetupColumn("volta do registro");
            ImGui::TableHeadersRow();
            for (const std::size_t linha : linhas) {
                const std::size_t inicio = linha * kBytesPorLinha;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("%08zX", inicio);
                ImGui::TableNextColumn();
                desenharLinha(p.noDisco, p.restaurado, inicio);
                ImGui::TableNextColumn();
                desenharLinha(p.restaurado, p.noDisco, inicio);
            }
            ImGui::EndTable();
        }

        if (!p.discoConfere) {
            ImGui::TextColored(kCorErro,
                               "O disco nao contem mais o que esta escrita deixou: o "
                               "desfazer sera recusado.");
            ImGui::TextWrapped(
                "Alguem gravou por cima depois, ou o registro e de outro disco. "
                "Restaurar agora destruiria dados que o registro nao conhece. (Pela "
                "linha de comando, --forcar insiste.)");
        }

        ImGui::Separator();
        // Copias: `p` deixa de existir quando o pedido e descartado abaixo.
        const bool confere = p.discoConfere;
        const std::uint64_t id = p.id;
        if (!confere) ImGui::BeginDisabled();
        if (ImGui::Button("restaurar", ImVec2(120, 0))) {
            comRegistro(sessao, [this, id](RegistroDeDesfazer& r) {
                // Uma chamada so: `desfazer` tem efeito, e chama-la duas vezes
                // para formar a mensagem desfaria duas anotacoes. Ele mesmo
                // confere de novo o disco antes de restaurar.
                const bool feito = r.desfazer(id);
                relatar(feito ? "anotacao " + std::to_string(id) + " desfeita"
                              : "anotacao " + std::to_string(id) +
                                    " nao encontrada ou ja desfeita",
                        !feito);
            });
            pedido_.reset();
            ImGui::CloseCurrentPopup();
        }
        if (!confere) ImGui::EndDisabled();
        ImGui::SameLine();
        if (pedido_ && ImGui::Button("cancelar", ImVec2(120, 0))) {
            relatar("desfazer cancelado: nada foi gravado", false);
            pedido_.reset();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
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
