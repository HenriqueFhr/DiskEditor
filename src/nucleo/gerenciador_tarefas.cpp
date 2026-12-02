// ---------------------------------------------------------------------------
// src/nucleo/gerenciador_tarefas.cpp  -  camada 0: o mini nucleo
//
// Aqui a unidade de processos e threads deixa de ser teoria. Nao ha simulacao
// alguma: este pool e o que de fato executa a varredura do disco, e os numeros
// que ele publica sao medidos, nao declarados.
//
// Correspondencia com os slides, linha a linha:
//
//      PCB .................... DescritorDeTarefa (`Tarefa::pcb`)
//      lista de prontos ....... Impl::prontos    (fila, ordenada por prioridade)
//      lista de espera ........ Impl::espera     (as duas listas encadeadas do slide 07)
//      Dispatch ............... Impl::executar, ao tirar a tarefa de prontos
//      TimeRunOut ............. Impl::pontoDePreempcao, quantum esgotado
//      Execucao -> Espera ..... ContextoDeTarefa::EmEspera (construtor)
//      WakeUp ................. ContextoDeTarefa::EmEspera (destrutor)
//      Bloqueio/Desbloqueio ... o JOIN (`Contexto::aguardar`)
//      Suspensao/Retomada ..... suspender()/retomar(), operacoes do slide 08
//      FORK / JOIN ............ criarSubtarefa() / aguardar()
//      CPU-bound x I/O-bound .. DescritorDeTarefa::perfil(), pela razao medida
//                               entre tempo de processamento e tempo de espera
//
// Nao existe transicao ESPERA -> EXECUCAO, como o slide 07 insiste: ao sair da
// espera a tarefa passa obrigatoriamente por PRONTA (WakeUp) e so entao por um
// Dispatch. O codigo registra as duas.
//
// Duas limitacoes honestas, que o relatorio deve registrar:
//
//  1. Uma thread do pool nao pode ser congelada DE FORA sem apoio do nucleo do
//     sistema operacional hospedeiro (SuspendThread e inseguro: congela a
//     thread com travas na mao). Por isso suspensao, cancelamento e preempcao
//     sao COOPERATIVOS: acontecem no ponto em que a tarefa relata progresso.
//     E a mesma razao pela qual o POSIX descarta `pthread_suspend`.
//  2. A preempcao por quantum nao salva contexto - um corpo de tarefa em C++
//     nao tem contexto salvavel em espaco de usuario. O TimeRunOut e real (a
//     tarefa devolve o processador com `std::this_thread::yield()` e volta a
//     disputa), mas a tarefa continua na MESMA thread depois dele.
// ---------------------------------------------------------------------------
#include "disco/nucleo/gerenciador_tarefas.hpp"

#include <algorithm>
#include <chrono>
#include <deque>
#include <map>
#include <stdexcept>
#include <thread>
#include <utility>

