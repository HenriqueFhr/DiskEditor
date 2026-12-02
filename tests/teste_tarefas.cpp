// ---------------------------------------------------------------------------
// tests/teste_tarefas.cpp  -  o mini nucleo: PCB, estados, FORK/JOIN, semaforos
//
// Teste de concorrencia nao pode ser instavel. Nada aqui usa `sleep` para
// SINCRONIZAR: a ordem que o teste quer observar e forcada por portoes
// (variavel de condicao) e por semaforos. Os poucos `sleep` que existem servem
// para dar DURACAO a um trabalho simulado (uma espera de E/S de 20 ms e uma
// espera de E/S de 20 ms, em qualquer maquina) ou para conferir que algo
// realmente NAO acontece - nesse caso, dormir mais so fortalece a conferencia,
// nunca a quebra.
//
// Nenhum caso pode travar para sempre: um cao de guarda encerra o processo com
// mensagem se o arquivo inteiro passar do tempo limite, e as esperas por
// condicao tem prazo e falham com mensagem.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

#include "disco/nucleo/gerenciador_tarefas.hpp"
#include "prova.hpp"

namespace {

using Relogio = std::chrono::steady_clock;
using disco::ContextoDeTarefa;
using disco::EstadoDaTarefa;
using disco::GerenciadorDeTarefas;
using disco::PerfilDaTarefa;
using disco::TransicaoDaTarefa;

constexpr int kLimiteDoCasoMs = 10000;

/// Cao de guarda do arquivo: se algum caso travar, o processo morre com
/// mensagem em vez de ficar pendurado para sempre no ctest.
class CaoDeGuarda {
public:
    explicit CaoDeGuarda(int segundos) {
        thread_ = std::thread([this, segundos] {
            std::unique_lock<std::mutex> trava(mtx_);
            if (!fim_.wait_for(trava, std::chrono::seconds(segundos),
                               [this] { return terminou_; })) {
                std::fprintf(stderr,
                             "FALHOU  teste_tarefas travou: passou de %d segundos\n",
                             segundos);
                std::fflush(stderr);
                std::_Exit(1);
            }
        });
    }
    ~CaoDeGuarda() {
        {
            std::lock_guard<std::mutex> trava(mtx_);
            terminou_ = true;
        }
        fim_.notify_all();
        thread_.join();
    }
    CaoDeGuarda(const CaoDeGuarda&) = delete;
    CaoDeGuarda& operator=(const CaoDeGuarda&) = delete;

private:
    std::mutex mtx_;
    std::condition_variable fim_;
    bool terminou_{false};
    std::thread thread_;
};

/// Portao: a thread que espera so avanca quando outra abre. E o que torna a
/// ordem dos eventos do teste uma consequencia do codigo, e nao do acaso do
/// escalonador do Windows.
class Portao {
public:
    void abrir() {
        {
            std::lock_guard<std::mutex> trava(mtx_);
            aberto_ = true;
        }
        cv_.notify_all();
    }
    [[nodiscard]] bool esperar(int limiteMs = kLimiteDoCasoMs) {
        std::unique_lock<std::mutex> trava(mtx_);
        return cv_.wait_for(trava, std::chrono::milliseconds(limiteMs),
                            [this] { return aberto_; });
    }

private:
    std::mutex mtx_;
    std::condition_variable cv_;
    bool aberto_{false};
};

/// Espera por uma condicao observavel do gerenciador, com prazo.
[[nodiscard]] bool esperarAte(const std::function<bool()>& pronto,
                              int limiteMs = kLimiteDoCasoMs) {
    const auto fim = Relogio::now() + std::chrono::milliseconds(limiteMs);
    while (Relogio::now() < fim) {
        if (pronto()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return pronto();
}

std::atomic<std::uint64_t> gRalo{0};

/// Queima processamento de verdade pelo tempo pedido. Um `sleep` nao serviria:
/// o que se quer aqui e tempo em estado de EXECUCAO, nao de espera.
void queimarMs(double ms) {
    const auto fim = Relogio::now() + std::chrono::duration<double, std::milli>(ms);
    std::uint64_t acumulado = 0;
    while (Relogio::now() < fim) {
        for (std::uint64_t i = 0; i < 512; ++i) acumulado += i * 2654435761u;
    }
    gRalo.fetch_add(acumulado, std::memory_order_relaxed);
}

/// Simula a latencia de um dispositivo. Dentro de `EmEspera`, e tempo em
/// estado de ESPERA - exatamente o que o PCB precisa contabilizar.
void esperarIoMs(double ms) {
    std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(ms));
}

/// As transicoes registradas para uma tarefa, pelos nomes dos slides.
[[nodiscard]] std::vector<std::string> transicoesDe(const GerenciadorDeTarefas& g,
                                                    std::uint64_t id) {
    std::vector<std::string> nomes;
    for (const disco::EventoDaTarefa& e : g.eventos()) {
        if (e.idDaTarefa == id) nomes.emplace_back(disco::nomeDaTransicao(e.transicao));
    }
    return nomes;
}

/// Confere a afirmacao do slide 07: nao existe transicao ESPERA -> EXECUCAO.
[[nodiscard]] bool semEsperaParaExecucao(const GerenciadorDeTarefas& g) {
    for (const disco::EventoDaTarefa& e : g.eventos()) {
        if (e.de == EstadoDaTarefa::Espera && e.para == EstadoDaTarefa::Execucao) {
            return false;
        }
    }
    return true;
}

/// O trabalho usado na comparacao monotarefa x multitarefa: o MESMO corpo nos
/// dois modos, com um pedaco de processamento e um pedaco de espera de E/S.
void trabalhoMisto(ContextoDeTarefa& ctx, std::atomic<std::uint64_t>& soma) {
    for (int passo = 0; passo < 2; ++passo) {
        {
            ContextoDeTarefa::EmEspera espera(ctx, "lendo setores");
            esperarIoMs(15.0);
        }
        queimarMs(8.0);
        soma.fetch_add(1, std::memory_order_relaxed);
        ctx.relatarProgresso(static_cast<std::uint64_t>(passo) + 1, 2);
    }
}

}  // namespace

int main() {
    CaoDeGuarda cao(120);

    PROVA("N tarefas somando o mesmo contador dao o total exato") {
        // Exclusao mutua com SEMAFORO BINARIO (mutex, no nome do slide 08):
        // inicia em 1, quem entra faz down, quem sai faz up.
        GerenciadorDeTarefas::Config cfg;
        cfg.threads = 4;
        GerenciadorDeTarefas g(cfg);

        disco::Semaforo mutex(1);
        std::uint64_t contador = 0;        // NAO atomico: a prova e da trava
        constexpr int kTarefas = 8;
        constexpr int kPorTarefa = 2000;

        for (int t = 0; t < kTarefas; ++t) {
            g.submeter("somadora " + std::to_string(t), [&](ContextoDeTarefa& ctx) {
                for (int i = 0; i < kPorTarefa; ++i) {
                    mutex.down();
                    ++contador;
                    mutex.up();
                }
                ctx.relatarProgresso(static_cast<std::uint64_t>(kPorTarefa),
                                     static_cast<std::uint64_t>(kPorTarefa));
            });
        }
        g.aguardarTodas();

        CONFERE_IGUAL(contador, std::uint64_t{kTarefas * kPorTarefa});
        CONFERE_IGUAL(mutex.valor(), 1);
        CONFERE_IGUAL(mutex.valorMinimoObservado(), 0);
        CONFERE_IGUAL(mutex.esperandoAgora(), std::size_t{0});
        // NAO se exige aqui que alguem tenha dormido no mutex: com 4 threads e
        // uma regiao critica de um incremento, e perfeitamente possivel que
        // nenhuma down() chegue a bloquear, e o teste falharia por sorte do
        // escalonador do sistema. O que esta prova garante e o que importa - o
        // total exato, que so sai certo se a exclusao mutua funcionar. Que o
        // semaforo realmente bloqueia quando precisa esta provado de forma
        // DETERMINISTICA na prova seguinte.

        const auto est = g.estatisticas();
        CONFERE_IGUAL(est.tarefasCriadas, std::size_t{kTarefas});
        CONFERE_IGUAL(est.tarefasTerminadas, std::size_t{kTarefas});
        CONFERE_IGUAL(est.threadsDoPool, std::size_t{4});
    }

    PROVA("o semaforo bloqueia quem chega quando o recurso esta tomado") {
        // Prova deterministica do bloqueio, sem depender de corrida: o
        // semaforo comeca em zero, logo QUALQUER down() tem de dormir. O teste
        // observa a thread dormindo antes de liberar.
        disco::Semaforo semaforo(0);
        CONFERE_IGUAL(semaforo.valor(), 0);
        CONFERE_IGUAL(semaforo.vezesQueBloqueou(), std::uint64_t{0});
        CONFERE(!semaforo.tentarDown());      // sem bloquear: falha de imediato

        std::atomic<bool> passou{false};
        std::thread quemEspera([&] {
            semaforo.down();                  // dorme aqui
            passou.store(true);
        });

        // Espera a thread aparecer na contagem de quem dorme, com limite de
        // tempo para o teste nunca ficar preso.
        bool viuDormindo = false;
        const auto limite = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < limite) {
            if (semaforo.esperandoAgora() == 1) { viuDormindo = true; break; }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CONFERE(viuDormindo);
        CONFERE(!passou.load());              // ainda nao passou: esta bloqueada

        semaforo.up();                        // V(S): acorda quem dormia
        quemEspera.join();

        CONFERE(passou.load());
        CONFERE_IGUAL(semaforo.vezesQueBloqueou(), std::uint64_t{1});
        CONFERE_IGUAL(semaforo.esperandoAgora(), std::size_t{0});
        CONFERE_IGUAL(semaforo.valor(), 0);
    }

    PROVA("a trava de giro protege, e o contador de giros mostra o desperdicio") {
        GerenciadorDeTarefas::Config cfg;
        cfg.threads = 4;
        GerenciadorDeTarefas g(cfg);

        disco::TravaDeGiro giro;
        std::uint64_t contador = 0;
        for (int t = 0; t < 4; ++t) {
            g.submeter("giradora", [&](ContextoDeTarefa&) {
                for (int i = 0; i < 20000; ++i) {
                    giro.entrar();
                    ++contador;
                    giro.sair();
                }
            });
        }
        g.aguardarTodas();
        CONFERE_IGUAL(contador, std::uint64_t{4 * 20000});
        // O numero em si depende da maquina; o que o teste prova e que a espera
        // ocupada existe e e medida, que e o argumento do slide contra ela.
        std::printf("    giros queimados na espera ocupada: %llu\n",
                    static_cast<unsigned long long>(giro.giros()));
    }

    PROVA("as transicoes sao registradas com os nomes dos slides, na ordem") {
        GerenciadorDeTarefas::Config cfg;
        cfg.threads = 1;
        GerenciadorDeTarefas g(cfg);

        const std::uint64_t id = g.submeter("curta", [](ContextoDeTarefa&) {});
        g.aguardar(id);

        const std::vector<std::string> esperada{"criacao", "dispatch", "termino"};
        CONFERE(transicoesDe(g, id) == esperada);

        const auto eventos = g.eventos();
        CONFERE_IGUAL(eventos.size(), std::size_t{3});
        CONFERE(eventos[0].de == EstadoDaTarefa::Nova);
        CONFERE(eventos[0].para == EstadoDaTarefa::Pronta);
        CONFERE(eventos[1].de == EstadoDaTarefa::Pronta);
        CONFERE(eventos[1].para == EstadoDaTarefa::Execucao);
        CONFERE(eventos[2].para == EstadoDaTarefa::Terminada);
        CONFERE(semEsperaParaExecucao(g));

        CONFERE_IGUAL(std::string(disco::nomeDoEstado(EstadoDaTarefa::Bloqueada)),
                      std::string("bloqueada"));
        CONFERE_IGUAL(std::string(disco::nomeDaTransicao(TransicaoDaTarefa::TimeRunOut)),
                      std::string("timerunout"));
        CONFERE_IGUAL(
            std::string(disco::nomeDaTransicao(TransicaoDaTarefa::PedidoDeEntradaSaida)),
            std::string("execucao->espera"));
    }

    PROVA("EmEspera leva a tarefa para ESPERA e a traz de volta por PRONTA") {
        GerenciadorDeTarefas g;
        Portao entrou;
        Portao liberar;

        const std::uint64_t id = g.submeter("leitora", [&](ContextoDeTarefa& ctx) {
            ContextoDeTarefa::EmEspera espera(ctx, "aguardando a MFT");
            entrou.abrir();
            (void)liberar.esperar();
        });

        CONFERE(entrou.esperar());
        // A tarefa esta DENTRO do escopo de EmEspera: o estado tem de ser
        // ESPERA e ela tem de estar na lista de espera do nucleo.
        CONFERE(esperarAte([&] {
            const auto t = g.tarefa(id);
            return t && t->estado == EstadoDaTarefa::Espera;
        }));
        const std::vector<std::uint64_t> esperaEsperada{id};
        CONFERE(g.filaDeEspera() == esperaEsperada);
        CONFERE_IGUAL(g.estatisticas().tarefasEmEspera, std::size_t{1});

        esperarIoMs(10.0);   // da duracao a espera de E/S, para haver o que medir
        liberar.abrir();
        g.aguardar(id);

        const auto t = g.tarefa(id);
        CONFERE(t.has_value());
        if (!(t->tempoDeEsperaDeIoMs >= 5.0)) {
            std::printf("DIAG espera=%.4f proc=%.4f pronta=%.4f turno=%.4f\n",
                        t->tempoDeEsperaDeIoMs, t->tempoDeProcessamentoMs,
                        t->tempoNaFilaDeProntosMs, t->turnaroundMs);
            for (const disco::EventoDaTarefa& ev : g.eventos()) {
                std::printf("DIAG   %s %s->%s em %.4f\n",
                            disco::nomeDaTransicao(ev.transicao),
                            disco::nomeDoEstado(ev.de), disco::nomeDoEstado(ev.para),
                            ev.instanteMs);
            }
        }
        CONFERE(t->tempoDeEsperaDeIoMs >= 5.0);
        CONFERE(t->estado == EstadoDaTarefa::Terminada);
        CONFERE(g.filaDeEspera().empty());

        const std::vector<std::string> esperada{"criacao", "dispatch", "execucao->espera",
                                                "wakeup",  "dispatch", "termino"};
        CONFERE(transicoesDe(g, id) == esperada);
        CONFERE(semEsperaParaExecucao(g));
        // Dispatch, saida de execucao, redispatch e termino: quatro trocas.
        CONFERE_IGUAL(t->trocasDeContexto, std::uint32_t{4});
    }

    PROVA("FORK e JOIN montam a arvore de processos") {
        GerenciadorDeTarefas::Config cfg;
        cfg.threads = 4;
        GerenciadorDeTarefas g(cfg);

        std::atomic<int> feitos{0};
        std::vector<std::uint64_t> filhos;
        std::mutex mtxFilhos;

        const std::uint64_t pai = g.submeter("pai", [&](ContextoDeTarefa& ctx) {
            std::vector<std::uint64_t> meus;
            for (int i = 0; i < 3; ++i) {
                meus.push_back(ctx.criarSubtarefa(
                    "filha " + std::to_string(i), [&](ContextoDeTarefa& filho) {
                        queimarMs(1.0);
                        feitos.fetch_add(1);
                        filho.relatarProgresso(1, 1);
                    }));
            }
            for (const std::uint64_t id : meus) ctx.aguardar(id);
            {
                std::lock_guard<std::mutex> trava(mtxFilhos);
                filhos = meus;
            }
        });
        g.aguardar(pai);

        CONFERE_IGUAL(feitos.load(), 3);
        CONFERE_IGUAL(filhos.size(), std::size_t{3});
        // A arvore: todo filho aponta para o pai, e o pai nao tem pai.
        int comPai = 0;
        for (const disco::RetratoDaTarefa& r : g.tarefas()) {
            if (r.idDoPai == pai) ++comPai;
            if (r.id == pai) CONFERE_IGUAL(r.idDoPai, std::uint64_t{0});
            CONFERE(r.estado == EstadoDaTarefa::Terminada);
        }
        CONFERE_IGUAL(comPai, 3);
        CONFERE_IGUAL(g.estatisticas().tarefasCriadas, std::size_t{4});

        // O JOIN e um BLOQUEIO no sentido do slide 07 (espera autorizacao para
        // prosseguir), nao uma espera de E/S.
        //
        // Nao se pode exigir EXATAMENTE 3 bloqueios aqui: se um filho terminar
        // antes de o pai chamar `aguardar` sobre ele, o pai nao bloqueia - e
        // registrar a transicao nesse caso seria mentira. O que se pode exigir
        // e o invariante: todo bloqueio tem o seu desbloqueio, e nao ha mais
        // bloqueios do que joins. O caso deterministico de bloqueio esta na
        // prova seguinte.
        const auto nomes = transicoesDe(g, pai);
        const auto bloqueios =
            std::count(nomes.begin(), nomes.end(), std::string("bloqueio"));
        const auto desbloqueios =
            std::count(nomes.begin(), nomes.end(), std::string("desbloqueio"));
        CONFERE_IGUAL(bloqueios, desbloqueios);
        CONFERE(bloqueios <= 3);
    }

    PROVA("o JOIN sobre filho ainda em execucao registra bloqueio e desbloqueio") {
        // Versao DETERMINISTICA do caso acima: o filho so pode terminar quando
        // o teste abrir o portao, e o portao so abre depois de o pai ter sido
        // observado no estado BLOQUEADA. Assim o bloqueio nao depende de quem
        // ganha a corrida.
        GerenciadorDeTarefas::Config cfg;
        cfg.threads = 4;
        GerenciadorDeTarefas g(cfg);

        disco::Semaforo portao(0);
        std::atomic<bool> filhoComecou{false};

        const std::uint64_t pai = g.submeter("pai", [&](ContextoDeTarefa& ctx) {
            const std::uint64_t filho =
                ctx.criarSubtarefa("filha", [&](ContextoDeTarefa&) {
                    filhoComecou.store(true);
                    portao.down();          // so termina quando o teste permitir
                });
            // Garante que o filho ja foi reivindicado por OUTRA thread do pool;
            // sem isso o pai executaria a subtarefa na propria thread e o
            // bloqueio seria de outra natureza (tambem registrado, mas e o
            // caminho do deadlock de pool, coberto na prova seguinte).
            while (!filhoComecou.load()) std::this_thread::yield();
            ctx.aguardar(filho);
        });

        // Espera o pai aparecer BLOQUEADA, com limite de tempo para o teste
        // nunca ficar preso.
        bool viuBloqueada = false;
        const auto limite = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < limite) {
            const auto r = g.tarefa(pai);
            if (r && r->estado == EstadoDaTarefa::Bloqueada) { viuBloqueada = true; break; }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CONFERE(viuBloqueada);

        portao.up();                 // libera o filho
        g.aguardar(pai);

        const auto nomes = transicoesDe(g, pai);
        CONFERE_IGUAL(std::count(nomes.begin(), nomes.end(), std::string("bloqueio")),
                      std::ptrdiff_t{1});
        CONFERE_IGUAL(std::count(nomes.begin(), nomes.end(), std::string("desbloqueio")),
                      std::ptrdiff_t{1});
    }

    PROVA("o JOIN nao trava mesmo quando ocuparia a ultima thread do pool") {
        // Pool de UMA thread. Se o pai dormisse no join, ninguem sobraria para
        // executar a filha: o deadlock de pool classico. O gerenciador executa
        // a subtarefa na propria thread que faz o join.
        GerenciadorDeTarefas::Config cfg;
        cfg.threads = 1;
        GerenciadorDeTarefas g(cfg);

        std::atomic<int> profundidade{0};
        const std::uint64_t pai = g.submeter("pai", [&](ContextoDeTarefa& ctx) {
            // Cadeia de tres niveis: fork/join dentro de fork/join.
            const std::uint64_t f1 = ctx.criarSubtarefa("nivel 1", [&](ContextoDeTarefa& c1) {
                const std::uint64_t f2 = c1.criarSubtarefa(
                    "nivel 2", [&](ContextoDeTarefa&) { profundidade.fetch_add(1); });
                c1.aguardar(f2);
                profundidade.fetch_add(1);
            });
            ctx.aguardar(f1);
            profundidade.fetch_add(1);
        });
        // `aguardar` tem prazo proprio: se travasse, o cao de guarda mataria o
        // processo com mensagem. O caso passa porque nao trava.
        CONFERE(esperarAte([&] {
            const auto t = g.tarefa(pai);
            return t && t->estado == EstadoDaTarefa::Terminada;
        }));
        CONFERE_IGUAL(profundidade.load(), 3);
        CONFERE_IGUAL(g.estatisticas().tarefasCriadas, std::size_t{3});
    }

    PROVA("a fila de prontos e mantida na ordem de dispatch") {
        GerenciadorDeTarefas::Config cfg;
        cfg.threads = 1;
        GerenciadorDeTarefas g(cfg);

        Portao presa;
        Portao soltar;
        const std::uint64_t bloqueadora = g.submeter("prende o pool", [&](ContextoDeTarefa&) {
            presa.abrir();
            (void)soltar.esperar();
        });
        CONFERE(presa.esperar());

        const std::uint64_t baixa = g.submeter("lote", [](ContextoDeTarefa&) {}, 1);
        const std::uint64_t alta = g.submeter("interativa", [](ContextoDeTarefa&) {}, 5);
        const std::uint64_t media = g.submeter("normal", [](ContextoDeTarefa&) {}, 3);
        CONFERE(esperarAte([&] { return g.filaDeProntos().size() == 3; }));

        // A prioridade MAIOR vem primeiro; empate seria por chegada.
        const std::vector<std::uint64_t> esperada{alta, media, baixa};
        CONFERE(g.filaDeProntos() == esperada);
        CONFERE_IGUAL(g.estatisticas().tarefasProntas, std::size_t{3});

        soltar.abrir();
        g.aguardarTodas();
        CONFERE(g.filaDeProntos().empty());
        CONFERE(g.tarefa(bloqueadora)->estado == EstadoDaTarefa::Terminada);
    }

    PROVA("o cancelamento interrompe a tarefa em execucao") {
        GerenciadorDeTarefas g;
        Portao comecou;
        std::atomic<std::uint64_t> voltas{0};

        const std::uint64_t id = g.submeter("laco longo", [&](ContextoDeTarefa& ctx) {
            comecou.abrir();
            while (!ctx.cancelada()) {
                voltas.fetch_add(1);
                ctx.relatarProgresso(voltas.load(), 0);
            }
        });
        CONFERE(comecou.esperar());
        CONFERE(esperarAte([&] { return voltas.load() > 0; }));

        g.cancelar(id);
        g.aguardar(id);
        CONFERE(g.tarefa(id)->estado == EstadoDaTarefa::Terminada);
        CONFERE(g.tarefa(id)->mensagem.empty());   // cancelada nao e erro
    }

    PROVA("cancelar antes do dispatch destroi a tarefa sem gastar processador") {
        GerenciadorDeTarefas::Config cfg;
        cfg.threads = 1;
        GerenciadorDeTarefas g(cfg);

        Portao presa;
        Portao soltar;
        g.submeter("prende o pool", [&](ContextoDeTarefa&) {
            presa.abrir();
            (void)soltar.esperar();
        });
        CONFERE(presa.esperar());

        std::atomic<bool> rodou{false};
        const std::uint64_t id = g.submeter("nunca roda", [&](ContextoDeTarefa&) {
            rodou.store(true);
        });
        CONFERE(esperarAte([&] { return g.filaDeProntos().size() == 1; }));
        g.cancelar(id);

        CONFERE(g.tarefa(id)->estado == EstadoDaTarefa::Terminada);
        CONFERE(g.filaDeProntos().empty());
        const std::vector<std::string> esperada{"criacao", "termino"};
        CONFERE(transicoesDe(g, id) == esperada);

        soltar.abrir();
        g.aguardarTodas();
        CONFERE(!rodou.load());   // nunca houve dispatch
    }

    PROVA("suspender congela a tarefa no ponto de progresso, e retomar a solta") {
        GerenciadorDeTarefas g;
        Portao comecou;
        std::atomic<std::uint64_t> voltas{0};

        const std::uint64_t id = g.submeter("varredura", [&](ContextoDeTarefa& ctx) {
            comecou.abrir();
            while (!ctx.cancelada()) {
                voltas.fetch_add(1);
                ctx.relatarProgresso(voltas.load(), 0);
            }
        });
        CONFERE(comecou.esperar());
        CONFERE(esperarAte([&] { return voltas.load() > 0; }));

        g.suspender(id);
        CONFERE(esperarAte([&] {
            const auto t = g.tarefa(id);
            return t && t->estado == EstadoDaTarefa::Suspensa;
        }));

        const std::uint64_t paradaEm = voltas.load();
        // Dormir aqui so pode FORTALECER a conferencia: se a suspensao nao
        // funcionasse, o contador andaria durante o sono.
        esperarIoMs(25.0);
        CONFERE_IGUAL(voltas.load(), paradaEm);

        g.retomar(id);
        CONFERE(esperarAte([&] { return voltas.load() > paradaEm; }));

        g.cancelar(id);
        g.aguardar(id);
        const auto nomes = transicoesDe(g, id);
        CONFERE(std::count(nomes.begin(), nomes.end(), std::string("suspensao")) == 1);
        CONFERE(std::count(nomes.begin(), nomes.end(), std::string("retomada")) == 1);
    }

    PROVA("o perfil CPU-bound x I/O-bound e medido, nao declarado") {
        GerenciadorDeTarefas::Config cfg;
        cfg.threads = 2;
        GerenciadorDeTarefas g(cfg);

        const std::uint64_t calculo = g.submeter("calculo", [](ContextoDeTarefa& ctx) {
            // Quase todo o tempo em EXECUCAO, com uma unica E/S curta.
            {
                ContextoDeTarefa::EmEspera espera(ctx, "le o cabecalho");
                esperarIoMs(2.0);
            }
            queimarMs(60.0);
        });
        const std::uint64_t leitura = g.submeter("leitura", [](ContextoDeTarefa& ctx) {
            // Quase todo o tempo em ESPERA, com rajadas curtas de processamento.
            for (int i = 0; i < 6; ++i) {
                {
                    ContextoDeTarefa::EmEspera espera(ctx, "le um bloco");
                    esperarIoMs(10.0);
                }
                queimarMs(0.5);
            }
        });
        g.aguardarTodas();

        const auto cpu = g.tarefa(calculo);
        const auto io = g.tarefa(leitura);
        CONFERE(cpu.has_value());
        CONFERE(io.has_value());
        CONFERE(cpu->perfil == PerfilDaTarefa::CpuBound);
        CONFERE(io->perfil == PerfilDaTarefa::IoBound);
        CONFERE(cpu->tempoDeProcessamentoMs > cpu->tempoDeEsperaDeIoMs);
        CONFERE(io->tempoDeEsperaDeIoMs > io->tempoDeProcessamentoMs);
        // Envelhecimento: a I/O-bound saiu da espera seis vezes e subiu de
        // prioridade; a CPU-bound, uma.
        CONFERE(io->prioridadeDinamica > cpu->prioridadeDinamica);
        CONFERE_IGUAL(io->prioridadeEstatica, 1);

        // Uma tarefa que nao chegou a rodar nao tem perfil.
        disco::DescritorDeTarefa vazio;
        CONFERE(vazio.perfil() == PerfilDaTarefa::Indefinido);
    }

    PROVA("o modo monotarefa faz o mesmo trabalho e mede ocupacao menor") {
        constexpr int kTarefas = 8;
        double ocupacaoMono = 0.0;
        double ocupacaoMulti = 0.0;
        std::uint64_t somaMono = 0;
        std::uint64_t somaMulti = 0;

        {
            GerenciadorDeTarefas::Config cfg;
            cfg.threads = 4;
            GerenciadorDeTarefas g(cfg);
            g.definirModoMonotarefa(true);
            CONFERE(g.modoMonotarefa());

            std::atomic<std::uint64_t> soma{0};
            for (int i = 0; i < kTarefas; ++i) {
                g.submeter("mono " + std::to_string(i), [&](ContextoDeTarefa& ctx) {
                    trabalhoMisto(ctx, soma);
                });
            }
            g.aguardarTodas();
            somaMono = soma.load();
            const auto est = g.estatisticas();
            ocupacaoMono = est.ocupacaoDoPool;
            // Em monotarefa o denominador da ocupacao e UMA thread, porque o
            // trabalho roda todo na thread que submeteu.
            CONFERE_IGUAL(est.threadsDoPool, std::size_t{1});
            CONFERE_IGUAL(est.tarefasTerminadas, std::size_t{kTarefas});
        }
        {
            GerenciadorDeTarefas::Config cfg;
            cfg.threads = 4;
            GerenciadorDeTarefas g(cfg);
            CONFERE(!g.modoMonotarefa());

            std::atomic<std::uint64_t> soma{0};
            for (int i = 0; i < kTarefas; ++i) {
                g.submeter("multi " + std::to_string(i), [&](ContextoDeTarefa& ctx) {
                    trabalhoMisto(ctx, soma);
                });
            }
            g.aguardarTodas();
            somaMulti = soma.load();
            ocupacaoMulti = g.estatisticas().ocupacaoDoPool;
        }

        // O MESMO codigo e o MESMO trabalho nos dois modos: so o paralelismo
        // muda. E essa igualdade que torna a comparacao legitima.
        CONFERE_IGUAL(somaMono, std::uint64_t{kTarefas * 2});
        CONFERE_IGUAL(somaMulti, somaMono);

        std::printf("    ocupacao monotarefa %.1f%% x multitarefa %.1f%%\n",
                    ocupacaoMono * 100.0, ocupacaoMulti * 100.0);
        // O numero do slide 05: em monotarefa a unica thread fica parada em
        // cada espera de E/S; com o pool, enquanto uma espera outra calcula.
        CONFERE(ocupacaoMono > 0.0);
        CONFERE(ocupacaoMono < 0.60);
        CONFERE(ocupacaoMulti > ocupacaoMono * 1.5);
    }

    PROVA("produtor/consumidor: a fila limitada nao perde nem duplica item") {
        // Capacidade pequena de proposito: e o que faz o gargalo aparecer
        // medido nos contadores de bloqueio dos dois semaforos.
        constexpr std::size_t kCapacidade = 2;
        constexpr int kProdutores = 3;
        constexpr int kPorProdutor = 40;
        constexpr int kConsumidores = 3;
        constexpr int kItens = kProdutores * kPorProdutor;

        disco::FilaLimitada<int> fila(kCapacidade);
        Portao soltarConsumidores;
        std::atomic<std::uint64_t> somaConsumida{0};
        std::atomic<int> consumidos{0};

        std::vector<std::thread> produtores;
        for (int p = 0; p < kProdutores; ++p) {
            produtores.emplace_back([&, p] {
                for (int i = 0; i < kPorProdutor; ++i) {
                    fila.inserir(p * kPorProdutor + i + 1);
                }
            });
        }

        // Os consumidores ficam presos no portao ate que a fila CHEIA tenha
        // feito os produtores dormirem: assim o bloqueio de produtor e certo,
        // nao sorteado.
        CONFERE(esperarAte([&] {
            return fila.ocupacao() == kCapacidade && fila.bloqueiosDeProdutor() > 0;
        }));

        std::vector<std::thread> consumidores;
        for (int c = 0; c < kConsumidores; ++c) {
            consumidores.emplace_back([&] {
                (void)soltarConsumidores.esperar();
                while (true) {
                    const std::optional<int> item = fila.retirar();
                    if (!item) return;   // fila encerrada
                    somaConsumida.fetch_add(static_cast<std::uint64_t>(*item));
                    consumidos.fetch_add(1);
                }
            });
        }
        soltarConsumidores.abrir();

        for (std::thread& t : produtores) t.join();
        // Depois do ultimo item, os tres consumidores dormem na fila VAZIA:
        // o bloqueio de consumidor tambem fica garantido.
        CONFERE(esperarAte([&] { return consumidos.load() == kItens; }));
        CONFERE(esperarAte([&] {
            return fila.bloqueiosDeConsumidor() >= static_cast<std::uint64_t>(kConsumidores);
        }));
        fila.encerrar(kConsumidores);
        for (std::thread& t : consumidores) t.join();

        // Nada perdido, nada duplicado: a soma e a prova.
        std::uint64_t esperada = 0;
        for (int i = 1; i <= kItens; ++i) esperada += static_cast<std::uint64_t>(i);
        CONFERE_IGUAL(somaConsumida.load(), esperada);
        CONFERE_IGUAL(fila.inseridos(), std::uint64_t{kItens});
        CONFERE_IGUAL(fila.retirados(), std::uint64_t{kItens});
        CONFERE_IGUAL(fila.ocupacao(), std::size_t{0});
        CONFERE(fila.maiorOcupacao() <= kCapacidade);
        CONFERE_IGUAL(fila.capacidade(), kCapacidade);

        std::printf("    gargalo: %llu bloqueios de produtor, %llu de consumidor\n",
                    static_cast<unsigned long long>(fila.bloqueiosDeProdutor()),
                    static_cast<unsigned long long>(fila.bloqueiosDeConsumidor()));
        CONFERE(fila.bloqueiosDeProdutor() > 0);
        CONFERE(fila.bloqueiosDeConsumidor() > 0);
    }

    PROVA("o semaforo contador nao deixa o valor passar do limite") {
        disco::Semaforo pool(3);
        CONFERE_IGUAL(pool.valor(), 3);
        CONFERE(pool.tentarDown());
        CONFERE(pool.tentarDown());
        CONFERE(pool.tentarDown());
        CONFERE(!pool.tentarDown());        // esgotado: nao bloqueia, recusa
        CONFERE_IGUAL(pool.valor(), 0);
        CONFERE_IGUAL(pool.valorMinimoObservado(), 0);
        CONFERE_IGUAL(pool.vezesQueBloqueou(), std::uint64_t{0});   // ninguem dormiu

        Portao desceu;
        std::thread quemDorme([&] {
            pool.down();   // valor zero: vai dormir
            desceu.abrir();
        });
        CONFERE(esperarAte([&] { return pool.esperandoAgora() == 1; }));
        CONFERE_IGUAL(pool.vezesQueBloqueou(), std::uint64_t{1});
        pool.up();
        CONFERE(desceu.esperar());
        quemDorme.join();
        CONFERE_IGUAL(pool.valor(), 0);
        CONFERE_IGUAL(pool.esperandoAgora(), std::size_t{0});
    }

    PROVA("o destrutor nao pendura thread nem abandona quem aguarda") {
        // Se alguma thread do pool nao fosse acordada, ou se uma tarefa da fila
        // fosse abandonada com alguem dormindo no join dela, este caso
        // simplesmente nunca terminaria - e o cao de guarda diria por que.
        for (int volta = 0; volta < 20; ++volta) {
            GerenciadorDeTarefas::Config cfg;
            cfg.threads = static_cast<std::size_t>(volta % 3) + 1;
            GerenciadorDeTarefas g(cfg);

            std::atomic<int> rodaram{0};
            for (int i = 0; i < 12; ++i) {
                g.submeter("lote " + std::to_string(i), [&](ContextoDeTarefa& ctx) {
                    for (int p = 0; p < 20 && !ctx.cancelada(); ++p) {
                        ctx.relatarProgresso(static_cast<std::uint64_t>(p), std::uint64_t{20});
                    }
                    rodaram.fetch_add(1);
                });
            }
            if (volta % 2 == 0) {
                g.cancelarTudo();
                g.aguardarTodas();
            }
            // Sem aguardar nada: o destrutor tem de resolver o resto sozinho.
        }
        CONFERE(true);
    }

    PROVA("zerar estatisticas limpa a linha de tempo e os contadores") {
        GerenciadorDeTarefas g;
        g.submeter("alguma", [](ContextoDeTarefa&) {});
        g.aguardarTodas();
        CONFERE(!g.eventos().empty());
        g.zerarEstatisticas();
        CONFERE(g.eventos().empty());
        CONFERE_IGUAL(g.estatisticas().trocasDeContexto, std::uint64_t{0});
        CONFERE_IGUAL(g.estatisticas().tarefasCriadas, std::size_t{0});
    }

    PROVA("setores lidos vao para o PCB, e limpar tira so as terminadas") {
        // Achado no ensaio da GUI (01/12): a coluna "setores lidos" ficava
        // sempre em 0, e nao havia como tirar da lista as tarefas terminadas.
        GerenciadorDeTarefas g;
        const auto lida = g.submeter("le 24 setores", [](ContextoDeTarefa& ctx) {
            for (int i = 0; i < 3; ++i) ctx.contarSetoresLidos(8);
        });
        g.aguardar(lida);
        CONFERE_IGUAL(g.tarefa(lida)->setoresLidos, std::uint64_t{24});

        std::mutex m;
        std::condition_variable cv;
        bool solta = false;
        const auto viva = g.submeter("ainda rodando", [&](ContextoDeTarefa&) {
            std::unique_lock<std::mutex> t(m);
            cv.wait(t, [&] { return solta; });
        });
        CONFERE_IGUAL(g.removerTerminadas(), std::size_t{1});
        CONFERE(!g.tarefa(lida).has_value());
        CONFERE(g.tarefa(viva).has_value());   // a que roda continua na lista
        {
            std::lock_guard<std::mutex> t(m);
            solta = true;
        }
        cv.notify_all();
        g.aguardar(viva);
        CONFERE_IGUAL(g.removerTerminadas(), std::size_t{1});
        CONFERE(g.tarefas().empty());
    }

    return prova::resultado();
}
