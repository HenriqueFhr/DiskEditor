// ---------------------------------------------------------------------------
// src/ui/painel_navegacao.cpp  -  CAMADA 4: painel da camada 3
//
// A arvore de diretorios e a lista de arquivos do caminho atual. Este painel
// nao sabe se o volume e FAT32 ou NTFS: ele so chama `listar`, e e isso que
// torna visivel a tese do trabalho - as perguntas da unidade de gerencia de
// arquivos vem do CONCEITO de sistema de arquivos, nao da estrutura de disco.
//
// O diretorio como TABELA DE SIMBOLOS: cada linha e um par nome -> posicao, e
// a posicao e mostrada em tres niveis (cluster logico, id interno do registro
// e LBA de onde a entrada veio). Clicar numa entrada leva o editor hexadecimal
// aos bytes da PROPRIA ENTRADA DE DIRETORIO - a prova de que a navegacao veio
// do disco, e nao da API de arquivos do Windows.
//
// Sobre a regra 5 da arquitetura: listar UM diretorio e trabalho proporcional
// ao tamanho daquele diretorio, nao ao do disco, e so acontece quando o
// caminho muda ou quando um no da arvore e aberto - nunca a cada quadro. O
// resultado fica num cache local. Varredura do volume inteiro e outra coisa, e
// esta no painel de mapa de ocupacao, como tarefa.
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

constexpr ImVec4 kCorApagada(0.85f, 0.55f, 0.55f, 1.0f);
constexpr ImVec4 kCorDiretorio(0.55f, 0.75f, 0.95f, 1.0f);
constexpr ImVec4 kCorResidente(0.70f, 0.85f, 0.60f, 1.0f);

constexpr ImGuiTableFlags kFlagsDeTabela =
    ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
    ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY |
    ImGuiTableFlags_Resizable;

/// Junta caminho e nome no formato do volume ("\" como separador, raiz "\").
[[nodiscard]] std::string juntar(const std::string& pai, const std::string& nome) {
    if (pai.empty() || pai == "\\") return "\\" + nome;
    return pai + "\\" + nome;
}

[[nodiscard]] std::string caminhoDoPai(const std::string& caminho) {
    const auto corte = caminho.find_last_of('\\');
    if (corte == std::string::npos || corte == 0) return "\\";
    return caminho.substr(0, corte);
}

class PainelDeNavegacao final : public Painel {
public:
    [[nodiscard]] const char* titulo() const override { return "Navegacao"; }
    [[nodiscard]] GrupoDePainel grupo() const override { return GrupoDePainel::Arquivos; }
    [[nodiscard]] bool visivelPorPadrao() const override { return true; }
    [[nodiscard]] bool disponivel(const Sessao& sessao) const override {
        return sessao.abertoAlgumAlvo();
    }

    void desenhar(Sessao& sessao) override {
        const auto info = sessao.infoDoVolume();
        if (!info) {
            ImGui::TextDisabled("nenhum volume montado - monte uma particao no"
                                " painel Dispositivo");
            return;
        }

        // Trocar de volume invalida todo o cache de listagens.
        const std::string assinatura = info->sistemaDeArquivos + "#" +
                                       info->numeroDeSerie + "#" +
                                       std::to_string(sessao.particaoMontada());
        if (assinatura != assinaturaDoVolume_) {
            assinaturaDoVolume_ = assinatura;
            cache_.clear();
        }

        desenharBarra(sessao);
        ImGui::Separator();

        const float larguraDaArvore = 280.0f;
        if (ImGui::BeginChild("arvore", ImVec2(larguraDaArvore, 0),
                              ImGuiChildFlags_Borders)) {
            desenharArvore(sessao);
        }
        ImGui::EndChild();
        ImGui::SameLine();
        if (ImGui::BeginChild("lista", ImVec2(0, 0))) {
            desenharLista(sessao, *info);
        }
        ImGui::EndChild();
    }

private:
    std::string assinaturaDoVolume_;
    std::map<std::string, std::vector<EntradaDeDiretorio>> cache_;
    bool incluirApagados_{false};
    char caminhoDigitado_[512]{"\\"};
    bool caminhoSincronizado_{false};