namespace disco {

// ---------------------------------------------------------------------------
// Semaforo contador - as operacoes Down/Up (P/V) do slide 09
// ---------------------------------------------------------------------------

Semaforo::Semaforo(int valorInicial) : valor_(valorInicial), minimo_(valorInicial) {}

void Semaforo::down() {
    std::unique_lock<std::mutex> trava(mutex_);
    // A definicao do slide: "se S = 0 entao bloqueia o processo, senao
    // S := S - 1". O valor nunca fica negativo, e e por isso que o minimo
    // observado e um numero interessante: zero significa que o recurso chegou a
    // acabar, e `bloqueios_` conta quantas vezes alguem dormiu por causa disso.
    if (valor_ == 0) {
        ++bloqueios_;
        ++esperando_;
        cv_.wait(trava, [this] { return valor_ > 0; });
        --esperando_;
    }
    --valor_;
    if (valor_ < minimo_) minimo_ = valor_;
}

void Semaforo::up() {
    {
        std::lock_guard<std::mutex> trava(mutex_);
        ++valor_;
    }
    // Notificar FORA da trava: quem acorda precisa do mutex, e acordar com ele
    // na mao so faria a thread despertada dormir de novo na entrada do mutex.
    cv_.notify_one();
}

bool Semaforo::tentarDown() {
    std::lock_guard<std::mutex> trava(mutex_);
    if (valor_ == 0) return false;
    --valor_;
    if (valor_ < minimo_) minimo_ = valor_;
    return true;
}

int Semaforo::valor() const {
    std::lock_guard<std::mutex> trava(mutex_);
    return valor_;
}

int Semaforo::valorMinimoObservado() const {
    std::lock_guard<std::mutex> trava(mutex_);
    return minimo_;
}

std::uint64_t Semaforo::vezesQueBloqueou() const {
    std::lock_guard<std::mutex> trava(mutex_);
    return bloqueios_;
}

std::size_t Semaforo::esperandoAgora() const {
    std::lock_guard<std::mutex> trava(mutex_);
    return esperando_;
}

// ---------------------------------------------------------------------------
// Trava de giro - test-and-set com ESPERA OCUPADA, para comparacao
// ---------------------------------------------------------------------------

void TravaDeGiro::entrar() {
    // `test_and_set` e a instrucao INDIVISIVEL do slide 09. O laco e a espera
    // ocupada que os slides condenam: cada volta e processamento queimado a
    // troco de nada, e `giros_` mede exatamente esse desperdicio. O semaforo
    // acima nao tem esse contador porque nao tem esse desperdicio: quem nao
    // consegue entrar dorme.
    while (trava_.test_and_set(std::memory_order_acquire)) {
        giros_.fetch_add(1, std::memory_order_relaxed);
    }
}

void TravaDeGiro::sair() { trava_.clear(std::memory_order_release); }

// ---------------------------------------------------------------------------
// Nomes
// ---------------------------------------------------------------------------

const char* nomeDoEstado(EstadoDaTarefa e) {
    switch (e) {
        case EstadoDaTarefa::Nova:      return "nova";
        case EstadoDaTarefa::Pronta:    return "pronta";
        case EstadoDaTarefa::Execucao:  return "execucao";
        case EstadoDaTarefa::Espera:    return "espera";
        case EstadoDaTarefa::Bloqueada: return "bloqueada";
        case EstadoDaTarefa::Suspensa:  return "suspensa";
        case EstadoDaTarefa::Terminada: return "terminada";
    }
    return "?";
}

const char* nomeDaTransicao(TransicaoDaTarefa t) {
    // Os nomes sao os dos slides, de proposito: e o elo entre o log do programa
    // e o diagrama de estados da aula.
    switch (t) {
        case TransicaoDaTarefa::Criacao:              return "criacao";
        case TransicaoDaTarefa::Dispatch:             return "dispatch";
        case TransicaoDaTarefa::TimeRunOut:           return "timerunout";
        case TransicaoDaTarefa::PedidoDeEntradaSaida: return "execucao->espera";
        case TransicaoDaTarefa::WakeUp:               return "wakeup";
        case TransicaoDaTarefa::Bloqueio:             return "bloqueio";
        case TransicaoDaTarefa::Desbloqueio:          return "desbloqueio";
        case TransicaoDaTarefa::Suspensao:            return "suspensao";
        case TransicaoDaTarefa::Retomada:             return "retomada";
        case TransicaoDaTarefa::Termino:              return "termino";
    }
    return "?";
}

// ---------------------------------------------------------------------------

namespace {

using Relogio = std::chrono::steady_clock;

[[nodiscard]] double emMs(Relogio::time_point de, Relogio::time_point ate) {
    return std::chrono::duration<double, std::milli>(ate - de).count();
}

/// Fatia de tempo. So tem efeito quando ha tarefa esperando na fila de
/// prontos: sem concorrencia por processador, preemptar nao faria sentido.
constexpr double kQuantumMs = 20.0;

/// Teto do envelhecimento. Numeros maiores sao prioridades MAIORES neste
/// modulo (a prioridade "sobe" quando o numero sobe), ao contrario do
/// `EscalonadorDeIO`, em que a prioridade e um nivel e zero e o mais urgente.
constexpr int kPrioridadeMaxima = 9;

/// Fracao de tempo em espera de E/S a partir da qual a tarefa e I/O-bound.
constexpr double kLimiarIoBound = 0.5;

/// Marca a thread que pertence a um pool, para que uma submissao feita de
/// dentro do pool nunca seja barrada pela capacidade da fila de prontos - isso
/// seria um deadlock de pool pelo caminho mais bobo possivel.
thread_local const void* kPoolDaThread = nullptr;

/// Uma tarefa viva: o PCB mais o que o nucleo precisa para controla-la.
/// Nao e copiavel porque `DescritorDeTarefa` tem um contador atomico de
/// progresso; vive sempre atras de um `shared_ptr`.
struct Tarefa {
    DescritorDeTarefa pcb;
    std::function<void(ContextoDeTarefa&)> corpo;

    std::atomic<bool> cancelada{false};
    bool suspensaoPedida{false};
    bool reivindicada{false};   ///< alguma thread ja tomou esta tarefa
    bool terminada{false};
    bool ocupaVaga{false};      ///< consumiu uma vaga da capacidade da fila

    Relogio::time_point marcaDeEstado{};  ///< quando o estado atual comecou
    std::condition_variable aviso;        ///< join, suspensao e retomada
};

using TarefaPtr = std::shared_ptr<Tarefa>;

}  // namespace

// ---------------------------------------------------------------------------
// Perfil MEDIDO, nunca declarado
// ---------------------------------------------------------------------------

PerfilDaTarefa DescritorDeTarefa::perfil() const {
    const double total = tempoDeProcessamentoMs + tempoDeEsperaDeIoMs;
    if (total <= 0.0) return PerfilDaTarefa::Indefinido;
    // O criterio e o do slide 08: o I/O-bound "passa a maior parte do tempo em
    // estado de espera"; o CPU-bound, em estado de execucao. A classificacao
    // sai da contabilidade de tempo do proprio PCB.
    return (tempoDeEsperaDeIoMs / total) >= kLimiarIoBound ? PerfilDaTarefa::IoBound
                                                           : PerfilDaTarefa::CpuBound;
}

// ---------------------------------------------------------------------------
// Implementacao
// ---------------------------------------------------------------------------

struct GerenciadorDeTarefas::Impl {
    Config cfg;

    mutable std::mutex mtx;                 ///< protege tudo o que vem abaixo
    std::condition_variable temTrabalho;    ///< acorda trabalhador ocioso
    std::condition_variable alguemTerminou; ///< para aguardarTodas()

    std::map<std::uint64_t, TarefaPtr> tabela;   ///< a lista de processos conhecidos
    std::deque<std::uint64_t> prontos;           ///< lista de prontos (ordem de dispatch)
    std::vector<std::uint64_t> espera;           ///< lista de espera, em ordem de entrada
    std::vector<std::thread> trabalhadores;
    std::vector<EventoDaTarefa> linhaDoTempo;

    bool encerrando{false};
    bool monotarefa{false};
    std::uint64_t proximoId{1};

