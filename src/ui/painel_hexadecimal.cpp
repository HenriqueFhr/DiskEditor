// ---------------------------------------------------------------------------
// src/ui/painel_hexadecimal.cpp  -  CAMADA 4: o editor hexadecimal
//
// A visao crua do disco, e o unico painel que ESCREVE.
//
// Sobre leitura durante o desenho: o painel le os setores da janela visivel
// quando o LBA em foco muda - nao a cada quadro. Sao poucos kilobytes,
// alinhados ao setor e normalmente servidos pelo cache. O que a regra 5 da
// arquitetura proibe e trabalho LONGO e ilimitado no desenho (varredura da
// tabela de arquivos, mapa de ocupacao, busca no disco inteiro); esse vai para
// o gerenciador de tarefas. Uma leitura limitada e sob demanda, nao.
//
// Sobre a edicao pelo teclado (desde 02/12/2026, pedido depois da
// apresentacao): com um byte selecionado e a grade em foco,
//   * na coluna HEX, digitar dois digitos hexadecimais troca o byte;
//   * na coluna de TEXTO (clique numa letra), digitar a letra troca o byte
//     pelo codigo ASCII dela - nao e preciso saber a tabela de cabeca;
//   * Tab / seta direita vao ao proximo byte, Shift+Tab / seta esquerda ao
//     anterior, setas para cima e para baixo pulam uma linha, Esc solta.
// O campo "novo valor (texto)" escreve uma palavra inteira a partir do byte
// selecionado.
//
// Sobre a edicao: os bytes alterados ficam num buffer local e so vao ao disco
// quando o usuario confirma. A gravacao e de setores inteiros, por
// leitura-modificacao-escrita, e passa pelo registro de desfazer - que guarda o
// conteudo anterior e recusa faixa vital. Nada disto e decidido aqui: a camada
// 1 e que impoe, e este painel apenas mostra o resultado.
// ---------------------------------------------------------------------------
#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <map>
#include <string>
#include <vector>

#include "disco/ui/painel.hpp"

namespace disco::ui {
namespace {

constexpr std::size_t kBytesPorLinha = 16;
constexpr int kSetoresVisiveis = 4;

class PainelHexadecimal final : public Painel {
public:
    [[nodiscard]] const char* titulo() const override { return "Hexadecimal"; }
    [[nodiscard]] GrupoDePainel grupo() const override {
        return GrupoDePainel::Hexadecimal;
    }
    [[nodiscard]] bool visivelPorPadrao() const override { return true; }
    [[nodiscard]] bool disponivel(const Sessao& sessao) const override {
        return sessao.abertoAlgumAlvo();
    }

    void desenhar(Sessao& sessao) override {
        const auto info = sessao.infoDoAlvo();
        if (!info) {
            ImGui::TextDisabled("nenhum alvo aberto");
            return;
        }
        bps_ = info->bytesPorSetorLogico;

        desenharBarraDeNavegacao(sessao, *info);
        garantirCarregado(sessao);

        ImGui::Separator();
        desenharGrade(sessao, !info->somenteLeitura);
        ImGui::Separator();
        desenharRodape(sessao);
    }

private:
    /// Em qual coluna o usuario esta editando: digitos hex ou letras.
    enum class Coluna { Hex, Texto };
    Coluna coluna_{Coluna::Hex};
    /// Primeiro digito hexadecimal ja digitado (-1: nenhum). O byte so muda
    /// no segundo digito, como num editor hexadecimal comum.
    int nibble_{-1};
    /// Pede para a grade rolar ate o byte selecionado (movimento pelo teclado).
    bool rolar_{false};
    char entradaTexto_[128]{};

    std::size_t bps_{512};
    Lba lbaCarregado_{0};
    bool carregado_{false};
    std::vector<std::byte> bytes_;

    /// Deslocamento -> novo valor. So os bytes realmente alterados.
    std::map<std::size_t, std::byte> alteracoes_;