    // -----------------------------------------------------------------------
    /// Listagem com cache. A leitura do disco acontece aqui, e so no quadro em
    /// que o caminho e visto pela primeira vez; nos quadros seguintes o
    /// resultado vem do cache. E a leitura "limitada e sob demanda" que a
    /// regra 5 permite.
    const std::vector<EntradaDeDiretorio>& entradasDe(Sessao& sessao,
                                                      const std::string& caminho) {
        const std::string chave = (incluirApagados_ ? "+" : "-") + caminho;
        const auto achado = cache_.find(chave);
        if (achado != cache_.end()) return achado->second;

        std::vector<EntradaDeDiretorio> entradas;
        try {
            auto trava = sessao.trava();
            SistemaDeArquivos* volume = sessao.volume();
            if (volume != nullptr) entradas = volume->listar(caminho, incluirApagados_);
        } catch (const std::exception& e) {
            sessao.relatarErro(std::string("listar ") + caminho + ": " + e.what());
        }
        return cache_.emplace(chave, std::move(entradas)).first->second;
    }

    void desenharBarra(Sessao& sessao) {
        if (!caminhoSincronizado_) {
            std::snprintf(caminhoDigitado_, sizeof caminhoDigitado_, "%s",
                          sessao.caminhoAtual().c_str());
            caminhoSincronizado_ = true;
        }

        if (ImGui::Button("raiz")) irPara(sessao, "\\");
        ImGui::SameLine();
        if (ImGui::Button("subir")) irPara(sessao, caminhoDoPai(sessao.caminhoAtual()));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(360.0f);
        if (ImGui::InputText("##caminho", caminhoDigitado_, sizeof caminhoDigitado_,
                             ImGuiInputTextFlags_EnterReturnsTrue)) {
            irPara(sessao, caminhoDigitado_);
        }
        ImGui::SameLine();
        if (ImGui::Button("ir")) irPara(sessao, caminhoDigitado_);
        ImGui::SameLine();
        if (ImGui::Button("reler")) cache_.clear();
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(
                "Descarta o cache de listagens e le os diretorios do disco de\n"
                "novo. Util depois de uma edicao no editor hexadecimal.");
            ImGui::EndTooltip();
        }

