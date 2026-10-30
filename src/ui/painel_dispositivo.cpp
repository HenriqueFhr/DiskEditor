// ---------------------------------------------------------------------------
// src/ui/painel_dispositivo.cpp  -  CAMADA 4: painel da camada 1
//
// Escolha do alvo, geometria, e a montagem de uma particao. E a primeira tela
// que o usuario ve, e e onde dois fatos da ementa aparecem de cara:
//
//  * enumerar discos e consultar geometria NAO e privilegiado; ler os setores
//    deles e. A fronteira entre modo usuario e modo nucleo nao esta no
//    dispositivo, esta na OPERACAO;
//  * o disco que contem o volume de boot e marcado e jamais tem a escrita
//    liberada.
//
// Sobre <windows.h> aqui: e usado apenas para o dialogo de escolha de arquivo,
// de onde sai um CAMINHO que e entregue a camada 1. Nenhum byte do alvo e lido
// fora de `Dispositivo` - e o que a regra 1 da arquitetura exige.
// ---------------------------------------------------------------------------
#include "imgui.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commdlg.h>

#include <cstdio>
#include <exception>
#include <string>

#include "disco/ui/painel.hpp"

namespace disco::ui {
namespace {

/// Converte o caminho do dialogo (UTF-16) para UTF-8.
[[nodiscard]] std::string paraUtf8(const wchar_t* largo) {
    if (largo == nullptr || largo[0] == L'\0') return {};
    const int bytes =
        ::WideCharToMultiByte(CP_UTF8, 0, largo, -1, nullptr, 0, nullptr, nullptr);
    if (bytes <= 1) return {};
    std::string s(static_cast<std::size_t>(bytes - 1), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, largo, -1, s.data(), bytes, nullptr, nullptr);
    return s;
}

/// Dialogo nativo de escolha de arquivo. Devolve vazio se o usuario cancelar.
[[nodiscard]] std::string escolherArquivo() {
    wchar_t arquivo[MAX_PATH] = L"";
    OPENFILENAMEW of{};
    of.lStructSize = sizeof of;
    of.lpstrFile = arquivo;
    of.nMaxFile = MAX_PATH;
    of.lpstrFilter =
        L"Imagens de disco (*.img;*.dd;*.vhd;*.raw)\0*.img;*.dd;*.vhd;*.raw\0"
        L"Todos os arquivos\0*.*\0";
    of.lpstrTitle = L"Escolher imagem de disco";
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (::GetOpenFileNameW(&of) == FALSE) return {};
    return paraUtf8(arquivo);
}

class PainelDeDispositivo final : public Painel {
public:
    [[nodiscard]] const char* titulo() const override { return "Dispositivo"; }
    [[nodiscard]] GrupoDePainel grupo() const override {
        return GrupoDePainel::Dispositivo;
    }
    [[nodiscard]] bool visivelPorPadrao() const override { return true; }

    void desenhar(Sessao& sessao) override {
        desenharDiscosDoSistema(sessao);
        ImGui::Spacing();
        desenharAberturaDeImagem(sessao);
        ImGui::Spacing();
        ImGui::Separator();
        desenharGeometria(sessao);
        desenharParticoes(sessao);
    }

private:
    bool permitirEscrita_{false};
    char caminhoDigitado_[512]{};

