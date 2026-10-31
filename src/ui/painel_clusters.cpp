// ---------------------------------------------------------------------------
// src/ui/painel_clusters.cpp  -  CAMADA 4: painel da camada 3
//
// Onde, no disco, esta o arquivo selecionado.
//
// A tabela tem tres colunas porque sao tres enderecos diferentes da mesma
// coisa, e confundi-los e o erro classico da unidade de gerencia de memoria:
//
//      CLUSTER         endereco LOGICO, dentro do volume
//      LBA             endereco FISICO, dentro do disco
//      offset no arq.  endereco LOGICO, dentro do arquivo
//
// A conversao cluster -> LBA e a conta do relocador da MMU:
//      LBA = primeiroSetorDeDados + (cluster - primeiroClusterDeDados) * setoresPorCluster
//
// A lista de faixas tambem responde a pergunta de ALOCACAO dos slides sem uma
// palavra de teoria: uma faixa so e alocacao contigua; muitas faixas curtas e
// a mesma alocacao encadeada depois da fragmentacao; e a propria lista,
// guardada fora do arquivo, e alocacao indexada.
//
// Sobre a regra 5 da arquitetura: `faixasDe` percorre a cadeia de UM arquivo -
// custo proporcional ao arquivo, nao ao disco - e e chamada apenas quando a
// selecao muda, nunca a cada quadro.
// ---------------------------------------------------------------------------
#include "imgui.h"

#include <cstdio>
#include <exception>
#include <string>
#include <vector>

#include "disco/ui/painel.hpp"

namespace disco::ui {
namespace {

constexpr ImVec4 kCorAviso(0.95f, 0.70f, 0.30f, 1.0f);
constexpr ImVec4 kCorDestaque(0.55f, 0.75f, 0.95f, 1.0f);
constexpr ImVec4 kCorEsparsa(0.70f, 0.70f, 0.85f, 1.0f);

constexpr ImGuiTableFlags kFlagsDeTabela =
    ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
    ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY;

class PainelDeClusters final : public Painel {
public:
    [[nodiscard]] const char* titulo() const override { return "Clusters do arquivo"; }
    [[nodiscard]] GrupoDePainel grupo() const override { return GrupoDePainel::Arquivos; }
    [[nodiscard]] bool visivelPorPadrao() const override { return true; }
    [[nodiscard]] bool disponivel(const Sessao& sessao) const override {
        return sessao.abertoAlgumAlvo();
    }

    void desenhar(Sessao& sessao) override {
        const auto info = sessao.infoDoVolume();
        if (!info) {
            ImGui::TextDisabled("nenhum volume montado");
            return;
        }

        const auto entrada = sessao.entradaSelecionada();
        if (!entrada) {
            ImGui::TextDisabled("nenhuma entrada selecionada - escolha um arquivo"
                                " no painel Navegacao");
            return;
        }

        garantirCalculado(sessao, *entrada);
        desenharResumo(*entrada, *info);
        desenharTabela(sessao, *info);
        desenharSlack(*entrada, *info);
    }

private:
    /// Identidade do que esta calculado, para nao recalcular a cada quadro.
    std::uint64_t idCalculado_{0};
    std::string caminhoCalculado_;
    bool calculado_{false};
    std::vector<FaixaDeClusters> faixas_;
    std::vector<Lba> lbasDoInicioDaFaixa_;
    std::size_t fragmentos_{0};

    void garantirCalculado(Sessao& sessao, const EntradaDeDiretorio& entrada) {
        if (calculado_ && entrada.idInterno == idCalculado_ &&
            entrada.caminho == caminhoCalculado_) {
            return;
        }

        faixas_.clear();
        lbasDoInicioDaFaixa_.clear();
        fragmentos_ = 0;
        calculado_ = false;

        try {
            auto trava = sessao.trava();
            SistemaDeArquivos* volume = sessao.volume();
            if (volume == nullptr) return;
            faixas_ = volume->faixasDe(entrada);
            fragmentos_ = volume->quantidadeDeFragmentos(entrada);
            // O LBA de cada faixa e guardado junto: `lbaDoCluster` e barata,
            // mas chama-la dentro do desenho exigiria segurar a trava do
            // volume a cada quadro, e o desenho nao deve bloquear tarefa.
            lbasDoInicioDaFaixa_.reserve(faixas_.size());
            for (const auto& f : faixas_) {
                lbasDoInicioDaFaixa_.push_back(
                    f.esparsa ? 0 : volume->lbaDoCluster(f.primeiroCluster));
            }
        } catch (const std::exception& e) {
            // Os dois vetores sao indexados em paralelo pelo desenho: uma
            // excecao no meio do preenchimento deixaria um menor que o outro,
            // e o desenho leria fora da faixa. Esvaziar os dois e a unica
            // saida segura.
            faixas_.clear();
            lbasDoInicioDaFaixa_.clear();
            sessao.relatarErro(std::string("faixas de ") + entrada.nome + ": " +
                               e.what());
        }

        idCalculado_ = entrada.idInterno;
        caminhoCalculado_ = entrada.caminho;
        calculado_ = true;
    }

