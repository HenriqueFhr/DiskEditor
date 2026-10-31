// ---------------------------------------------------------------------------
// src/dispositivo/escalonador_io.cpp  -  camada 1: escalonamento de verdade
//
// A unidade de escalonamento deixa de ser teoria aqui. `lerSetores` NAO le: ela
// cria uma requisicao, coloca na FILA DE PRONTOS e bloqueia a thread chamadora
// numa variavel de condicao. A thread servidora retira da fila pela politica
// escolhida, faz a E/S e acorda quem esperava. A correspondencia com os slides
// de processos e direta:
//
//      EXECUCAO -> ESPERA ..... a chamadora entra no wait da sua condicao
//      PRONTO ................. a requisicao esta na fila
//      dispatch ............... a servidora toma a requisicao da fila
//      timerunout ............. o quantum em setores esgotou: preempcao
//      wakeup ................. notify na condicao da requisicao concluida
//
// A fila e UNICA e servida por N servidoras, o caso "fortemente acoplado" do
// slide de multiplos processadores - e por isso ela exige exclusao mutua. Toda
// a estrutura vive sob um mutex; a E/S em si acontece FORA dele, senao as
// servidoras se serializariam e nao haveria concorrencia alguma a medir.
// ---------------------------------------------------------------------------
#include "disco/dispositivo/escalonador_io.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <sstream>
#include <thread>
#include <utility>