    int lbaDigitado_{0};
    std::size_t selecionado_{0};
    bool temSelecao_{false};
    char entradaHex_[3]{};
    bool pedindoConfirmacao_{false};
    /// Por que a ultima gravacao foi recusada. Mostrado DENTRO do painel: na
    /// barra de estado a mensagem ficava cortada na borda da janela, e o byte
    /// alterado continuava na tela - parecia que tinha gravado.
    std::string recusaDaGravacao_;

    // -----------------------------------------------------------------------
    void desenharBarraDeNavegacao(Sessao& sessao, const InfoDispositivo& info) {
        const Lba foco = sessao.setorEmFoco();

        ImGui::Text("setor");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(140.0f);
        lbaDigitado_ = static_cast<int>(foco);
        if (ImGui::InputInt("##lba", &lbaDigitado_, 1, kSetoresVisiveis,
                            ImGuiInputTextFlags_EnterReturnsTrue)) {
            irPara(sessao, static_cast<Lba>(std::max(0, lbaDigitado_)), info);
        }

        ImGui::SameLine();
        if (ImGui::Button("<<")) irPara(sessao, recuar(foco, kSetoresVisiveis), info);
        ImGui::SameLine();
        if (ImGui::Button("<")) irPara(sessao, recuar(foco, 1), info);
        ImGui::SameLine();
        if (ImGui::Button(">")) irPara(sessao, foco + 1, info);
        ImGui::SameLine();
        if (ImGui::Button(">>")) irPara(sessao, foco + kSetoresVisiveis, info);

        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();
        if (ImGui::Button("inicio")) irPara(sessao, 0, info);
        ImGui::SameLine();
        if (ImGui::Button("fim")) {
            irPara(sessao, info.totalDeSetores - kSetoresVisiveis, info);
        }

        // Atalhos para as estruturas importantes do alvo: poupa decorar LBA.
        const auto tabela = sessao.tabelaDeParticoes();
        if (tabela) {
            ImGui::SameLine();
            ImGui::TextDisabled("|");
            ImGui::SameLine();
            if (ImGui::Button("MBR")) irPara(sessao, 0, info);
            if (tabela->gpt) {
                ImGui::SameLine();
                if (ImGui::Button("GPT")) irPara(sessao, 1, info);
            }
            for (const auto& p : tabela->particoes) {
                ImGui::SameLine();
                char rotulo[24];
                std::snprintf(rotulo, sizeof rotulo, "p%d", p.numero);
                if (ImGui::Button(rotulo)) irPara(sessao, p.primeiroSetor, info);
                if (ImGui::BeginItemTooltip()) {
                    ImGui::Text("setor de boot da particao %d (LBA %llu)", p.numero,
                                static_cast<unsigned long long>(p.primeiroSetor));
                    ImGui::EndTooltip();
                }
            }
        }

        ImGui::Text("offset em bytes: %llu   |   %s",
                    static_cast<unsigned long long>(foco * bps_),
                    info.somenteLeitura ? "somente leitura" : "escrita liberada");
    }

    static Lba recuar(Lba de, Lba quanto) { return de >= quanto ? de - quanto : 0; }

    void irPara(Sessao& sessao, Lba lba, const InfoDispositivo& info) {
        if (info.totalDeSetores == 0) return;
        const Lba maximo = info.totalDeSetores - 1;
        sessao.irParaSetor(std::min(lba, maximo));
        temSelecao_ = false;
    }

    // -----------------------------------------------------------------------
    /// Le os setores da janela visivel, e **somente** quando o foco muda.
    void garantirCarregado(Sessao& sessao) {
        const Lba foco = sessao.setorEmFoco();
        if (carregado_ && foco == lbaCarregado_) return;

        // Mudar de setor descarta edicoes nao gravadas: avisar e perder e pior
        // do que nao deixar mudar, mas pior ainda seria gravar sem o usuario
        // pedir. Entao avisamos no rodape enquanto houver alteracao pendente.
        if (!alteracoes_.empty() && foco != lbaCarregado_) {
            alteracoes_.clear();
        }

        auto trava = sessao.trava();
        Dispositivo* dispositivo = sessao.dispositivo();
        if (dispositivo == nullptr) return;

        const auto total = dispositivo->totalDeSetores();
        const auto quantidade = static_cast<std::size_t>(
            std::min<std::uint64_t>(kSetoresVisiveis, total > foco ? total - foco : 0));
        if (quantidade == 0) return;

        try {
            // Prioridade Interativa: o usuario esta esperando na tela, e o
            // escalonador deve atender antes de qualquer varredura de fundo.
            bytes_ = dispositivo->ler(foco, quantidade, Prioridade::Interativa);
            lbaCarregado_ = foco;
            carregado_ = true;
        } catch (const std::exception& e) {
            trava.unlock();
            sessao.relatarErro(e.what());
            bytes_.clear();
            carregado_ = false;
        }
    }

