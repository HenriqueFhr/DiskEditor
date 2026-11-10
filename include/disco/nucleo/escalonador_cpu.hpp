#pragma once
// ---------------------------------------------------------------------------
// disco/nucleo/escalonador_cpu.hpp  -  CAMADA 0 (nucleo de apoio)
//
// Escalonador de PROCESSOS sobre a CPU, deterministico, em tempo discreto.
//
// O `EscalonadorDeIO` da camada 1 aplica as politicas do slide 10 a
// REQUISICOES DE DISCO. Este modulo aplica as mesmas politicas ao objeto que o
// slide de fato descreve: PROCESSOS disputando UM processador, cada um com o
// seu descritor (chegada, rajadas de CPU intercaladas com rajadas de E/S,
// prioridade). Politicas:
//
//   nao preemptivas   FIFO, SJF, prioridade nao preemptiva
//   preemptivas       SRTF (SJF preemptivo), circular com quantum, prioridade
//                     preemptiva, multiplas filas, multiplas filas com
//                     realimentacao
//
// O que e SIMULADO e o que e MEDIDO. O escalonador e uma simulacao: o tempo e
// um contador inteiro ("unidades de tempo", u.t.), e nenhum processo do
// hospedeiro e escalonado por ele. A simulacao e deliberada - e o unico modo
// de o resultado ser deterministico e conferivel contra a conta feita a mao
// nos exercicios. A ligacao com o programa real esta nas CARGAS: o comando
// `cpu --medir` executa tarefas reais do DiskEditor sobre uma imagem, mede as
// rajadas de CPU e de E/S de cada uma com relogio de alta resolucao e entrega
// as rajadas medidas a este simulador (ver src/cli/comandos_cpu.cpp).
//
// O modelo de estados e o mesmo do `GerenciadorDeTarefas` (slide 07): os
// processos passam por Nova, Pronta, Execucao, Espera e Terminada, e cada
// passagem e registrada com o nome do slide (criacao, dispatch, timerunout,
// pedido de E/S, wakeup, termino).
//
// Convencoes, fixadas aqui porque o resultado de um exercicio depende delas:
//
//   1. O tempo e inteiro. Uma rajada de N u.t. ocupa os intervalos
//      [t, t+1), ..., [t+N-1, t+N).
//   2. Num mesmo instante t, a ordem de entrada na fila de prontos e:
//      (a) processos que CHEGAM em t, pela ordem da carga;
//      (b) processos que TERMINAM E/S em t, pela ordem da carga;
//      (c) o processo que perdeu a CPU em t (fim de quantum ou preempcao).
//      E a convencao usual dos livros para o circular: quem chega no mesmo
//      instante em que o quantum de outro esgota entra na fila antes dele.
//   3. Empate na escolha (mesma rajada no SJF, mesma prioridade): vence quem
//      entrou primeiro na fila de prontos; persistindo, o de menor indice na
//      carga. Uma preempcao so ocorre por desigualdade ESTRITA.
//   4. Prioridade: por padrao, MENOR numero = MAIOR prioridade. O slide nao
//      fixa a convencao; `maiorNumeroEhMaiorPrioridade` inverte.
//   5. A E/S e atendida em paralelo, sem fila de dispositivo: cada processo
//      tem o seu. O que se estuda aqui e a disputa pela CPU.
//   6. Fim de quantum com a fila de prontos vazia nao tira a CPU do processo:
//      ele continua, com novo quantum, sem mudanca de contexto.
//   7. Mudanca de contexto e a passagem da CPU de um processo a OUTRO
//      processo (ociosidade no meio nao conta como processo). O custo e
//      `custoDaTrocaDeContexto` u.t. de CPU ocupada sem trabalho util,
//      padrao zero, para que os exercicios classicos batam.
//   8. Tempo de espera = turnaround - tempo de CPU - tempo de E/S, isto e, o
//      tempo passado na fila de prontos (inclusive durante a troca de
//      contexto). Com uma unica rajada, e o "turnaround - execucao" do slide.
//      Tempo de resposta = primeiro dispatch efetivo - chegada.
// ---------------------------------------------------------------------------

#include <cstdint>
#include <string>
#include <vector>

#include "disco/nucleo/gerenciador_tarefas.hpp"

