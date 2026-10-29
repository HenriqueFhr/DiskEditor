#pragma once
// ---------------------------------------------------------------------------
// disco/dispositivo/escalonador_io.hpp  -  CAMADA 1 (decorador)
//
// Escalonador de requisicoes de entrada e saida.
//
// Este decorador existe para que a unidade de ESCALONAMENTO deixe de ser
// teoria e passe a ser medida. Em vez de atender cada pedido de setor na hora,
// ele enfileira a requisicao e uma thread servidora a retira segundo uma
// politica escolhida. Com isso o programa tem, de verdade:
//
//   * uma FILA DE PRONTOS de requisicoes;
//   * politicas NAO PREEMPTIVAS (FCFS, SJF) e PREEMPTIVAS (circular, por
//     prioridade com preempcao, multiplas filas com realimentacao);
//   * QUANTUM configuravel, com o trade-off entre overhead e tempo de
//     resposta visivel nos numeros;
//   * TEMPO DE TURNAROUND e TEMPO DE ESPERA por requisicao e em media;
//   * STARVATION observavel: uma requisicao de prioridade `Lote` pode ficar
//     para tras indefinidamente enquanto chegam requisicoes `Interativa`, e o
//     contador de envelhecimento mostra isso.
//
// Alem das politicas de CPU, implementa as politicas classicas de disco
// (SSTF, SCAN, C-SCAN), que trabalham sobre a posicao do "cabecote" - aqui, o
// LBA corrente. Elas nao estao nos slides, e sao declaradas no relatorio como
// extensao do tema de escalonamento ao recurso disco.
//
// O ganho so aparece quando ha concorrencia: e o GerenciadorDeTarefas, varrendo
// o disco com varias threads, que enche esta fila.
// ---------------------------------------------------------------------------

#include <cstdint>
#include <string>
#include <vector>

#include "disco/dispositivo/dispositivo.hpp"

namespace disco {

/// Politica de atendimento da fila de requisicoes.
enum class PoliticaDeEscalonamento {
    Fcfs,                       ///< FIFO: ordem de chegada, nao preemptivo
    Sjf,                        ///< menor requisicao primeiro, nao preemptivo
    Circular,                   ///< round robin com quantum, preemptivo
    Prioridade,                 ///< por prioridade, com envelhecimento opcional
    MultiplasFilas,             ///< uma fila por prioridade, quantum por fila
    MultiplasFilasRealimentadas,///< com realimentacao: quem usa muito desce de fila
    Sstf,                       ///< menor deslocamento do cabecote primeiro
    Scan,                       ///< elevador: varre num sentido e volta
    CScan,                      ///< elevador circular: varre sempre no mesmo sentido
};

[[nodiscard]] std::string nomeDoEscalonamento(PoliticaDeEscalonamento p);
[[nodiscard]] PoliticaDeEscalonamento escalonamentoPorNome(const std::string& nome);
[[nodiscard]] bool escalonamentoEhPreemptivo(PoliticaDeEscalonamento p);

/// Registro de uma requisicao atendida, para a tabela da tela e para o log.
struct RequisicaoAtendida {
    std::uint64_t id{0};
    Lba inicio{0};
    std::size_t quantidadeDeSetores{0};
    bool escrita{false};
    Prioridade prioridade{Prioridade::Normal};
    std::string tarefa;             ///< nome da tarefa que pediu

    double chegadaMs{0.0};          ///< instante em que entrou na fila
    double inicioDoServicoMs{0.0};  ///< instante em que a servidora a tomou
    double fimMs{0.0};              ///< instante em que terminou

    std::uint64_t deslocamentoDoCabecote{0};  ///< |LBA pedido - LBA anterior|
    std::uint32_t preempcoes{0};    ///< quantas vezes perdeu a vez (circular)
    std::uint32_t esperasNaFila{0}; ///< quantas vezes foi preterida (starvation)

    /// Turnaround: da chegada ao termino. E a definicao do slide.
    [[nodiscard]] double turnaroundMs() const { return fimMs - chegadaMs; }
    /// Espera: turnaround menos o tempo de servico efetivo.
    [[nodiscard]] double esperaMs() const { return inicioDoServicoMs - chegadaMs; }
    [[nodiscard]] double servicoMs() const { return fimMs - inicioDoServicoMs; }
};

/// Numeros agregados do escalonador.
struct EstatisticasDeEscalonamento {
    std::uint64_t requisicoes{0};
    std::uint64_t setoresTransferidos{0};
    std::uint64_t deslocamentoTotalDoCabecote{0};  ///< soma dos saltos de LBA
    std::uint64_t preempcoes{0};
    std::uint64_t trocasDeContexto{0};