namespace disco {

std::string nomeDoEscalonamento(PoliticaDeEscalonamento p) {
    switch (p) {
        case PoliticaDeEscalonamento::Fcfs:            return "fcfs";
        case PoliticaDeEscalonamento::Sjf:             return "sjf";
        case PoliticaDeEscalonamento::Circular:        return "circular";
        case PoliticaDeEscalonamento::Prioridade:      return "prioridade";
        case PoliticaDeEscalonamento::MultiplasFilas:  return "multifilas";
        case PoliticaDeEscalonamento::MultiplasFilasRealimentadas:
            return "multifilas-realimentadas";
        case PoliticaDeEscalonamento::Sstf:            return "sstf";
        case PoliticaDeEscalonamento::Scan:            return "scan";
        case PoliticaDeEscalonamento::CScan:           return "cscan";
    }
    return "?";
}

PoliticaDeEscalonamento escalonamentoPorNome(const std::string& nome) {
    if (nome == "fcfs" || nome == "fifo") return PoliticaDeEscalonamento::Fcfs;
    if (nome == "sjf")                    return PoliticaDeEscalonamento::Sjf;
    if (nome == "circular" || nome == "rr") return PoliticaDeEscalonamento::Circular;
    if (nome == "prioridade")             return PoliticaDeEscalonamento::Prioridade;
    if (nome == "multifilas")             return PoliticaDeEscalonamento::MultiplasFilas;
    if (nome == "multifilas-realimentadas" || nome == "realimentadas")
        return PoliticaDeEscalonamento::MultiplasFilasRealimentadas;
    if (nome == "sstf")  return PoliticaDeEscalonamento::Sstf;
    if (nome == "scan")  return PoliticaDeEscalonamento::Scan;
    if (nome == "cscan" || nome == "c-scan") return PoliticaDeEscalonamento::CScan;
    throw ErroDeDispositivo("politica de escalonamento desconhecida: '" + nome + "'");
}

bool escalonamentoEhPreemptivo(PoliticaDeEscalonamento p) {
    // A classificacao e a do slide: FIFO e SJF sao nao preemptivos; circular,
    // prioridades e as multiplas filas sao preemptivos. SSTF, SCAN e C-SCAN
    // sao politicas de disco e atendem a requisicao inteira - interromper uma
    // transferencia no meio nao economiza deslocamento de cabecote algum.
    switch (p) {
        case PoliticaDeEscalonamento::Circular:
        case PoliticaDeEscalonamento::Prioridade:
        case PoliticaDeEscalonamento::MultiplasFilas:
        case PoliticaDeEscalonamento::MultiplasFilasRealimentadas:
            return true;
        default:
            return false;
    }
}

namespace {

/// Quantos preterimentos (vezes em que a requisicao foi passada para tras) valem
/// um nivel de prioridade no envelhecimento. Sem isso, uma requisicao de lote
/// numa fila alimentada por requisicoes interativas nunca seria atendida - o
/// starvation do slide.
constexpr std::uint32_t kPreterimentosPorNivel = 3;

/// Niveis de fila no esquema de multiplas filas (sistema/interativo, normal, lote).
constexpr int kNiveisDeFila = 3;

/// Modelo de custo da SIMULACAO de `compararPoliticas`. Nao e medicao: e um
/// modelo declarado, com busca proporcional ao deslocamento do cabecote e
/// transferencia proporcional ao numero de setores. Os numeros foram escolhidos
/// para que a busca domine em acesso espalhado - que e exatamente a razao de
/// SSTF e SCAN existirem.
constexpr double kMsPorSetorDeBusca = 0.001;      ///< 1 ms a cada 1000 setores
constexpr double kMsPorSetorTransferido = 0.010;  ///< 10 ms a cada 1000 setores

/// Visao de uma requisicao candidata, suficiente para qualquer das politicas.
/// Existe para que a ESCOLHA seja o mesmo codigo no escalonador real e na
/// simulacao de comparacao - se fossem duas implementacoes, a tabela comparativa
/// do relatorio nao provaria nada sobre o escalonador de verdade.
struct Candidato {
    Lba posicao{0};             ///< LBA que seria atendido agora
    std::size_t restantes{0};   ///< setores que faltam (criterio do SJF)
    int prioridade{0};          ///< prioridade EFETIVA, ja envelhecida
    int nivel{0};               ///< fila de origem, nas multiplas filas
    std::uint64_t ordem{0};     ///< ordem de chegada: desempate estavel
};

[[nodiscard]] std::uint64_t distancia(Lba a, Lba b) { return a > b ? a - b : b - a; }

/// Escolhe o indice do proximo candidato a ser atendido.
/// `sentidoCrescente` e o estado do elevador, atualizado em SCAN.
[[nodiscard]] std::size_t escolherCandidato(PoliticaDeEscalonamento politica,
                                            const std::vector<Candidato>& c,
                                            Lba cabecote, bool& sentidoCrescente) {
    std::size_t melhor = 0;
    switch (politica) {
        case PoliticaDeEscalonamento::Fcfs:
        case PoliticaDeEscalonamento::Circular:
            // Ordem de chegada. No circular, quem sofreu preempcao volta ao fim
            // da fila e por isso recebe uma `ordem` nova.
            for (std::size_t i = 1; i < c.size(); ++i) {
                if (c[i].ordem < c[melhor].ordem) melhor = i;
            }
            return melhor;

        case PoliticaDeEscalonamento::Sjf:
            // "Menor tempo de utilizacao primeiro". Aqui o tempo de servico e
            // estimavel sem adivinhacao: e o numero de setores pedidos - a
            // dificuldade que o slide aponta no SJF de CPU nao existe em E/S.
            for (std::size_t i = 1; i < c.size(); ++i) {
                if (c[i].restantes < c[melhor].restantes ||
                    (c[i].restantes == c[melhor].restantes &&
                     c[i].ordem < c[melhor].ordem)) {
                    melhor = i;
                }
            }
            return melhor;

        case PoliticaDeEscalonamento::Prioridade:
            for (std::size_t i = 1; i < c.size(); ++i) {
                if (c[i].prioridade < c[melhor].prioridade ||
                    (c[i].prioridade == c[melhor].prioridade &&
                     c[i].ordem < c[melhor].ordem)) {
                    melhor = i;
                }
            }
            return melhor;

        case PoliticaDeEscalonamento::MultiplasFilas:
        case PoliticaDeEscalonamento::MultiplasFilasRealimentadas:
            // Uma fila por nivel; uma fila so executa quando as de nivel menor
            // estao vazias. Dentro da fila, FIFO.
            for (std::size_t i = 1; i < c.size(); ++i) {
                if (c[i].nivel < c[melhor].nivel ||
                    (c[i].nivel == c[melhor].nivel && c[i].ordem < c[melhor].ordem)) {
                    melhor = i;
                }
            }
            return melhor;

        case PoliticaDeEscalonamento::Sstf:
            for (std::size_t i = 1; i < c.size(); ++i) {
                const std::uint64_t di = distancia(c[i].posicao, cabecote);
                const std::uint64_t dm = distancia(c[melhor].posicao, cabecote);
                if (di < dm || (di == dm && c[i].ordem < c[melhor].ordem)) melhor = i;
            }
            return melhor;

        case PoliticaDeEscalonamento::Scan: {
            // Elevador: varre num sentido atendendo o que encontra; esgotado o
            // sentido, inverte.
            bool achou = false;
            for (std::size_t i = 0; i < c.size(); ++i) {
                const bool noSentido = sentidoCrescente ? (c[i].posicao >= cabecote)
                                                        : (c[i].posicao <= cabecote);
                if (!noSentido) continue;
                if (!achou) { melhor = i; achou = true; continue; }
                const bool antes = sentidoCrescente
                                       ? (c[i].posicao < c[melhor].posicao)
                                       : (c[i].posicao > c[melhor].posicao);
                if (antes) melhor = i;
            }
            if (achou) return melhor;

            sentidoCrescente = !sentidoCrescente;
            for (std::size_t i = 1; i < c.size(); ++i) {
                const bool antes = sentidoCrescente
                                       ? (c[i].posicao < c[melhor].posicao)
                                       : (c[i].posicao > c[melhor].posicao);
                if (antes) melhor = i;
            }
            return melhor;
        }

        case PoliticaDeEscalonamento::CScan: {
            // Elevador circular: sempre no sentido crescente. Chegando ao fim,
            // o cabecote volta ao inicio SEM atender ninguem no caminho de
            // volta - e isso que torna a espera maxima mais justa que no SCAN.
            bool achou = false;
            for (std::size_t i = 0; i < c.size(); ++i) {
                if (c[i].posicao < cabecote) continue;
                if (!achou || c[i].posicao < c[melhor].posicao) { melhor = i; achou = true; }
            }
            if (achou) return melhor;
            for (std::size_t i = 1; i < c.size(); ++i) {
                if (c[i].posicao < c[melhor].posicao) melhor = i;
            }
            return melhor;
        }
    }
    return melhor;
}

/// Quantum efetivo de uma requisicao.
///
/// No escalonamento CIRCULAR puro o quantum e o MESMO para todos: e a propria
/// definicao do round robin no slide, e e o que torna a politica justa. A
/// variacao de quantum por nivel pertence as MULTIPLAS FILAS, em que a fila de
/// maior prioridade (nivel menor) recebe quantum MENOR para responder rapido e
/// a de menor prioridade recebe quantum maior para gastar menos troca de
/// contexto.
///
/// Confundir as duas coisas tem efeito observavel: como o nivel e derivado da
/// prioridade, uma requisicao de prioridade Normal (nivel 1) receberia o dobro
/// do quantum no circular, e a politica deixaria de ser circular.
[[nodiscard]] std::size_t quantumEfetivo(PoliticaDeEscalonamento politica,
                                         std::size_t quantumBase, int nivel) {
    switch (politica) {
        case PoliticaDeEscalonamento::MultiplasFilas:
        case PoliticaDeEscalonamento::MultiplasFilasRealimentadas:
            return quantumBase * static_cast<std::size_t>(nivel + 1);
        default:
            return quantumBase;
    }
}

/// Nome da thread chamadora, so para a coluna "tarefa" da tela.
[[nodiscard]] std::string nomeDaThreadAtual() {
    std::ostringstream fluxo;
    fluxo << "thread " << std::this_thread::get_id();
    return fluxo.str();
}

using Relogio = std::chrono::steady_clock;

[[nodiscard]] double emMs(Relogio::time_point de, Relogio::time_point ate) {
    return std::chrono::duration<double, std::milli>(ate - de).count();
}

/// Uma requisicao na fila de prontos. O `cv` proprio e o que permite acordar
/// exatamente a thread que pediu ESTE setor, e nao todas as que esperam.
struct Requisicao {
    std::uint64_t id{0};
    Lba inicio{0};
    std::size_t quantidade{0};
    std::size_t feitos{0};
    bool escrita{false};
    Prioridade prioridade{Prioridade::Normal};
    std::string tarefa;