namespace disco {

enum class PoliticaDeCpu {
    Fifo,                         ///< ordem de chegada, nao preemptivo
    Sjf,                          ///< menor rajada primeiro, nao preemptivo
    Srtf,                         ///< menor tempo restante primeiro (SJF preemptivo)
    Circular,                     ///< round robin com quantum
    PrioridadeNaoPreemptiva,      ///< prioridade, sem tomar a CPU de quem esta nela
    PrioridadePreemptiva,         ///< prioridade, tomando a CPU quando chega alguem melhor
    MultiplasFilas,               ///< filas fixas por classe de processo
    MultiplasFilasRealimentadas,  ///< filas adaptativas: quem esgota o quantum desce
};

[[nodiscard]] const char* nomeDaPoliticaDeCpu(PoliticaDeCpu p);
/// Aceita os nomes da CLI: fifo, fcfs, sjf, srtf, circular, rr,
/// prioridade, prioridade-preemptiva, multiplas-filas, realimentacao, mlfq.
/// Lanca `std::invalid_argument` para nome desconhecido.
[[nodiscard]] PoliticaDeCpu politicaDeCpuPorNome(const std::string& nome);
[[nodiscard]] bool politicaDeCpuEhPreemptiva(PoliticaDeCpu p);
/// Todas, na ordem do slide, para a comparacao.
[[nodiscard]] std::vector<PoliticaDeCpu> todasAsPoliticasDeCpu();

/// O descritor de um processo da carga: o que se sabe dele ANTES de rodar.
struct ProcessoDeCpu {
    std::string nome;
    std::uint32_t chegada{0};
    /// Rajadas alternadas, comecando e terminando em CPU:
    /// CPU, E/S, CPU, E/S, ..., CPU. Tamanho impar, todas maiores que zero.
    std::vector<std::uint32_t> rajadas;
    int prioridade{0};
    /// Classe, para as multiplas filas estaticas: 0 = fila mais prioritaria
    /// (no slide, a fila de processos do sistema).
    int fila{0};

    [[nodiscard]] std::uint32_t totalDeCpu() const;
    [[nodiscard]] std::uint32_t totalDeEs() const;
};

/// Um nivel do esquema de multiplas filas. `quantum` igual a zero significa
/// fila FIFO sem limite de tempo (o processo so sai por E/S, termino ou
/// preempcao por fila mais prioritaria).
struct NivelDeFila {
    std::uint32_t quantum{0};
};

struct ConfigDoEscalonadorDeCpu {
    PoliticaDeCpu politica{PoliticaDeCpu::Fifo};
    std::uint32_t quantum{4};             ///< circular
    bool maiorNumeroEhMaiorPrioridade{false};

    /// Envelhecimento (aging): a cada `intervaloDeEnvelhecimento` u.t.
    /// seguidas na fila de prontos, a prioridade dinamica melhora um ponto. Ao
    /// deixar a CPU, volta a estatica. E a prioridade dinamica do slide, e o
    /// remedio para a starvation. Vale para as duas politicas de prioridade.
    bool envelhecimento{false};
    std::uint32_t intervaloDeEnvelhecimento{5};
    /// Acrescimo de prioridade ao sair da espera (slide 10, prioridades): o
    /// processo que volta de E/S ganha esta quantidade de pontos ate deixar a
    /// CPU. Zero desliga.
    int acrescimoAoSairDaEspera{0};

    /// Niveis das multiplas filas. Vazio usa o padrao:
    ///   estaticas:      {q, q, 0}       - sistema, interativos (circulares), lote (FIFO)
    ///   realimentadas:  {q, 2q, 4q}     - o quantum cresce ao descer, e a
    ///                                     ultima fila e circular
    std::vector<NivelDeFila> niveis;
    /// Realimentacao: o processo que sai para E/S ANTES de esgotar o quantum
    /// sobe um nivel. E o que faz o I/O-bound subir e o CPU-bound descer.
    bool promoverAoSairDaEspera{true};