    double turnaroundMedioMs{0.0};
    double turnaroundMaximoMs{0.0};
    double esperaMediaMs{0.0};
    double esperaMaximaMs{0.0};
    double tempoTotalMs{0.0};

    std::size_t tamanhoAtualDaFila{0};
    std::size_t maiorFilaObservada{0};
    std::uint64_t maiorEsperaNaFila{0};   ///< indicio de starvation

    /// Throughput: requisicoes atendidas por segundo.
    [[nodiscard]] double throughput() const {
        return tempoTotalMs > 0.0
                   ? static_cast<double>(requisicoes) * 1000.0 / tempoTotalMs
                   : 0.0;
    }
    /// Deslocamento medio do cabecote por requisicao - a metrica que separa
    /// FCFS de SSTF e de SCAN.
    [[nodiscard]] double deslocamentoMedio() const {
        return requisicoes ? static_cast<double>(deslocamentoTotalDoCabecote)
                             / static_cast<double>(requisicoes)
                           : 0.0;
    }
};

/// Uma requisicao ainda na fila, para a tela mostrar a fila de prontos.
struct RequisicaoNaFila {
    std::uint64_t id{0};
    Lba inicio{0};
    std::size_t quantidadeDeSetores{0};
    bool escrita{false};
    Prioridade prioridade{Prioridade::Normal};
    std::string tarefa;
    double esperandoHaMs{0.0};
    int filaDeOrigem{0};        ///< nivel, no esquema de multiplas filas
};

/// Escalonador que envolve outro `Dispositivo`.
///
/// `lerSetores` NAO le na hora: cria a requisicao, coloca na fila e bloqueia a
/// thread chamadora ate a servidora concluir. Isso e, deliberadamente, o
/// comportamento de uma chamada de sistema que leva o processo do estado de
/// EXECUCAO ao estado de ESPERA e de volta a PRONTO quando a E/S termina.
class EscalonadorDeIO final : public Dispositivo {
public:
    struct Config {
        PoliticaDeEscalonamento politica{PoliticaDeEscalonamento::Fcfs};
        std::size_t servidoras{1};          ///< threads que atendem a fila
        std::size_t quantumEmSetores{64};   ///< time-slice das politicas preemptivas
        bool envelhecimento{true};          ///< prioridade dinamica: evita starvation
        std::size_t historicoMaximo{4096};  ///< requisicoes guardadas para a tela
    };

    EscalonadorDeIO(DispositivoPtr abaixo, Config config);
    ~EscalonadorDeIO() override;

    [[nodiscard]] const InfoDispositivo& info() const override;

    void lerSetores(Lba inicio, std::size_t quantidade, std::span<std::byte> destino,
                    Prioridade prioridade) override;
    void escreverSetores(Lba inicio, std::size_t quantidade,
                         std::span<const std::byte> origem, Prioridade prioridade) override;
    void sincronizar() override;

    [[nodiscard]] EstatisticasDeEscalonamento estatisticas() const;
    [[nodiscard]] std::vector<RequisicaoAtendida> historico() const;
    [[nodiscard]] std::vector<RequisicaoNaFila> filaAtual() const;
    [[nodiscard]] Lba posicaoDoCabecote() const;
    [[nodiscard]] const Config& config() const;

    /// Troca a politica em tempo de execucao, para comparar na mesma tela.
    void trocarPolitica(PoliticaDeEscalonamento nova);
    void ajustarQuantum(std::size_t setores);
    void zerarEstatisticas();

    /// Modo de comparacao: reexecuta uma sequencia de requisicoes JA
    /// REGISTRADA sob cada politica, sem tocar no disco, e devolve o
    /// deslocamento do cabecote e o turnaround de cada uma. E o que permite
    /// mostrar a tabela "FCFS x SJF x Circular x SSTF x SCAN" do slide com os
    /// numeros do disco real deste computador.
    struct Comparacao {
        PoliticaDeEscalonamento politica{};
        std::uint64_t deslocamentoTotal{0};
        double turnaroundMedio{0.0};
        double esperaMedia{0.0};
        double esperaMaxima{0.0};
        std::vector<Lba> ordemDeAtendimento;
    };
    [[nodiscard]] std::vector<Comparacao> compararPoliticas(
        const std::vector<RequisicaoAtendida>& sequencia, Lba cabecoteInicial) const;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

}  // namespace disco
