// ---------------------------------------------------------------------------
// src/ui/painel_mapa.cpp  -  CAMADA 4: painel da camada 3
//
// O mapa de ocupacao de clusters do volume, e o espaco livre nas TRES
// representacoes dos slides.
//
// Este painel e o caso de uso que JUSTIFICA a concorrencia do trabalho. Montar
// o mapa exige ler a estrutura de controle de espaco livre do volume inteiro -
// a FAT ou o $Bitmap -, o que e trabalho proporcional ao tamanho do disco. A
// regra 5 da arquitetura proibe isso dentro de `desenhar()`: iria travar a
// janela por segundos ou minutos. Por isso a construcao do mapa e submetida ao
// `GerenciadorDeTarefas`, com progresso e cancelamento, e o painel desenha o
// resultado quando ele chega.
//
// Um volume grande tem MILHOES de clusters, e nenhuma tela tem milhoes de
// pixels uteis. O mapa portanto e resumido em duas etapas:
//
//   1. a tarefa reduz o volume a um numero fixo de BALDES (kBaldes), cada um
//      com a contagem de clusters livres, ocupados e de estrutura. Esse custo
//      e pago uma vez;
//   2. o desenho agrupa baldes em CELULAS conforme a largura disponivel. Esse
//      custo e constante por quadro, e independe do tamanho do disco.
//
// Assim o mapa de um volume de 64 MiB e o de um de 2 TiB custam o mesmo para
// desenhar - que e o unico jeito de a janela continuar fluida.
// ---------------------------------------------------------------------------
#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <cmath>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "disco/ui/painel.hpp"

namespace disco::ui {
namespace {

/// Resolucao do resumo produzido pela tarefa. 4096 baldes bastam para qualquer
/// tela: a 8 pixels por celula, uma janela de 1600 pixels de largura mostra
/// cerca de 200 colunas.
constexpr std::size_t kBaldes = 4096;

constexpr float kLadoDaCelula = 10.0f;
constexpr float kEspacoEntreCelulas = 1.0f;

constexpr ImVec4 kCorLivre(0.20f, 0.22f, 0.26f, 1.0f);
constexpr ImVec4 kCorOcupado(0.35f, 0.65f, 0.40f, 1.0f);
constexpr ImVec4 kCorEstrutura(0.35f, 0.55f, 0.90f, 1.0f);
constexpr ImVec4 kCorDefeituoso(0.90f, 0.35f, 0.32f, 1.0f);
constexpr ImVec4 kCorAviso(0.95f, 0.70f, 0.30f, 1.0f);

constexpr ImGuiTableFlags kFlagsDeTabela = ImGuiTableFlags_Borders |
                                           ImGuiTableFlags_RowBg |
                                           ImGuiTableFlags_SizingStretchProp;

/// Um balde do resumo: a contagem por estado de uma faixa de clusters.
struct Balde {
    std::uint32_t livres{0};
    std::uint32_t estrutura{0};
    std::uint32_t total{0};

    [[nodiscard]] std::uint32_t ocupados() const {
        const std::uint32_t usados = livres + estrutura;
        return total > usados ? total - usados : 0;
    }
};

/// Resultado da tarefa. Vive num `shared_ptr` para que a tarefa possa
/// escrever nele mesmo que o painel troque de alvo no meio do caminho.
struct Resumo {
    std::mutex mutex;
    bool pronto{false};
    bool cancelado{false};
    std::string erro;
    std::string assinatura;      ///< volume a que este resumo pertence

    std::vector<Balde> baldes;
    std::uint64_t clustersPorBalde{0};
    std::uint64_t totalDeClusters{0};
    Cluster primeiroCluster{0};