    std::byte* destino{nullptr};
    const std::byte* origem{nullptr};

    Relogio::time_point chegada{};
    Relogio::time_point inicioDoServico{};
    Relogio::time_point fim{};
    bool comecou{false};

    std::uint64_t deslocamento{0};
    std::uint32_t preempcoes{0};
    std::uint32_t esperas{0};   ///< quantas vezes foi preterida
    int nivel{0};
    std::uint64_t ordem{0};     ///< posicao na fila; muda na preempcao

    bool concluida{false};
    std::exception_ptr erro;
    std::condition_variable cv;
};

using RequisicaoPtr = std::shared_ptr<Requisicao>;

}  // namespace

// ---------------------------------------------------------------------------

struct EscalonadorDeIO::Impl {
    DispositivoPtr abaixo;
    Config cfg;
    InfoDispositivo info;

    mutable std::mutex mtx;             ///< exclusao mutua da fila unica
    std::condition_variable temTrabalho;
    std::vector<RequisicaoPtr> fila;
    std::vector<std::thread> servidoras;
    bool encerrando{false};

    std::uint64_t proximoId{1};
    std::uint64_t proximaOrdem{1};
    Lba cabecote{0};
    bool sentidoCrescente{true};

    Relogio::time_point nascimento{Relogio::now()};
    Relogio::time_point primeiraChegada{};
    Relogio::time_point ultimoFim{};
    bool houveRequisicao{false};