    std::size_t criadas{0};
    std::size_t terminadas{0};
    std::uint64_t trocasDeContexto{0};
    std::uint64_t preempcoes{0};

    Relogio::time_point nascimento{Relogio::now()};
    Relogio::time_point primeiraSubmissao{};
    Relogio::time_point ultimaConclusao{};
    bool houveTarefa{false};
    double somaProcessamentoMs{0.0};

    /// Vagas na fila de prontos: a `capacidadeDaFila` da Config, aplicada de
    /// verdade. E o semaforo contador "vazio" do slide 09 governando um pool.
    std::optional<Semaforo> vagas;

    // -- contexto entregue ao corpo da tarefa ------------------------------
    class Contexto final : public ContextoDeTarefa {
    public:
        Contexto(Impl& impl, TarefaPtr tarefa) : impl_(impl), tarefa_(std::move(tarefa)) {}

        [[nodiscard]] std::uint64_t id() const override;
        [[nodiscard]] bool cancelada() const override;
        void relatarProgresso(std::uint64_t feitos, std::uint64_t totais) override;
        void relatarMensagem(std::string texto) override;
        void contarSetoresLidos(std::uint64_t quantidade) override;
        std::uint64_t criarSubtarefa(std::string nome,
                                     std::function<void(ContextoDeTarefa&)> corpo) override;
        void aguardar(std::uint64_t idDaSubtarefa) override;

    protected:
        void entrarEmEspera(const std::string& motivo) override;
        void sairDeEspera() override;

    private:
        Impl& impl_;
        TarefaPtr tarefa_;
    };

