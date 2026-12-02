#pragma once
// ---------------------------------------------------------------------------
// disco/nucleo/gerenciador_tarefas.hpp  -  CAMADA 0 (nucleo de apoio)
//
// Gerenciador de tarefas: o "mini nucleo" do DiskEditor.
//
// Varrer um disco de 238 GB a procura do dono de um cluster, reconstruir o mapa
// de ocupacao ou procurar uma sequencia de bytes sao trabalhos longos. Em vez de
// travar a janela, o programa os executa como TAREFAS concorrentes. Isso da ao
// trabalho, de forma honesta, quase toda a unidade de processos e threads:
//
//  * cada tarefa tem um DESCRITOR (`DescritorDeTarefa`) com identificacao,
//    prioridade, contexto de software (quotas) e contabilidade de tempo - e o
//    PCB dos slides, com os campos que os slides listam;
//  * as tarefas transitam entre os estados PRONTA, EXECUCAO, ESPERA, BLOQUEADA
//    e TERMINADA, e cada transicao e registrada com o nome do slide (dispatch,
//    timerunout, wakeup, execucao->espera);
//  * tarefas criam SUBTAREFAS, formando a arvore de processos, com FORK (criar)
//    e JOIN (esperar o filho);
//  * sao classificadas em CPU-bound e I/O-bound pela proporcao medida entre
//    tempo de processamento e tempo de espera de E/S - e nao por declaracao;
//  * threads compartilham o mesmo espaco de enderecamento (o cache de setores,
//    o volume aberto), o que torna a exclusao mutua obrigatoria e nao
//    decorativa;
//  * o pool de threads tem tamanho fixo e e alimentado por uma FILA LIMITADA
//    (`FilaLimitada`), que e o problema do PRODUTOR/CONSUMIDOR com
//    sincronizacao condicional resolvido com semaforos contadores.
//
// Nada disto e simulacao: e a infraestrutura que realmente executa a varredura
// do disco. O modo didatico apenas mostra os numeros que ela ja produz.
// ---------------------------------------------------------------------------

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <string>
#include <vector>

namespace disco {

// ---------------------------------------------------------------------------
// Semaforo contador
// ---------------------------------------------------------------------------

/// Semaforo contador com as operacoes dos slides: `down` e `P(S)` descem,
/// `up` e `V(S)` sobem. Instrumentado: guarda o valor minimo observado e
/// quantas vezes alguem efetivamente dormiu nele, para que a tela possa
/// mostrar o gargalo em numeros.
///
/// Implementado sobre mutex e variavel de condicao, NAO sobre espera ocupada -
/// e a diferenca entre o semaforo e o test-and-set em laco dos slides. A
/// versao com espera ocupada existe em `TravaDeGiro`, para comparacao.
class Semaforo {
public:
    explicit Semaforo(int valorInicial = 0);

    void down();                 ///< P(S): decrementa; dorme se ficaria negativo
    void up();                   ///< V(S): incrementa e acorda um dos que dormem
    [[nodiscard]] bool tentarDown();  ///< sem bloquear

    [[nodiscard]] int valor() const;
    [[nodiscard]] int valorMinimoObservado() const;
    [[nodiscard]] std::uint64_t vezesQueBloqueou() const;
    [[nodiscard]] std::size_t esperandoAgora() const;

private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    int valor_;
    int minimo_;
    std::uint64_t bloqueios_{0};
    std::size_t esperando_{0};
};

/// Exclusao mutua por ESPERA OCUPADA sobre uma instrucao atomica de
/// test-and-set. Existe para demonstrar, com numeros, por que os slides a
/// descartam: o contador `giros` mostra o processamento queimado a troco de
/// nada. Nao e usada no caminho normal do programa.
class TravaDeGiro {
public:
    void entrar();
    void sair();
    [[nodiscard]] std::uint64_t giros() const { return giros_.load(); }

private:
    std::atomic_flag trava_ = ATOMIC_FLAG_INIT;
    std::atomic<std::uint64_t> giros_{0};
};

// ---------------------------------------------------------------------------
// Fila limitada - produtor / consumidor
// ---------------------------------------------------------------------------

/// Fila de capacidade limitada com sincronizacao condicional: o produtor
/// espera quando esta cheia, o consumidor espera quando esta vazia. E o
/// esquema `vazio`/`cheio` + `mutex` dos slides, com os tres sincronizadores
/// visiveis para a tela.
///
/// O papel pensado para ela no programa e o de leitores de setores (produtores)
/// alimentando decodificadores de estrutura (consumidores), mas HOJE ela so e
/// exercitada em tests/teste_tarefas.cpp, que mede o gargalo com `capacidade`
/// pequena. Nenhum comando nem painel a usa ainda.
template <typename T>
class FilaLimitada {
public:
    explicit FilaLimitada(std::size_t capacidade)
        : capacidade_(capacidade), vazias_(static_cast<int>(capacidade)), cheias_(0) {}