    // copia do que `espacoLivre()` respondeu
    std::uint64_t livres{0};
    std::uint64_t ocupados{0};
    std::uint64_t defeituosos{0};
    std::uint64_t reservados{0};
    std::uint64_t maiorSegmento{0};
    std::size_t quantidadeDeSegmentos{0};
    EspacoLivre::Representacao nativa{EspacoLivre::Representacao::Bitmap};
    std::string onde;
    std::uint32_t bytesPorCluster{0};
};

[[nodiscard]] const char* nomeDaRepresentacao(EspacoLivre::Representacao r) {
    switch (r) {
        case EspacoLivre::Representacao::Bitmap:            return "bitmap";
        case EspacoLivre::Representacao::ListaEncadeada:    return "lista encadeada";
        case EspacoLivre::Representacao::TabelaDeSegmentos: return "tabela de segmentos";
    }
    return "?";
}

/// Mistura duas cores. Uma celula que cobre milhares de clusters quase nunca
/// tem um estado so; o tom intermediario e a informacao honesta.
[[nodiscard]] ImVec4 misturar(const ImVec4& a, const ImVec4& b, float t) {
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t,
                  a.z + (b.z - a.z) * t, 1.0f);
}

class PainelDeMapa final : public Painel {
public:
    [[nodiscard]] const char* titulo() const override { return "Mapa de ocupacao"; }
    [[nodiscard]] GrupoDePainel grupo() const override { return GrupoDePainel::Arquivos; }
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

        const std::string assinatura = info->sistemaDeArquivos + "#" +
                                       info->numeroDeSerie + "#" +
                                       std::to_string(sessao.particaoMontada());

        desenharControles(sessao, assinatura);
        ImGui::Separator();

        // Retrato sob trava, desenho fora dela: a tarefa continua escrevendo
        // no resumo enquanto esta tela desenha, e segurar a trava do resumo
        // durante o desenho inteiro seria exatamente o contrario do que a
        // sessao recomenda.
        Resumo retrato;
        bool temResumo = false;
        if (resumo_) {
            std::lock_guard<std::mutex> trava(resumo_->mutex);
            if (resumo_->assinatura == assinatura) {
                retrato.pronto = resumo_->pronto;
                retrato.cancelado = resumo_->cancelado;
                retrato.erro = resumo_->erro;
                retrato.baldes = resumo_->baldes;
                retrato.clustersPorBalde = resumo_->clustersPorBalde;
                retrato.totalDeClusters = resumo_->totalDeClusters;
                retrato.primeiroCluster = resumo_->primeiroCluster;
                retrato.livres = resumo_->livres;
                retrato.ocupados = resumo_->ocupados;
                retrato.defeituosos = resumo_->defeituosos;
                retrato.reservados = resumo_->reservados;
                retrato.maiorSegmento = resumo_->maiorSegmento;
                retrato.quantidadeDeSegmentos = resumo_->quantidadeDeSegmentos;
                retrato.nativa = resumo_->nativa;
                retrato.onde = resumo_->onde;
                retrato.bytesPorCluster = resumo_->bytesPorCluster;
                temResumo = true;
            }
        }

        if (!temResumo) {
            ImGui::TextWrapped(
                "O mapa ainda nao foi construido para este volume. A construcao "
                "le a estrutura de controle de espaco livre do volume inteiro - "
                "trabalho proporcional ao tamanho do disco -, e por isso roda "
                "como tarefa, e nao dentro do desenho.");
            return;
        }
        if (!retrato.erro.empty()) {
            ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.40f, 1.0f), "erro: %s",
                               retrato.erro.c_str());
            return;
        }
        if (retrato.cancelado) {
            ImGui::TextColored(kCorAviso, "construcao cancelada pelo usuario");
            return;
        }
        if (!retrato.pronto) {
            ImGui::TextDisabled("construindo o mapa...");
            return;
        }

        desenharLegenda(retrato);
        desenharMapa(sessao, retrato);
        ImGui::Separator();
        desenharTresRepresentacoes(retrato);
    }