    std::vector<RequisicaoAtendida> historico;
    std::uint64_t requisicoes{0};
    std::uint64_t setoresTransferidos{0};
    std::uint64_t deslocamentoTotal{0};
    std::uint64_t preempcoes{0};
    std::uint64_t trocasDeContexto{0};
    double somaTurnaround{0.0};
    double maiorTurnaround{0.0};
    double somaEspera{0.0};
    double maiorEspera{0.0};
    std::size_t maiorFila{0};
    std::uint64_t maiorEsperaNaFila{0};

    /// Prioridade efetiva: a prioridade estatica melhorada pelo
    /// ENVELHECIMENTO. E o "acrescimo de prioridade" do slide, aqui aplicado a
    /// quem foi preterido muitas vezes, e e o que impede starvation.
    [[nodiscard]] int prioridadeEfetiva(const Requisicao& r) const {
        int base = static_cast<int>(r.prioridade);
        if (cfg.envelhecimento) {
            base -= static_cast<int>(r.esperas / kPreterimentosPorNivel);
        }
        return base < 0 ? 0 : base;
    }

    /// Enfileira e bloqueia a chamadora ate a conclusao. Este metodo E a
    /// transicao EXECUCAO -> ESPERA -> PRONTO -> EXECUCAO do slide de processos.
    void submeter(const RequisicaoPtr& req) {
        std::unique_lock<std::mutex> trava(mtx);
        if (encerrando) {
            throw ErroDeDispositivo("escalonador de E/S em encerramento");
        }
        req->id = proximoId++;
        req->ordem = proximaOrdem++;
        req->chegada = Relogio::now();
        req->nivel = static_cast<int>(req->prioridade);
        if (req->nivel >= kNiveisDeFila) req->nivel = kNiveisDeFila - 1;
        if (!houveRequisicao) {
            primeiraChegada = req->chegada;
            houveRequisicao = true;
        }
        fila.push_back(req);
        maiorFila = std::max(maiorFila, fila.size());
        trava.unlock();
        temTrabalho.notify_one();

        trava.lock();
        req->cv.wait(trava, [&] { return req->concluida; });
        if (req->erro) std::rethrow_exception(req->erro);
    }