    /// Insere; bloqueia enquanto a fila estiver cheia.
    void inserir(T item) {
        vazias_.down();
        {
            std::lock_guard<std::mutex> g(mutex_);
            fila_.push(std::move(item));
            if (fila_.size() > maiorOcupacao_) maiorOcupacao_ = fila_.size();
            ++inseridos_;
        }
        cheias_.up();
    }

    /// Retira; bloqueia enquanto a fila estiver vazia. Devolve vazio apos
    /// `encerrar()`, para que os consumidores possam terminar.
    std::optional<T> retirar() {
        cheias_.down();
        std::lock_guard<std::mutex> g(mutex_);
        if (fila_.empty()) return std::nullopt;   // encerrada
        T item = std::move(fila_.front());
        fila_.pop();
        ++retirados_;
        vazias_.up();
        return item;
    }

    /// Acorda todos os consumidores para que vejam a fila encerrada.
    void encerrar(std::size_t consumidores) {
        encerrada_ = true;
        for (std::size_t i = 0; i < consumidores; ++i) cheias_.up();
    }

    [[nodiscard]] std::size_t capacidade() const { return capacidade_; }
    [[nodiscard]] std::size_t ocupacao() const {
        std::lock_guard<std::mutex> g(mutex_);
        return fila_.size();
    }
    [[nodiscard]] std::size_t maiorOcupacao() const { return maiorOcupacao_; }
    [[nodiscard]] std::uint64_t inseridos() const { return inseridos_; }
    [[nodiscard]] std::uint64_t retirados() const { return retirados_; }
    /// Quantas vezes um produtor dormiu por fila cheia (consumidor lento).
    [[nodiscard]] std::uint64_t bloqueiosDeProdutor() const { return vazias_.vezesQueBloqueou(); }
    /// Quantas vezes um consumidor dormiu por fila vazia (produtor lento).
    [[nodiscard]] std::uint64_t bloqueiosDeConsumidor() const { return cheias_.vezesQueBloqueou(); }

private:
    mutable std::mutex mutex_;
    std::queue<T> fila_;
    std::size_t capacidade_;
    Semaforo vazias_;      ///< quantas posicoes livres ha
    Semaforo cheias_;      ///< quantos itens ha para consumir
    std::size_t maiorOcupacao_{0};
    std::uint64_t inseridos_{0};
    std::uint64_t retirados_{0};
    std::atomic<bool> encerrada_{false};
};

// ---------------------------------------------------------------------------
// Descritor de tarefa (PCB) e estados
// ---------------------------------------------------------------------------

/// Os estados da unidade de processos. `Suspensa` e distinta de `Bloqueada`:
/// a suspensao vem de fora (o usuario pausou a varredura), o bloqueio vem de
/// dentro (a tarefa pediu E/S ou uma trava).
enum class EstadoDaTarefa {
    Nova,
    Pronta,
    Execucao,
    Espera,
    Bloqueada,
    Suspensa,
    Terminada,
};

[[nodiscard]] const char* nomeDoEstado(EstadoDaTarefa e);

/// Nome que os slides dao a cada transicao de estado.
enum class TransicaoDaTarefa {
    Criacao,            ///< nova -> pronta
    Dispatch,           ///< pronta -> execucao
    TimeRunOut,         ///< execucao -> pronta (fim do quantum, preempcao)
    PedidoDeEntradaSaida,   ///< execucao -> espera
    WakeUp,             ///< espera -> pronta
    Bloqueio,           ///< execucao -> bloqueada (trava indisponivel)
    Desbloqueio,        ///< bloqueada -> pronta
    Suspensao,
    Retomada,
    Termino,
};

[[nodiscard]] const char* nomeDaTransicao(TransicaoDaTarefa t);

/// Uma transicao registrada, para a linha de tempo da tela.
struct EventoDaTarefa {
    std::uint64_t idDaTarefa{0};
    std::string nomeDaTarefa;
    TransicaoDaTarefa transicao{};
    EstadoDaTarefa de{};
    EstadoDaTarefa para{};
    double instanteMs{0.0};
    std::string detalhe;        ///< "esperando MFT", "quantum esgotado"
};

/// Classificacao medida, nao declarada.
enum class PerfilDaTarefa { Indefinido, CpuBound, IoBound };

/// O PCB: tudo o que o nucleo sabe sobre uma tarefa.
struct DescritorDeTarefa {
    // identificacao (contexto de software)
    std::uint64_t id{0};
    std::string nome;
    std::uint64_t idDoPai{0};
    std::vector<std::uint64_t> filhos;     ///< arvore de processos