        ImGui::SameLine();
        if (ImGui::Checkbox("incluir apagados", &incluirApagados_)) {
            // A chave do cache inclui essa opcao, mas limpar deixa claro que a
            // lista foi relida com o novo criterio.
            cache_.clear();
        }
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(
                "Mostra tambem o que o sistema de arquivos considera lixo:\n"
                "entradas de diretorio da FAT com o primeiro byte do nome\n"
                "trocado por 0xE5, e registros da MFT sem o bit de 'em uso'.\n"
                "Os dados do arquivo continuam no disco ate serem sobrescritos.");
            ImGui::EndTooltip();
        }

        ImGui::Text("caminho atual: %s", sessao.caminhoAtual().c_str());
    }

    void irPara(Sessao& sessao, const std::string& caminho) {
        sessao.definirCaminhoAtual(caminho.empty() ? "\\" : caminho);
        caminhoSincronizado_ = false;
    }

    // -----------------------------------------------------------------------
    /// A arvore de diretorios, aberta no caminho atual. Cada no e listado uma
    /// unica vez, quando o usuario o abre: nunca ha varredura do volume aqui.
    void desenharArvore(Sessao& sessao) {
        ImGui::TextDisabled("arvore de diretorios");
        ImGui::Separator();

        const std::string atual = sessao.caminhoAtual();
        const bool raizSelecionada = (atual == "\\");

        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow |
                                   ImGuiTreeNodeFlags_DefaultOpen |
                                   ImGuiTreeNodeFlags_SpanAvailWidth;
        if (raizSelecionada) flags |= ImGuiTreeNodeFlags_Selected;

        const bool aberta = ImGui::TreeNodeEx("\\ (raiz)", flags);
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) irPara(sessao, "\\");
        if (aberta) {
            desenharFilhos(sessao, "\\", 0);
            ImGui::TreePop();
        }
    }

    /// Profundidade limitada: uma arvore muito funda em um unico quadro
    /// custaria uma listagem por nivel aberto. O limite e generoso e protege
    /// contra um volume com recursao em ponteiro de reanalise.
    static constexpr int kProfundidadeMaxima = 24;

    void desenharFilhos(Sessao& sessao, const std::string& caminho, int nivel) {
        if (nivel >= kProfundidadeMaxima) {
            ImGui::TextDisabled("(profundidade maxima)");
            return;
        }

        const std::string atual = sessao.caminhoAtual();
        // Copia deliberada: `entradasDe` pode inserir no cache ao descer um
        // nivel, e isso invalidaria uma referencia para o vetor do pai.
        const std::vector<EntradaDeDiretorio> entradas = entradasDe(sessao, caminho);

        int id = 0;
        for (const auto& e : entradas) {
            if (!e.ehDiretorio || e.apagada) continue;
            if (e.nome == "." || e.nome == "..") continue;

            const std::string filho = juntar(caminho, e.nome);
            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow |
                                       ImGuiTreeNodeFlags_SpanAvailWidth;
            if (filho == atual) flags |= ImGuiTreeNodeFlags_Selected;

            ImGui::PushID(id++);
            const bool aberta = ImGui::TreeNodeEx(e.nome.c_str(), flags);
            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
                irPara(sessao, filho);
            }
            if (aberta) {
                desenharFilhos(sessao, filho, nivel + 1);
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
    }

    // -----------------------------------------------------------------------
    void desenharLista(Sessao& sessao, const InfoVolume& info) {
        const std::string caminho = sessao.caminhoAtual();
        const std::vector<EntradaDeDiretorio> entradas = entradasDe(sessao, caminho);

        ImGui::Text("%s  -  %zu entrada(s)", caminho.c_str(), entradas.size());
        ImGui::TextDisabled("cada linha e um par nome -> posicao: e o diretorio"
                            " como tabela de simbolos");

        const auto selecionada = sessao.entradaSelecionada();

        if (ImGui::BeginTable("entradas", 10, kFlagsDeTabela,
                              ImVec2(0.0f, -ImGui::GetFrameHeightWithSpacing() * 5))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("nome", ImGuiTableColumnFlags_WidthStretch, 2.4f);
            ImGui::TableSetupColumn("atributos");
            ImGui::TableSetupColumn("tamanho");
            ImGui::TableSetupColumn("alocado");
            ImGui::TableSetupColumn("modificacao");
            ImGui::TableSetupColumn("criacao");
            ImGui::TableSetupColumn("ult. acesso");
            ImGui::TableSetupColumn("1o cluster");
            ImGui::TableSetupColumn("id interno");
            ImGui::TableSetupColumn("origem (LBA)");
            ImGui::TableHeadersRow();

            int id = 0;
            for (const auto& e : entradas) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();

                const bool estaSelecionada =
                    selecionada && selecionada->idInterno == e.idInterno &&
                    selecionada->nome == e.nome;

                ImGui::PushID(id++);
                std::string rotulo = e.nome;
                if (e.ehDiretorio) rotulo += "\\";
                if (ImGui::Selectable(rotulo.c_str(), estaSelecionada,
                                      ImGuiSelectableFlags_SpanAllColumns |
                                          ImGuiSelectableFlags_AllowDoubleClick)) {
                    selecionar(sessao, e);
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
                        e.ehDiretorio && !e.apagada) {
                        irPara(sessao, juntar(caminho, e.nome));
                    }
                }
                if (ImGui::BeginItemTooltip()) {
                    ImGui::TextUnformatted(e.caminho.c_str());
                    if (!e.nomeCurto.empty()) {
                        ImGui::Text("nome curto (8.3 / espaco DOS): %s",
                                    e.nomeCurto.c_str());
                    }
                    ImGui::Text("entrada de %u bytes, no deslocamento %u do setor %llu",
                                e.tamanhoDaEntrada, e.origemOffset,
                                static_cast<unsigned long long>(e.origemLba));
                    ImGui::TextUnformatted(
                        "clique: seleciona e leva o editor hexadecimal aos bytes\n"
                        "desta entrada de diretorio. Duplo clique num diretorio:\n"
                        "entra nele.");
                    ImGui::EndTooltip();
                }
                ImGui::PopID();

                // O nome e desenhado pelo Selectable; a cor vai num marcador
                // ao lado, porque Selectable nao aceita cor de texto propria.
                ImGui::SameLine();
                if (e.apagada) {
                    ImGui::TextColored(kCorApagada, "[apagada]");
                } else if (e.ehDiretorio) {
                    ImGui::TextColored(kCorDiretorio, "[dir]");
                } else if (e.residente) {
                    ImGui::TextColored(kCorResidente, "[residente]");
                } else {
                    ImGui::TextUnformatted("");
                }

                ImGui::TableNextColumn();
                ImGui::TextUnformatted(e.atributos.texto().c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(e.tamanhoEmBytes));
                ImGui::TableNextColumn();
                ImGui::Text("%llu",
                            static_cast<unsigned long long>(e.tamanhoAlocadoEmBytes));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(e.ultimaModificacao.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(e.criacao.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(e.ultimoAcesso.c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(e.primeiroCluster));
                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(e.idInterno));
                ImGui::TableNextColumn();
                ImGui::Text("%llu", static_cast<unsigned long long>(e.origemLba));
            }
            ImGui::EndTable();
        }

        desenharRodape(sessao, info);
    }

    void desenharRodape(Sessao& sessao, const InfoVolume& info) {
        ImGui::Separator();
        const auto selecionada = sessao.entradaSelecionada();
        if (!selecionada) {
            ImGui::TextDisabled("nenhuma entrada selecionada");
            ImGui::TextDisabled("legenda: [apagada] entrada marcada como livre,"
                                " [residente] conteudo dentro do proprio registro");
            return;
        }

        ImGui::Text("%s", selecionada->caminho.c_str());
        ImGui::Text("atributos %s   |   %llu bytes usados de %llu alocados"
                    "   |   slack %llu bytes (fragmentacao interna)",
                    selecionada->atributos.texto().c_str(),
                    static_cast<unsigned long long>(selecionada->tamanhoEmBytes),
                    static_cast<unsigned long long>(selecionada->tamanhoAlocadoEmBytes),
                    static_cast<unsigned long long>(selecionada->slack()));
        ImGui::Text("id interno %llu   |   pai %llu   |   entrada lida do setor %llu"
                    " do volume, deslocamento %u",
                    static_cast<unsigned long long>(selecionada->idInterno),
                    static_cast<unsigned long long>(selecionada->idDoPai),
                    static_cast<unsigned long long>(selecionada->origemLba),
                    selecionada->origemOffset);

        if (ImGui::Button("ver os bytes da entrada de diretorio")) {
            sessao.irParaSetor(lbaNoDisco(sessao, selecionada->origemLba));
        }
        ImGui::SameLine();
        const bool temCluster = selecionada->primeiroCluster != 0 &&
                                !selecionada->residente;
        if (!temCluster) ImGui::BeginDisabled();
        if (ImGui::Button("ir ao primeiro cluster do arquivo")) {
            // A sessao faz a traducao cluster -> LBA e soma a base da
            // particao: e a mesma conta do relocador da MMU.
            sessao.irParaCluster(selecionada->primeiroCluster);
        }
        if (!temCluster) ImGui::EndDisabled();
        if (!temCluster) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", selecionada->residente
                                          ? "(conteudo residente: nao ocupa cluster)"
                                          : "(sem cluster proprio)");
        }

        ImGui::Text("cluster %llu  ->  LBA do volume = %llu + (cluster - %llu) x %u",
                    static_cast<unsigned long long>(selecionada->primeiroCluster),
                    static_cast<unsigned long long>(info.primeiroSetorDeDados),
                    static_cast<unsigned long long>(info.primeiroClusterDeDados),
                    info.setoresPorCluster);
    }

    // -----------------------------------------------------------------------
    /// Selecionar uma entrada tambem move o editor hexadecimal para os bytes
    /// dela. E o elo que prova a origem da informacao: o nome que aparece na
    /// lista esta, byte a byte, naquele setor.
    void selecionar(Sessao& sessao, const EntradaDeDiretorio& e) {
        sessao.selecionarEntrada(e);
        sessao.irParaSetor(lbaNoDisco(sessao, e.origemLba));
    }

    /// `origemLba` e endereco do VOLUME; o editor hexadecimal mostra o DISCO.
    /// Somar o primeiro setor da particao e a traducao de endereco logico para
    /// fisico que o recorte de volume faz em toda leitura.
    [[nodiscard]] static Lba lbaNoDisco(const Sessao& sessao, Lba lbaDoVolume) {
        const int montada = sessao.particaoMontada();
        if (montada <= 0) return lbaDoVolume;
        const auto tabela = sessao.tabelaDeParticoes();
        if (!tabela) return lbaDoVolume;
        const auto particao = tabela->particaoNumero(montada);
        return particao ? lbaDoVolume + particao->primeiroSetor : lbaDoVolume;
    }
};

const RegistraPainel<PainelDeNavegacao> registro;

}  // namespace
}  // namespace disco::ui