    void desenharDiscosDoSistema(Sessao& sessao) {
        ImGui::SeparatorText("Discos fisicos do computador");

        const bool elevado = processoElevado();
        if (!elevado) {
            ImGui::TextColored(
                ImVec4(0.95f, 0.70f, 0.30f, 1.0f),
                "Sem privilegio de administrador: a leitura de setores sera negada.");
            ImGui::TextWrapped(
                "Enumerar os discos e consultar a geometria nao sao operacoes "
                "privilegiadas, e por isso a lista abaixo funciona. Ler os bytes "
                "deles e privilegiado - a fronteira entre modo usuario e modo "
                "nucleo esta na operacao, nao no dispositivo.");
        }

        const auto discos = sessao.discosDoSistema();
        if (discos.empty()) {
            ImGui::TextDisabled("nenhum disco fisico encontrado");
            return;
        }

        constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_Borders |
                                           ImGuiTableFlags_RowBg |
                                           ImGuiTableFlags_SizingStretchProp;
        if (ImGui::BeginTable("discos", 6, kFlags)) {
            ImGui::TableSetupColumn("dispositivo");
            ImGui::TableSetupColumn("modelo");
            ImGui::TableSetupColumn("tamanho");
            ImGui::TableSetupColumn("setor log./fis.");
            ImGui::TableSetupColumn("observacao");
            ImGui::TableSetupColumn("");
            ImGui::TableHeadersRow();

            for (const auto& d : discos) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(d.caminho.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(d.modelo.empty() ? "(sem identificacao)"
                                                        : d.modelo.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(tamanhoLegivel(d.tamanhoEmBytes).c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%zu / %zu", d.bytesPorSetorLogico, d.bytesPorSetorFisico);
                ImGui::TableNextColumn();
                if (d.ehDiscoDoSistema) {
                    ImGui::TextColored(ImVec4(0.95f, 0.70f, 0.30f, 1.0f),
                                       "disco do sistema - somente leitura");
                } else if (d.removivel) {
                    ImGui::TextDisabled("removivel");
                }
                ImGui::TableNextColumn();
                ImGui::PushID(d.caminho.c_str());
                if (ImGui::SmallButton("abrir")) {
                    executar(sessao, [&] {
                        sessao.abrirDiscoFisico(d.caminho,
                                                permitirEscrita_ && !d.ehDiscoDoSistema);
                    });
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }

    void desenharAberturaDeImagem(Sessao& sessao) {
        ImGui::SeparatorText("Imagem de disco");
        ImGui::SetNextItemWidth(420.0f);
        ImGui::InputTextWithHint("##caminho", "caminho de uma imagem .img / .vhd",
                                 caminhoDigitado_, sizeof caminhoDigitado_);
        ImGui::SameLine();
        if (ImGui::Button("procurar...")) {
            const std::string escolhido = escolherArquivo();
            if (!escolhido.empty()) {
                std::snprintf(caminhoDigitado_, sizeof caminhoDigitado_, "%s",
                              escolhido.c_str());
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("abrir") && caminhoDigitado_[0] != '\0') {
            executar(sessao,
                     [&] { sessao.abrirImagem(caminhoDigitado_, permitirEscrita_); });
        }

        ImGui::Checkbox("liberar escrita", &permitirEscrita_);
        ImGui::SameLine();
        ImGui::TextDisabled("(?)");
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(
                "Somente leitura e o padrao. Com a escrita liberada, toda\n"
                "gravacao ainda passa pelo registro de desfazer, que guarda o\n"
                "conteudo anterior e recusa escrita nas estruturas vitais\n"
                "(tabela de particoes, FAT, MFT, $Bitmap, setor de boot).\n\n"
                "O disco do sistema nunca tem a escrita liberada.");
            ImGui::EndTooltip();
        }
    }

    void desenharGeometria(Sessao& sessao) {
        const auto info = sessao.infoDoAlvo();
        if (!info) {
            ImGui::TextDisabled("nenhum alvo aberto");
            return;
        }

        ImGui::SeparatorText("Alvo aberto");
        campo("descricao", "%s", info->descricao.c_str());
        campo("caminho", "%s", info->caminho.c_str());
        campo("tamanho", "%s (%llu bytes)", tamanhoLegivel(info->tamanhoEmBytes()).c_str(),
              static_cast<unsigned long long>(info->tamanhoEmBytes()));
        campo("total de setores", "%llu  (LBA 0 a %llu)",
              static_cast<unsigned long long>(info->totalDeSetores),
              static_cast<unsigned long long>(info->totalDeSetores - 1));
        campo("setor logico", "%zu bytes", info->bytesPorSetorLogico);
        campo("setor fisico", "%zu bytes", info->bytesPorSetorFisico);
        campo("modo", "%s", info->somenteLeitura ? "somente leitura" : "ESCRITA LIBERADA");

        if (info->bytesPorSetorFisico > info->bytesPorSetorLogico) {
            ImGui::Spacing();
            ImGui::TextWrapped(
                "O setor fisico e %zux maior que o logico. O disco emula setores "
                "de %zu bytes, mas le e grava em blocos de %zu. Uma escrita de um "
                "setor logico obriga o controlador a ler o bloco fisico inteiro, "
                "alterar %zu bytes e regravar o bloco - o mesmo fenomeno de "
                "leitura-modificacao-escrita que a camada 1 faz em software para "
                "atender a um pedido desalinhado.",
                info->bytesPorSetorFisico / info->bytesPorSetorLogico,
                info->bytesPorSetorLogico, info->bytesPorSetorFisico,
                info->bytesPorSetorLogico);
        }

        if (ImGui::Button("fechar alvo")) sessao.fechar();
    }

    void desenharParticoes(Sessao& sessao) {
        const auto tabela = sessao.tabelaDeParticoes();
        if (!tabela) return;

        ImGui::SeparatorText("Montar uma particao");
        ImGui::Text("particionamento: %s", nomeDoFormato(tabela->formato));

        const int montada = sessao.particaoMontada();
        constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_Borders |
                                           ImGuiTableFlags_RowBg |
                                           ImGuiTableFlags_SizingStretchProp;
        if (ImGui::BeginTable("particoes-montar", 6, kFlags)) {
            ImGui::TableSetupColumn("n");
            ImGui::TableSetupColumn("inicio (LBA)");
            ImGui::TableSetupColumn("tamanho");
            ImGui::TableSetupColumn("tipo");
            ImGui::TableSetupColumn("sist. arq.");
            ImGui::TableSetupColumn("");
            ImGui::TableHeadersRow();

            const auto info = sessao.infoDoAlvo();
            const std::size_t bps = info ? info->bytesPorSetorLogico : 512;

            for (const auto& p : tabela->particoes) {
                ImGui::TableNextRow();
                if (p.numero == montada) {
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0,
                                           ImGui::GetColorU32(ImVec4(0.18f, 0.30f, 0.20f, 1.0f)));
                }
                ImGui::TableNextColumn();
                ImGui::Text("%d", p.numero);
                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(p.primeiroSetor));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(tamanhoLegivel(p.tamanhoEmBytes(bps)).c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(p.tipoLegivel.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(nomeDoPalpite(p.palpite));
                ImGui::TableNextColumn();
                ImGui::PushID(p.numero);
                if (ImGui::SmallButton(p.numero == montada ? "montada" : "montar")) {
                    executar(sessao, [&] { sessao.montarParticao(p.numero); });
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }

        if (tabela->particoes.empty()) {
            ImGui::TextDisabled("nenhuma particao - o alvo pode ser um volume solto");
            if (ImGui::Button("montar o alvo inteiro como um volume")) {
                executar(sessao, [&] { sessao.montarParticao(0); });
            }
        }
    }

    // -- auxiliares --------------------------------------------------------

    /// Rotulo alinhado seguido do valor, o formato usado em todos os paineis.
    template <typename... Args>
    static void campo(const char* rotulo, const char* formato, Args... args) {
        ImGui::Text("%-22s", rotulo);
        ImGui::SameLine(190.0f);
        ImGui::Text(formato, args...);
    }

    /// Executa uma acao que pode lancar, levando o erro para a barra de estado
    /// em vez de derrubar o programa. Abrir e montar leem o disco, mas sao
    /// leituras pequenas e disparadas por clique - nao cabe tarefa de fundo
    /// aqui. O trabalho longo (varredura, mapa, busca) e que vai para o
    /// gerenciador de tarefas.
    template <typename F>
    static void executar(Sessao& sessao, F&& acao) {
        try {
            acao();
        } catch (const std::exception& e) {
            sessao.relatarErro(e.what());
        }
    }
};

const RegistraPainel<PainelDeDispositivo> registro;

}  // namespace
}  // namespace disco::ui