    void lacoDaServidora() {
        std::unique_lock<std::mutex> trava(mtx);
        while (true) {
            temTrabalho.wait(trava, [&] { return !fila.empty() || encerrando; });
            if (fila.empty()) {
                // So sai quando a fila esta vazia: nenhuma requisicao e
                // abandonada com a chamadora dormindo sobre ela.
                if (encerrando) return;
                continue;
            }

            // -------- escolha (a politica de escalonamento) ------------------
            std::vector<Candidato> candidatos;
            candidatos.reserve(fila.size());
            for (const RequisicaoPtr& r : fila) {
                Candidato c;
                c.posicao = r->inicio + r->feitos;
                c.restantes = r->quantidade - r->feitos;
                c.prioridade = prioridadeEfetiva(*r);
                c.nivel = r->nivel;
                c.ordem = r->ordem;
                candidatos.push_back(c);
            }
            const std::size_t escolhido =
                escolherCandidato(cfg.politica, candidatos, cabecote, sentidoCrescente);

            RequisicaoPtr req = fila[escolhido];
            fila.erase(fila.begin() + static_cast<std::ptrdiff_t>(escolhido));

            // Quem ficou na fila foi PRETERIDO. O contador e o indicio de
            // starvation que a tela mostra, e a entrada do envelhecimento.
            for (const RequisicaoPtr& r : fila) {
                ++r->esperas;
                maiorEsperaNaFila = std::max(maiorEsperaNaFila,
                                             static_cast<std::uint64_t>(r->esperas));
            }

            // -------- dispatch ----------------------------------------------
            if (!req->comecou) {
                req->comecou = true;
                req->inicioDoServico = Relogio::now();
            }
            ++trocasDeContexto;

            const Lba alvo = req->inicio + req->feitos;
            const std::uint64_t salto = distancia(alvo, cabecote);
            deslocamentoTotal += salto;
            req->deslocamento += salto;

            std::size_t fatia = req->quantidade - req->feitos;
            if (escalonamentoEhPreemptivo(cfg.politica) && cfg.quantumEmSetores > 0) {
                fatia = std::min(fatia,
                                 quantumEfetivo(cfg.politica, cfg.quantumEmSetores,
                                                req->nivel));
            }
            cabecote = alvo + fatia;

            const std::size_t bps = info.bytesPorSetorLogico;
            const std::size_t deslocamentoNoBuffer = req->feitos * bps;

            // -------- a E/S acontece FORA da trava --------------------------
            trava.unlock();
            std::exception_ptr falha;
            try {
                if (req->escrita) {
                    executarEscrita(*req, alvo, fatia, deslocamentoNoBuffer);
                } else {
                    executarLeitura(*req, alvo, fatia, deslocamentoNoBuffer);
                }
            } catch (...) {
                falha = std::current_exception();
            }
            trava.lock();

            if (falha) {
                req->erro = falha;
                req->fim = Relogio::now();
                concluir(req);
                continue;
            }

            req->feitos += fatia;
            setoresTransferidos += fatia;

            if (req->feitos < req->quantidade) {
                // timerunout: o quantum esgotou e a requisicao volta ao FIM da
                // fila de prontos. Nas filas com realimentacao ela ainda desce
                // um nivel - "quem usa muito o recurso desce de fila".
                ++req->preempcoes;
                ++preempcoes;
                req->ordem = proximaOrdem++;
                if (cfg.politica == PoliticaDeEscalonamento::MultiplasFilasRealimentadas &&
                    req->nivel < kNiveisDeFila - 1) {
                    ++req->nivel;
                }
                fila.push_back(req);
                maiorFila = std::max(maiorFila, fila.size());
                temTrabalho.notify_one();
                continue;
            }

            req->fim = Relogio::now();
            concluir(req);
        }
    }

    /// Fecha a contabilidade da requisicao e acorda a chamadora (wakeup).
    void concluir(const RequisicaoPtr& req) {
        RequisicaoAtendida reg;
        reg.id = req->id;
        reg.inicio = req->inicio;
        reg.quantidadeDeSetores = req->quantidade;
        reg.escrita = req->escrita;
        reg.prioridade = req->prioridade;
        reg.tarefa = req->tarefa;
        reg.chegadaMs = emMs(nascimento, req->chegada);
        reg.inicioDoServicoMs = emMs(nascimento, req->inicioDoServico);
        reg.fimMs = emMs(nascimento, req->fim);
        reg.deslocamentoDoCabecote = req->deslocamento;
        reg.preempcoes = req->preempcoes;
        reg.esperasNaFila = req->esperas;

        ++requisicoes;
        somaTurnaround += reg.turnaroundMs();
        maiorTurnaround = std::max(maiorTurnaround, reg.turnaroundMs());
        somaEspera += reg.esperaMs();
        maiorEspera = std::max(maiorEspera, reg.esperaMs());
        ultimoFim = req->fim;

        historico.push_back(std::move(reg));
        if (cfg.historicoMaximo > 0 && historico.size() > cfg.historicoMaximo) {
            historico.erase(historico.begin());
        }

        req->concluida = true;
        req->cv.notify_all();
    }

    void executarLeitura(Requisicao& req, Lba alvo, std::size_t fatia, std::size_t offset) {
        const std::size_t bps = info.bytesPorSetorLogico;
        abaixo->lerSetores(alvo, fatia,
                           std::span<std::byte>(req.destino + offset, fatia * bps),
                           req.prioridade);
    }