    // -----------------------------------------------------------------------
    void desenharResumo(const EntradaDeDiretorio& entrada, const InfoVolume& info) {
        ImGui::SeparatorText(entrada.caminho.empty() ? entrada.nome.c_str()
                                                     : entrada.caminho.c_str());

        campo("tamanho", "%llu bytes (%s)",
              static_cast<unsigned long long>(entrada.tamanhoEmBytes),
              tamanhoLegivel(entrada.tamanhoEmBytes).c_str());
        campo("alocado", "%llu bytes (%s)",
              static_cast<unsigned long long>(entrada.tamanhoAlocadoEmBytes),
              tamanhoLegivel(entrada.tamanhoAlocadoEmBytes).c_str());
        campo("bytes por cluster", "%u (%s)", info.bytesPorCluster,
              tamanhoLegivel(info.bytesPorCluster).c_str());
        campo("esquema de alocacao", "%s", nomeDoEsquema(info.esquema));

        ImGui::Text("%-22s", "faixas / fragmentos");
        ImGui::SameLine(190.0f);
        if (fragmentos_ > 1) {
            ImGui::TextColored(kCorAviso, "%zu faixa(s), %zu fragmento(s) - arquivo"
                                          " FRAGMENTADO",
                               faixas_.size(), fragmentos_);
        } else {
            ImGui::Text("%zu faixa(s), %zu fragmento(s) - contiguo", faixas_.size(),
                        fragmentos_);
        }

        if (entrada.residente) {
            ImGui::TextWrapped(
                "Conteudo RESIDENTE: o arquivo e pequeno demais para valer um "
                "cluster proprio e cabe dentro do proprio registro da tabela de "
                "arquivos. Nao ha cluster de dados, e por isso a tabela abaixo "
                "pode vir vazia.");
        }

        ImGui::TextWrapped(
            "Traducao de endereco logico para fisico, a mesma conta do relocador "
            "da MMU: LBA = %llu + (cluster - %llu) x %u.",
            static_cast<unsigned long long>(info.primeiroSetorDeDados),
            static_cast<unsigned long long>(info.primeiroClusterDeDados),
            info.setoresPorCluster);
    }