    // estado e escalonamento
    EstadoDaTarefa estado{EstadoDaTarefa::Nova};
    int prioridadeEstatica{1};
    int prioridadeDinamica{1};             ///< sobe ao sair da espera (envelhecimento)
    std::uint32_t quantumsConsumidos{0};
    std::uint32_t preempcoes{0};
    std::uint32_t trocasDeContexto{0};

    // contabilidade de tempo
    double criadaEmMs{0.0};
    double tempoDeProcessamentoMs{0.0};    ///< tempo em EXECUCAO
    double tempoDeEsperaDeIoMs{0.0};       ///< tempo em ESPERA por E/S
    double tempoNaFilaDeProntosMs{0.0};
    double terminadaEmMs{0.0};

    // contexto de software: quotas, como nos slides
    std::uint64_t setoresLidos{0};
    std::uint64_t setoresEscritos{0};
    std::uint64_t quotaDeSetores{0};       ///< 0 = sem limite
    std::uint64_t quotaDeMolduras{0};

    // progresso, para a barra na tela
    std::atomic<std::uint64_t> passosFeitos{0};
    std::uint64_t passosTotais{0};
    std::string mensagem;

    [[nodiscard]] PerfilDaTarefa perfil() const;
    [[nodiscard]] double turnaroundMs() const { return terminadaEmMs - criadaEmMs; }
    [[nodiscard]] double fracaoConcluida() const {
        return passosTotais ? static_cast<double>(passosFeitos.load())
                              / static_cast<double>(passosTotais)
                            : 0.0;
    }
};

/// Visao imutavel de um descritor, para a interface ler sem travar o nucleo.
struct RetratoDaTarefa {
    std::uint64_t id{0};
    std::string nome;
    std::uint64_t idDoPai{0};
    EstadoDaTarefa estado{};
    int prioridadeEstatica{1};
    int prioridadeDinamica{1};
    PerfilDaTarefa perfil{};
    double tempoDeProcessamentoMs{0.0};
    double tempoDeEsperaDeIoMs{0.0};
    double tempoNaFilaDeProntosMs{0.0};
    double turnaroundMs{0.0};
    std::uint32_t preempcoes{0};
    std::uint32_t trocasDeContexto{0};
    std::uint64_t setoresLidos{0};
    double fracaoConcluida{0.0};
    std::string mensagem;
};

// ---------------------------------------------------------------------------
// Gerenciador
// ---------------------------------------------------------------------------

/// Contexto que o corpo da tarefa recebe. E por ele que a tarefa informa
/// progresso, verifica cancelamento e declara que vai esperar E/S - o que
/// permite ao gerenciador contabilizar os estados corretamente.
class ContextoDeTarefa {
public:
    virtual ~ContextoDeTarefa() = default;

    [[nodiscard]] virtual std::uint64_t id() const = 0;
    [[nodiscard]] virtual bool cancelada() const = 0;
    virtual void relatarProgresso(std::uint64_t feitos, std::uint64_t totais) = 0;
    virtual void relatarMensagem(std::string texto) = 0;
    /// Soma setores lidos ao PCB: o "contexto de software" (quotas) dos slides.
    virtual void contarSetoresLidos(std::uint64_t quantidade) = 0;