    void executarEscrita(Requisicao& req, Lba alvo, std::size_t fatia, std::size_t offset) {
        const std::size_t bps = info.bytesPorSetorLogico;
        abaixo->escreverSetores(
            alvo, fatia, std::span<const std::byte>(req.origem + offset, fatia * bps),
            req.prioridade);
    }
};

// ---------------------------------------------------------------------------

EscalonadorDeIO::EscalonadorDeIO(DispositivoPtr abaixo, Config config)
    : d(std::make_unique<Impl>()) {
    if (!abaixo) throw ErroDeDispositivo("escalonador de E/S sem dispositivo abaixo");
    d->abaixo = std::move(abaixo);
    d->cfg = config;
    if (d->cfg.servidoras == 0) d->cfg.servidoras = 1;
    d->info = d->abaixo->info();

    d->servidoras.reserve(d->cfg.servidoras);
    for (std::size_t i = 0; i < d->cfg.servidoras; ++i) {
        d->servidoras.emplace_back([impl = d.get()] { impl->lacoDaServidora(); });
    }
}

EscalonadorDeIO::~EscalonadorDeIO() {
    {
        std::lock_guard<std::mutex> trava(d->mtx);
        d->encerrando = true;
    }
    d->temTrabalho.notify_all();
    for (std::thread& t : d->servidoras) {
        if (t.joinable()) t.join();
    }
    // Rede de seguranca: se por algum motivo restou requisicao na fila, ninguem
    // pode ficar dormindo para sempre num wait que nunca sera notificado.
    std::lock_guard<std::mutex> trava(d->mtx);
    for (const RequisicaoPtr& r : d->fila) {
        r->erro = std::make_exception_ptr(
            ErroDeDispositivo("requisicao de E/S cancelada: escalonador encerrado"));
        r->concluida = true;
        r->cv.notify_all();
    }
    d->fila.clear();
}

const InfoDispositivo& EscalonadorDeIO::info() const { return d->info; }

const EscalonadorDeIO::Config& EscalonadorDeIO::config() const { return d->cfg; }

void EscalonadorDeIO::lerSetores(Lba inicio, std::size_t quantidade,
                                 std::span<std::byte> destino, Prioridade prioridade) {
    exigeSetoresValidos(inicio, quantidade);
    exigeBufferDeSetores(destino.size(), quantidade);

    auto req = std::make_shared<Requisicao>();
    req->inicio = inicio;
    req->quantidade = quantidade;
    req->escrita = false;
    req->prioridade = prioridade;
    req->tarefa = nomeDaThreadAtual();
    req->destino = destino.data();
    d->submeter(req);
}

void EscalonadorDeIO::escreverSetores(Lba inicio, std::size_t quantidade,
                                      std::span<const std::byte> origem,
                                      Prioridade prioridade) {
    exigePermissaoDeEscrita();
    exigeSetoresValidos(inicio, quantidade);
    exigeBufferDeSetores(origem.size(), quantidade);

    auto req = std::make_shared<Requisicao>();
    req->inicio = inicio;
    req->quantidade = quantidade;
    req->escrita = true;
    req->prioridade = prioridade;
    req->tarefa = nomeDaThreadAtual();
    req->origem = origem.data();
    d->submeter(req);
}

void EscalonadorDeIO::sincronizar() {
    // Nao passa pela fila: sincronizar e uma barreira, nao uma transferencia.
    // Enfileira-la daria a ela uma posicao na politica, e a semantica de
    // "tudo que foi escrito chegou ao meio" se perderia.
    d->abaixo->sincronizar();
}

EstatisticasDeEscalonamento EscalonadorDeIO::estatisticas() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    EstatisticasDeEscalonamento e;
    e.requisicoes = d->requisicoes;
    e.setoresTransferidos = d->setoresTransferidos;
    e.deslocamentoTotalDoCabecote = d->deslocamentoTotal;
    e.preempcoes = d->preempcoes;
    e.trocasDeContexto = d->trocasDeContexto;
    const auto n = static_cast<double>(d->requisicoes);
    e.turnaroundMedioMs = d->requisicoes ? d->somaTurnaround / n : 0.0;
    e.turnaroundMaximoMs = d->maiorTurnaround;
    e.esperaMediaMs = d->requisicoes ? d->somaEspera / n : 0.0;
    e.esperaMaximaMs = d->maiorEspera;
    e.tempoTotalMs = d->houveRequisicao ? emMs(d->primeiraChegada, d->ultimoFim) : 0.0;
    e.tamanhoAtualDaFila = d->fila.size();
    e.maiorFilaObservada = d->maiorFila;
    e.maiorEsperaNaFila = d->maiorEsperaNaFila;
    return e;
}

std::vector<RequisicaoAtendida> EscalonadorDeIO::historico() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    return d->historico;
}

