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
        desenharGrade(sessao);
        ImGui::Separator();
        desenharRodape(sessao);
    }

private:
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
    void desenharGrade(Sessao& sessao) {
        if (bytes_.empty()) {
            ImGui::TextDisabled("sem dados - setor ilegivel ou fora do alvo");
            return;
        }

        const auto entrada = sessao.entradaSelecionada();
        const std::uint64_t offsetBase = lbaCarregado_ * bps_;

        if (ImGui::BeginChild("grade", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() * 4))) {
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

                // Coluna de texto.
                ImGui::SameLine(0.0f, 0.0f);
                ImGui::Text("  |");
                for (std::size_t i = 0; i < kBytesPorLinha; ++i) {
                    const std::size_t pos = inicio + i;
                    if (pos >= bytes_.size()) break;
                    const auto v = valorEm(pos);
                    const char c = (v >= 0x20 && v < 0x7F) ? static_cast<char>(v) : '.';
                    ImGui::SameLine(0.0f, 0.0f);
                    if (alteracoes_.count(pos) != 0) {
                        ImGui::TextColored(ImVec4(0.98f, 0.75f, 0.30f, 1.0f), "%c", c);
                    } else {
                        ImGui::Text("%c", c);
                    }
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
        std::snprintf(rotulo, sizeof rotulo, "%02X##b%zu", valorEm(pos), pos);
        if (selecionado) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.25f, 0.45f, 0.70f, 1.0f));
        } else {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        }
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(1.0f, 0.0f));
        if (ImGui::SmallButton(rotulo)) {
            selecionado_ = pos;
            temSelecao_ = true;
            std::snprintf(entradaHex_, sizeof entradaHex_, "%02X", valorEm(pos));
        }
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
            }
        } else {
            ImGui::TextDisabled("clique num byte para inspecionar"
                                " (e, com a escrita liberada, alterar)");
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

    void aplicarEdicao() {
        unsigned novo = 0;
        if (std::sscanf(entradaHex_, "%x", &novo) != 1) return;
        if (!temSelecao_ || selecionado_ >= bytes_.size()) return;

        const auto valor = static_cast<std::byte>(novo & 0xFFu);
        if (valor == bytes_[selecionado_]) {
            alteracoes_.erase(selecionado_);   // voltou ao original
        } else {
            alteracoes_[selecionado_] = valor;
        }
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
