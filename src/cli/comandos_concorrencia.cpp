// ---------------------------------------------------------------------------
// src/cli/comandos_concorrencia.cpp  -  tarefas, travas e banqueiro
//
// Os tres comandos da unidade de processos. Nenhum deles simula: os `tarefas`
// executam uma varredura real do volume, as `travas` disputam os recursos que
// a edicao de um arquivo de fato precisa, e o `banqueiro` concede as quotas
// que o programa usa de verdade.
//
//      tarefas    PCB, estados, transicoes nomeadas, filas de prontos e de
//                 espera, perfil CPU-bound x I/O-bound e ocupacao do pool -
//                 com --comparar reproduzindo os 30% x 90% do slide 05
//      travas     um impasse provocado de proposito, o grafo de alocacao, as
//                 quatro condicoes de Coffman, a reducao de grafo e a correcao
//      banqueiro  a tabela P/T/M, uma sequencia de pedidos e o veredito
//                 seguro / nao seguro de cada um
// ---------------------------------------------------------------------------
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "disco/cli/comando.hpp"
#include "disco/nucleo/gerenciador_tarefas.hpp"
#include "disco/nucleo/gerenciador_travas.hpp"

namespace disco::cli {
namespace {

[[nodiscard]] const char* nomeDoPerfil(PerfilDaTarefa p) {
    switch (p) {
        case PerfilDaTarefa::CpuBound:   return "CPU-bound";
        case PerfilDaTarefa::IoBound:    return "I/O-bound";
        case PerfilDaTarefa::Indefinido: return "indefinido";
    }
    return "?";
}

// ===========================================================================
// tarefas
// ===========================================================================

/// O item de trabalho da varredura: um arquivo do volume, com o LBA do seu
/// primeiro cluster. A lista e montada antes da parte concorrente porque a
/// travessia da tabela de arquivos nao e reentrante; o que se paraleliza e a
/// LEITURA, que desce pela pilha de dispositivos e essa sim e segura para
/// varias threads.
struct ItemDeTrabalho {
    std::string caminho;
    Lba lba{0};
    std::uint64_t slack{0};
    bool temDados{false};
};

/// Resultado de uma execucao do MESMO trabalho, em um dos dois modos.
struct Execucao {
    std::string modo;
    EstatisticasDeTarefas estatisticas;
    std::vector<RetratoDaTarefa> tarefas;
    std::vector<EventoDaTarefa> eventos;
    std::uint64_t somaDeSlack{0};
    std::uint64_t setoresLidos{0};
    std::uint64_t somaDeVerificacao{0};
};

/// Executa a varredura. `monotarefa` decide se o trabalho roda numa thread so
/// ou no pool - o corpo das tarefas e o mesmo nos dois casos, e e isso que faz
/// a comparacao significar algo.
[[nodiscard]] Execucao executarVarredura(const std::vector<ItemDeTrabalho>& itens,
                                         const DispositivoPtr& dispositivo,
                                         std::size_t setoresPorLeitura,
                                         std::size_t divisoes, bool monotarefa,
                                         bool mostrarAoVivo) {
    Execucao e;
    e.modo = monotarefa ? "monotarefa" : "multitarefa";

    GerenciadorDeTarefas::Config cfg;
    // Em modo monotarefa o pool tem UMA thread. Nao e detalhe: o corpo roda na
    // thread que submeteu, e a unica thread do pool existe apenas para atender
    // um eventual FORK, que o pai imediatamente aguarda com JOIN. O resultado e
    // que nunca ha duas coisas em execucao ao mesmo tempo, que e a definicao de
    // monoprogramavel.
    cfg.threads = monotarefa ? 1 : 0;
    cfg.capacidadeDaFila = 64;
    cfg.registrarEventos = true;

    GerenciadorDeTarefas gerente(cfg);
    gerente.definirModoMonotarefa(monotarefa);

    std::vector<std::uint64_t> ids;
    std::vector<std::uint64_t> somas(divisoes, 0);
    std::vector<std::uint64_t> verificacoes(divisoes, 0);
    std::vector<std::uint64_t> setores(divisoes, 0);

    for (std::size_t d = 0; d < divisoes; ++d) {
        const auto primeiro = itens.size() * d / divisoes;
        const auto ultimo = itens.size() * (d + 1) / divisoes;
        ids.push_back(gerente.submeter(
            "soma-slack-" + std::to_string(d + 1),
            [&, d, primeiro, ultimo](ContextoDeTarefa& ctx) {
                for (std::size_t i = primeiro; i < ultimo; ++i) {
                    if (ctx.cancelada()) return;
                    const ItemDeTrabalho& item = itens[i];
                    somas[d] += item.slack;
                    if (!item.temDados) continue;

                    // A PARTE I/O-BOUND: a thread entra em ESPERA, desce a
                    // pilha de dispositivos e volta a PRONTA quando a leitura
                    // termina. E a transicao execucao -> espera -> pronta do
                    // slide 07, registrada por nome.
                    std::vector<std::byte> bytes;
                    {
                        ContextoDeTarefa::EmEspera espera(
                            ctx, "lendo o primeiro cluster de " + item.caminho);
                        bytes = dispositivo->ler(item.lba, setoresPorLeitura,
                                                 Prioridade::Lote);
                    }
                    setores[d] += setoresPorLeitura;

                    // A PARTE CPU-BOUND: uma soma de verificacao sobre os bytes
                    // lidos, em memoria, sem tocar o dispositivo. E o
                    // contrapeso que faz o perfil medido ter dois lados.
                    std::uint64_t soma = 0;
                    for (const std::byte b : bytes) {
                        soma = soma * 1000003u + std::to_integer<unsigned>(b);
                    }
                    verificacoes[d] ^= soma;

                    ctx.relatarProgresso(i - primeiro + 1, ultimo - primeiro);
                }
            },
            1));
    }

    // Enquanto o trabalho roda, o estado vivo. E o "ps interno" pedido: o
    // comando le os descritores sem travar o nucleo, exatamente como a
    // interface grafica faria a cada quadro.
    if (mostrarAoVivo) {
        std::printf("\nDURANTE a varredura (amostras do estado do pool)\n");
        std::printf("  %-8s %-8s %-8s %-10s %-8s %-10s %s\n", "exec.", "prontas",
                    "espera", "bloq.", "term.", "ocupacao", "fila de prontos");
        for (int amostra = 0; amostra < 6; ++amostra) {
            const auto est = gerente.estatisticas();
            if (est.tarefasTerminadas == est.tarefasCriadas && amostra > 0) break;
            const auto prontos = gerente.filaDeProntos();
            std::string fila;
            for (const auto id : prontos) {
                if (!fila.empty()) fila += " ";
                fila += std::to_string(id);
            }
            if (fila.empty()) fila = "(vazia)";
            std::printf("  %-8zu %-8zu %-8zu %-10zu %-8zu %-10.1f %s\n",
                        est.tarefasEmExecucao, est.tarefasProntas, est.tarefasEmEspera,
                        est.tarefasBloqueadas, est.tarefasTerminadas,
                        100.0 * est.ocupacaoDoPool, fila.c_str());
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
    }

    for (const auto id : ids) gerente.aguardar(id);
    gerente.aguardarTodas();

    e.estatisticas = gerente.estatisticas();
    e.tarefas = gerente.tarefas();
    e.eventos = gerente.eventos();
    for (std::size_t d = 0; d < divisoes; ++d) {
        e.somaDeSlack += somas[d];
        e.setoresLidos += setores[d];
        e.somaDeVerificacao ^= verificacoes[d];
    }
    return e;
}

void imprimirTabelaDePcb(const Execucao& e) {
    std::printf("\nDESCRITORES DE TAREFA (o PCB do slide 07)\n");
    std::printf("  %-4s %-4s %-22s %-11s %-11s %9s %9s %9s %6s %6s\n", "id", "pai",
                "nome", "estado", "perfil", "exec.ms", "espera.ms", "turn.ms",
                "preem.", "trocas");
    for (const auto& t : e.tarefas) {
        std::printf("  %-4llu %-4llu %-22.22s %-11s %-11s %9.1f %9.1f %9.1f %6u %6u\n",
                    static_cast<unsigned long long>(t.id),
                    static_cast<unsigned long long>(t.idDoPai), t.nome.c_str(),
                    nomeDoEstado(t.estado), nomeDoPerfil(t.perfil),
                    t.tempoDeProcessamentoMs, t.tempoDeEsperaDeIoMs, t.turnaroundMs,
                    t.preempcoes, t.trocasDeContexto);
    }
}

void imprimirTransicoes(const Execucao& e) {
    // Contagem por nome de transicao. A verificacao que vale: a soma de
    // WakeUp tem de casar com a de PedidoDeEntradaSaida, e ESPERA -> EXECUCAO
    // nao pode aparecer nenhuma vez.
    struct Contagem { const char* nome; std::size_t quantas; };
    Contagem contagens[] = {
        {nomeDaTransicao(TransicaoDaTarefa::Criacao), 0},
        {nomeDaTransicao(TransicaoDaTarefa::Dispatch), 0},
        {nomeDaTransicao(TransicaoDaTarefa::TimeRunOut), 0},
        {nomeDaTransicao(TransicaoDaTarefa::PedidoDeEntradaSaida), 0},
        {nomeDaTransicao(TransicaoDaTarefa::WakeUp), 0},
        {nomeDaTransicao(TransicaoDaTarefa::Bloqueio), 0},
        {nomeDaTransicao(TransicaoDaTarefa::Desbloqueio), 0},
        {nomeDaTransicao(TransicaoDaTarefa::Suspensao), 0},
        {nomeDaTransicao(TransicaoDaTarefa::Retomada), 0},
        {nomeDaTransicao(TransicaoDaTarefa::Termino), 0},
    };
    std::size_t esperaParaExecucao = 0;
    for (const auto& ev : e.eventos) {
        const auto i = static_cast<std::size_t>(ev.transicao);
        if (i < std::size(contagens)) ++contagens[i].quantas;
        if (ev.de == EstadoDaTarefa::Espera && ev.para == EstadoDaTarefa::Execucao) {
            ++esperaParaExecucao;
        }
    }

    std::printf("\nTRANSICOES DE ESTADO, pelos nomes do slide 07\n");
    for (const auto& ct : contagens) {
        if (ct.quantas == 0) continue;
        std::printf("  %-24s %zu\n", ct.nome, ct.quantas);
    }
    std::printf("  %-24s %zu  %s\n", "espera -> execucao", esperaParaExecucao,
                esperaParaExecucao == 0
                    ? "(correto: essa transicao NAO existe no diagrama)"
                    : "(ERRO: o diagrama do slide nao a permite)");
    std::printf("  total de eventos registrados: %zu\n", e.eventos.size());
}

int comandoTarefas(const Argumentos& args) {
    auto pilha = abrirAlvo(args);
    auto volume = montarDaLinhaDeComando(args, pilha);
    const auto& v = volume.sistema->info();

    auto divisoes = static_cast<std::size_t>(std::max<long long>(1, args.opcaoNumero("divisoes", 8)));
    const bool comparar = args.temOpcao("comparar");
    const bool monotarefa = args.temOpcao("monotarefa");

    // ---- fase 1: a lista de trabalho -------------------------------------
    // Esta parte e sequencial por necessidade, nao por escolha: a travessia da
    // tabela de arquivos mantem estado interno e nao e reentrante. Ela tambem
    // demonstra FORK e JOIN, porque a tarefa coordenadora cria uma subtarefa de
    // conferencia e espera por ela.
    std::vector<ItemDeTrabalho> itens;
    {
        GerenciadorDeTarefas gerente;
        std::uint64_t conferidos = 0;
        const auto id = gerente.submeter(
            "varredura-da-tabela-de-arquivos",
            [&](ContextoDeTarefa& ctx) {
                {
                    ContextoDeTarefa::EmEspera espera(ctx, "percorrendo a tabela de arquivos");
                    volume.sistema->percorrerTudo([&](const EntradaDeDiretorio& entrada) {
                        if (ctx.cancelada()) return false;
                        if (entrada.ehDiretorio) return true;
                        ItemDeTrabalho item;
                        item.caminho = entrada.caminho;
                        item.slack = entrada.slack();
                        if (!entrada.residente && entrada.primeiroCluster != 0 &&
                            entrada.tamanhoAlocadoEmBytes > 0) {
                            item.lba = volume.sistema->lbaDoCluster(entrada.primeiroCluster);
                            item.temDados = true;
                        }
                        itens.push_back(std::move(item));
                        ctx.relatarProgresso(itens.size(), 0);
                        return true;
                    });
                }

                // FORK: a conferencia da lista roda como SUBTAREFA, e o pai
                // espera por ela com JOIN. E a arvore de processos do slide 07
                // com dois nos, no caminho real do comando.
                const auto filho = ctx.criarSubtarefa(
                    "conferencia-da-lista", [&](ContextoDeTarefa& filhoCtx) {
                        for (const auto& item : itens) {
                            if (filhoCtx.cancelada()) return;
                            if (item.temDados) ++conferidos;
                        }
                    });
                ctx.aguardar(filho);
            },
            1);
        gerente.aguardar(id);
        gerente.aguardarTodas();

        const auto retrato = gerente.tarefa(id);
        if (retrato && retrato->mensagem.rfind("erro:", 0) == 0) {
            throw ErroDeEstrutura("a varredura da tabela de arquivos falhou: " +
                                  retrato->mensagem);
        }

        // Mais divisoes que arquivos criaria tarefas sem trabalho, e o PCB delas
        // so mostraria o custo de criar e destruir.
        divisoes = std::max<std::size_t>(1, std::min(divisoes, itens.size()));

        std::printf("TAREFAS - varredura real do volume %s\n\n", v.sistemaDeArquivos.c_str());
        std::printf("  arquivos encontrados ..... %zu\n", itens.size());
        std::printf("  com dados em cluster ..... %llu\n",
                    static_cast<unsigned long long>(conferidos));
        std::printf("  trabalho por tarefa ...... ate %zu arquivo(s) (em %zu divisoes)\n",
                    (itens.size() + divisoes - 1) / divisoes, divisoes);
        std::printf(
            "  fase 1 ................... FORK de 1 subtarefa e JOIN concluidos\n"
            "                             (arvore de processos com 2 nos)\n");
    }

    if (itens.empty()) {
        std::printf("\nnenhum arquivo no volume: nao ha trabalho a distribuir.\n");
        return 0;
    }

    const auto setoresPorLeitura =
        std::max<std::size_t>(1, static_cast<std::size_t>(v.setoresPorCluster));

    // ---- fase 2: o trabalho concorrente ----------------------------------
    if (!comparar) {
        const auto e = executarVarredura(itens, volume.dispositivo, setoresPorLeitura, divisoes,
                                         monotarefa, true);

        std::printf("\nmodo ....................... %s\n", e.modo.c_str());
        std::printf("threads do pool ............ %zu\n", e.estatisticas.threadsDoPool);
        std::printf("tarefas criadas ............ %zu\n", e.estatisticas.tarefasCriadas);
        std::printf("setores lidos .............. %llu\n",
                    static_cast<unsigned long long>(e.setoresLidos));
        std::printf("slack somado ............... %s\n",
                    tamanhoLegivel(e.somaDeSlack).c_str());

        imprimirTabelaDePcb(e);
        imprimirTransicoes(e);

        std::printf("\nOCUPACAO DO POOL\n");
        std::printf("  tempo de parede .......... %.1f ms\n", e.estatisticas.tempoTotalMs);
        std::printf("  trocas de contexto ....... %llu\n",
                    static_cast<unsigned long long>(e.estatisticas.trocasDeContexto));
        std::printf("  preempcoes ............... %llu\n",
                    static_cast<unsigned long long>(e.estatisticas.preempcoes));
        std::printf("  ocupacao ................. %.1f%%\n",
                    100.0 * e.estatisticas.ocupacaoDoPool);

        std::printf(
            "\nA ocupacao e o tempo em que havia tarefa em EXECUCAO sobre o tempo de\n"
            "parede. Com o pool, enquanto uma tarefa espera a leitura de um cluster\n"
            "outra calcula a soma de verificacao da sua, e a fracao sobe. Rode com\n"
            "--comparar para ver os dois modos lado a lado.\n");
    } else {
        // ---- a comparacao do slide 05 -------------------------------------
        std::printf("\nexecutando o MESMO trabalho em modo monotarefa...\n");
        const auto mono = executarVarredura(itens, volume.dispositivo, setoresPorLeitura,
                                            divisoes, true, false);
        std::printf("executando o MESMO trabalho em modo multitarefa...\n");
        const auto multi = executarVarredura(itens, volume.dispositivo, setoresPorLeitura,
                                             divisoes, false, false);

        std::printf(
            "\nCOMPARACAO MONOTAREFA x MULTITAREFA\n"
            "mesmo corpo de tarefa, mesmo trabalho, mesma quantidade de leituras:\n"
            "muda apenas o paralelismo.\n\n");
        std::printf("  %-32s %16s %16s\n", "medida", "monotarefa", "multitarefa");
        std::printf("  %s\n", std::string(66, '-').c_str());
        std::printf("  %-32s %16zu %16zu\n", "threads do pool",
                    mono.estatisticas.threadsDoPool, multi.estatisticas.threadsDoPool);
        std::printf("  %-32s %16zu %16zu\n", "tarefas executadas",
                    mono.estatisticas.tarefasTerminadas,
                    multi.estatisticas.tarefasTerminadas);
        std::printf("  %-32s %16llu %16llu\n", "setores lidos",
                    static_cast<unsigned long long>(mono.setoresLidos),
                    static_cast<unsigned long long>(multi.setoresLidos));
        std::printf("  %-32s %16.1f %16.1f\n", "tempo de parede (ms)",
                    mono.estatisticas.tempoTotalMs, multi.estatisticas.tempoTotalMs);
        std::printf("  %-32s %16llu %16llu\n", "trocas de contexto",
                    static_cast<unsigned long long>(mono.estatisticas.trocasDeContexto),
                    static_cast<unsigned long long>(multi.estatisticas.trocasDeContexto));
        std::printf("  %-32s %15.1f%% %15.1f%%\n", "OCUPACAO DO POOL",
                    100.0 * mono.estatisticas.ocupacaoDoPool,
                    100.0 * multi.estatisticas.ocupacaoDoPool);
        std::printf("  %s\n", std::string(66, '-').c_str());

        const bool mesmoResultado = mono.somaDeSlack == multi.somaDeSlack &&
                                    mono.somaDeVerificacao == multi.somaDeVerificacao;
        std::printf(
            "  resultado do trabalho: %s\n"
            "  (slack somado: %s nos dois; soma de verificacao %s)\n",
            mesmoResultado ? "IDENTICO nos dois modos" : "DIVERGENTE - erro de sincronizacao",
            tamanhoLegivel(mono.somaDeSlack).c_str(),
            mesmoResultado ? "confere" : "DIVERGE");

        std::printf(
            "\nO slide 05 quantifica o ganho da multiprogramacao em cerca de 30%% de\n"
            "utilizacao de CPU no monoprogramavel contra cerca de 90%% no\n"
            "multiprogramavel. A medicao acima e a mesma conta, feita com o trabalho\n"
            "real de varrer este volume: em monotarefa a unica thread fica parada em\n"
            "cada espera de E/S, porque nao ha outra coisa pronta para ocupar o\n"
            "processador; com o pool, a espera de uma tarefa e o processamento de\n"
            "outra, e a fracao de tempo com trabalho em execucao sobe.\n");

        // A ocupacao e o tempo de parede contam historias diferentes, e o
        // relatorio precisa das duas. Num volume pequeno o trabalho dura
        // microssegundos e o custo de criar e coordenar threads domina.
        if (multi.estatisticas.tempoTotalMs >= mono.estatisticas.tempoTotalMs) {
            std::printf(
                "\nNeste volume, porem, o tempo de parede NAO caiu: o trabalho inteiro\n"
                "dura fracoes de milissegundo, e o custo de criar, despachar e\n"
                "sincronizar as threads e maior que a espera de E/S que elas\n"
                "sobrepoem. E o overhead que o slide 10 aponta como contrapeso de toda\n"
                "politica de multiprogramacao. A ocupacao mostra a forma do\n"
                "resultado; o ganho em tempo aparece num volume grande, como o disco\n"
                "do computador.\n");
        }

        imprimirTabelaDePcb(multi);
        imprimirTransicoes(multi);
    }

    // ---- as metricas da pilha de dispositivos ----------------------------
    if (pilha.cache != nullptr) {
        const auto cache = pilha.cache->estatisticas();
        std::printf("\nCACHE DE SETORES durante o trabalho\n");
        std::printf("  consultas ................ %llu\n",
                    static_cast<unsigned long long>(cache.consultas));
        std::printf("  acertos / faltas ......... %llu / %llu\n",
                    static_cast<unsigned long long>(cache.acertos),
                    static_cast<unsigned long long>(cache.faltas));
        std::printf("  taxa de acerto ........... %.2f%%\n", 100.0 * cache.taxaDeAcerto());
        std::printf("  substituicoes ............ %llu\n",
                    static_cast<unsigned long long>(cache.substituicoes));
        std::printf("  conjunto de trabalho ..... %zu blocos distintos (%zu molduras)\n",
                    cache.blocosDistintosReferenciados, cache.molduras);
    }
    if (pilha.escalonador != nullptr) {
        const auto esc = pilha.escalonador->estatisticas();
        std::printf("\nESCALONADOR DE E/S durante o trabalho\n");
        std::printf("  requisicoes .............. %llu\n",
                    static_cast<unsigned long long>(esc.requisicoes));
        std::printf("  maior fila observada ..... %zu requisicoes\n", esc.maiorFilaObservada);
        std::printf("  turnaround medio ......... %.3f ms\n", esc.turnaroundMedioMs);
        std::printf("  espera media ............. %.3f ms\n", esc.esperaMediaMs);
        std::printf("  deslocamento do cabecote . %llu LBA (%.1f por requisicao)\n",
                    static_cast<unsigned long long>(esc.deslocamentoTotalDoCabecote),
                    esc.deslocamentoMedio());
    }

    if (args.temOpcao("didatico")) {
        std::printf(
            "\n--- modo didatico -----------------------------------------------\n"
            "O que esta acontecendo, nos termos dos slides:\n"
            "\n"
            "A fase 1 percorre a tabela de arquivos. Ela e sequencial porque a\n"
            "travessia mantem estado interno; e tambem o lugar onde FORK e JOIN\n"
            "aparecem, com a tarefa coordenadora criando uma subtarefa de\n"
            "conferencia e esperando por ela - arvore de processos com dois nos.\n"
            "\n"
            "A fase 2 divide a lista entre tarefas irmas. Cada uma alterna duas\n"
            "naturezas: a leitura do primeiro cluster do arquivo, que e I/O-BOUND e\n"
            "leva a tarefa ao estado de ESPERA, e a soma de verificacao sobre os\n"
            "bytes lidos, que e CPU-BOUND e a mantem em EXECUCAO. O perfil impresso\n"
            "na tabela de PCB nao e declarado: sai da razao MEDIDA entre esses dois\n"
            "tempos, que e exatamente o criterio do slide 08.\n"
            "\n"
            "As threads compartilham o espaco de enderecamento - o cache de setores,\n"
            "o volume aberto, o contador de estatisticas. Por isso a tabela de\n"
            "molduras do cache e protegida por exclusao mutua: ela e a REGIAO\n"
            "CRITICA do programa, e a prova disso e a comparacao final, que confere\n"
            "se os dois modos chegaram ao MESMO resultado.\n");
    }
    return 0;
}

// ===========================================================================
// travas
// ===========================================================================

void imprimirGrafo(const std::vector<ArestaDoGrafo>& arestas) {
    if (arestas.empty()) {
        std::printf("  (o grafo esta vazio: nenhuma trava detida nem pedida)\n");
        return;
    }
    std::printf("  %-28s %-6s %-22s %s\n", "aresta", "modo", "significado", "ha quanto tempo");
    for (const auto& a : arestas) {
        char seta[72];
        if (a.alocado) {
            // Convencao do slide: seta que SAI do recurso e alocacao.
            std::snprintf(seta, sizeof seta, "%s -> tarefa %llu", nomeDoRecurso(a.recurso),
                          static_cast<unsigned long long>(a.idDaTarefa));
        } else {
            // Seta que CHEGA ao recurso e pedido.
            std::snprintf(seta, sizeof seta, "tarefa %llu -> %s",
                          static_cast<unsigned long long>(a.idDaTarefa),
                          nomeDoRecurso(a.recurso));
        }
        std::printf("  %-28s %-6s %-22s %.1f ms\n", seta,
                    a.modo == ModoDeTrava::Exclusivo ? "excl." : "comp.",
                    a.alocado ? "ALOCADO (sai do rec.)" : "REQUISITADO (chega)",
                    a.desdeMs);
    }
}

void imprimirDiagnostico(const DiagnosticoDeImpasse& dg) {
    std::printf("\nDIAGNOSTICO\n");
    std::printf("  ha impasse ............... %s\n", dg.haImpasse ? "SIM" : "nao");

    std::printf("\n  as quatro condicoes de Coffman, conferidas no estado atual\n");
    std::printf("    1. exclusao mutua ...... %s\n", dg.exclusaoMutua ? "SIM" : "nao");
    std::printf("    2. posse e espera ...... %s\n", dg.esperaPorRecurso ? "SIM" : "nao");
    std::printf("    3. nao-preempcao ....... %s\n", dg.naoPreempcao ? "SIM" : "nao");
    std::printf("    4. espera circular ..... %s\n", dg.esperaCircular ? "SIM" : "nao");
    std::printf(
        "    as quatro precisam valer AO MESMO TEMPO. As tres primeiras sao\n"
        "    verdadeiras em qualquer sistema com trava exclusiva; a quarta e a\n"
        "    que decide, e e a que a prevencao ataca.\n");

    if (!dg.ciclo.empty()) {
        std::printf("\n  o ciclo encontrado\n");
        for (const auto& a : dg.ciclo) {
            std::printf("    tarefa %llu %s %s\n",
                        static_cast<unsigned long long>(a.idDaTarefa),
                        a.alocado ? "<- detem   " : "-> espera  ",
                        nomeDoRecurso(a.recurso));
        }
    }

    if (!dg.passosDaReducao.empty()) {
        std::printf("\n  REDUCAO DE GRAFO, passo a passo\n");
        std::size_t n = 0;
        for (const auto& passo : dg.passosDaReducao) {
            std::printf("    %2zu. %s\n", ++n, passo.c_str());
        }
    }

    if (!dg.tarefasEmImpasse.empty()) {
        std::printf("\n  tarefas no grafo irredutivel:");
        for (const auto id : dg.tarefasEmImpasse) {
            std::printf(" %llu", static_cast<unsigned long long>(id));
        }
        std::printf("\n");
    }
}

int comandoTravas(const Argumentos& args) {
    const bool prevencao = args.temOpcao("prevencao");
    const bool mostrarDot = args.temOpcao("grafo");

    GerenciadorDeTravas::Config cfg;
    cfg.exigirOrdemTotal = prevencao;
    // A deteccao periodica fica DESLIGADA: quem detecta aqui e o comando, no
    // momento em que escolher, para que a saida mostre o impasse montado e nao
    // um impasse ja corrigido por uma thread de fundo antes de ser visto.
    cfg.detectarPeriodicamente = false;
    GerenciadorDeTravas travas(cfg);

    std::printf(
        "TRAVAS - impasse provocado de proposito sobre os recursos do programa\n"
        "\n"
        "Editar um arquivo exige, ao mesmo tempo, o VOLUME (para nao haver duas\n"
        "edicoes simultaneas) e a AREA DE DADOS (para gravar). Duas tarefas que\n"
        "pecam esses dois recursos em ORDENS OPOSTAS satisfazem as quatro\n"
        "condicoes de Coffman. Os recursos abaixo existem no programa; o cenario\n"
        "e que foi armado.\n"
        "\n"
        "  prevencao por ordem total .. %s\n"
        "  ordem total dos recursos ... ",
        prevencao ? "LIGADA" : "desligada");
    for (int i = 0; i <= static_cast<int>(Recurso::CacheDeSetoresR); ++i) {
        const auto r = static_cast<Recurso>(i);
        std::printf("%s%s", i == 0 ? "" : " < ", nomeDoRecurso(r));
    }
    std::printf("\n");

    // As duas tarefas sao threads de verdade, com ids de tarefa de verdade. A
    // tarefa A pede volume e depois area de dados; a B, o contrario.
    constexpr std::uint64_t kTarefaA = 101;
    constexpr std::uint64_t kTarefaB = 102;

    std::string erroA;
    std::string erroB;
    std::atomic<int> prontas{0};

    const auto corpo = [&](std::uint64_t id, Recurso primeiro, Recurso segundo,
                           std::string& erro) {
        try {
            auto g1 = travas.adquirir(id, primeiro, ModoDeTrava::Exclusivo);
            ++prontas;
            // Espera deliberada: as duas tarefas precisam estar com o primeiro
            // recurso na mao antes de pedirem o segundo. Sem isso, uma delas
            // terminaria antes de a outra comecar e nao haveria impasse algum -
            // o que, de resto, e a razao pela qual impasse e dificil de
            // reproduzir num programa real.
            while (prontas.load() < 2) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            auto g2 = travas.adquirir(id, segundo, ModoDeTrava::Exclusivo);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        } catch (const OrdemDeTravasViolada& e) {
            erro = std::string("OrdemDeTravasViolada: ") + e.what();
            ++prontas;  // libera a outra, que de todo modo nao vai impasse
        } catch (const ImpasseDetectado& e) {
            erro = std::string("ImpasseDetectado: ") + e.what();
        } catch (const std::exception& e) {
            erro = e.what();
        }
    };

    std::printf(
        "\nordem de aquisicao\n"
        "  tarefa %llu: %s depois %s\n"
        "  tarefa %llu: %s depois %s   <- ordem INVERTIDA, e a causa\n",
        static_cast<unsigned long long>(kTarefaA), nomeDoRecurso(Recurso::Volume),
        nomeDoRecurso(Recurso::AreaDeDados),
        static_cast<unsigned long long>(kTarefaB), nomeDoRecurso(Recurso::AreaDeDados),
        nomeDoRecurso(Recurso::Volume));

    std::thread a(corpo, kTarefaA, Recurso::Volume, Recurso::AreaDeDados, std::ref(erroA));
    std::thread b(corpo, kTarefaB, Recurso::AreaDeDados, Recurso::Volume, std::ref(erroB));

    // Tempo para o cenario se montar: as duas com um recurso cada e pedindo o
    // da outra.
    std::this_thread::sleep_for(std::chrono::milliseconds(120));

    std::printf("\nGRAFO DE ALOCACAO (convencao do slide 09)\n");
    const auto grafo = travas.grafoDeAlocacao();
    imprimirGrafo(grafo);

    const auto dg = travas.detectar();
    imprimirDiagnostico(dg);

    if (mostrarDot) {
        std::printf(
            "\nGRAFO EM DOT (para anexar ao relatorio: dot -Tpng grafo.dot -o grafo.png)\n"
            "%s\n",
            travas.grafoEmDot().c_str());
    }

    if (dg.haImpasse) {
        std::printf("\nCORRECAO\n");
        const auto vitima = travas.corrigirImpasse();
        if (vitima) {
            std::printf(
                "  vitima escolhida ......... tarefa %llu\n"
                "  criterio ................. MENOR CUSTO: menos recursos detidos e\n"
                "                             menos tempo de posse, isto e, menos\n"
                "                             trabalho investido. E a resposta a\n"
                "                             critica do slide a 'eliminacao de\n"
                "                             processos criticos de atualizacao'.\n",
                static_cast<unsigned long long>(*vitima));
        } else {
            std::printf("  nenhuma vitima elegivel encontrada\n");
        }
    }

    a.join();
    b.join();

    std::printf("\nDESFECHO DAS TAREFAS\n");
    std::printf("  tarefa %llu ............... %s\n",
                static_cast<unsigned long long>(kTarefaA),
                erroA.empty() ? "concluiu, com os dois recursos obtidos" : erroA.c_str());
    std::printf("  tarefa %llu ............... %s\n",
                static_cast<unsigned long long>(kTarefaB),
                erroB.empty() ? "concluiu, com os dois recursos obtidos" : erroB.c_str());

    const auto depois = travas.detectar();
    std::printf("  estado final ............. %s\n",
                depois.haImpasse ? "AINDA EM IMPASSE" : "sem impasse, recursos liberados");

    if (prevencao) {
        std::printf(
            "\nCOM A PREVENCAO LIGADA O IMPASSE NAO OCORRE.\n"
            "A quarta via do slide 09 - atacar a espera circular - e implementada\n"
            "como ORDEM TOTAL de aquisicao (o slide sugere usar um recurso por vez;\n"
            "a ordem total e a variante classica, que nao obriga a soltar o que ja\n"
            "se detem): os recursos tem ordem crescente e pedir\n"
            "um de ordem menor ou igual a de outro ja detido e RECUSADO na hora, com\n"
            "OrdemDeTravasViolada. A tarefa que tentou adquirir fora de ordem nao\n"
            "esperou por nada: ela recebeu um erro. O preco e que o programa passa a\n"
            "ter uma obrigacao de projeto - adquirir sempre na mesma ordem -, e e\n"
            "esse o efeito colateral que o slide registra para cada via de\n"
            "prevencao.\n");
    } else {
        std::printf(
            "\nCOM A PREVENCAO DESLIGADA O IMPASSE OCORRE, e foi detectado acima.\n"
            "Rode 'disco-cli travas --prevencao' para ver a mesma disputa, com as\n"
            "mesmas duas tarefas e os mesmos dois recursos, terminando sem impasse\n"
            "porque a aquisicao fora de ordem e recusada antes de haver espera.\n");
    }

    if (args.temOpcao("didatico")) {
        std::printf(
            "\n--- modo didatico -----------------------------------------------\n"
            "A convencao das setas e a do slide 09: a seta que CHEGA ao recurso e um\n"
            "pedido, a que SAI dele e uma alocacao. Com isso o grafo fica bipartido,\n"
            "tarefas de um lado e recursos do outro, e o impasse e um CICLO.\n"
            "\n"
            "A deteccao e feita por reducao de grafo. Eliminam-se sucessivamente os\n"
            "nos satisfaziveis - aqueles cujos pedidos podem ser atendidos com o que\n"
            "esta livre. Se o grafo reduzir por completo, nao ha impasse; o que\n"
            "sobrar e irredutivel e as tarefas que sobraram estao travadas.\n"
            "\n"
            "Das quatro vias de prevencao, o programa adota a quarta porque e a\n"
            "unica cujo efeito colateral ele pode pagar. Atacar a exclusao mutua\n"
            "exigiria um volume compartilhavel, que ele nao e. Atacar a posse e\n"
            "espera exigiria pedir todos os recursos de uma vez, deixando o volume\n"
            "travado durante a edicao inteira. Atacar a nao-preempcao significaria\n"
            "tomar a tabela de arquivos de quem esta no meio de uma escrita - isto\n"
            "e, corromper o sistema de arquivos para evitar um impasse.\n");
    }
    return dg.haImpasse && !prevencao ? 0 : 0;
}

// ===========================================================================
// banqueiro
// ===========================================================================

void imprimirTabelaDoBanqueiro(const Banqueiro& banqueiro) {
    const auto tabela = banqueiro.tabela();
    const auto disponivel = banqueiro.disponivel();
    const int tipos = static_cast<int>(RecursoContavel::Contagem);

    std::printf("  %-4s %-22s", "P", "tarefa");
    for (int i = 0; i < tipos; ++i) {
        const auto r = static_cast<RecursoContavel>(i);
        std::printf(" %14.14s", nomeDoRecursoContavel(r));
    }
    std::printf("\n");
    std::printf("  %-4s %-22s", "", "");
    for (int i = 0; i < tipos; ++i) std::printf(" %14s", "T / M = saldo");
    std::printf("\n");

    for (const auto& linha : tabela) {
        std::printf("  %-4llu %-22.22s", static_cast<unsigned long long>(linha.idDaTarefa),
                    linha.nomeDaTarefa.c_str());
        for (int i = 0; i < tipos; ++i) {
            const auto r = static_cast<RecursoContavel>(i);
            char celula[24];
            std::snprintf(celula, sizeof celula, "%d / %d = %d", linha.possui[i],
                          linha.totalMaximo[i], linha.aindaPodePedir(r));
            std::printf(" %14s", celula);
        }
        std::printf("\n");
    }

    std::printf("  %-4s %-22s", "", "DISPONIVEL");
    for (std::size_t i = 0; i < disponivel.size(); ++i) {
        char celula[24];
        std::snprintf(celula, sizeof celula, "%d", disponivel[i]);
        std::printf(" %14s", celula);
    }
    std::printf("\n");
}

int comandoBanqueiro(const Argumentos& args) {
    // O cenario reproduz a forma dos exercicios do slide 09: um conjunto fixo
    // de tarefas, cada uma declarando o maximo que vai pedir, e uma sequencia
    // de requisicoes avaliada uma a uma. Os recursos sao os do programa -
    // molduras de cache, buffers de leitura e descritores abertos -, e nao
    // unidades abstratas.
    const int total[static_cast<int>(RecursoContavel::Contagem)] = {10, 5, 4};
    Banqueiro banqueiro(total);

    struct Declaracao {
        std::uint64_t id;
        const char* nome;
        int maximo[static_cast<int>(RecursoContavel::Contagem)];
    };
    const Declaracao declaracoes[] = {
        {1, "mapa-de-ocupacao",   {7, 3, 2}},
        {2, "varredura-da-mft",   {4, 2, 2}},
        {3, "editor-hexadecimal", {5, 2, 1}},
    };

    std::printf(
        "ALGORITMO DO BANQUEIRO - quotas dos recursos contaveis do programa\n"
        "\n"
        "Cada tarefa declara, ao nascer, o MAXIMO que pode vir a pedir de cada\n"
        "recurso. O banqueiro so concede se o estado resultante for SEGURO: se,\n"
        "supondo que todas as tarefas pecam o maximo que ainda podem, existir uma\n"
        "ordem em que todas terminam. A tabela e a dos exercicios: P de processo,\n"
        "T do que tem, M do maximo, e o saldo M - T.\n\n");

    std::printf("recursos existentes no sistema\n");
    for (int i = 0; i < static_cast<int>(RecursoContavel::Contagem); ++i) {
        std::printf("  %-20s %d unidades\n",
                    nomeDoRecursoContavel(static_cast<RecursoContavel>(i)), total[i]);
    }

    for (const auto& d : declaracoes) {
        banqueiro.registrarTarefa(d.id, d.nome, d.maximo);
    }

    std::printf("\nESTADO INICIAL\n");
    imprimirTabelaDoBanqueiro(banqueiro);

    const auto inicial = banqueiro.avaliarEstado();
    std::printf("  estado ................... %s\n",
                inicial.estadoSeguro ? "SEGURO" : "NAO SEGURO");
    if (!inicial.sequenciaSegura.empty()) {
        std::printf("  sequencia segura ......... ");
        for (std::size_t i = 0; i < inicial.sequenciaSegura.size(); ++i) {
            std::printf("%s%llu", i == 0 ? "" : " -> ",
                        static_cast<unsigned long long>(inicial.sequenciaSegura[i]));
        }
        std::printf("\n");
    }

    // ---- a sequencia de pedidos -------------------------------------------
    struct Pedido {
        std::uint64_t id;
        RecursoContavel recurso;
        int quantidade;
        const char* comentario;
    };
    const Pedido pedidos[] = {
        {1, RecursoContavel::MolduraDeCache,  5, "pedido moderado: sobra folga"},
        {2, RecursoContavel::MolduraDeCache,  2, "ainda dentro do que o saldo cobre"},
        {3, RecursoContavel::MolduraDeCache,  2, "o disponivel comeca a apertar"},
        {1, RecursoContavel::MolduraDeCache,  2, "chega ao maximo declarado"},
        {2, RecursoContavel::MolduraDeCache,  2, "pedido que pode levar a estado nao seguro"},
        {3, RecursoContavel::BufferDeLeitura, 2, "outro recurso, outra coluna"},
        {2, RecursoContavel::DescritorAberto, 2, "ultimo recurso contavel"},
    };

    std::printf("\nSEQUENCIA DE PEDIDOS\n");
    std::printf("  %-4s %-20s %-6s %-10s %-8s %s\n", "P", "recurso", "pede", "veredito",
                "estado", "sequencia segura");
    std::printf("  %s\n", std::string(96, '-').c_str());

    std::vector<std::string> explicacoes;
    for (const auto& p : pedidos) {
        const auto veredito = banqueiro.pedir(p.id, p.recurso, p.quantidade);

        std::string sequencia;
        for (std::size_t i = 0; i < veredito.sequenciaSegura.size(); ++i) {
            if (i != 0) sequencia += " -> ";
            sequencia += std::to_string(veredito.sequenciaSegura[i]);
        }
        if (sequencia.empty()) sequencia = "(nenhuma)";

        std::printf("  %-4llu %-20.20s %-6d %-10s %-8s %s\n",
                    static_cast<unsigned long long>(p.id),
                    nomeDoRecursoContavel(p.recurso), p.quantidade,
                    veredito.concedido ? "CONCEDIDO" : "recusado",
                    veredito.estadoSeguro ? "seguro" : "NAO SEG.", sequencia.c_str());

        if (!veredito.concedido && !veredito.explicacao.empty()) {
            explicacoes.push_back("tarefa " + std::to_string(p.id) + ", " +
                                  nomeDoRecursoContavel(p.recurso) + ": " +
                                  veredito.explicacao);
        }
    }
    std::printf("  %s\n", std::string(96, '-').c_str());

    std::printf("\nESTADO FINAL\n");
    imprimirTabelaDoBanqueiro(banqueiro);

    if (!explicacoes.empty()) {
        std::printf("\nPEDIDOS RECUSADOS, com o motivo\n");
        for (const auto& e : explicacoes) {
            std::printf("  - %s\n", e.c_str());
        }
    }

    std::printf(
        "\nUma recusa acima nao significa que faltava recurso: significa que\n"
        "CONCEDER levaria a um estado em que nao ha ordem garantida de termino. O\n"
        "banqueiro bloqueia a tarefa mesmo havendo unidade disponivel, e e esse o\n"
        "carater CONSERVATIVO que os slides apontam como defeito do algoritmo,\n"
        "junto com a exigencia de numero fixo de processos e recursos e com a\n"
        "dificuldade de declarar o maximo de antemao.\n");

    if (args.temOpcao("didatico")) {
        std::printf(
            "\n--- modo didatico -----------------------------------------------\n"
            "A regra do slide 09, aplicada a cada pedido: supoe-se o atendimento e\n"
            "supoe-se que TODAS as tarefas nao bloqueadas, inclusive a pedinte,\n"
            "requisitem o maximo que ainda podem. Sobre essa situacao - a pior\n"
            "possivel - roda-se o algoritmo de deteccao. Se ainda assim existe uma\n"
            "ordem em que todas terminam, o estado e seguro e o recurso e entregue.\n"
            "\n"
            "A sequencia segura impressa em cada linha e a PROVA do veredito, e e\n"
            "exatamente a ordem de termino que o exercicio pede que o aluno escreva.\n"
            "Quando a coluna aparece vazia, nao e omissao: e a constatacao de que\n"
            "nenhuma ordem serve.\n"
            "\n"
            "A diferenca entre este comando e o comando travas e a diferenca entre\n"
            "PREVENCAO e DETECCAO. O banqueiro impede que o estado perigoso seja\n"
            "alcancado, ao custo de recusar pedidos inofensivos. O gerenciador de\n"
            "travas deixa o impasse acontecer e o encontra depois, ao custo de\n"
            "percorrer o grafo e de sacrificar uma vitima.\n");
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Registro
// ---------------------------------------------------------------------------
const RegistraComando regTarefas{{
    "tarefas",
    "varredura real do volume mostrando PCB, estados e ocupacao do pool",
    "tarefas <alvo> [--particao=N] [--monotarefa] [--comparar] [--divisoes=N]",
    comandoTarefas,
}};

const RegistraComando regTravas{{
    "travas",
    "impasse provocado, grafo de alocacao, Coffman, reducao e correcao",
    "travas [--prevencao] [--grafo] [--didatico]",
    comandoTravas,
}};

const RegistraComando regBanqueiro{{
    "banqueiro",
    "tabela P/T/M e o veredito seguro / nao seguro de cada pedido",
    "banqueiro [--didatico]",
    comandoBanqueiro,
}};

}  // namespace
}  // namespace disco::cli