    // -----------------------------------------------------------------------
    void desenharTabela(Sessao& sessao, const InfoVolume& info) {
        if (faixas_.empty()) {
            ImGui::TextDisabled("nenhuma faixa de clusters");
            return;
        }

        if (ImGui::BeginTable("faixas", 6, kFlagsDeTabela,
                              ImVec2(0.0f, -ImGui::GetFrameHeightWithSpacing() * 7))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("cluster (logico)");
            ImGui::TableSetupColumn("LBA (fisico)");
            ImGui::TableSetupColumn("offset no arquivo");
            ImGui::TableSetupColumn("clusters");
            ImGui::TableSetupColumn("bytes");
            ImGui::TableSetupColumn("observacao", ImGuiTableColumnFlags_WidthStretch,
                                    1.8f);
            ImGui::TableHeadersRow();

            for (std::size_t i = 0; i < faixas_.size(); ++i) {
                const auto& f = faixas_[i];
                const std::uint64_t bytes =
                    f.quantidadeDeClusters * static_cast<std::uint64_t>(info.bytesPorCluster);

                // Descontinuidade: a faixa nao comeca onde a anterior acabou.
                // Cada marca destas e um salto do cabecote na leitura
                // sequencial do arquivo.
                const bool descontinua =
                    i > 0 && !f.esparsa && !faixas_[i - 1].esparsa &&
                    f.primeiroCluster != faixas_[i - 1].ultimoCluster() + 1;

                ImGui::TableNextRow();
                if (descontinua) {
                    ImGui::TableSetBgColor(
                        ImGuiTableBgTarget_RowBg0,
                        ImGui::GetColorU32(ImVec4(0.32f, 0.26f, 0.14f, 1.0f)));
                } else if (f.esparsa) {
                    ImGui::TableSetBgColor(
                        ImGuiTableBgTarget_RowBg0,
                        ImGui::GetColorU32(ImVec4(0.20f, 0.20f, 0.28f, 1.0f)));
                }

                ImGui::TableNextColumn();
                ImGui::PushID(static_cast<int>(i));
                char rotulo[64];
                if (f.quantidadeDeClusters == 1) {
                    std::snprintf(rotulo, sizeof rotulo, "%llu",
                                  static_cast<unsigned long long>(f.primeiroCluster));
                } else {
                    std::snprintf(rotulo, sizeof rotulo, "%llu - %llu",
                                  static_cast<unsigned long long>(f.primeiroCluster),
                                  static_cast<unsigned long long>(f.ultimoCluster()));
                }
                if (ImGui::SmallButton(rotulo) && !f.esparsa) {
                    // A sessao traduz cluster -> LBA e soma a base da particao.
                    sessao.irParaCluster(f.primeiroCluster);
                }
                if (ImGui::BeginItemTooltip()) {
                    ImGui::TextUnformatted(
                        f.esparsa ? "faixa esparsa: nao ha cluster no disco"
                                  : "levar o editor hexadecimal a este cluster");
                    ImGui::EndTooltip();
                }
                ImGui::PopID();

                ImGui::TableNextColumn();
                if (f.esparsa) {
                    ImGui::TextColored(kCorEsparsa, "-");
                } else {
                    const Lba primeiro = lbasDoInicioDaFaixa_[i];
                    const std::uint64_t setores =
                        f.quantidadeDeClusters *
                        static_cast<std::uint64_t>(info.setoresPorCluster);
                    ImGui::Text("%llu - %llu",
                                static_cast<unsigned long long>(primeiro),
                                static_cast<unsigned long long>(primeiro + setores - 1));
                }

                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(f.offsetNoArquivo));
                ImGui::TableNextColumn();
                ImGui::Text("%llu",
                            static_cast<unsigned long long>(f.quantidadeDeClusters));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(tamanhoLegivel(bytes).c_str());

                ImGui::TableNextColumn();
                if (f.esparsa) {
                    ImGui::TextColored(kCorEsparsa,
                                       "faixa ESPARSA: buraco do arquivo, nao ocupa"
                                       " disco e le como zeros");
                } else if (descontinua) {
                    const auto anterior = faixas_[i - 1].ultimoCluster();
                    const long long salto =
                        static_cast<long long>(f.primeiroCluster) -
                        static_cast<long long>(anterior + 1);
                    ImGui::TextColored(kCorAviso,
                                       "DESCONTINUIDADE: salto de %lld cluster(s)"
                                       " no disco",
                                       salto);
                } else if (i == 0) {
                    ImGui::TextColored(kCorDestaque, "inicio do arquivo");
                } else {
                    ImGui::TextUnformatted("continua a faixa anterior");
                }
            }
            ImGui::EndTable();
        }
    }

    // -----------------------------------------------------------------------
    /// Fragmentacao interna: o que sobra do ultimo cluster, com a conta na
    /// tela. Um cluster nunca pertence a dois arquivos, e por isso esse espaco
    /// esta perdido mesmo estando vazio.
    static void desenharSlack(const EntradaDeDiretorio& entrada,
                              const InfoVolume& info) {
        ImGui::SeparatorText("Fragmentacao interna (slack space) do ultimo cluster");

        if (entrada.tamanhoAlocadoEmBytes == 0) {
            ImGui::TextDisabled("nada alocado: sem slack a calcular");
            return;
        }

        const std::uint64_t slack = entrada.slack();
        ImGui::Text("alocado - usado = %llu - %llu = %llu bytes (%s)",
                    static_cast<unsigned long long>(entrada.tamanhoAlocadoEmBytes),
                    static_cast<unsigned long long>(entrada.tamanhoEmBytes),
                    static_cast<unsigned long long>(slack),
                    tamanhoLegivel(slack).c_str());

        if (info.bytesPorCluster > 0) {
            const double fracao = static_cast<double>(slack) /
                                  static_cast<double>(info.bytesPorCluster);
            ImGui::Text("equivale a %.2f cluster(s) de %s", fracao,
                        tamanhoLegivel(info.bytesPorCluster).c_str());
            ImGui::ProgressBar(static_cast<float>(fracao > 1.0 ? 1.0 : fracao),
                               ImVec2(260.0f, 0.0f), "desperdicio do ultimo cluster");
        }

        ImGui::TextWrapped(
            "Esse espaco esta reservado ao arquivo e nao pode ser usado por "
            "outro: um cluster nunca pertence a dois arquivos. Com cluster de "
            "%s, o desperdicio medio por arquivo e de meio cluster - e por isso "
            "que um volume com muitos arquivos pequenos perde mais com cluster "
            "grande, mesmo sem nenhuma fragmentacao externa.",
            tamanhoLegivel(info.bytesPorCluster).c_str());
    }

    template <typename... Args>
    static void campo(const char* rotulo, const char* formato, Args... args) {
        ImGui::Text("%-22s", rotulo);
        ImGui::SameLine(190.0f);
        ImGui::Text(formato, args...);
    }
};

const RegistraPainel<PainelDeClusters> registro;

}  // namespace
}  // namespace disco::ui