    // -- tudo abaixo exige `mtx` na mao, salvo onde dito ---------------------
    void registrar(Tarefa& t, TransicaoDaTarefa transicao, EstadoDaTarefa para,
                   std::string detalhe);
    TarefaPtr criar(std::string nome, std::function<void(ContextoDeTarefa&)> corpo,
                    int prioridade, std::uint64_t idDoPai);
    void inserirEmProntos(const TarefaPtr& t);
    [[nodiscard]] TarefaPtr retirarDosProntos();
    void removerDosProntos(std::uint64_t id);
    void liberarVaga(Tarefa& t);
    void executar(const TarefaPtr& t, std::unique_lock<std::mutex>& trava);
    void pontoDePreempcao(const TarefaPtr& t, std::unique_lock<std::mutex>& trava);
    void lacoDoTrabalhador();
    [[nodiscard]] std::size_t ativas() const;
    [[nodiscard]] std::size_t threadsEfetivas() const;
    [[nodiscard]] RetratoDaTarefa retrato(const Tarefa& t) const;
};

// ---------------------------------------------------------------------------

void GerenciadorDeTarefas::Impl::registrar(Tarefa& t, TransicaoDaTarefa transicao,
                                           EstadoDaTarefa para, std::string detalhe) {
    const auto agora = Relogio::now();
    const double decorrido = emMs(t.marcaDeEstado, agora);

    // A contabilidade de tempo do PCB e fechada na SAIDA de cada estado. E o
    // que torna o perfil CPU-bound x I/O-bound uma medicao.
    switch (t.pcb.estado) {
        case EstadoDaTarefa::Execucao:
            t.pcb.tempoDeProcessamentoMs += decorrido;
            somaProcessamentoMs += decorrido;
            break;
        case EstadoDaTarefa::Espera:
            t.pcb.tempoDeEsperaDeIoMs += decorrido;
            break;
        case EstadoDaTarefa::Pronta:
            t.pcb.tempoNaFilaDeProntosMs += decorrido;
            break;
        default:
            break;  // Nova, Bloqueada, Suspensa e Terminada nao tem acumulador
    }

    const EstadoDaTarefa de = t.pcb.estado;

    // Troca de contexto: so existe quando o processador troca de dono, isto e,
    // quando a tarefa entra ou sai do estado de execucao.
    if (de == EstadoDaTarefa::Execucao || para == EstadoDaTarefa::Execucao) {
        ++t.pcb.trocasDeContexto;
        ++trocasDeContexto;
    }
    if (transicao == TransicaoDaTarefa::TimeRunOut) {
        ++t.pcb.preempcoes;
        ++preempcoes;
    }

    t.pcb.estado = para;
    t.marcaDeEstado = agora;

    if (para == EstadoDaTarefa::Terminada) {
        t.pcb.terminadaEmMs = emMs(nascimento, agora);
        ultimaConclusao = agora;
        ++terminadas;
    }

    if (cfg.registrarEventos) {
        EventoDaTarefa ev;
        ev.idDaTarefa = t.pcb.id;
        ev.nomeDaTarefa = t.pcb.nome;
        ev.transicao = transicao;
        ev.de = de;
        ev.para = para;
        ev.instanteMs = emMs(nascimento, agora);
        ev.detalhe = std::move(detalhe);
        linhaDoTempo.push_back(std::move(ev));
        if (cfg.limiteDeEventos > 0 && linhaDoTempo.size() > cfg.limiteDeEventos) {
            linhaDoTempo.erase(linhaDoTempo.begin());
        }
    }
}

TarefaPtr GerenciadorDeTarefas::Impl::criar(std::string nome,
                                            std::function<void(ContextoDeTarefa&)> corpo,
                                            int prioridade, std::uint64_t idDoPai) {
    // A sequencia de CRIACAO do slide 08: nomear, inserir na lista de processos
    // conhecidos, determinar a prioridade inicial, criar o descritor.
    auto t = std::make_shared<Tarefa>();
    t->pcb.id = proximoId++;
    t->pcb.nome = std::move(nome);
    t->pcb.idDoPai = idDoPai;
    t->pcb.prioridadeEstatica = prioridade;
    t->pcb.prioridadeDinamica = prioridade;
    t->pcb.criadaEmMs = emMs(nascimento, Relogio::now());
    t->corpo = std::move(corpo);
    t->marcaDeEstado = Relogio::now();

    tabela.emplace(t->pcb.id, t);
    ++criadas;
    if (!houveTarefa) {
        primeiraSubmissao = t->marcaDeEstado;
        houveTarefa = true;
    }
    registrar(*t, TransicaoDaTarefa::Criacao, EstadoDaTarefa::Pronta,
              idDoPai ? "fork de " + std::to_string(idDoPai) : "submetida");
    return t;
}

void GerenciadorDeTarefas::Impl::inserirEmProntos(const TarefaPtr& t) {
    // A fila e mantida JA na ordem de dispatch (prioridade dinamica decrescente,
    // chegada como desempate), de modo que `filaDeProntos()` mostre exatamente
    // a ordem em que as tarefas serao despachadas - e nao uma ordem que o
    // escalonador recalcularia depois.
    auto onde = prontos.begin();
    while (onde != prontos.end()) {
        const auto outra = tabela.find(*onde);
        if (outra == tabela.end()) { ++onde; continue; }
        if (outra->second->pcb.prioridadeDinamica < t->pcb.prioridadeDinamica) break;
        ++onde;
    }
    prontos.insert(onde, t->pcb.id);
}

TarefaPtr GerenciadorDeTarefas::Impl::retirarDosProntos() {
    while (!prontos.empty()) {
        const std::uint64_t id = prontos.front();
        prontos.pop_front();
        const auto it = tabela.find(id);
        if (it == tabela.end() || it->second->terminada) continue;
        return it->second;
    }
    return nullptr;
}

void GerenciadorDeTarefas::Impl::removerDosProntos(std::uint64_t id) {
    const auto onde = std::find(prontos.begin(), prontos.end(), id);
    if (onde != prontos.end()) prontos.erase(onde);
}

void GerenciadorDeTarefas::Impl::liberarVaga(Tarefa& t) {
    if (!t.ocupaVaga) return;
    t.ocupaVaga = false;
    if (vagas) vagas->up();
}

void GerenciadorDeTarefas::Impl::executar(const TarefaPtr& t,
                                          std::unique_lock<std::mutex>& trava) {
    t->reivindicada = true;
    liberarVaga(*t);
    registrar(*t, TransicaoDaTarefa::Dispatch, EstadoDaTarefa::Execucao, "dispatch");

    Contexto ctx(*this, t);
    std::string erro;

    // O corpo roda FORA da trava - do contrario as tarefas se serializariam no
    // mutex do proprio gerenciador e nao haveria concorrencia alguma a medir.
    trava.unlock();
    if (!t->cancelada.load() && t->corpo) {
        try {
            t->corpo(ctx);
        } catch (const std::exception& e) {
            erro = e.what();
        } catch (...) {
            erro = "excecao desconhecida";
        }
    }
    trava.lock();

    std::string detalhe = "termino normal";
    if (!erro.empty()) {
        t->pcb.mensagem = "erro: " + erro;
        detalhe = "terminada por excecao: " + erro;
    } else if (t->cancelada.load()) {
        detalhe = "cancelada";
    }

    // Uma tarefa suspensa no momento do encerramento sai da suspensao para
    // terminar: `registrar` fecha a contabilidade do estado em que ela estava.
    t->suspensaoPedida = false;
    registrar(*t, TransicaoDaTarefa::Termino, EstadoDaTarefa::Terminada, std::move(detalhe));
    t->terminada = true;
    t->aviso.notify_all();
    alguemTerminou.notify_all();
}

void GerenciadorDeTarefas::Impl::pontoDePreempcao(const TarefaPtr& t,
                                                  std::unique_lock<std::mutex>& trava) {
    // SUSPENSAO (slide 08: "realizada por breves periodos, para atender um
    // momento de pico"). Cooperativa por necessidade: congelar uma thread de
    // fora, com travas na mao, travaria o programa inteiro.
    if (t->suspensaoPedida && !encerrando && !t->cancelada.load()) {
        registrar(*t, TransicaoDaTarefa::Suspensao, EstadoDaTarefa::Suspensa,
                  "suspensa por pedido externo");
        t->aviso.wait(trava, [&] {
            return !t->suspensaoPedida || encerrando || t->cancelada.load();
        });
        registrar(*t, TransicaoDaTarefa::Retomada, EstadoDaTarefa::Execucao,
                  "retomada do ponto em que parou");
    }

    // TIMERUNOUT. Preempta somente se ha alguem na fila de prontos: sem
    // disputa pelo processador, tirar a tarefa de execucao nao beneficiaria
    // ninguem e so somaria troca de contexto - o custo que o slide 07 cobra.
    if (prontos.empty() || encerrando) return;
    if (emMs(t->marcaDeEstado, Relogio::now()) < kQuantumMs) return;

    ++t->pcb.quantumsConsumidos;
    registrar(*t, TransicaoDaTarefa::TimeRunOut, EstadoDaTarefa::Pronta, "quantum esgotado");
    trava.unlock();
    // A devolucao do processador e real; o que nao existe em espaco de usuario
    // e o salvamento de contexto, e por isso a tarefa volta na mesma thread.
    std::this_thread::yield();
    trava.lock();
    registrar(*t, TransicaoDaTarefa::Dispatch, EstadoDaTarefa::Execucao,
              "redispatch apos timerunout");
}

void GerenciadorDeTarefas::Impl::lacoDoTrabalhador() {
    kPoolDaThread = this;
    std::unique_lock<std::mutex> trava(mtx);
    while (true) {
        temTrabalho.wait(trava, [this] { return !prontos.empty() || encerrando; });
        TarefaPtr t = retirarDosProntos();
        if (!t) {
            // So encerra com a fila de prontos vazia: nenhuma tarefa e
            // abandonada com alguem dormindo no join dela.
            if (encerrando) return;
            continue;
        }
        executar(t, trava);
    }
}

std::size_t GerenciadorDeTarefas::Impl::ativas() const {
    std::size_t n = 0;
    for (const auto& [id, t] : tabela) {
        (void)id;
        if (!t->terminada) ++n;
    }
    return n;
}

std::size_t GerenciadorDeTarefas::Impl::threadsEfetivas() const {
    // No modo monotarefa o trabalho roda na thread que submeteu: o denominador
    // da ocupacao e UM processador, e e isso que faz a comparacao com o modo
    // multitarefa ser a comparacao do slide 05.
    return monotarefa ? 1 : trabalhadores.size();
}

RetratoDaTarefa GerenciadorDeTarefas::Impl::retrato(const Tarefa& t) const {
    RetratoDaTarefa r;
    r.id = t.pcb.id;
    r.nome = t.pcb.nome;
    r.idDoPai = t.pcb.idDoPai;
    r.estado = t.pcb.estado;
    r.prioridadeEstatica = t.pcb.prioridadeEstatica;
    r.prioridadeDinamica = t.pcb.prioridadeDinamica;
    r.perfil = t.pcb.perfil();
    r.tempoDeProcessamentoMs = t.pcb.tempoDeProcessamentoMs;
    r.tempoDeEsperaDeIoMs = t.pcb.tempoDeEsperaDeIoMs;
    r.tempoNaFilaDeProntosMs = t.pcb.tempoNaFilaDeProntosMs;
    r.turnaroundMs = t.terminada ? t.pcb.turnaroundMs()
                                 : emMs(nascimento, Relogio::now()) - t.pcb.criadaEmMs;
    r.preempcoes = t.pcb.preempcoes;
    r.trocasDeContexto = t.pcb.trocasDeContexto;
    r.setoresLidos = t.pcb.setoresLidos;
    r.fracaoConcluida = t.pcb.fracaoConcluida();
    r.mensagem = t.pcb.mensagem;
    return r;
}

// ---------------------------------------------------------------------------
// Contexto da tarefa
// ---------------------------------------------------------------------------

std::uint64_t GerenciadorDeTarefas::Impl::Contexto::id() const { return tarefa_->pcb.id; }

bool GerenciadorDeTarefas::Impl::Contexto::cancelada() const {
    return tarefa_->cancelada.load();
}

void GerenciadorDeTarefas::Impl::Contexto::relatarProgresso(std::uint64_t feitos,
                                                            std::uint64_t totais) {
    tarefa_->pcb.passosFeitos.store(feitos, std::memory_order_relaxed);
    std::unique_lock<std::mutex> trava(impl_.mtx);
    tarefa_->pcb.passosTotais = totais;
    // Relatar progresso e o ponto de preempcao natural: a tarefa esta entre
    // dois pedacos de trabalho, e e aqui que suspensao e quantum valem.
    impl_.pontoDePreempcao(tarefa_, trava);
}

void GerenciadorDeTarefas::Impl::Contexto::contarSetoresLidos(std::uint64_t quantidade) {
    std::lock_guard<std::mutex> trava(impl_.mtx);
    tarefa_->pcb.setoresLidos += quantidade;
}

void GerenciadorDeTarefas::Impl::Contexto::relatarMensagem(std::string texto) {
    std::lock_guard<std::mutex> trava(impl_.mtx);
    tarefa_->pcb.mensagem = std::move(texto);
}

void GerenciadorDeTarefas::Impl::Contexto::entrarEmEspera(const std::string& motivo) {
    std::lock_guard<std::mutex> trava(impl_.mtx);
    impl_.registrar(*tarefa_, TransicaoDaTarefa::PedidoDeEntradaSaida,
                    EstadoDaTarefa::Espera, motivo);
    impl_.espera.push_back(tarefa_->pcb.id);
}

void GerenciadorDeTarefas::Impl::Contexto::sairDeEspera() {
    std::lock_guard<std::mutex> trava(impl_.mtx);
    std::erase(impl_.espera, tarefa_->pcb.id);
    // ESPERA -> PRONTA (WakeUp) e so depois PRONTA -> EXECUCAO (Dispatch). O
    // slide 07 e explicito: nao existe transicao ESPERA -> EXECUCAO.
    impl_.registrar(*tarefa_, TransicaoDaTarefa::WakeUp, EstadoDaTarefa::Pronta,
                    "e/s concluida");
    // Envelhecimento: quem acabou de esperar E/S ganha prioridade. E a politica
    // que o slide 10 recomenda para favorecer o processo I/O-bound, que usa o
    // processador em rajadas curtas.
    if (tarefa_->pcb.prioridadeDinamica < kPrioridadeMaxima) {
        ++tarefa_->pcb.prioridadeDinamica;
    }
    impl_.registrar(*tarefa_, TransicaoDaTarefa::Dispatch, EstadoDaTarefa::Execucao,
                    "retoma apos a e/s");
}

std::uint64_t GerenciadorDeTarefas::Impl::Contexto::criarSubtarefa(
    std::string nome, std::function<void(ContextoDeTarefa&)> corpo) {
    std::unique_lock<std::mutex> trava(impl_.mtx);
    if (impl_.encerrando) {
        throw std::runtime_error("gerenciador de tarefas em encerramento: fork recusado");
    }
    // FORK do slide 08: o filho herda a prioridade do pai e entra na arvore de
    // processos. O filho NAO consome vaga da fila de prontos - barrar um fork
    // pela capacidade da fila travaria o join correspondente.
    TarefaPtr filho = impl_.criar(std::move(nome), std::move(corpo),
                                  tarefa_->pcb.prioridadeEstatica, tarefa_->pcb.id);
    tarefa_->pcb.filhos.push_back(filho->pcb.id);
    impl_.inserirEmProntos(filho);
    const std::uint64_t id = filho->pcb.id;
    trava.unlock();
    impl_.temTrabalho.notify_one();
    return id;
}

void GerenciadorDeTarefas::Impl::Contexto::aguardar(std::uint64_t idDaSubtarefa) {
    std::unique_lock<std::mutex> trava(impl_.mtx);
    const auto it = impl_.tabela.find(idDaSubtarefa);
    if (it == impl_.tabela.end()) return;
    TarefaPtr filho = it->second;
    if (filho->terminada) return;

    if (!filho->reivindicada) {
        // DEADLOCK DE POOL, e a solucao adotada.
        //
        // Se esta thread ficasse dormindo no join e ela fosse a ultima livre do
        // pool, ninguem sobraria para executar o filho: o pai esperaria para
        // sempre por um filho que nunca seria despachado. A solucao aqui e
        // executar o filho NESTA MESMA THREAD, que de todo modo ja estaria
        // parada. Nao custa thread nova, nao depende do tamanho do pool e
        // funciona em cadeia (o filho pode fazer fork/join tambem).
        //
        // A alternativa - crescer o pool temporariamente - foi descartada: o
        // custo de criar thread no meio do join e justamente o que o pool
        // existe para evitar, e o numero de threads deixaria de ser o
        // denominador conhecido da ocupacao medida.
        impl_.removerDosProntos(idDaSubtarefa);
        impl_.registrar(*tarefa_, TransicaoDaTarefa::Bloqueio, EstadoDaTarefa::Bloqueada,
                        "join: executa a subtarefa " + std::to_string(idDaSubtarefa) +
                            " na propria thread");
        impl_.executar(filho, trava);
    } else {
        // O filho ja esta em alguma thread: aqui o pai apenas BLOQUEIA, no
        // sentido do slide 07 - espera autorizacao para prosseguir, nao
        // conclusao de E/S.
        impl_.registrar(*tarefa_, TransicaoDaTarefa::Bloqueio, EstadoDaTarefa::Bloqueada,
                        "join: aguardando a subtarefa " + std::to_string(idDaSubtarefa));
        filho->aviso.wait(trava, [&] { return filho->terminada || impl_.encerrando; });
    }

    impl_.registrar(*tarefa_, TransicaoDaTarefa::Desbloqueio, EstadoDaTarefa::Pronta,
                    "join concluido");
    impl_.registrar(*tarefa_, TransicaoDaTarefa::Dispatch, EstadoDaTarefa::Execucao,
                    "retoma apos o join");
}

// ---------------------------------------------------------------------------
// Interface publica
// ---------------------------------------------------------------------------

GerenciadorDeTarefas::GerenciadorDeTarefas() : GerenciadorDeTarefas(Config{}) {}

GerenciadorDeTarefas::GerenciadorDeTarefas(Config config) : d(std::make_unique<Impl>()) {
    d->cfg = config;
    if (d->cfg.threads == 0) {
        const unsigned n = std::thread::hardware_concurrency();
        d->cfg.threads = n > 0 ? static_cast<std::size_t>(n) : std::size_t{2};
    }
    if (d->cfg.capacidadeDaFila == 0) d->cfg.capacidadeDaFila = 1;
    d->vagas.emplace(static_cast<int>(d->cfg.capacidadeDaFila));

    d->trabalhadores.reserve(d->cfg.threads);
    for (std::size_t i = 0; i < d->cfg.threads; ++i) {
        d->trabalhadores.emplace_back([impl = d.get()] { impl->lacoDoTrabalhador(); });
    }
}

GerenciadorDeTarefas::~GerenciadorDeTarefas() {
    {
        std::lock_guard<std::mutex> trava(d->mtx);
        d->encerrando = true;
        for (auto& [id, t] : d->tabela) {
            (void)id;
            t->cancelada.store(true);
            t->suspensaoPedida = false;
        }
        // Nenhuma tarefa abandonada sem acordar quem a aguarda: o que ainda
        // estava na fila de prontos termina aqui, com o motivo registrado, e os
        // joins pendentes sao notificados.
        while (!d->prontos.empty()) {
            const std::uint64_t id = d->prontos.front();
            d->prontos.pop_front();
            const auto it = d->tabela.find(id);
            if (it == d->tabela.end() || it->second->terminada) continue;
            Tarefa& t = *it->second;
            d->liberarVaga(t);
            d->registrar(t, TransicaoDaTarefa::Termino, EstadoDaTarefa::Terminada,
                         "abandonada: gerenciador encerrado");
            t.terminada = true;
            t.aviso.notify_all();
        }
        for (auto& [id, t] : d->tabela) {
            (void)id;
            t->aviso.notify_all();
        }
    }
    d->temTrabalho.notify_all();
    d->alguemTerminou.notify_all();
    for (std::thread& t : d->trabalhadores) {
        if (t.joinable()) t.join();
    }
}

std::uint64_t GerenciadorDeTarefas::submeter(std::string nome,
                                             std::function<void(ContextoDeTarefa&)> corpo,
                                             int prioridade) {
    bool mono = false;
    {
        std::lock_guard<std::mutex> trava(d->mtx);
        if (d->encerrando) {
            throw std::runtime_error("gerenciador de tarefas em encerramento");
        }
        mono = d->monotarefa;
    }

    if (mono) {
        // MODO MONOTAREFA. O corpo e o MESMO, o trabalho e o MESMO; muda so o
        // paralelismo, que e a unica forma de a comparacao de ocupacao do
        // slide 05 significar alguma coisa. A tarefa roda na thread que
        // submeteu, uma depois da outra.
        std::unique_lock<std::mutex> trava(d->mtx);
        TarefaPtr t = d->criar(std::move(nome), std::move(corpo), prioridade, 0);
        const std::uint64_t id = t->pcb.id;
        d->executar(t, trava);
        return id;
    }

    // Capacidade da fila de prontos. Submissao feita de DENTRO do pool nao
    // espera por vaga: isso seria um deadlock entre a tarefa que submete e a
    // fila que so esvazia quando as tarefas sao despachadas.
    const bool deDentroDoPool = (kPoolDaThread == d.get());
    bool comVaga = false;
    if (!deDentroDoPool && d->vagas) {
        d->vagas->down();
        comVaga = true;
    }

    std::uint64_t id = 0;
    {
        std::unique_lock<std::mutex> trava(d->mtx);
        if (d->encerrando) {
            if (comVaga) d->vagas->up();
            throw std::runtime_error("gerenciador de tarefas em encerramento");
        }
        TarefaPtr t = d->criar(std::move(nome), std::move(corpo), prioridade, 0);
        t->ocupaVaga = comVaga;
        id = t->pcb.id;
        d->inserirEmProntos(t);
    }
    d->temTrabalho.notify_one();
    return id;
}

void GerenciadorDeTarefas::definirModoMonotarefa(bool ativo) {
    std::lock_guard<std::mutex> trava(d->mtx);
    d->monotarefa = ativo;
}

bool GerenciadorDeTarefas::modoMonotarefa() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    return d->monotarefa;
}