    /// Marca a transicao execucao -> espera e, ao sair de escopo, espera ->
    /// pronta. Usar em volta de qualquer bloqueio em E/S.
    class EmEspera {
    public:
        EmEspera(ContextoDeTarefa& ctx, std::string motivo);
        ~EmEspera();
        EmEspera(const EmEspera&) = delete;
        EmEspera& operator=(const EmEspera&) = delete;
    private:
        ContextoDeTarefa& ctx_;
    };

    /// Cria uma subtarefa (FORK) e devolve o id. `aguardar` e o JOIN.
    virtual std::uint64_t criarSubtarefa(std::string nome,
                                         std::function<void(ContextoDeTarefa&)> corpo) = 0;
    virtual void aguardar(std::uint64_t idDaSubtarefa) = 0;

protected:
    virtual void entrarEmEspera(const std::string& motivo) = 0;
    virtual void sairDeEspera() = 0;
    friend class EmEspera;
};

/// Numeros agregados do gerenciador.
struct EstatisticasDeTarefas {
    std::size_t threadsDoPool{0};
    std::size_t tarefasCriadas{0};
    std::size_t tarefasTerminadas{0};
    std::size_t tarefasProntas{0};
    std::size_t tarefasEmExecucao{0};
    std::size_t tarefasEmEspera{0};
    std::size_t tarefasBloqueadas{0};
    std::uint64_t trocasDeContexto{0};
    std::uint64_t preempcoes{0};

    /// Ocupacao do pool: tempo em execucao sobre tempo total. E o numero que
    /// reproduz a comparacao monoprogramavel (cerca de 30%) x multiprogramavel
    /// (cerca de 90%) do slide de sistemas multiprogramaveis, medido com o
    /// trabalho real de varrer o disco.
    double ocupacaoDoPool{0.0};
    double tempoTotalMs{0.0};
};

/// Pool de threads com descritores, estados e contabilidade.
class GerenciadorDeTarefas {
public:
    struct Config {
        std::size_t threads{0};         ///< 0 = tantas quantos processadores
        std::size_t capacidadeDaFila{64};
        bool registrarEventos{true};
        std::size_t limiteDeEventos{20000};
    };

    // Dois construtores em vez de um argumento padrao `= {}`: o GCC nao
    // aceita `{}` como argumento padrao de um agregado ANINHADO enquanto a
    // classe externa esta incompleta, porque os inicializadores de membro
    // de `Config` ainda nao estao disponiveis nesse ponto.
    GerenciadorDeTarefas();
    explicit GerenciadorDeTarefas(Config config);
    ~GerenciadorDeTarefas();

    GerenciadorDeTarefas(const GerenciadorDeTarefas&)            = delete;
    GerenciadorDeTarefas& operator=(const GerenciadorDeTarefas&) = delete;

    /// Submete uma tarefa. Devolve o id do descritor.
    std::uint64_t submeter(std::string nome,
                           std::function<void(ContextoDeTarefa&)> corpo,
                           int prioridade = 1);

    /// Modo MONOTAREFA: executa tudo numa thread so. Existe para que a
    /// comparacao com o modo multitarefa seja feita com o mesmo codigo e o
    /// mesmo trabalho, e so o paralelismo mude.
    void definirModoMonotarefa(bool ativo);
    [[nodiscard]] bool modoMonotarefa() const;

    void cancelar(std::uint64_t id);
    void cancelarTudo();
    void suspender(std::uint64_t id);
    void retomar(std::uint64_t id);
    void aguardar(std::uint64_t id);
    void aguardarTodas();

    [[nodiscard]] std::vector<RetratoDaTarefa> tarefas() const;
    [[nodiscard]] std::optional<RetratoDaTarefa> tarefa(std::uint64_t id) const;
    [[nodiscard]] std::vector<EventoDaTarefa> eventos() const;
    [[nodiscard]] EstatisticasDeTarefas estatisticas() const;
    void zerarEstatisticas();

    /// Tira da lista de processos conhecidos as tarefas ja TERMINADAS (o
    /// descritor e liberado, como no fim da sequencia de destruicao do slide
    /// 08). As que ainda rodam, esperam ou estao prontas ficam. Devolve
    /// quantas sairam.
    std::size_t removerTerminadas();

    /// As listas encadeadas de prontos e de espera dos slides, na ordem em que
    /// o gerenciador as mantem.
    [[nodiscard]] std::vector<std::uint64_t> filaDeProntos() const;
    [[nodiscard]] std::vector<std::uint64_t> filaDeEspera() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

}  // namespace disco