    // -----------------------------------------------------------------------
    void desenharGrade(Sessao& sessao, bool podeEscrever) {
        if (bytes_.empty()) {
            ImGui::TextDisabled("sem dados - setor ilegivel ou fora do alvo");
            return;
        }

        const auto entrada = sessao.entradaSelecionada();
        const std::uint64_t offsetBase = lbaCarregado_ * bps_;

        // NoNavInputs: as setas e o Tab desta grade sao do editor (proximo
        // byte), e nao da navegacao de foco entre widgets da interface.
        if (ImGui::BeginChild("grade", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() * 5),
                              ImGuiChildFlags_None, ImGuiWindowFlags_NoNavInputs)) {
            if (ImGui::IsWindowFocused() && !ImGui::GetIO().WantTextInput) {
                tratarTeclado(podeEscrever);
            }
            for (std::size_t linha = 0; linha * kBytesPorLinha < bytes_.size(); ++linha) {
                const std::size_t inicio = linha * kBytesPorLinha;

                // Marca o limite de setor: e a unidade real de transferencia,
                // e ver onde ela cai ajuda a entender o alinhamento.
                if (inicio % bps_ == 0) {
                    if (linha > 0) ImGui::Separator();
                    ImGui::TextColored(ImVec4(0.55f, 0.75f, 0.95f, 1.0f),
                                       "setor %llu  (offset %llu)",
                                       static_cast<unsigned long long>(
                                           lbaCarregado_ + inicio / bps_),
                                       static_cast<unsigned long long>(offsetBase + inicio));
                }

                ImGui::Text("%010llX ", static_cast<unsigned long long>(offsetBase + inicio));

                for (std::size_t i = 0; i < kBytesPorLinha; ++i) {
                    const std::size_t pos = inicio + i;
                    ImGui::SameLine(0.0f, 0.0f);
                    if (i == kBytesPorLinha / 2) {
                        ImGui::Text("  ");
                        ImGui::SameLine(0.0f, 0.0f);
                    }
                    if (pos >= bytes_.size()) {
                        ImGui::Text("   ");
                        continue;
                    }
                    desenharByte(pos);
                }

                // Coluna de texto. Clicar numa letra seleciona o byte para
                // edicao por LETRAS: digitar 'S' grava 0x53.
                ImGui::SameLine(0.0f, 0.0f);
                ImGui::Text("  |");
                for (std::size_t i = 0; i < kBytesPorLinha; ++i) {
                    const std::size_t pos = inicio + i;
                    if (pos >= bytes_.size()) break;
                    const auto v = valorEm(pos);
                    const char c[2] = {(v >= 0x20 && v < 0x7F) ? static_cast<char>(v) : '.', '\0'};
                    ImGui::SameLine(0.0f, 0.0f);
                    if (temSelecao_ && pos == selecionado_) {
                        const ImVec2 p = ImGui::GetCursorScreenPos();
                        const ImVec2 t = ImGui::CalcTextSize("W");
                        ImGui::GetWindowDrawList()->AddRectFilled(
                            p, ImVec2(p.x + t.x, p.y + t.y),
                            ImGui::GetColorU32(coluna_ == Coluna::Texto
                                                   ? ImVec4(0.25f, 0.45f, 0.70f, 1.0f)
                                                   : ImVec4(0.25f, 0.30f, 0.40f, 1.0f)));
                    }
                    if (alteracoes_.count(pos) != 0) {
                        ImGui::TextColored(ImVec4(0.98f, 0.75f, 0.30f, 1.0f), "%s", c);
                    } else {
                        ImGui::TextUnformatted(c);
                    }
                    if (ImGui::IsItemClicked()) selecionar(pos, Coluna::Texto);
                }
                ImGui::SameLine(0.0f, 0.0f);
                ImGui::Text("|");
            }
        }
        ImGui::EndChild();
        (void)entrada;
    }