void GerenciadorDeTarefas::cancelar(std::uint64_t id) {
    std::lock_guard<std::mutex> trava(d->mtx);
    const auto it = d->tabela.find(id);
    if (it == d->tabela.end()) return;
    Tarefa& t = *it->second;
    if (t.terminada) return;
    t.cancelada.store(true);
    // O cancelamento vence a suspensao: uma tarefa suspensa precisa acordar
    // para poder terminar.
    t.suspensaoPedida = false;
    t.aviso.notify_all();
    if (!t.reivindicada) {
        // Ainda nao despachada: destruicao direta, sem gastar processador.
        d->removerDosProntos(id);
        d->liberarVaga(t);
        d->registrar(t, TransicaoDaTarefa::Termino, EstadoDaTarefa::Terminada,
                     "cancelada antes do dispatch");
        t.terminada = true;
        t.aviso.notify_all();
        d->alguemTerminou.notify_all();
    }
}

void GerenciadorDeTarefas::cancelarTudo() {
    std::vector<std::uint64_t> ids;
    {
        std::lock_guard<std::mutex> trava(d->mtx);
        ids.reserve(d->tabela.size());
        for (const auto& [id, t] : d->tabela) {
            if (!t->terminada) ids.push_back(id);
        }
    }
    for (const std::uint64_t id : ids) cancelar(id);
}