std::vector<RequisicaoNaFila> EscalonadorDeIO::filaAtual() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    const auto agora = Relogio::now();
    std::vector<RequisicaoNaFila> retrato;
    retrato.reserve(d->fila.size());
    for (const RequisicaoPtr& r : d->fila) {
        RequisicaoNaFila item;
        item.id = r->id;
        item.inicio = r->inicio + r->feitos;
        item.quantidadeDeSetores = r->quantidade - r->feitos;
        item.escrita = r->escrita;
        item.prioridade = r->prioridade;
        item.tarefa = r->tarefa;
        item.esperandoHaMs = emMs(r->chegada, agora);
        item.filaDeOrigem = r->nivel;
        retrato.push_back(std::move(item));
    }
    return retrato;
}

Lba EscalonadorDeIO::posicaoDoCabecote() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    return d->cabecote;
}

void EscalonadorDeIO::trocarPolitica(PoliticaDeEscalonamento nova) {
    std::lock_guard<std::mutex> trava(d->mtx);
    d->cfg.politica = nova;
    d->sentidoCrescente = true;
}

void EscalonadorDeIO::ajustarQuantum(std::size_t setores) {
    std::lock_guard<std::mutex> trava(d->mtx);
    d->cfg.quantumEmSetores = setores;
}

void EscalonadorDeIO::zerarEstatisticas() {
    std::lock_guard<std::mutex> trava(d->mtx);
    d->historico.clear();
    d->requisicoes = 0;
    d->setoresTransferidos = 0;
    d->deslocamentoTotal = 0;
    d->preempcoes = 0;
    d->trocasDeContexto = 0;
    d->somaTurnaround = 0.0;
    d->maiorTurnaround = 0.0;
    d->somaEspera = 0.0;
    d->maiorEspera = 0.0;
    d->maiorFila = d->fila.size();
    d->maiorEsperaNaFila = 0;
    d->houveRequisicao = false;
}