    [[nodiscard]] unsigned valorEm(std::size_t pos) const {
        const auto it = alteracoes_.find(pos);
        const std::byte b = (it != alteracoes_.end()) ? it->second : bytes_[pos];
        return std::to_integer<unsigned>(b);
    }

    void desenharByte(std::size_t pos) {
        const bool alterado = alteracoes_.count(pos) != 0;
        const bool selecionado = temSelecao_ && pos == selecionado_;

        if (alterado) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.98f, 0.75f, 0.30f, 1.0f));
        } else if (valorEm(pos) == 0) {
            // Zero em cinza: num setor quase vazio, destacar o que NAO e zero
            // e o que faz a estrutura aparecer.
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.45f, 0.48f, 1.0f));
        } else {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_Text));
        }

        char rotulo[24];
        if (selecionado && nibble_ >= 0) {
            // Meio byte digitado: mostra o primeiro digito e espera o segundo.
            std::snprintf(rotulo, sizeof rotulo, "%X_##b%zu", static_cast<unsigned>(nibble_), pos);
        } else {
            std::snprintf(rotulo, sizeof rotulo, "%02X##b%zu", valorEm(pos), pos);
        }
        if (selecionado) {
            ImGui::PushStyleColor(ImGuiCol_Button, coluna_ == Coluna::Hex
                                                       ? ImVec4(0.25f, 0.45f, 0.70f, 1.0f)
                                                       : ImVec4(0.25f, 0.30f, 0.40f, 1.0f));
            if (rolar_) {
                ImGui::SetScrollHereY(0.5f);
                rolar_ = false;
            }
        } else {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        }
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(1.0f, 0.0f));
        if (ImGui::SmallButton(rotulo)) selecionar(pos, Coluna::Hex);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::Text(" ");
    }

    // -----------------------------------------------------------------------
    void desenharRodape(Sessao& sessao) {
        const auto info = sessao.infoDoAlvo();
        if (!info) return;

        if (temSelecao_ && selecionado_ < bytes_.size()) {
            const std::uint64_t offset = lbaCarregado_ * bps_ + selecionado_;
            const unsigned v = valorEm(selecionado_);
            ImGui::Text("byte %llu  (setor %llu, offset %zu no setor)  =  "
                        "%02X  |  %u  |  %d  |  %c",
                        static_cast<unsigned long long>(offset),
                        static_cast<unsigned long long>(lbaCarregado_ + selecionado_ / bps_),
                        selecionado_ % bps_, v, v, static_cast<int>(static_cast<signed char>(v)),
                        (v >= 0x20 && v < 0x7F) ? static_cast<char>(v) : '.');

            if (!info->somenteLeitura) {
                ImGui::SetNextItemWidth(60.0f);
                if (ImGui::InputText("novo valor (hex)", entradaHex_, sizeof entradaHex_,
                                     ImGuiInputTextFlags_CharsHexadecimal |
                                         ImGuiInputTextFlags_EnterReturnsTrue)) {
                    aplicarEdicao();
                }
                ImGui::SameLine();
                if (ImGui::Button("alterar")) aplicarEdicao();
                ImGui::SameLine();
                ImGui::TextDisabled("|");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(220.0f);
                if (ImGui::InputText("novo valor (texto)", entradaTexto_, sizeof entradaTexto_,
                                     ImGuiInputTextFlags_EnterReturnsTrue)) {
                    escreverTexto();
                }
                ImGui::SameLine();
                if (ImGui::Button("escrever texto")) escreverTexto();
                if (ImGui::BeginItemTooltip()) {
                    ImGui::TextUnformatted(
                        "Escreve o texto a partir do byte selecionado, um byte por\n"
                        "letra (o codigo ASCII de cada uma). Fica pendente, como\n"
                        "qualquer alteracao, ate 'gravar no disco'.");
                    ImGui::EndTooltip();
                }
            }
            ImGui::TextDisabled(
                info->somenteLeitura
                    ? "Tab/setas: proximo byte  |  Esc: soltar  |  somente leitura"
                    : (coluna_ == Coluna::Hex
                           ? "coluna HEX: digite 2 digitos (ex.: 4 1 = 'A')  |  Tab/setas: "
                             "proximo byte  |  clique numa letra para editar por TEXTO"
                           : "coluna TEXTO: digite as letras  |  Tab/setas: proximo byte  |  "
                             "clique num byte hex para editar em HEX"));
        } else {
            ImGui::TextDisabled("clique num byte (ou numa letra da coluna de texto) para"
                                " inspecionar e, com a escrita liberada, alterar");
        }

        if (!recusaDaGravacao_.empty()) {
            ImGui::Separator();
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.40f, 1.0f),
                               "GRAVACAO RECUSADA - nada foi escrito no disco: %s",
                               recusaDaGravacao_.c_str());
            ImGui::PopTextWrapPos();
        }

        if (alteracoes_.empty()) return;

        ImGui::Separator();
        ImGui::TextColored(ImVec4(0.98f, 0.75f, 0.30f, 1.0f),
                           "%zu byte(s) alterado(s) e NAO gravado(s)", alteracoes_.size());
        ImGui::SameLine();
        if (ImGui::Button("descartar")) {
            alteracoes_.clear();
            recusaDaGravacao_.clear();
        }
        ImGui::SameLine();
        if (ImGui::Button("gravar no disco")) pedindoConfirmacao_ = true;

        if (pedindoConfirmacao_) desenharConfirmacao(sessao);
    }

    void selecionar(std::size_t pos, Coluna coluna) {
        if (pos >= bytes_.size()) return;
        selecionado_ = pos;
        temSelecao_ = true;
        coluna_ = coluna;
        nibble_ = -1;
        std::snprintf(entradaHex_, sizeof entradaHex_, "%02X", valorEm(pos));
    }

    /// Troca o byte na memoria (pendente ate "gravar no disco"). Voltar ao
    /// valor original desfaz a pendencia.
    void definir(std::size_t pos, std::byte valor) {
        if (pos >= bytes_.size()) return;
        if (valor == bytes_[pos]) {
            alteracoes_.erase(pos);
        } else {
            alteracoes_[pos] = valor;
        }
    }

    /// Move a selecao, sem sair da janela carregada (trocar de setor
    /// descartaria as alteracoes pendentes).
    void mover(long long delta) {
        if (!temSelecao_ || bytes_.empty()) return;
        const long long ultimo = static_cast<long long>(bytes_.size()) - 1;
        const long long novo =
            std::clamp(static_cast<long long>(selecionado_) + delta, 0LL, ultimo);
        selecionar(static_cast<std::size_t>(novo), coluna_);
        rolar_ = true;
    }

    static int digitoHex(unsigned c) {
        if (c >= '0' && c <= '9') return static_cast<int>(c - '0');
        if (c >= 'a' && c <= 'f') return static_cast<int>(c - 'a' + 10);
        if (c >= 'A' && c <= 'F') return static_cast<int>(c - 'A' + 10);
        return -1;
    }

    void tratarTeclado(bool podeEscrever) {
        if (!temSelecao_ || bytes_.empty()) return;
        const ImGuiIO& io = ImGui::GetIO();

        if (ImGui::IsKeyPressed(ImGuiKey_Tab)) mover(io.KeyShift ? -1 : 1);
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) mover(1);
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) mover(-1);
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) mover(static_cast<long long>(kBytesPorLinha));
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) mover(-static_cast<long long>(kBytesPorLinha));
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            temSelecao_ = false;
            nibble_ = -1;
            return;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Backspace)) {
            if (nibble_ >= 0) {
                nibble_ = -1;   // desiste do digito pela metade
            } else {
                mover(-1);
            }
        }
        if (!podeEscrever) return;

        for (const ImWchar ch : io.InputQueueCharacters) {
            const auto c = static_cast<unsigned>(ch);
            if (coluna_ == Coluna::Texto) {
                if (c < 0x20 || c >= 0x7F) continue;   // so ASCII imprimivel
                definir(selecionado_, static_cast<std::byte>(c));
                mover(1);
            } else {
                const int d = digitoHex(c);
                if (d < 0) continue;
                if (nibble_ < 0) {
                    nibble_ = d;
                } else {
                    definir(selecionado_, static_cast<std::byte>((nibble_ << 4) | d));
                    nibble_ = -1;
                    mover(1);
                }
            }
        }
    }

    void escreverTexto() {
        if (!temSelecao_) return;
        std::size_t pos = selecionado_;
        for (const char* p = entradaTexto_; *p != '\0' && pos < bytes_.size(); ++p, ++pos) {
            definir(pos, static_cast<std::byte>(static_cast<unsigned char>(*p)));
        }
        selecionar(std::min(pos, bytes_.size() - 1), Coluna::Texto);
        rolar_ = true;
    }

    void aplicarEdicao() {
        unsigned novo = 0;
        if (std::sscanf(entradaHex_, "%x", &novo) != 1) return;
        if (!temSelecao_ || selecionado_ >= bytes_.size()) return;
        definir(selecionado_, static_cast<std::byte>(novo & 0xFFu));
    }

    void desenharConfirmacao(Sessao& sessao) {
        ImGui::OpenPopup("confirmar gravacao");
        if (!ImGui::BeginPopupModal("confirmar gravacao", nullptr,
                                    ImGuiWindowFlags_AlwaysAutoResize)) {
            return;
        }

        ImGui::TextWrapped(
            "A gravacao e de setores inteiros: os setores afetados serao lidos, "
            "os bytes abaixo alterados, e os setores regravados por inteiro. O "
            "conteudo anterior vai para o registro de desfazer antes da "
            "gravacao, e o setor e relido e comparado depois.");
        ImGui::Separator();

        ImGui::Text("%-14s %-10s %-10s %s", "offset", "antes", "depois", "setor");
        for (const auto& [pos, novo] : alteracoes_) {
            ImGui::Text("%-14llu %02X         %02X         %llu",
                        static_cast<unsigned long long>(lbaCarregado_ * bps_ + pos),
                        std::to_integer<unsigned>(bytes_[pos]),
                        std::to_integer<unsigned>(novo),
                        static_cast<unsigned long long>(lbaCarregado_ + pos / bps_));
        }

        ImGui::Separator();
        if (ImGui::Button("gravar", ImVec2(120, 0))) {
            gravar(sessao);
            pedindoConfirmacao_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("cancelar", ImVec2(120, 0))) {
            pedindoConfirmacao_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    void gravar(Sessao& sessao) {
        try {
            auto trava = sessao.trava();
            Dispositivo* dispositivo = sessao.dispositivo();
            if (dispositivo == nullptr) return;

            // Uma escrita por byte alterado seria mais simples, mas geraria uma
            // anotacao de desfazer por byte. Agrupando por setor, o registro
            // guarda o setor inteiro antes e depois, que e a unidade que faz
            // sentido desfazer.
            std::map<Lba, std::vector<std::pair<std::size_t, std::byte>>> porSetor;
            for (const auto& [pos, novo] : alteracoes_) {
                porSetor[lbaCarregado_ + pos / bps_].emplace_back(pos % bps_, novo);
            }

            for (const auto& [lba, mudancas] : porSetor) {
                auto setor = dispositivo->ler(lba, 1, Prioridade::Interativa);
                for (const auto& [offset, valor] : mudancas) setor[offset] = valor;
                dispositivo->escreverSetores(lba, 1, setor, Prioridade::Interativa);
            }
            dispositivo->sincronizar();

            alteracoes_.clear();
            recusaDaGravacao_.clear();
            carregado_ = false;   // forca a releitura, para mostrar o disco real
        } catch (const std::exception& e) {
            recusaDaGravacao_ = e.what();
            sessao.relatarErro(e.what());
        }
    }
};

const RegistraPainel<PainelHexadecimal> registro;

}  // namespace
}  // namespace disco::ui