    std::uint32_t custoDaTrocaDeContexto{0};
    /// Trava de seguranca contra carga malformada: a simulacao para aqui.
    std::uint64_t limiteDeTempo{1'000'000};
};

/// O que aconteceu com um processo.
struct MetricasDeProcesso {
    std::string nome;
    std::uint32_t chegada{0};
    std::uint32_t inicio{0};             ///< primeiro instante em execucao
    std::uint32_t termino{0};
    std::uint32_t tempoDeCpu{0};
    std::uint32_t tempoDeEs{0};
    std::uint32_t turnaround{0};         ///< termino - chegada
    std::uint32_t espera{0};             ///< turnaround - CPU - E/S
    std::uint32_t resposta{0};           ///< inicio - chegada
    std::uint32_t maiorEsperaContinua{0};///< maior permanencia seguida na fila de prontos
    std::uint32_t despachos{0};
    std::uint32_t preempcoes{0};         ///< perdas involuntarias da CPU
    std::uint32_t promocoes{0};          ///< realimentacao: subidas de fila
    std::uint32_t rebaixamentos{0};      ///< realimentacao: descidas de fila
    int prioridadeDinamicaMinima{0};     ///< melhor prioridade alcancada (envelhecimento)
    bool terminou{false};
};

/// Um trecho do diagrama de Gantt.
struct TrechoDeGantt {
    static constexpr int kOcioso = -1;
    static constexpr int kTroca = -2;
    int processo{kOcioso};               ///< indice na carga, ou kOcioso / kTroca
    std::uint32_t inicio{0};
    std::uint32_t fim{0};
};

/// Uma transicao de estado, com o nome do slide 07.
struct EventoDeCpu {
    std::uint32_t instante{0};
    int processo{0};
    TransicaoDaTarefa transicao{};
    EstadoDaTarefa de{};
    EstadoDaTarefa para{};
    std::string detalhe;
};

struct ResultadoDeEscalonamento {
    PoliticaDeCpu politica{};
    ConfigDoEscalonadorDeCpu config;
    std::vector<MetricasDeProcesso> processos;
    std::vector<TrechoDeGantt> gantt;    ///< trechos contiguos, sem buracos
    std::vector<EventoDeCpu> eventos;

    std::uint32_t inicio{0};             ///< primeira chegada
    std::uint32_t fim{0};                ///< ultimo termino
    std::uint32_t tempoOcupado{0};       ///< CPU executando processo
    std::uint32_t tempoOcioso{0};
    std::uint32_t tempoEmTroca{0};
    std::uint32_t trocasDeContexto{0};
    std::uint32_t preempcoes{0};
    bool interrompidoPeloLimite{false};

    double turnaroundMedio{0.0};
    double esperaMedia{0.0};
    double respostaMedia{0.0};
    std::uint32_t maiorEspera{0};

    /// Fracao do intervalo [inicio, fim) em que a CPU fez trabalho util.
    [[nodiscard]] double utilizacao() const;
    /// Processos terminados por unidade de tempo.
    [[nodiscard]] double throughput() const;
    /// A sequencia de nomes da linha de tempo, "P1 P2 P1 ...", para os testes.
    [[nodiscard]] std::string ordemDeExecucao() const;
};

/// Executa a carga sob a configuracao dada. Lanca `std::invalid_argument` se
/// a carga for invalida (rajadas em numero par, rajada zero, carga vazia).
[[nodiscard]] ResultadoDeEscalonamento escalonarCpu(
    const std::vector<ProcessoDeCpu>& carga, const ConfigDoEscalonadorDeCpu& config);

/// Diagrama de Gantt em texto, com a escala de tempo embaixo:
///
///     |P1        |P2  |P3      |
///     0          5    7        11
///
/// Cada u.t. ocupa `colunasPorUnidade` colunas; se o diagrama passar de
/// `larguraMaxima`, a escala e reduzida e o texto diz isso. "##" e troca de
/// contexto; "--", ociosidade.
[[nodiscard]] std::string ganttEmTexto(const ResultadoDeEscalonamento& r,
                                       std::size_t larguraMaxima = 100);

/// Le uma carga em texto simples, uma linha por processo:
///
///     # nome  chegada  rajadas      prioridade  [fila]
///     P1      0        10           3
///     P2      1        4,6,2        1           1
///
/// `rajadas` e uma unica rajada de CPU ou a lista CPU,E/S,CPU,... separada
/// por virgula. Linhas vazias e o que vier depois de '#' sao ignorados.
/// Prioridade e fila sao opcionais (padrao 0). Lanca `std::invalid_argument`
/// com o numero da linha em caso de erro.
[[nodiscard]] std::vector<ProcessoDeCpu> lerCargaDeCpu(const std::string& texto);

/// Cargas de demonstracao, embutidas para a CLI e a GUI:
///   "exemplo"     cinco processos de rajada unica, para os exercicios
///   "cpu-io"      um CPU-bound e dois I/O-bound com rajadas de E/S
///   "starvation"  um processo de baixa prioridade e uma corrente de
///                 processos de alta prioridade chegando sem parar
[[nodiscard]] std::vector<ProcessoDeCpu> cargaDeDemonstracao(const std::string& nome);
[[nodiscard]] std::vector<std::string> nomesDasCargasDeDemonstracao();

}  // namespace disco