private:
    std::shared_ptr<Resumo> resumo_;
    std::uint64_t idDaTarefa_{0};
    bool tarefaViva_{false};

    // -----------------------------------------------------------------------
    void desenharControles(Sessao& sessao, const std::string& assinatura) {
        std::optional<RetratoDaTarefa> tarefa;
        if (tarefaViva_) tarefa = sessao.tarefas().tarefa(idDaTarefa_);
        const bool emAndamento =
            tarefa && tarefa->estado != EstadoDaTarefa::Terminada;

        if (emAndamento) ImGui::BeginDisabled();
        if (ImGui::Button("construir o mapa")) construir(sessao, assinatura);
        if (emAndamento) ImGui::EndDisabled();

        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(
                "Submete uma tarefa ao gerenciador de tarefas. A leitura vai\n"
                "com prioridade de Lote: a navegacao do usuario continua\n"
                "sendo atendida antes dela pelo escalonador de E/S.");
            ImGui::EndTooltip();
        }

        if (emAndamento) {
            ImGui::SameLine();
            if (ImGui::Button("cancelar")) sessao.tarefas().cancelar(idDaTarefa_);
            ImGui::SameLine();
            ImGui::ProgressBar(static_cast<float>(tarefa->fracaoConcluida),
                               ImVec2(260.0f, 0.0f));
            ImGui::SameLine();
            ImGui::Text("%s  |  %s", nomeDoEstado(tarefa->estado),
                        tarefa->mensagem.empty() ? "lendo" : tarefa->mensagem.c_str());
        } else if (tarefa) {
            ImGui::SameLine();
            ImGui::Text("tarefa %llu terminada em %.0f ms  |  %llu setor(es) lido(s)",
                        static_cast<unsigned long long>(tarefa->id),
                        tarefa->turnaroundMs,
                        static_cast<unsigned long long>(tarefa->setoresLidos));
        }
    }

    /// Submete a construcao do mapa. Esta funcao e o exemplo canonico da regra
    /// 5 da arquitetura: todo o trabalho longo acontece no corpo da tarefa.
    void construir(Sessao& sessao, const std::string& assinatura) {
        auto resumo = std::make_shared<Resumo>();
        resumo->assinatura = assinatura;
        resumo_ = resumo;

        // O ponteiro do volume e tomado SOB TRAVA e usado FORA dela. Isso e
        // seguro pelo protocolo da sessao: toda troca de alvo cancela as
        // tarefas e ESPERA por elas antes de destruir o volume. Segurar a
        // trava durante a varredura inteira bloquearia o desenho - o oposto do
        // que esta tela existe para demonstrar.
        SistemaDeArquivos* volume = nullptr;
        {
            auto trava = sessao.trava();
            volume = sessao.volume();
        }
        if (volume == nullptr) return;

        idDaTarefa_ = sessao.tarefas().submeter(
            "mapa de ocupacao",
            [resumo, volume](ContextoDeTarefa& ctx) {
                construirResumo(ctx, *volume, *resumo);
            },
            // Prioridade de tarefa BAIXA: no gerenciador de tarefas numeros
            // maiores sao prioridades maiores (ao contrario de `Prioridade`,
            // do escalonador de E/S, em que zero e o mais urgente). Varredura
            // de fundo entra abaixo do padrao, que e 1.
            0);
        tarefaViva_ = true;
    }

    // -----------------------------------------------------------------------
    /// O corpo da tarefa. Roda fora da thread de desenho.
    static void construirResumo(ContextoDeTarefa& ctx, SistemaDeArquivos& volume,
                                Resumo& saida) {
        try {
            ctx.relatarMensagem("lendo o controle de espaco livre do volume");
            ctx.relatarProgresso(0, 100);

            EspacoLivre livre;
            {
                // A leitura da FAT ou do $Bitmap e uma chamada bloqueante que
                // vai ao disco: a tarefa declara que esta em ESPERA DE E/S,
                // para que a contabilidade de estados do nucleo fique certa e
                // o perfil medido (I/O-bound) saia correto.
                ContextoDeTarefa::EmEspera espera(ctx, "controle de espaco livre");
                livre = volume.espacoLivre();
            }
            if (ctx.cancelada()) {
                std::lock_guard<std::mutex> trava(saida.mutex);
                saida.cancelado = true;
                return;
            }
            ctx.relatarProgresso(40, 100);

            const auto& info = volume.info();
            const std::uint64_t total = livre.totalDeClusters;
            const std::uint64_t baldes =
                std::min<std::uint64_t>(kBaldes, total > 0 ? total : 1);
            const std::uint64_t porBalde = (total + baldes - 1) / (baldes > 0 ? baldes : 1);

            std::vector<Balde> vetor(static_cast<std::size_t>(baldes));

            // Total de clusters por balde: o ultimo balde pode ser menor.
            for (std::uint64_t b = 0; b < baldes; ++b) {
                const std::uint64_t inicio = b * porBalde;
                const std::uint64_t fim = std::min(inicio + porBalde, total);
                vetor[static_cast<std::size_t>(b)].total =
                    static_cast<std::uint32_t>(fim > inicio ? fim - inicio : 0);
            }

            // Os segmentos livres sao a forma COMPACTA do mesmo bitmap: em vez
            // de um bit por cluster, um par (inicio, quantidade) por faixa.
            // Distribui-los nos baldes custa O(segmentos + baldes), e nao
            // O(clusters) - e o que torna o mapa viavel num volume grande.
            ctx.relatarMensagem("resumindo os segmentos livres em baldes");
            const std::size_t segmentos = livre.segmentosLivres.size();
            std::size_t feitos = 0;
            for (const auto& s : livre.segmentosLivres) {
                if (ctx.cancelada()) {
                    std::lock_guard<std::mutex> trava(saida.mutex);
                    saida.cancelado = true;
                    return;
                }
                acumular(vetor, porBalde, total, info, s.primeiroCluster,
                         s.quantidadeDeClusters, false);
                ++feitos;
                if (segmentos > 0 && feitos % 4096 == 0) {
                    ctx.relatarProgresso(
                        40 + 40 * static_cast<std::uint64_t>(feitos) /
                                 static_cast<std::uint64_t>(segmentos),
                        100);
                }
            }

            // As estruturas do proprio sistema de arquivos vem em LBA do
            // volume; traduzidas para cluster, sao as areas que o mapa pinta
            // de azul. Sao os clusters que nao pertencem a nenhum arquivo do
            // usuario e ainda assim nao estao livres.
            ctx.relatarMensagem("marcando as estruturas do sistema de arquivos");
            for (const auto& e : info.estruturas) {
                if (e.quantidadeDeSetores == 0 || info.setoresPorCluster == 0) continue;
                // So as estruturas VITAIS entram no mapa. As demais que a
                // camada 3 declara incluem a propria area de dados inteira, e
                // pinta-la como estrutura apagaria o mapa. A distincao e a que
                // a camada 3 ja faz para proteger a escrita, e nao depende de
                // saber qual sistema de arquivos esta montado.
                if (!e.vital) continue;
                const Cluster primeiro = volume.clusterDoLba(e.primeiroSetor);
                const std::uint64_t clusters =
                    (e.quantidadeDeSetores + info.setoresPorCluster - 1) /
                    info.setoresPorCluster;
                acumular(vetor, porBalde, total, info, primeiro, clusters, true);
            }
            ctx.relatarProgresso(95, 100);

            {
                std::lock_guard<std::mutex> trava(saida.mutex);
                saida.baldes = std::move(vetor);
                saida.clustersPorBalde = porBalde;
                saida.totalDeClusters = total;
                saida.primeiroCluster = info.primeiroClusterDeDados;
                saida.livres = livre.clustersLivres;
                saida.ocupados = livre.clustersOcupados;
                saida.defeituosos = livre.clustersDefeituosos;
                saida.reservados = livre.clustersReservados;
                saida.maiorSegmento = livre.maiorSegmentoLivre();
                saida.quantidadeDeSegmentos = livre.segmentosLivres.size();
                saida.nativa = livre.nativa;
                saida.onde = livre.onde;
                saida.bytesPorCluster = info.bytesPorCluster;
                saida.pronto = true;
            }
            ctx.relatarProgresso(100, 100);
            ctx.relatarMensagem("mapa pronto");
        } catch (const std::exception& e) {
            std::lock_guard<std::mutex> trava(saida.mutex);
            saida.erro = e.what();
        }
    }

    /// Soma `clusters` clusters a partir de `primeiro` nos baldes que eles
    /// cobrem. `estrutura` escolhe em qual contador entram.
    static void acumular(std::vector<Balde>& baldes, std::uint64_t porBalde,
                         std::uint64_t total, const InfoVolume& info,
                         Cluster primeiro, std::uint64_t clusters, bool estrutura) {
        if (porBalde == 0 || clusters == 0 || baldes.empty()) return;

        // Os indices do mapa contam a partir do primeiro cluster de dados: no
        // FAT32 ele e 2, no NTFS e 0. O painel nao precisa saber qual - so
        // precisa nao supor nenhum dos dois.
        const Cluster base = info.primeiroClusterDeDados;
        // Um cluster ABAIXO do primeiro de dados nao pertence a area mapeada:
        // e o caso das FAT e do setor de boot, que ficam antes dela, e para os
        // quais a camada 3 devolve zero. Recortar para zero pintaria o inicio
        // da area de dados como estrutura, o que seria mentira. O teste e
        // generico: num volume cujo primeiro cluster de dados e zero, nada e
        // descartado por ele.
        if (primeiro < base) return;
        const std::uint64_t inicio = primeiro - base;
        if (inicio >= total) return;
        const std::uint64_t fim = std::min(inicio + clusters, total);

        std::uint64_t pos = inicio;
        while (pos < fim) {
            const std::size_t b = static_cast<std::size_t>(pos / porBalde);
            if (b >= baldes.size()) break;
            const std::uint64_t limiteDoBalde =
                std::min(static_cast<std::uint64_t>(b + 1) * porBalde, fim);
            const auto quanto = static_cast<std::uint32_t>(limiteDoBalde - pos);
            if (estrutura) {
                baldes[b].estrutura += quanto;
            } else {
                baldes[b].livres += quanto;
            }
            pos = limiteDoBalde;
        }
    }

    // -----------------------------------------------------------------------
    static void desenharLegenda(const Resumo& r) {
        ImGui::TextUnformatted("estado:");
        ImGui::SameLine();
        amostra(kCorLivre, "livre");
        ImGui::SameLine();
        amostra(kCorOcupado, "ocupado por arquivo");
        ImGui::SameLine();
        amostra(kCorEstrutura, "estrutura do sistema de arquivos");
        ImGui::SameLine();
        amostra(kCorDefeituoso, "defeituoso");

        if (r.defeituosos == 0) {
            ImGui::TextDisabled(
                "nenhum cluster defeituoso neste volume; a camada 3 informa a"
                " CONTAGEM de defeituosos, nao a posicao deles, por isso eles"
                " nao aparecem pintados no mapa");
        } else {
            ImGui::TextColored(kCorAviso,
                               "%llu cluster(s) marcado(s) como defeituoso(s)",
                               static_cast<unsigned long long>(r.defeituosos));
        }
    }

    static void amostra(const ImVec4& cor, const char* texto) {
        ImGui::ColorButton(texto, cor,
                           ImGuiColorEditFlags_NoTooltip |
                               ImGuiColorEditFlags_NoPicker |
                               ImGuiColorEditFlags_NoDragDrop,
                           ImVec2(12.0f, 12.0f));
        ImGui::SameLine();
        ImGui::TextUnformatted(texto);
    }

    // -----------------------------------------------------------------------
    /// Desenha o mapa com `ImDrawList`: um retangulo por faixa de clusters.
    void desenharMapa(Sessao& sessao, const Resumo& r) {
        if (r.baldes.empty() || r.totalDeClusters == 0) {
            ImGui::TextDisabled("volume sem clusters a mostrar");
            return;
        }

        const float larguraDisponivel = std::max(ImGui::GetContentRegionAvail().x, 80.0f);
        const float passo = kLadoDaCelula + kEspacoEntreCelulas;
        const auto colunas = static_cast<std::size_t>(
            std::max(1.0f, std::floor(larguraDisponivel / passo)));

        // Uma celula por balde seria o ideal; se nao couberem, varias celulas
        // compartilham baldes. O numero de celulas e sempre limitado pelo
        // numero de baldes, para que o desenho nunca cresca com o disco.
        const std::size_t celulas = r.baldes.size();
        const std::size_t linhas = (celulas + colunas - 1) / colunas;
        const std::size_t baldesPorCelula = 1;

        const std::uint64_t clustersPorCelula =
            r.clustersPorBalde * baldesPorCelula;
        ImGui::Text("%zu celula(s) de %llu cluster(s) cada  |  %s por celula"
                    "  |  %llu cluster(s) no volume",
                    celulas, static_cast<unsigned long long>(clustersPorCelula),
                    tamanhoLegivel(clustersPorCelula *
                                   static_cast<std::uint64_t>(r.bytesPorCluster)).c_str(),
                    static_cast<unsigned long long>(r.totalDeClusters));

        const float altura = std::min(static_cast<float>(linhas) * passo, 420.0f);
        if (!ImGui::BeginChild("mapa", ImVec2(0.0f, altura + 8.0f),
                               ImGuiChildFlags_Borders)) {
            ImGui::EndChild();
            return;
        }

        const ImVec2 origem = ImGui::GetCursorScreenPos();
        ImDrawList* desenho = ImGui::GetWindowDrawList();

        // Um unico botao invisivel cobre o mapa inteiro: milhares de widgets
        // reais custariam caro e nao acrescentariam nada.
        ImGui::InvisibleButton("area-do-mapa",
                               ImVec2(static_cast<float>(colunas) * passo,
                                      static_cast<float>(linhas) * passo));
        const bool sobre = ImGui::IsItemHovered();
        const ImVec2 mouse = ImGui::GetIO().MousePos;

        for (std::size_t i = 0; i < celulas; ++i) {
            const std::size_t coluna = i % colunas;
            const std::size_t linha = i / colunas;
            const ImVec2 canto(origem.x + static_cast<float>(coluna) * passo,
                               origem.y + static_cast<float>(linha) * passo);
            const ImVec2 oposto(canto.x + kLadoDaCelula, canto.y + kLadoDaCelula);

            const Balde& b = r.baldes[i];
            desenho->AddRectFilled(canto, oposto, ImGui::GetColorU32(corDoBalde(b)));

            if (sobre && mouse.x >= canto.x && mouse.x < oposto.x &&
                mouse.y >= canto.y && mouse.y < oposto.y) {
                desenharDicaDaCelula(sessao, r, i, b, canto, oposto, desenho);
            }
        }

        ImGui::EndChild();
    }

    [[nodiscard]] static ImVec4 corDoBalde(const Balde& b) {
        if (b.total == 0) return ImVec4(0.12f, 0.12f, 0.14f, 1.0f);

        const float estrutura = static_cast<float>(b.estrutura) /
                                static_cast<float>(b.total);
        // Estrutura domina a cor: saber que ali esta a FAT ou a MFT e mais
        // importante do que a proporcao exata de uso daquela faixa.
        if (estrutura > 0.5f) return kCorEstrutura;

        const float ocupado = static_cast<float>(b.ocupados() + b.estrutura) /
                              static_cast<float>(b.total);
        return misturar(kCorLivre, kCorOcupado, ocupado);
    }

    void desenharDicaDaCelula(Sessao& sessao, const Resumo& r, std::size_t indice,
                              const Balde& b, const ImVec2& canto,
                              const ImVec2& oposto, ImDrawList* desenho) {
        desenho->AddRect(ImVec2(canto.x - 1.0f, canto.y - 1.0f),
                         ImVec2(oposto.x + 1.0f, oposto.y + 1.0f),
                         ImGui::GetColorU32(ImVec4(1.0f, 1.0f, 1.0f, 0.9f)));

        const Cluster primeiro = r.primeiroCluster +
                                 static_cast<std::uint64_t>(indice) * r.clustersPorBalde;
        const Cluster ultimo = b.total > 0 ? primeiro + b.total - 1 : primeiro;

        if (ImGui::BeginTooltip()) {
            ImGui::Text("clusters %llu a %llu",
                        static_cast<unsigned long long>(primeiro),
                        static_cast<unsigned long long>(ultimo));
            ImGui::Text("livres ..... %u", b.livres);
            ImGui::Text("ocupados ... %u", b.ocupados());
            ImGui::Text("estrutura .. %u", b.estrutura);
            ImGui::TextDisabled("clique para levar o editor hexadecimal ao"
                                " primeiro cluster da faixa");
            ImGui::EndTooltip();
        }

        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            sessao.irParaCluster(primeiro);
        }
    }

    // -----------------------------------------------------------------------
    /// O espaco livre nas tres formas dos slides, sobre os MESMOS dados. A
    /// conversao entre elas e o que mostra que sao representacoes, e nao
    /// informacoes diferentes.
    static void desenharTresRepresentacoes(const Resumo& r) {
        ImGui::SeparatorText("Espaco livre nas tres representacoes dos slides");

        const auto porBytes = [&r](std::uint64_t clusters) {
            return tamanhoLegivel(clusters *
                                  static_cast<std::uint64_t>(r.bytesPorCluster));
        };

        ImGui::Text("este volume anota nativamente como %s  (%s)",
                    nomeDaRepresentacao(r.nativa),
                    r.onde.empty() ? "origem nao informada" : r.onde.c_str());
        ImGui::Text("total %llu clusters (%s)  |  ocupados %llu (%s)  |  livres %llu (%s)",
                    static_cast<unsigned long long>(r.totalDeClusters),
                    porBytes(r.totalDeClusters).c_str(),
                    static_cast<unsigned long long>(r.ocupados),
                    porBytes(r.ocupados).c_str(),
                    static_cast<unsigned long long>(r.livres),
                    porBytes(r.livres).c_str());

        if (ImGui::BeginTable("representacoes", 4, kFlagsDeTabela)) {
            ImGui::TableSetupColumn("representacao");
            ImGui::TableSetupColumn("tamanho da estrutura");
            ImGui::TableSetupColumn("custo", ImGuiTableColumnFlags_WidthStretch, 1.8f);
            ImGui::TableSetupColumn("nativa aqui");
            ImGui::TableHeadersRow();

            char tamanho[64];

            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted("1. bitmap (1 bit por cluster)");
            ImGui::TableNextColumn();
            std::snprintf(tamanho, sizeof tamanho, "%llu bits = %s",
                          static_cast<unsigned long long>(r.totalDeClusters),
                          tamanhoLegivel((r.totalDeClusters + 7) / 8).c_str());
            ImGui::TextUnformatted(tamanho);
            ImGui::TableNextColumn();
            ImGui::TextWrapped("constante: independe da ocupacao e da fragmentacao");
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(
                r.nativa == EspacoLivre::Representacao::Bitmap ? "sim" : "-");

            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted("2. lista encadeada de livres");
            ImGui::TableNextColumn();
            std::snprintf(tamanho, sizeof tamanho, "%llu elo(s)",
                          static_cast<unsigned long long>(r.livres));
            ImGui::TextUnformatted(tamanho);
            ImGui::TableNextColumn();
            ImGui::TextWrapped("cresce com o espaco LIVRE: achar N blocos exige"
                               " percorrer N elos");
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(
                r.nativa == EspacoLivre::Representacao::ListaEncadeada ? "sim" : "-");

            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted("3. tabela de segmentos (inicio, quantidade)");
            ImGui::TableNextColumn();
            std::snprintf(tamanho, sizeof tamanho, "%zu segmento(s)",
                          r.quantidadeDeSegmentos);
            ImGui::TextUnformatted(tamanho);
            ImGui::TableNextColumn();
            ImGui::TextWrapped("cresce com a FRAGMENTACAO do espaco livre, nao com o"
                               " tamanho dele");
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(
                r.nativa == EspacoLivre::Representacao::TabelaDeSegmentos ? "sim" : "-");

            ImGui::EndTable();
        }

        ImGui::TextWrapped(
            "Maior segmento contiguo livre: %llu cluster(s) = %s. Ha %s livres no "
            "total, mas o maior arquivo CONTIGUO que ainda cabe e esse - com "
            "alocacao contigua, e ele o limite, e nao o espaco livre somado. E a "
            "fragmentacao externa dos slides, medida neste volume.",
            static_cast<unsigned long long>(r.maiorSegmento),
            porBytes(r.maiorSegmento).c_str(), porBytes(r.livres).c_str());
    }
};

const RegistraPainel<PainelDeMapa> registro;

}  // namespace
}  // namespace disco::ui