void GerenciadorDeTarefas::suspender(std::uint64_t id) {
    std::lock_guard<std::mutex> trava(d->mtx);
    const auto it = d->tabela.find(id);
    if (it == d->tabela.end()) return;
    Tarefa& t = *it->second;
    if (t.terminada || t.cancelada.load()) return;
    t.suspensaoPedida = true;
    if (!t.reivindicada && t.pcb.estado == EstadoDaTarefa::Pronta) {
        // Suspender antes do dispatch e o caso facil: basta tirar da lista de
        // prontos. A vaga da fila continua retida, porque a tarefa continua
        // existindo e vai voltar para a fila na retomada.
        d->removerDosProntos(id);
        d->registrar(t, TransicaoDaTarefa::Suspensao, EstadoDaTarefa::Suspensa,
                     "suspensa antes do dispatch");
    }
}

void GerenciadorDeTarefas::retomar(std::uint64_t id) {
    {
        std::lock_guard<std::mutex> trava(d->mtx);
        const auto it = d->tabela.find(id);
        if (it == d->tabela.end()) return;
        Tarefa& t = *it->second;
        t.suspensaoPedida = false;
        if (t.pcb.estado == EstadoDaTarefa::Suspensa && !t.reivindicada) {
            d->registrar(t, TransicaoDaTarefa::Retomada, EstadoDaTarefa::Pronta,
                         "retomada: volta para a fila de prontos");
            d->inserirEmProntos(it->second);
        }
        t.aviso.notify_all();
    }
    d->temTrabalho.notify_one();
}