// ---------------------------------------------------------------------------
// Comparacao de politicas: SIMULACAO pura, sem tocar no disco.
//
// Reexecuta uma sequencia JA REGISTRADA (o historico real de um mapa ou de uma
// varredura de MFT) sob cada politica, usando o mesmo codigo de escolha do
// escalonador verdadeiro. E o que permite imprimir a tabela
// "FCFS x SJF x Circular x SSTF x SCAN" com os LBAs deste computador.
// ---------------------------------------------------------------------------
namespace {

struct ItemSimulado {
    Lba inicio{0};
    std::size_t total{0};
    std::size_t feitos{0};
    int prioridade{0};
    int nivel{0};
    std::uint64_t ordem{0};
    std::uint32_t esperas{0};
    double chegada{0.0};
    double inicioDoServico{0.0};
    double fim{0.0};
    bool comecou{false};
    bool pronta{false};
};

[[nodiscard]] EscalonadorDeIO::Comparacao simular(
    PoliticaDeEscalonamento politica, const std::vector<RequisicaoAtendida>& sequencia,
    Lba cabecoteInicial, std::size_t quantum, bool envelhecimento) {
    EscalonadorDeIO::Comparacao r;
    r.politica = politica;
    if (sequencia.empty()) return r;

    std::vector<ItemSimulado> itens;
    itens.reserve(sequencia.size());
    std::uint64_t ordem = 0;
    for (const RequisicaoAtendida& a : sequencia) {
        ItemSimulado it;
        it.inicio = a.inicio;
        it.total = a.quantidadeDeSetores > 0 ? a.quantidadeDeSetores : 1;
        it.prioridade = static_cast<int>(a.prioridade);
        it.nivel = std::min(it.prioridade, kNiveisDeFila - 1);
        it.ordem = ordem++;
        it.chegada = a.chegadaMs;
        itens.push_back(it);
    }

    Lba cabecote = cabecoteInicial;
    bool sentidoCrescente = true;
    double agora = 0.0;
    std::uint64_t proximaOrdem = ordem;
    std::size_t prontas = 0;

    while (prontas < itens.size()) {
        // Candidatas: as que ja CHEGARAM. Se nenhuma chegou, o recurso fica
        // ocioso ate a proxima chegada - o tempo nao anda de graca.
        std::vector<std::size_t> indices;
        for (std::size_t i = 0; i < itens.size(); ++i) {
            if (!itens[i].pronta && itens[i].chegada <= agora) indices.push_back(i);
        }
        if (indices.empty()) {
            double proxima = -1.0;
            for (const ItemSimulado& it : itens) {
                if (!it.pronta && (proxima < 0.0 || it.chegada < proxima)) {
                    proxima = it.chegada;
                }
            }
            agora = proxima;
            continue;
        }

        std::vector<Candidato> candidatos;
        candidatos.reserve(indices.size());
        for (const std::size_t i : indices) {
            const ItemSimulado& it = itens[i];
            Candidato c;
            c.posicao = it.inicio + it.feitos;
            c.restantes = it.total - it.feitos;
            c.prioridade = it.prioridade;
            if (envelhecimento) {
                c.prioridade -= static_cast<int>(it.esperas / kPreterimentosPorNivel);
                if (c.prioridade < 0) c.prioridade = 0;
            }
            c.nivel = it.nivel;
            c.ordem = it.ordem;
            candidatos.push_back(c);
        }

        const std::size_t escolhido =
            escolherCandidato(politica, candidatos, cabecote, sentidoCrescente);
        ItemSimulado& it = itens[indices[escolhido]];
        for (const std::size_t i : indices) {
            if (i != indices[escolhido]) ++itens[i].esperas;
        }

        const Lba alvo = it.inicio + it.feitos;
        const std::uint64_t salto = distancia(alvo, cabecote);
        r.deslocamentoTotal += salto;

        if (!it.comecou) {
            it.comecou = true;
            it.inicioDoServico = agora;
            // Ordem de ATENDIMENTO: o instante do dispatch inicial de cada
            // requisicao. Uma retomada depois de preempcao nao reaparece aqui.
            r.ordemDeAtendimento.push_back(it.inicio);
        }

        std::size_t fatia = it.total - it.feitos;
        if (escalonamentoEhPreemptivo(politica) && quantum > 0) {
            fatia = std::min(fatia, quantumEfetivo(politica, quantum, it.nivel));
        }

        agora += static_cast<double>(salto) * kMsPorSetorDeBusca +
                 static_cast<double>(fatia) * kMsPorSetorTransferido;
        cabecote = alvo + fatia;
        it.feitos += fatia;

        if (it.feitos >= it.total) {
            it.pronta = true;
            it.fim = agora;
            ++prontas;
        } else {
            it.ordem = proximaOrdem++;
            if (politica == PoliticaDeEscalonamento::MultiplasFilasRealimentadas &&
                it.nivel < kNiveisDeFila - 1) {
                ++it.nivel;
            }
        }
    }

    double somaTurnaround = 0.0;
    double somaEspera = 0.0;
    for (const ItemSimulado& it : itens) {
        somaTurnaround += it.fim - it.chegada;
        const double espera = it.inicioDoServico - it.chegada;
        somaEspera += espera;
        r.esperaMaxima = std::max(r.esperaMaxima, espera);
    }
    const auto n = static_cast<double>(itens.size());
    r.turnaroundMedio = somaTurnaround / n;
    r.esperaMedia = somaEspera / n;
    return r;
}

}  // namespace

std::vector<EscalonadorDeIO::Comparacao> EscalonadorDeIO::compararPoliticas(
    const std::vector<RequisicaoAtendida>& sequencia, Lba cabecoteInicial) const {
    static constexpr PoliticaDeEscalonamento kTodas[] = {
        PoliticaDeEscalonamento::Fcfs,
        PoliticaDeEscalonamento::Sjf,
        PoliticaDeEscalonamento::Circular,
        PoliticaDeEscalonamento::Prioridade,
        PoliticaDeEscalonamento::MultiplasFilas,
        PoliticaDeEscalonamento::MultiplasFilasRealimentadas,
        PoliticaDeEscalonamento::Sstf,
        PoliticaDeEscalonamento::Scan,
        PoliticaDeEscalonamento::CScan,
    };

    std::size_t quantum = 0;
    bool envelhecimento = false;
    {
        std::lock_guard<std::mutex> trava(d->mtx);
        quantum = d->cfg.quantumEmSetores;
        envelhecimento = d->cfg.envelhecimento;
    }

    std::vector<Comparacao> saida;
    saida.reserve(std::size(kTodas));
    for (const PoliticaDeEscalonamento p : kTodas) {
        saida.push_back(simular(p, sequencia, cabecoteInicial, quantum, envelhecimento));
    }
    return saida;
}

}  // namespace disco
