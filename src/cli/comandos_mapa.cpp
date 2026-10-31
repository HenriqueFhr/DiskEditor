// ---------------------------------------------------------------------------
// src/cli/comandos_mapa.cpp  -  ocupacao, alocacao e desperdicio
//
// Tres comandos que respondem, sobre o mesmo volume, as tres perguntas da
// unidade de gerencia de arquivos:
//
//      mapa       onde esta o espaco livre, e em que estado de fragmentacao
//      alocacao   como UM arquivo esta registrado no disco, nos tres esquemas
//                 dos slides, e quanto isso custa para le-lo
//      slack      quanto se perde no ultimo cluster, com os bytes a vista
//
// Os tres fazem varredura proporcional ao tamanho do volume, e por isso
// nenhum deles roda o laco no proprio fluxo do comando: o trabalho vai para o
// GerenciadorDeTarefas, que relata progresso e pode ser cancelado. E a mesma
// regra que vale para a interface grafica (nada de trabalho longo dentro do
// desenho), aplicada aqui por consistencia e porque e ela que faz as metricas
// de concorrencia existirem.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "disco/cli/comando.hpp"
#include "disco/nucleo/gerenciador_tarefas.hpp"

namespace disco::cli {
namespace {

struct Contexto {
    PilhaDeDispositivos pilha;
    VolumeAberto volume;
};

[[nodiscard]] Contexto abrirEMontar(const Argumentos& args) {
    Contexto c;
    c.pilha = abrirAlvo(args);
    c.volume = montarDaLinhaDeComando(args, c.pilha);
    return c;
}

/// Barra de progresso de uma linha, reescrita no lugar. Chamada pela tarefa,
/// logo roda em OUTRA thread que nao a do comando - e por isso a impressao e
/// de uma linha fechada, nunca de pedacos.
void mostrarProgresso(const char* rotulo, std::uint64_t feitos, std::uint64_t totais) {
    if (totais == 0) return;
    const auto porcento = feitos * 100 / totais;
    std::printf("\r  %s %3llu%%", rotulo, static_cast<unsigned long long>(porcento));
    std::fflush(stdout);
}

void limparProgresso() { std::printf("\r%60s\r", ""); }

// ---------------------------------------------------------------------------
// mapa: ocupacao de clusters, e as tres representacoes do espaco livre
// ---------------------------------------------------------------------------

/// O estado de uma faixa de clusters, resumido numa celula do mapa. A escala e
/// de densidade porque uma celula cobre varios clusters: dizer apenas
/// "ocupada" perderia a informacao que interessa, que e justamente o
/// entremeado de livres e ocupados - a fragmentacao externa.
[[nodiscard]] char celulaDaDensidade(std::uint64_t ocupados, std::uint64_t total) {
    if (total == 0) return ' ';
    if (ocupados == 0) return '.';
    if (ocupados == total) return '@';
    const auto permil = ocupados * 1000 / total;
    if (permil < 250) return ':';
    if (permil < 500) return '-';
    if (permil < 750) return '+';
    return '#';
}

struct ResultadoDoMapa {
    std::vector<std::uint64_t> ocupadosPorFaixa;
    std::vector<std::uint64_t> clustersPorFaixa;
    std::uint64_t ocupados{0};
    std::uint64_t livres{0};
    std::uint64_t primeiroCluster{0};
    std::uint64_t totalVarrido{0};
    bool varreduraPorCluster{false};
};

int comandoMapa(const Argumentos& args) {
    auto c = abrirEMontar(args);
    const auto& v = c.volume.sistema->info();

    const auto faixasPedidas =
        static_cast<std::size_t>(args.opcaoNumero("faixas", 64));
    const auto limiteDeClusters = static_cast<std::uint64_t>(
        args.opcaoNumero("limite-de-clusters", 4000000));

    // O espaco livre pela contabilidade do PROPRIO sistema de arquivos. Serve
    // de referencia para conferir a varredura cluster a cluster feita abaixo:
    // duas vias para o mesmo numero, que e o que torna o resultado verificavel.
    std::printf("lendo a anotacao de espaco livre do volume...\n");
    const auto livre = c.volume.sistema->espacoLivre();

    ResultadoDoMapa r;
    r.primeiroCluster = v.primeiroClusterDeDados;
    r.totalVarrido = livre.totalDeClusters;
    const std::size_t faixas =
        std::max<std::size_t>(1, std::min<std::size_t>(
            faixasPedidas, static_cast<std::size_t>(std::min<std::uint64_t>(
                               livre.totalDeClusters, 100000))));
    r.ocupadosPorFaixa.assign(faixas, 0);
    r.clustersPorFaixa.assign(faixas, 0);

    const bool porCluster = livre.totalDeClusters <= limiteDeClusters;
    r.varreduraPorCluster = porCluster;

    // ---- a varredura, como TAREFA ----------------------------------------
    GerenciadorDeTarefas tarefas;
    const auto id = tarefas.submeter(
        "mapa-de-ocupacao",
        [&](ContextoDeTarefa& ctx) {
            ctx.relatarMensagem("varrendo a tabela de alocacao");
            const std::uint64_t total = r.totalVarrido;
            if (total == 0) return;

            if (porCluster) {
                // Caminho normal: pergunta o estado de CADA cluster. E o laco
                // proporcional ao tamanho do volume, e e por isso que ele esta
                // aqui dentro e nao no corpo do comando.
                //
                // A consulta e feita em LOTES, e a transicao
                // EXECUCAO -> ESPERA e marcada uma vez por lote, nao uma vez
                // por cluster. O motivo e de medicao: a tabela de alocacao e
                // lida do disco em blocos, de modo que apenas a primeira
                // consulta de cada bloco provoca E/S de verdade. Marcar espera
                // a cada cluster inventaria centenas de milhares de transicoes
                // que nao existem, e o custo de registra-las passaria a dominar
                // o tempo medido - o observador alterando o observado.
                constexpr std::uint64_t kLote = 4096;
                for (std::uint64_t base = 0; base < total; base += kLote) {
                    if (ctx.cancelada()) return;
                    const std::uint64_t fim = std::min(base + kLote, total);
                    ContextoDeTarefa::EmEspera espera(ctx, "lendo a tabela de alocacao");
                    for (std::uint64_t i = base; i < fim; ++i) {
                        const Cluster cluster = r.primeiroCluster + i;
                        const bool estaLivre = c.volume.sistema->clusterLivre(cluster);
                        const auto faixa = static_cast<std::size_t>(i * faixas / total);
                        ++r.clustersPorFaixa[faixa];
                        if (estaLivre) {
                            ++r.livres;
                        } else {
                            ++r.ocupados;
                            ++r.ocupadosPorFaixa[faixa];
                        }
                    }
                    ctx.relatarProgresso(fim, total);
                }
            } else {
                // Volume grande demais para uma pergunta por cluster. Em vez de
                // levar minutos, o mapa e montado a partir da tabela de
                // segmentos livres, que o sistema de arquivos ja entregou. O
                // resultado e o mesmo; o custo passa a ser proporcional ao
                // numero de segmentos, nao ao de clusters.
                for (std::size_t f = 0; f < faixas; ++f) {
                    const std::uint64_t inicio = f * total / faixas;
                    const std::uint64_t fim = (f + 1) * total / faixas;
                    r.clustersPorFaixa[f] = fim - inicio;
                    r.ocupadosPorFaixa[f] = fim - inicio;
                }
                for (const auto& s : livre.segmentosLivres) {
                    if (ctx.cancelada()) return;
                    const std::uint64_t base =
                        s.primeiroCluster >= r.primeiroCluster
                            ? s.primeiroCluster - r.primeiroCluster : 0;
                    for (std::uint64_t k = 0; k < s.quantidadeDeClusters; ++k) {
                        const std::uint64_t i = base + k;
                        if (i >= total) break;
                        const auto faixa = static_cast<std::size_t>(i * faixas / total);
                        if (r.ocupadosPorFaixa[faixa] > 0) --r.ocupadosPorFaixa[faixa];
                    }
                }
                r.livres = livre.clustersLivres;
                r.ocupados = livre.clustersOcupados;
            }
            ctx.relatarProgresso(total, total);
        },
        1);

    // O comando fica no papel de observador: le o progresso do descritor
    // enquanto a tarefa roda. E o mesmo que a interface grafica faz a cada
    // quadro, sem bloquear.
    std::uint64_t ultimoPorcento = 101;
    while (true) {
        const auto retrato = tarefas.tarefa(id);
        if (!retrato || retrato->estado == EstadoDaTarefa::Terminada) break;
        const auto porcento = static_cast<std::uint64_t>(retrato->fracaoConcluida * 100.0);
        if (porcento != ultimoPorcento) {
            ultimoPorcento = porcento;
            mostrarProgresso("varrendo", porcento, 100);
        }
        // Dormir aqui nao e preguica: sem isso o observador rouba processador
        // da tarefa que ele observa, e a ocupacao medida ficaria sem sentido.
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }
    tarefas.aguardar(id);
    limparProgresso();

    const auto estatisticas = tarefas.estatisticas();
    const auto retrato = tarefas.tarefa(id);

    // ---- o mapa -----------------------------------------------------------
    const auto clustersPorCelula =
        faixas > 0 ? (r.totalVarrido + faixas - 1) / faixas : 0;

    std::printf("MAPA DE OCUPACAO - %s, cluster de %s\n", v.sistemaDeArquivos.c_str(),
                tamanhoLegivel(v.bytesPorCluster).c_str());
    std::printf("%llu clusters de dados a partir do cluster %llu, em %zu celulas de %llu clusters\n\n",
                static_cast<unsigned long long>(r.totalVarrido),
                static_cast<unsigned long long>(r.primeiroCluster), faixas,
                static_cast<unsigned long long>(clustersPorCelula));

    const std::size_t porLinha = 64;
    for (std::size_t f = 0; f < faixas; f += porLinha) {
        const std::uint64_t clusterInicial =
            r.primeiroCluster + f * r.totalVarrido / faixas;
        std::printf("  %10llu  ", static_cast<unsigned long long>(clusterInicial));
        for (std::size_t k = f; k < std::min(f + porLinha, faixas); ++k) {
            std::putchar(celulaDaDensidade(r.ocupadosPorFaixa[k], r.clustersPorFaixa[k]));
        }
        std::putchar('\n');
    }

    std::printf(
        "\nlegenda (fracao de clusters OCUPADOS na celula)\n"
        "  .  nenhum       :  ate 25%%      -  ate 50%%\n"
        "  +  ate 75%%      #  ate 99%%      @  todos\n");

    // ---- os numeros -------------------------------------------------------
    std::printf("\nocupacao\n");
    std::printf("  clusters ocupados ........ %llu (%s)\n",
                static_cast<unsigned long long>(r.ocupados),
                tamanhoLegivel(r.ocupados * v.bytesPorCluster).c_str());
    std::printf("  clusters livres .......... %llu (%s)\n",
                static_cast<unsigned long long>(r.livres),
                tamanhoLegivel(r.livres * v.bytesPorCluster).c_str());
    std::printf("  ocupacao do volume ....... %.2f%%\n",
                r.totalVarrido ? 100.0 * static_cast<double>(r.ocupados) /
                                     static_cast<double>(r.totalVarrido)
                               : 0.0);

    // Conferencia das duas vias. Divergir nao e erro do programa: a contagem
    // do FSInfo da FAT32, por exemplo, e declaradamente uma DICA e pode estar
    // desatualizada. Dizer isso e mais util que esconder.
    if (r.varreduraPorCluster && r.livres != livre.clustersLivres) {
        std::printf(
            "  conferencia .............. a varredura achou %llu livres; a\n"
            "                             anotacao do volume (%s) diz %llu.\n"
            "                             A anotacao e uma DICA e pode estar\n"
            "                             desatualizada; a varredura e autoritativa.\n",
            static_cast<unsigned long long>(r.livres), livre.onde.c_str(),
            static_cast<unsigned long long>(livre.clustersLivres));
    } else if (r.varreduraPorCluster) {
        std::printf("  conferencia .............. a varredura cluster a cluster confere\n"
                    "                             com a anotacao do volume (%s)\n",
                    livre.onde.c_str());
    }

    // ---- as tres representacoes do espaco livre ---------------------------
    const char* nativa = "?";
    switch (livre.nativa) {
        case EspacoLivre::Representacao::Bitmap:            nativa = "bitmap"; break;
        case EspacoLivre::Representacao::ListaEncadeada:    nativa = "lista encadeada"; break;
        case EspacoLivre::Representacao::TabelaDeSegmentos: nativa = "tabela de segmentos"; break;
    }
    std::printf(
        "\ncontrole de espaco livre - o custo de cada representacao do slide\n"
        "  %-24s %-20s %s\n", "representacao", "custo", "tamanho neste volume");
    std::printf("  %-24s %-20s %s\n", "1. bitmap", "constante",
                tamanhoLegivel((livre.totalDeClusters + 7) / 8).c_str());
    char texto[64];
    std::snprintf(texto, sizeof texto, "%llu elos",
                  static_cast<unsigned long long>(livre.clustersLivres));
    std::printf("  %-24s %-20s %s\n", "2. lista encadeada", "cresce com o livre", texto);
    std::snprintf(texto, sizeof texto, "%zu pares (inicio, n)", livre.segmentosLivres.size());
    std::printf("  %-24s %-20s %s\n", "3. tabela de segmentos", "cresce com a frag.", texto);
    std::printf("  este volume usa nativamente a forma '%s' (%s)\n", nativa,
                livre.onde.c_str());

    // ---- fragmentacao externa ---------------------------------------------
    const auto maior = livre.maiorSegmentoLivre();
    std::printf("\nfragmentacao externa\n");
    std::printf("  segmentos livres ......... %zu\n", livre.segmentosLivres.size());
    std::printf("  maior segmento contiguo .. %llu clusters (%s)\n",
                static_cast<unsigned long long>(maior),
                tamanhoLegivel(maior * v.bytesPorCluster).c_str());
    if (livre.clustersLivres > 0) {
        std::printf("  maior / livre total ...... %.2f%%\n",
                    100.0 * static_cast<double>(maior) /
                        static_cast<double>(livre.clustersLivres));
    }

    // As duas ordenacoes que os slides cobram: first-fit por endereco,
    // best-fit por tamanho.
    if (!livre.segmentosLivres.empty()) {
        auto porEndereco = livre.segmentosLivres;
        auto porTamanho = livre.segmentosLivres;
        std::sort(porEndereco.begin(), porEndereco.end(),
                  [](const auto& a, const auto& b) {
                      return a.primeiroCluster < b.primeiroCluster;
                  });
        std::sort(porTamanho.begin(), porTamanho.end(),
                  [](const auto& a, const auto& b) {
                      return a.quantidadeDeClusters < b.quantidadeDeClusters;
                  });

        const std::size_t quantas = std::min<std::size_t>(5, porEndereco.size());
        std::printf(
            "\nlista de areas livres, nas duas ordenacoes do slide 11\n"
            "  %-38s %s\n", "first-fit (por endereco crescente)",
            "best-fit (por tamanho crescente)");
        for (std::size_t i = 0; i < quantas; ++i) {
            char esquerda[48];
            char direita[48];
            std::snprintf(esquerda, sizeof esquerda, "cluster %llu, %llu clusters",
                          static_cast<unsigned long long>(porEndereco[i].primeiroCluster),
                          static_cast<unsigned long long>(porEndereco[i].quantidadeDeClusters));
            std::snprintf(direita, sizeof direita, "cluster %llu, %llu clusters",
                          static_cast<unsigned long long>(porTamanho[i].primeiroCluster),
                          static_cast<unsigned long long>(porTamanho[i].quantidadeDeClusters));
            std::printf("  %-38s %s\n", esquerda, direita);
        }
        if (porEndereco.size() > quantas) {
            std::printf("  ... e mais %zu segmentos (use 'livres --segmentos')\n",
                        porEndereco.size() - quantas);
        }
    }

    // ---- a varredura como tarefa ------------------------------------------
    std::printf("\na varredura como tarefa\n");
    std::printf("  modo ..................... %s\n",
                r.varreduraPorCluster ? "pergunta por cluster (autoritativa)"
                                      : "a partir da tabela de segmentos (volume grande)");
    if (retrato) {
        std::printf("  tempo em execucao ........ %.1f ms\n", retrato->tempoDeProcessamentoMs);
        std::printf("  tempo em espera de E/S ... %.1f ms\n", retrato->tempoDeEsperaDeIoMs);
        std::printf("  transicoes de contexto ... %u\n", retrato->trocasDeContexto);
    }
    std::printf("  ocupacao do pool ......... %.1f%%\n", 100.0 * estatisticas.ocupacaoDoPool);

    if (c.pilha.cache != nullptr) {
        const auto cache = c.pilha.cache->estatisticas();
        std::printf("  taxa de acerto do cache .. %.2f%% (%llu acertos, %llu faltas)\n",
                    100.0 * cache.taxaDeAcerto(),
                    static_cast<unsigned long long>(cache.acertos),
                    static_cast<unsigned long long>(cache.faltas));
    }

    // ---- o paragrafo didatico ---------------------------------------------
    std::printf(
        "\nO que estes numeros significam: o espaco livre total e %s, mas o maior\n"
        "arquivo CONTIGUO que ainda cabe neste volume e de %s. Com alocacao\n"
        "contigua e esse o limite, e nao o espaco livre - e a fragmentacao\n"
        "externa dos slides 11 e 15, medida neste volume.\n",
        tamanhoLegivel(livre.clustersLivres * v.bytesPorCluster).c_str(),
        tamanhoLegivel(maior * v.bytesPorCluster).c_str());

    if (args.temOpcao("didatico")) {
        std::printf(
            "\n--- modo didatico -----------------------------------------------\n"
            "As tres representacoes acima descrevem o MESMO espaco livre, e e a\n"
            "conversao entre elas que mostra que sao representacoes, nao\n"
            "informacoes distintas. O bitmap custa um bit por cluster, sempre, e\n"
            "nada diz sobre AGRUPAMENTO: para achar espaco contiguo e preciso\n"
            "varrer. A lista encadeada custa proporcionalmente ao espaco LIVRE, e\n"
            "achar n blocos exige percorrer n elos. A tabela de segmentos custa\n"
            "proporcionalmente a FRAGMENTACAO: num volume recem-formatado ela tem\n"
            "uma linha so, e num volume muito usado ela pode ser maior que o\n"
            "bitmap.\n"
            "\n"
            "As duas ordenacoes da lista de areas livres sao o detalhe que os\n"
            "slides cobram: first-fit precisa da lista por ENDERECO crescente,\n"
            "para parar na primeira area suficiente; best-fit precisa da lista por\n"
            "TAMANHO, para achar a de menor sobra. Sao os mesmos dados em duas\n"
            "ordens, e a escolha da ordem e a escolha da estrategia.\n"
            "\n"
            "A varredura rodou como TAREFA, e nao no fluxo do comando, porque o\n"
            "custo dela cresce com o tamanho do volume: %llu consultas a tabela de\n"
            "alocacao neste caso. E o mesmo motivo pelo qual a interface grafica\n"
            "nao pode faze-la dentro do desenho de um quadro.\n",
            static_cast<unsigned long long>(r.varreduraPorCluster ? r.totalVarrido : 0));
    }
    return 0;
}

// ---------------------------------------------------------------------------
// alocacao: os tres esquemas dos slides sobre a estrutura real
// ---------------------------------------------------------------------------
int comandoAlocacao(const Argumentos& args) {
    if (args.posicionais.size() < 2) {
        throw std::invalid_argument("uso: alocacao <alvo> <caminho> [--particao=N] [--didatico]");
    }
    auto c = abrirEMontar(args);
    const std::string caminho = args.posicionais[1];

    const auto entrada = c.volume.sistema->localizar(caminho);
    if (!entrada) throw ErroDeEstrutura("nao encontrado: " + caminho);

    const auto& v = c.volume.sistema->info();
    const auto faixas = c.volume.sistema->faixasDe(*entrada);
    const auto fragmentos = c.volume.sistema->quantidadeDeFragmentos(*entrada);
    const bool ehFat = v.esquema == EsquemaDeAlocacao::Encadeada;

    std::printf("ALOCACAO DE %s\n\n", entrada->caminho.c_str());
    std::printf("  tamanho .................. %llu bytes (%s)\n",
                static_cast<unsigned long long>(entrada->tamanhoEmBytes),
                tamanhoLegivel(entrada->tamanhoEmBytes).c_str());
    std::printf("  alocado .................. %llu bytes (%s)\n",
                static_cast<unsigned long long>(entrada->tamanhoAlocadoEmBytes),
                tamanhoLegivel(entrada->tamanhoAlocadoEmBytes).c_str());
    std::printf("  cluster do volume ........ %s (%u setores)\n",
                tamanhoLegivel(v.bytesPorCluster).c_str(), v.setoresPorCluster);

    if (entrada->residente) {
        std::printf(
            "\n  CONTEUDO RESIDENTE. O arquivo e pequeno demais para valer um\n"
            "  cluster proprio e esta GUARDADO DENTRO do registro MFT, no proprio\n"
            "  atributo $DATA. Nao ha alocacao a mostrar: nenhum dos tres esquemas\n"
            "  do slide se aplica, porque nao houve bloco de dados algum alocado.\n"
            "  E o caso extremo do argumento do slide 16 sobre desperdicio: aqui o\n"
            "  sistema de arquivos evita o cluster inteiro.\n");
        return 0;
    }

    // ---- a estrutura real, faixa por faixa --------------------------------
    std::printf("\nESTRUTURA REAL: %s\n", ehFat ? "a cadeia encadeada da FAT"
                                                : "a lista de data runs do $DATA");
    std::printf(
        ehFat
            ? "Cada entrada da FAT contem o numero do PROXIMO cluster; a lista abaixo\n"
              "e essa cadeia percorrida, com os trechos contiguos agrupados. A ultima\n"
              "entrada da cadeia e o fim de cadeia (EOC, 0x0FFFFFF8 ou maior).\n\n"
            : "Cada data run e um par (comprimento, deslocamento relativo assinado) no\n"
              "atributo $DATA do registro MFT. O deslocamento e relativo ao run\n"
              "anterior, e por isso pode ser negativo: o arquivo pode voltar no disco.\n\n");

    std::printf("%-6s %-20s %-24s %16s %s\n", "faixa", "clusters", "LBA no volume",
                "offset no arq.", "observacao");
    std::uint64_t offset = 0;
    std::uint64_t saltos = 0;
    std::uint64_t distanciaTotal = 0;
    for (std::size_t i = 0; i < faixas.size(); ++i) {
        const auto& f = faixas[i];
        const std::uint64_t bytes = f.quantidadeDeClusters * v.bytesPorCluster;

        char clusters[32];
        char lbas[40];
        std::snprintf(clusters, sizeof clusters, "%llu-%llu",
                      static_cast<unsigned long long>(f.primeiroCluster),
                      static_cast<unsigned long long>(f.ultimoCluster()));
        if (f.esparsa) {
            std::snprintf(lbas, sizeof lbas, "%s", "- (nao ocupa disco)");
        } else {
            std::snprintf(lbas, sizeof lbas, "%llu-%llu",
                          static_cast<unsigned long long>(
                              c.volume.sistema->lbaDoCluster(f.primeiroCluster)),
                          static_cast<unsigned long long>(
                              c.volume.sistema->lbaDoCluster(f.ultimoCluster()) +
                              v.setoresPorCluster - 1));
        }

        std::string observacao;
        if (f.esparsa) {
            observacao = "buraco esparso";
        } else if (i > 0 && !faixas[i - 1].esparsa &&
                   f.primeiroCluster != faixas[i - 1].ultimoCluster() + 1) {
            ++saltos;
            const auto de = faixas[i - 1].ultimoCluster();
            const auto para = f.primeiroCluster;
            const std::uint64_t d = para > de ? para - de : de - para;
            distanciaTotal += d;
            observacao = "SALTO de " + std::to_string(d) + " clusters" +
                         (para < de ? " PARA TRAS" : "");
        }

        std::printf("%-6zu %-20s %-24s %16llu %s\n", i + 1, clusters, lbas,
                    static_cast<unsigned long long>(offset), observacao.c_str());
        offset += bytes;
    }

    // ---- a classificacao nos tres esquemas --------------------------------
    const char* classificacao = nullptr;
    const char* porque = nullptr;
    if (faixas.size() <= 1) {
        classificacao = "CONTIGUA";
        porque =
            "o arquivo ocupa uma unica faixa de clusters consecutivos. E o caso\n"
            "ideal do slide 15: um registro 'Arquivo | Bloco inicial | Extensao'\n"
            "basta para descreve-lo, e a leitura nao exige nenhum salto.";
    } else if (ehFat) {
        classificacao = "ENCADEADA FRAGMENTADA";
        porque =
            "o arquivo esta em mais de uma faixa e o registro da ligacao e um\n"
            "PONTEIRO POR BLOCO, dentro da FAT. Os pedacos sao os 'extents' do\n"
            "slide 15, e o esquema so permite acesso sequencial aos blocos.";
    } else {
        classificacao = "INDEXADA";
        porque =
            "o arquivo esta em mais de uma faixa e TODOS os ponteiros estao numa\n"
            "unica estrutura - a lista de data runs, dentro do registro MFT. E o\n"
            "'bloco de indice' do slide 15, e por isso o acesso direto a um bloco\n"
            "qualquer e possivel.";
    }

    std::printf("\nCLASSIFICACAO NOS TRES ESQUEMAS DO SLIDE 15\n");
    std::printf("  esquema do volume ........ %s\n", nomeDoEsquema(v.esquema));
    std::printf("  este arquivo ............. %s\n", classificacao);
    std::printf("  faixas ................... %zu\n", faixas.size());
    std::printf("  fragmentos (extents) ..... %zu\n", fragmentos);
    std::printf("  por que .................. ");
    {
        bool primeira = true;
        std::string linha;
        for (const char ch : std::string(porque)) {
            if (ch == '\n') {
                std::printf("%s%s\n", primeira ? "" : "                             ",
                            linha.c_str());
                linha.clear();
                primeira = false;
            } else {
                linha += ch;
            }
        }
        if (!linha.empty()) {
            std::printf("%s%s\n", primeira ? "" : "                             ",
                        linha.c_str());
        }
    }

    // ---- o custo de ler o arquivo -----------------------------------------
    const std::uint64_t clustersDoArquivo =
        v.bytesPorCluster > 0
            ? (entrada->tamanhoAlocadoEmBytes + v.bytesPorCluster - 1) / v.bytesPorCluster
            : 0;

    std::printf("\nCUSTO DE LER O ARQUIVO INTEIRO\n");
    std::printf("  clusters a transferir .... %llu\n",
                static_cast<unsigned long long>(clustersDoArquivo));
    std::printf("  saltos de cabecote ....... %llu\n",
                static_cast<unsigned long long>(saltos));
    if (saltos > 0) {
        std::printf("  distancia somada ......... %llu clusters (%s de deslocamento)\n",
                    static_cast<unsigned long long>(distanciaTotal),
                    tamanhoLegivel(distanciaTotal * v.bytesPorCluster).c_str());
        std::printf("  deslocamento medio ....... %.1f clusters por salto\n",
                    static_cast<double>(distanciaTotal) / static_cast<double>(saltos));
    } else {
        std::printf("  distancia somada ......... 0 (arquivo contiguo: leitura sequencial)\n");
    }

    std::printf("\nCUSTO DE LER O ULTIMO CLUSTER DIRETAMENTE (acesso direto, slide 14)\n");
    if (ehFat) {
        std::printf(
            "  %llu leituras de entrada da FAT, porque a alocacao encadeada obriga a\n"
            "  percorrer a cadeia do inicio ao fim: nao existe atalho para o\n"
            "  enesimo bloco. E o defeito que o slide 15 chama de 'so permite\n"
            "  acesso sequencial'.\n",
            static_cast<unsigned long long>(clustersDoArquivo));
    } else {
        std::printf(
            "  %zu somas de comprimento de data run, lidas de uma estrutura so, o\n"
            "  registro MFT. O bloco de indice da alocacao indexada permite acesso\n"
            "  DIRETO: o custo nao depende de quantos clusters o arquivo tem.\n",
            faixas.size());
    }

    if (args.temOpcao("didatico")) {
        std::printf(
            "\n--- modo didatico -----------------------------------------------\n"
            "Os slides apresentam tres esquemas de alocacao como alternativas de\n"
            "projeto. Este comando mostra que elas nao sao hipoteses: cada uma tem\n"
            "um sistema de arquivos real que a implementa, e o MESMO comando exibe\n"
            "as tres, porque fala com a interface SistemaDeArquivos e nao com a\n"
            "estrutura de disco de um deles.\n"
            "\n"
            "  contigua ... uma unica faixa. No NTFS, um unico data run; no limite,\n"
            "               a propria particao, descrita por LBA inicial e tamanho.\n"
            "  encadeada .. a FAT32: a entrada de 28 bits de cada cluster guarda o\n"
            "               NUMERO DO PROXIMO. O 'espaco gasto com o endereco do\n"
            "               proximo bloco' criticado no slide e a FAT inteira, e\n"
            "               como BPB_NumFATs vale 2, e gasto duas vezes.\n"
            "  indexada ... o NTFS: a lista de data runs reunida no registro MFT. No\n"
            "               ext4 o mesmo papel cabe ao i-node, com 12 ponteiros\n"
            "               diretos, um indireto, um duplo e um triplo.\n"
            "\n"
            "A conta de saltos acima e o que o slide 15 quer dizer com 'a\n"
            "fragmentacao ocasiona perda de tempo no acesso', e e tambem a\n"
            "justificativa da desfragmentacao: ela nao recupera espaco, ela\n"
            "elimina saltos.\n");
    }
    return 0;
}

// ---------------------------------------------------------------------------
// slack: a conta de desperdicio do slide 16, e os bytes
// ---------------------------------------------------------------------------
int comandoSlack(const Argumentos& args) {
    if (args.posicionais.size() < 2) {
        throw std::invalid_argument("uso: slack <alvo> <caminho> [--particao=N] [--total]");
    }
    auto c = abrirEMontar(args);
    const std::string caminho = args.posicionais[1];

    const auto entrada = c.volume.sistema->localizar(caminho);
    if (!entrada) throw ErroDeEstrutura("nao encontrado: " + caminho);

    const auto& v = c.volume.sistema->info();
    const std::uint64_t cluster = v.bytesPorCluster;
    if (cluster == 0) throw ErroDeEstrutura("tamanho de cluster invalido no volume");

    const std::uint64_t tamanho = entrada->tamanhoEmBytes;
    const std::uint64_t necessarios = (tamanho + cluster - 1) / cluster;
    const std::uint64_t alocadoPelaConta = necessarios * cluster;
    const std::uint64_t slack = entrada->slack();

    std::printf("SLACK SPACE DE %s\n\n", entrada->caminho.c_str());

    // A conta do slide, com os numeros nomeados como no slide.
    std::printf("a conta do slide 16\n");
    std::printf("  tamanho do arquivo ....... %llu bytes (%s)\n",
                static_cast<unsigned long long>(tamanho), tamanhoLegivel(tamanho).c_str());
    std::printf("  tamanho do cluster ....... %llu bytes (%s)\n",
                static_cast<unsigned long long>(cluster), tamanhoLegivel(cluster).c_str());
    std::printf("  clusters necessarios ..... teto(%llu / %llu) = %llu\n",
                static_cast<unsigned long long>(tamanho),
                static_cast<unsigned long long>(cluster),
                static_cast<unsigned long long>(necessarios));
    std::printf("  espaco alocado ........... %llu x %llu = %llu bytes (%s)\n",
                static_cast<unsigned long long>(necessarios),
                static_cast<unsigned long long>(cluster),
                static_cast<unsigned long long>(alocadoPelaConta),
                tamanhoLegivel(alocadoPelaConta).c_str());
    std::printf("  slack space .............. %llu - %llu = %llu bytes (%s)\n",
                static_cast<unsigned long long>(alocadoPelaConta),
                static_cast<unsigned long long>(tamanho),
                static_cast<unsigned long long>(alocadoPelaConta - tamanho),
                tamanhoLegivel(alocadoPelaConta - tamanho).c_str());
    std::printf("  desperdicio relativo ..... %.2f%% do espaco alocado\n",
                alocadoPelaConta ? 100.0 * static_cast<double>(alocadoPelaConta - tamanho) /
                                       static_cast<double>(alocadoPelaConta)
                                 : 0.0);

    std::printf("\no que a estrutura de disco diz\n");
    std::printf("  alocado, lido do disco ... %llu bytes (%s)\n",
                static_cast<unsigned long long>(entrada->tamanhoAlocadoEmBytes),
                tamanhoLegivel(entrada->tamanhoAlocadoEmBytes).c_str());
    std::printf("  slack, lido do disco ..... %llu bytes (%s)\n",
                static_cast<unsigned long long>(slack), tamanhoLegivel(slack).c_str());
    if (entrada->tamanhoAlocadoEmBytes != alocadoPelaConta && !entrada->residente) {
        std::printf(
            "  observacao ............... a conta e a estrutura divergem. Isso\n"
            "                             acontece quando o arquivo e esparso,\n"
            "                             comprimido ou residente - casos em que o\n"
            "                             espaco alocado nao e multiplo simples do\n"
            "                             cluster.\n");
    }

    // ---- hexdump dos bytes de slack ---------------------------------------
    if (entrada->residente) {
        std::printf(
            "\nO conteudo e RESIDENTE no registro MFT: nao ha ultimo cluster e nao\n"
            "ha slack de cluster a mostrar. O NTFS evita, neste caso, o desperdicio\n"
            "inteiro que o slide 16 descreve.\n");
    } else if (slack == 0) {
        std::printf("\nNao ha slack: o tamanho do arquivo e multiplo exato do cluster.\n");
    } else {
        const auto faixas = c.volume.sistema->faixasDe(*entrada);
        Cluster ultimo = 0;
        bool achou = false;
        for (const auto& f : faixas) {
            if (!f.esparsa) {
                ultimo = f.ultimoCluster();
                achou = true;
            }
        }
        if (!achou) {
            std::printf("\nNao foi possivel localizar o ultimo cluster do arquivo.\n");
        } else {
            const auto lba = c.volume.sistema->lbaDoCluster(ultimo);
            const auto dados =
                c.volume.dispositivo->ler(lba, v.setoresPorCluster, Prioridade::Interativa);
            const auto dentroDoCluster = static_cast<std::size_t>(tamanho % cluster);
            const std::size_t inicio = std::min(dentroDoCluster, dados.size());

            std::printf(
                "\nHEXDUMP DOS BYTES DE SLACK\n"
                "ultimo cluster do arquivo: %llu (LBA %llu do volume)\n"
                "o arquivo termina no byte %zu deste cluster; o resto e slack\n\n",
                static_cast<unsigned long long>(ultimo),
                static_cast<unsigned long long>(lba), inicio);

            std::vector<std::byte> recorte(dados.begin() + static_cast<std::ptrdiff_t>(inicio),
                                           dados.end());
            const auto limite = static_cast<std::size_t>(args.opcaoNumero("n", 256));
            if (recorte.size() > limite) recorte.resize(limite);
            std::fputs(formatarHexdump(recorte, inicio).c_str(), stdout);
            if (dados.size() - inicio > recorte.size()) {
                std::printf("... e mais %zu bytes de slack (use -n para ver mais)\n",
                            dados.size() - inicio - recorte.size());
            }

            bool tudoZero = true;
            for (std::size_t i = inicio; i < dados.size(); ++i) {
                if (dados[i] != std::byte{0}) tudoZero = false;
            }
            std::printf(
                tudoZero
                    ? "\nOs bytes de slack estao todos em zero: este volume foi\n"
                      "formatado por este programa e a area nunca foi usada.\n"
                    : "\nOs bytes de slack NAO estao em zero: sao residuos de conteudo\n"
                      "anterior. O sistema de arquivos nao limpa o cluster ao aloca-lo,\n"
                      "so registra o novo tamanho - e por isso que o slack space e\n"
                      "material de pericia, e nao apenas desperdicio.\n");
        }
    }

    // ---- o desperdicio do volume inteiro, como tarefa ---------------------
    if (!args.temOpcao("sem-total")) {
        std::printf("\nsomando o slack de TODOS os arquivos do volume...\n");

        struct Soma {
            std::uint64_t arquivos{0};
            std::uint64_t diretorios{0};
            std::uint64_t residentes{0};
            std::uint64_t somaTamanho{0};
            std::uint64_t somaAlocado{0};
            std::uint64_t somaSlack{0};
            std::uint64_t maiorSlack{0};
            std::string arquivoDoMaiorSlack;
        } soma;

        GerenciadorDeTarefas tarefas;
        const auto id = tarefas.submeter(
            "soma-do-slack-do-volume",
            [&](ContextoDeTarefa& ctx) {
                std::uint64_t vistos = 0;
                ContextoDeTarefa::EmEspera espera(ctx, "percorrendo a tabela de arquivos");
                c.volume.sistema->percorrerTudo([&](const EntradaDeDiretorio& e) {
                    if (ctx.cancelada()) return false;
                    ++vistos;
                    if ((vistos & 0xFF) == 0) ctx.relatarProgresso(vistos, 0);
                    if (e.ehDiretorio) {
                        ++soma.diretorios;
                        return true;
                    }
                    ++soma.arquivos;
                    if (e.residente) ++soma.residentes;
                    soma.somaTamanho += e.tamanhoEmBytes;
                    soma.somaAlocado += e.tamanhoAlocadoEmBytes;
                    const auto s = e.slack();
                    soma.somaSlack += s;
                    if (s > soma.maiorSlack) {
                        soma.maiorSlack = s;
                        soma.arquivoDoMaiorSlack = e.caminho;
                    }
                    return true;
                });
            },
            1);
        tarefas.aguardar(id);

        const auto retrato = tarefas.tarefa(id);
        if (retrato && retrato->mensagem.rfind("erro:", 0) == 0) {
            std::printf("  a varredura falhou: %s\n", retrato->mensagem.c_str());
            return 0;
        }

        std::printf("\nDESPERDICIO TOTAL DO VOLUME\n");
        std::printf("  arquivos ................. %llu (%llu diretorios, %llu residentes)\n",
                    static_cast<unsigned long long>(soma.arquivos),
                    static_cast<unsigned long long>(soma.diretorios),
                    static_cast<unsigned long long>(soma.residentes));
        std::printf("  soma dos tamanhos ........ %s\n",
                    tamanhoLegivel(soma.somaTamanho).c_str());
        std::printf("  soma do alocado .......... %s\n",
                    tamanhoLegivel(soma.somaAlocado).c_str());
        std::printf("  slack total .............. %s\n",
                    tamanhoLegivel(soma.somaSlack).c_str());
        if (soma.somaAlocado > 0) {
            std::printf("  desperdicio do volume .... %.2f%% do espaco alocado\n",
                        100.0 * static_cast<double>(soma.somaSlack) /
                            static_cast<double>(soma.somaAlocado));
        }
        if (soma.arquivos > 0) {
            std::printf("  slack medio por arquivo .. %s  (a teoria diz meio cluster: %s)\n",
                        tamanhoLegivel(soma.somaSlack / soma.arquivos).c_str(),
                        tamanhoLegivel(cluster / 2).c_str());
        }
        if (!soma.arquivoDoMaiorSlack.empty()) {
            std::printf("  maior slack .............. %s em %s\n",
                        tamanhoLegivel(soma.maiorSlack).c_str(),
                        soma.arquivoDoMaiorSlack.c_str());
        }

        std::printf(
            "\nO slack medio por arquivo e a medida direta da previsao do slide 16:\n"
            "como o ultimo cluster de cada arquivo fica parcialmente usado, o\n"
            "desperdicio esperado e de MEIO CLUSTER por arquivo. Dobrar o tamanho\n"
            "do cluster dobra esse numero - e a tabela de eficiencia da FAT16, que\n"
            "cai de 98%% com cluster de 2 KB para 56%% com cluster de 64 KB.\n");
    }

    if (args.temOpcao("didatico")) {
        std::printf(
            "\n--- modo didatico -----------------------------------------------\n"
            "Slack space e o nome que o slide 16 da a FRAGMENTACAO INTERNA: o\n"
            "espaco perdido DENTRO da unidade de alocacao. E diferente da\n"
            "fragmentacao externa dos slides 11 e 15, que e o espaco perdido ENTRE\n"
            "as unidades, e que o comando mapa mede.\n"
            "\n"
            "A causa e a regra do slide 16 de que um cluster nao pode pertencer a\n"
            "mais de um arquivo. Sem ela, nao haveria desperdicio - e tambem nao\n"
            "haveria como dizer de quem e um cluster, que e o que o comando dono\n"
            "responde.\n"
            "\n"
            "O compromisso e o mesmo do tamanho da pagina na unidade 12: cluster\n"
            "pequeno desperdica menos mas exige tabela de alocacao maior e mais\n"
            "idas ao disco; cluster grande faz o inverso. A FAT16 precisou de\n"
            "clusters grandes por ter apenas 16 bits de endereco, e e por isso que\n"
            "a FAT32, com 28 bits, pode voltar a clusters pequenos.\n");
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Registro
// ---------------------------------------------------------------------------
const RegistraComando regMapa{{
    "mapa",
    "mapa de ocupacao de clusters e fragmentacao do espaco livre",
    "mapa <alvo> [--particao=N] [--faixas=N] [--didatico]",
    comandoMapa,
}};

const RegistraComando regAlocacao{{
    "alocacao",
    "os tres esquemas de alocacao do slide sobre um arquivo real",
    "alocacao <alvo> <caminho> [--particao=N] [--didatico]",
    comandoAlocacao,
}};

const RegistraComando regSlack{{
    "slack",
    "a conta de desperdicio do slide 16, com os bytes de slack",
    "slack <alvo> <caminho> [--particao=N] [-n bytes] [--sem-total]",
    comandoSlack,
}};

}  // namespace
}  // namespace disco::cli