void GerenciadorDeTarefas::aguardar(std::uint64_t id) {
    std::unique_lock<std::mutex> trava(d->mtx);
    const auto it = d->tabela.find(id);
    if (it == d->tabela.end()) return;
    TarefaPtr t = it->second;
    t->aviso.wait(trava, [&] { return t->terminada || d->encerrando; });
}

void GerenciadorDeTarefas::aguardarTodas() {
    std::unique_lock<std::mutex> trava(d->mtx);
    d->alguemTerminou.wait(trava, [this] { return d->ativas() == 0 || d->encerrando; });
}

std::vector<RetratoDaTarefa> GerenciadorDeTarefas::tarefas() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    std::vector<RetratoDaTarefa> saida;
    saida.reserve(d->tabela.size());
    for (const auto& [id, t] : d->tabela) {
        (void)id;
        saida.push_back(d->retrato(*t));
    }
    return saida;
}

std::optional<RetratoDaTarefa> GerenciadorDeTarefas::tarefa(std::uint64_t id) const {
    std::lock_guard<std::mutex> trava(d->mtx);
    const auto it = d->tabela.find(id);
    if (it == d->tabela.end()) return std::nullopt;
    return d->retrato(*it->second);
}

std::vector<EventoDaTarefa> GerenciadorDeTarefas::eventos() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    return d->linhaDoTempo;
}

EstatisticasDeTarefas GerenciadorDeTarefas::estatisticas() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    const auto agora = Relogio::now();

    EstatisticasDeTarefas e;
    e.threadsDoPool = d->threadsEfetivas();
    e.tarefasCriadas = d->criadas;
    e.tarefasTerminadas = d->terminadas;
    e.trocasDeContexto = d->trocasDeContexto;
    e.preempcoes = d->preempcoes;

    // Tempo em execucao ainda nao fechado: o que as tarefas que estao rodando
    // AGORA acumularam desde o ultimo registro de transicao.
    double processamento = d->somaProcessamentoMs;
    for (const auto& [id, t] : d->tabela) {
        (void)id;
        switch (t->pcb.estado) {
            case EstadoDaTarefa::Pronta:    ++e.tarefasProntas; break;
            case EstadoDaTarefa::Espera:    ++e.tarefasEmEspera; break;
            case EstadoDaTarefa::Bloqueada: ++e.tarefasBloqueadas; break;
            case EstadoDaTarefa::Execucao:
                ++e.tarefasEmExecucao;
                processamento += emMs(t->marcaDeEstado, agora);
                break;
            default: break;
        }
    }

    if (d->houveTarefa) {
        e.tempoTotalMs = (d->ativas() > 0) ? emMs(d->primeiraSubmissao, agora)
                                           : emMs(d->primeiraSubmissao, d->ultimaConclusao);
    }

    // OCUPACAO DO POOL: tempo em execucao sobre tempo total, como no slide 05.
    //
    // O denominador e o tempo de parede, NAO o tempo de parede multiplicado
    // pelo numero de threads. E deliberado: o que o slide compara e a fracao
    // do tempo em que havia processamento acontecendo. Em modo monotarefa, a
    // unica thread fica parada em cada espera de E/S e a ocupacao cai para a
    // razao entre processamento e processamento+espera (os tais 30%); com o
    // pool, enquanto uma tarefa espera a E/S outra calcula, e a fracao sobe.
    //
    // Com varias threads o numerador pode passar o denominador (mais de um
    // processador ocupado ao mesmo tempo); o valor e limitado a 1, que se le
    // como "houve processamento em andamento durante todo o tempo".
    if (e.tempoTotalMs > 0.0) {
        e.ocupacaoDoPool = processamento / e.tempoTotalMs;
        if (e.ocupacaoDoPool > 1.0) e.ocupacaoDoPool = 1.0;
        if (e.ocupacaoDoPool < 0.0) e.ocupacaoDoPool = 0.0;
    }
    return e;
}

void GerenciadorDeTarefas::zerarEstatisticas() {
    std::lock_guard<std::mutex> trava(d->mtx);
    d->linhaDoTempo.clear();
    d->trocasDeContexto = 0;
    d->preempcoes = 0;
    d->criadas = 0;
    d->terminadas = 0;
    d->somaProcessamentoMs = 0.0;
    d->houveTarefa = false;
    d->nascimento = Relogio::now();
}

std::size_t GerenciadorDeTarefas::removerTerminadas() {
    std::lock_guard<std::mutex> trava(d->mtx);
    // Uma terminada nao esta em prontos nem em espera, e quem ainda a segura
    // (o trabalhador que acabou de roda-la) tem a propria copia do ponteiro.
    // Um JOIN posterior sobre um id que saiu volta na hora - o mesmo que
    // `aguardar` ja faz com uma tarefa terminada.
    return std::erase_if(d->tabela, [](const auto& par) { return par.second->terminada; });
}

std::vector<std::uint64_t> GerenciadorDeTarefas::filaDeProntos() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    return {d->prontos.begin(), d->prontos.end()};
}

std::vector<std::uint64_t> GerenciadorDeTarefas::filaDeEspera() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    return d->espera;
}

// ---------------------------------------------------------------------------
// EmEspera: a transicao EXECUCAO -> ESPERA -> PRONTA com escopo
// ---------------------------------------------------------------------------

ContextoDeTarefa::EmEspera::EmEspera(ContextoDeTarefa& ctx, std::string motivo) : ctx_(ctx) {
    ctx_.entrarEmEspera(motivo);
}

ContextoDeTarefa::EmEspera::~EmEspera() {
    // O destrutor nao pode lancar; `sairDeEspera` nao lanca por construcao, mas
    // a garantia fica explicita aqui.
    try {
        ctx_.sairDeEspera();
    } catch (...) {
    }
}

}  // namespace disco
