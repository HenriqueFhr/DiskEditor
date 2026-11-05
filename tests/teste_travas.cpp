// ---------------------------------------------------------------------------
// tests/teste_travas.cpp  -  grafo de alocacao, as quatro condicoes de Coffman,
//                            reducao de grafo, deteccao, correcao e prevencao
//
// Este arquivo provoca um IMPASSE DE VERDADE entre duas tarefas que pedem
// `Volume` e `TabelaDeArquivos` em ordens opostas, e confere item por item o
// aparato do slide 09 sobre esse impasse.
//
// Testar deadlock de proposito exige disciplina: NENHUM caso aqui pode travar
// para sempre. A regra do arquivo e a mesma do teste_tarefas.cpp:
//
//   * nada de `sleep` para SINCRONIZAR - a ordem dos eventos e forcada por
//     portoes (variavel de condicao) e observada no proprio grafo de alocacao;
//   * toda espera tem prazo e falha com mensagem (`esperarAte`);
//   * um cao de guarda encerra o processo se o arquivo inteiro passar do limite;
//   * a deteccao periodica fica DESLIGADA nos casos que precisam de controle
//     exato do momento da deteccao, para que o resultado nao dependa de quem
//     chegou primeiro: o detector de fundo ou o teste.
//
// A ordem em que as duas tarefas chegam ao impasse e livre, mas O FATO de o
// impasse existir e deterministico: cada tarefa adquire o primeiro recurso,
// sinaliza, e so pede o segundo depois de o teste ter confirmado, pelo grafo,
// que as duas ja detem o primeiro.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "disco/nucleo/gerenciador_travas.hpp"
#include "prova.hpp"

namespace {

using Relogio = std::chrono::steady_clock;
using disco::ArestaDoGrafo;
using disco::DiagnosticoDeImpasse;
using disco::GerenciadorDeTravas;
using disco::ImpasseDetectado;
using disco::ModoDeTrava;
using disco::OrdemDeTravasViolada;
using disco::Recurso;

using Guarda = GerenciadorDeTravas::Guarda;

constexpr int kLimiteDoCasoMs = 10000;
constexpr ModoDeTrava kEx = ModoDeTrava::Exclusivo;
constexpr ModoDeTrava kCo = ModoDeTrava::Compartilhado;

/// Cao de guarda do arquivo: se algum caso travar, o processo morre com
/// mensagem em vez de ficar pendurado para sempre no ctest. Num teste de
/// deadlock isto nao e luxo, e requisito.
class CaoDeGuarda {
public:
    explicit CaoDeGuarda(int segundos) {
        thread_ = std::thread([this, segundos] {
            std::unique_lock<std::mutex> trava(mtx_);
            if (!fim_.wait_for(trava, std::chrono::seconds(segundos),
                               [this] { return terminou_; })) {
                std::fprintf(stderr,
                             "FALHOU  teste_travas travou: passou de %d segundos\n",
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
    CaoDeGuarda(const CaoDeGuarda&)            = delete;
    CaoDeGuarda& operator=(const CaoDeGuarda&) = delete;

private:
    std::mutex mtx_;
    std::condition_variable fim_;
    bool terminou_{false};
    std::thread thread_;
};

/// Portao: a thread que espera so avanca quando outra abre. E o que torna a
/// ordem dos eventos do teste uma consequencia do codigo, e nao do acaso do
/// escalonador.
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

/// Espera por uma condicao observavel do gerenciador, com prazo. Devolve falso
/// se o prazo estourar - e ai o caso FALHA com mensagem, nunca fica preso.
[[nodiscard]] bool esperarAte(const std::function<bool()>& pronto,
                              int limiteMs = kLimiteDoCasoMs) {
    const auto fim = Relogio::now() + std::chrono::milliseconds(limiteMs);
    while (Relogio::now() < fim) {
        if (pronto()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return pronto();
}

/// Config sem deteccao periodica: o teste decide quando detectar. Sem isto, o
/// detector de fundo poderia corrigir o impasse antes de o teste olhar, e o
/// caso passaria ou falharia por sorte.
[[nodiscard]] GerenciadorDeTravas::Config semDetectorDeFundo(bool ordemTotal) {
    GerenciadorDeTravas::Config cfg;
    cfg.exigirOrdemTotal = ordemTotal;
    cfg.detectarPeriodicamente = false;
    return cfg;
}

/// Quantas arestas de posse (recurso -> tarefa) o grafo tem.
[[nodiscard]] std::size_t quantosAlocados(const GerenciadorDeTravas& g) {
    const auto arestas = g.grafoDeAlocacao();
    return static_cast<std::size_t>(
        std::count_if(arestas.begin(), arestas.end(),
                      [](const ArestaDoGrafo& a) { return a.alocado; }));
}

/// Quantas arestas de pedido (tarefa -> recurso) o grafo tem.
[[nodiscard]] std::size_t quantosPedidos(const GerenciadorDeTravas& g) {
    const auto arestas = g.grafoDeAlocacao();
    return static_cast<std::size_t>(
        std::count_if(arestas.begin(), arestas.end(),
                      [](const ArestaDoGrafo& a) { return !a.alocado; }));
}

/// Existe a aresta pedida, com a direcao pedida?
[[nodiscard]] bool temAresta(const std::vector<ArestaDoGrafo>& arestas,
                             std::uint64_t id, Recurso r, bool alocado) {
    return std::any_of(arestas.begin(), arestas.end(), [&](const ArestaDoGrafo& a) {
        return a.idDaTarefa == id && a.recurso == r && a.alocado == alocado;
    });
}

[[nodiscard]] bool contem(const std::string& onde, const std::string& oque) {
    return onde.find(oque) != std::string::npos;
}

/// O par de recursos do impasse, nas duas ordens opostas.
constexpr Recurso kPrimeiroDeA = Recurso::Volume;
constexpr Recurso kSegundoDeA  = Recurso::TabelaDeArquivos;
constexpr Recurso kPrimeiroDeB = Recurso::TabelaDeArquivos;
constexpr Recurso kSegundoDeB  = Recurso::Volume;

/// O cenario do impasse, montado de forma deterministica e desmontado sem
/// deixar thread pendurada. Serve a varios casos, que diferem apenas no que
/// conferem sobre o mesmo impasse.
class CenarioDeImpasse {
public:
    explicit CenarioDeImpasse(GerenciadorDeTravas& g) : g_(g) {
        lancar(1, kPrimeiroDeA, kSegundoDeA, chegouA_, resultadoA_);
        lancar(2, kPrimeiroDeB, kSegundoDeB, chegouB_, resultadoB_);
    }

    ~CenarioDeImpasse() {
        // Rede de seguranca: se o caso falhou no meio, as threads podem estar
        // paradas no portao ou dormindo no segundo recurso. Abrir o portao
        // primeiro garante que elas chegam ao impasse; depois a correcao em
        // laco, com limite de tentativas, solta as duas. Assim o destrutor
        // nunca fica preso nem deixa thread viva.
        portao_.abrir();
        for (int tentativa = 0; tentativa < 20; ++tentativa) {
            if (esperarAte([this] { return terminaram(); }, 100)) break;
            (void)g_.corrigirImpasse();
        }
        if (threadA_.joinable()) threadA_.join();
        if (threadB_.joinable()) threadB_.join();
    }

    CenarioDeImpasse(const CenarioDeImpasse&)            = delete;
    CenarioDeImpasse& operator=(const CenarioDeImpasse&) = delete;

    /// Espera as duas tarefas deterem o primeiro recurso, e so entao libera o
    /// pedido do segundo. E aqui que o impasse deixa de ser acaso.
    [[nodiscard]] bool armar() {
        if (!esperarAte([this] { return chegouA_.load() && chegouB_.load(); })) {
            return false;
        }
        if (!esperarAte([this] { return quantosAlocados(g_) == 2; })) return false;
        portao_.abrir();
        // O impasse esta formado quando as duas arestas de PEDIDO aparecem no
        // grafo: `adquirir` registra o pedido antes de dormir, exatamente para
        // que o impasse seja visivel enquanto acontece.
        return esperarAte([this] { return quantosPedidos(g_) == 2; });
    }

    [[nodiscard]] bool terminaram() const {
        return resultadoA_.load() != 0 && resultadoB_.load() != 0;
    }
    /// 0 = ainda rodando, 1 = conseguiu os dois recursos, 2 = ImpasseDetectado,
    /// 3 = outra excecao.
    [[nodiscard]] int resultadoA() const { return resultadoA_.load(); }
    [[nodiscard]] int resultadoB() const { return resultadoB_.load(); }

private:
    void lancar(std::uint64_t id, Recurso primeiro, Recurso segundo,
                std::atomic<bool>& chegou, std::atomic<int>& resultado) {
        std::thread t([this, id, primeiro, segundo, &chegou, &resultado] {
            try {
                Guarda g1 = g_.adquirir(id, primeiro, kEx);
                chegou.store(true);
                // Nao pede o segundo antes de o teste confirmar que a outra
                // tarefa tambem ja tem o primeiro dela.
                if (!portao_.esperar()) {
                    resultado.store(3);
                    return;
                }
                Guarda g2 = g_.adquirir(id, segundo, kEx);
                resultado.store(1);
            } catch (const ImpasseDetectado&) {
                resultado.store(2);
            } catch (const std::exception&) {
                resultado.store(3);
            }
        });
        if (id == 1) {
            threadA_ = std::move(t);
        } else {
            threadB_ = std::move(t);
        }
    }

    GerenciadorDeTravas& g_;
    Portao portao_;
    std::atomic<bool> chegouA_{false};
    std::atomic<bool> chegouB_{false};
    std::atomic<int> resultadoA_{0};
    std::atomic<int> resultadoB_{0};
    std::thread threadA_;
    std::thread threadB_;
};

}  // namespace

int main() {
    CaoDeGuarda cao(60);

    // -----------------------------------------------------------------------
    // Nomes e ordem dos recursos
    // -----------------------------------------------------------------------

    PROVA("ordemDoRecurso e o valor declarado no enum, crescente por camada") {
        const Recurso todos[7] = {
            Recurso::Volume,            Recurso::TabelaDeArquivos,
            Recurso::IndiceDeDiretorio, Recurso::MapaDeOcupacao,
            Recurso::AreaDeDados,       Recurso::RegistroDeDesfazerR,
            Recurso::CacheDeSetoresR,
        };
        for (int i = 0; i < 7; ++i) {
            CONFERE_IGUAL(disco::ordemDoRecurso(todos[i]), i);
        }
        // A ordem total e ESTRITAMENTE crescente: duas ordens iguais tornariam
        // a prevencao incapaz de decidir.
        for (int i = 1; i < 7; ++i) {
            CONFERE(disco::ordemDoRecurso(todos[i - 1]) < disco::ordemDoRecurso(todos[i]));
        }
    }

    PROVA("nomeDoRecurso da um nome proprio e distinto a cada recurso") {
        const Recurso todos[7] = {
            Recurso::Volume,            Recurso::TabelaDeArquivos,
            Recurso::IndiceDeDiretorio, Recurso::MapaDeOcupacao,
            Recurso::AreaDeDados,       Recurso::RegistroDeDesfazerR,
            Recurso::CacheDeSetoresR,
        };
        std::vector<std::string> nomes;
        for (const Recurso r : todos) {
            const std::string n = disco::nomeDoRecurso(r);
            CONFERE(!n.empty());
            CONFERE(n != std::string("?"));
            nomes.push_back(n);
        }
        std::sort(nomes.begin(), nomes.end());
        CONFERE_IGUAL(static_cast<std::size_t>(
                          std::distance(nomes.begin(),
                                        std::unique(nomes.begin(), nomes.end()))),
                      std::size_t{7});
        CONFERE_IGUAL(std::string(disco::nomeDoRecurso(Recurso::Volume)),
                      std::string("volume"));
        CONFERE_IGUAL(std::string(disco::nomeDoRecurso(Recurso::TabelaDeArquivos)),
                      std::string("tabela-de-arquivos"));
    }

    // -----------------------------------------------------------------------
    // Aquisicao, liberacao e os dois modos
    // -----------------------------------------------------------------------

    PROVA("adquirir e liberar um recurso exclusivo deixa o grafo vazio") {
        GerenciadorDeTravas g(semDetectorDeFundo(true));
        CONFERE(g.prevencaoAtiva());
        CONFERE_IGUAL(g.grafoDeAlocacao().size(), std::size_t{0});
        {
            Guarda guarda = g.adquirir(1, Recurso::Volume, kEx);
            CONFERE(guarda.detida());
            CONFERE_IGUAL(quantosAlocados(g), std::size_t{1});
            CONFERE_IGUAL(quantosPedidos(g), std::size_t{0});
        }
        CONFERE_IGUAL(g.grafoDeAlocacao().size(), std::size_t{0});
        // E o recurso esta livre de novo para outra tarefa.
        Guarda outra = g.tentarAdquirir(2, Recurso::Volume, kEx);
        CONFERE(outra.detida());
    }

    PROVA("adquirir e liberar um recurso compartilhado deixa o grafo vazio") {
        GerenciadorDeTravas g(semDetectorDeFundo(true));
        {
            Guarda guarda = g.adquirir(1, Recurso::CacheDeSetoresR, kCo);
            CONFERE(guarda.detida());
            const auto arestas = g.grafoDeAlocacao();
            CONFERE_IGUAL(arestas.size(), std::size_t{1});
            CONFERE(arestas[0].alocado);
            CONFERE(arestas[0].modo == kCo);
        }
        CONFERE_IGUAL(g.grafoDeAlocacao().size(), std::size_t{0});
    }

    PROVA("dois leitores compartilhados coexistem no mesmo recurso") {
        GerenciadorDeTravas g(semDetectorDeFundo(true));
        Guarda leitor1 = g.adquirir(1, Recurso::TabelaDeArquivos, kCo);
        // `tentarAdquirir` nao bloqueia: se devolve guarda detida, a coexistencia
        // e imediata, sem depender de nenhuma corrida.
        Guarda leitor2 = g.tentarAdquirir(2, Recurso::TabelaDeArquivos, kCo);
        CONFERE(leitor1.detida());
        CONFERE(leitor2.detida());
        CONFERE_IGUAL(quantosAlocados(g), std::size_t{2});
        Guarda leitor3 = g.tentarAdquirir(3, Recurso::TabelaDeArquivos, kCo);
        CONFERE(leitor3.detida());
        CONFERE_IGUAL(quantosAlocados(g), std::size_t{3});
    }

    PROVA("um escritor exclui os leitores e os leitores excluem o escritor") {
        GerenciadorDeTravas g(semDetectorDeFundo(true));
        {
            // Leitores primeiro: o escritor nao entra.
            Guarda leitor = g.adquirir(1, Recurso::AreaDeDados, kCo);
            CONFERE(leitor.detida());
            Guarda escritor = g.tentarAdquirir(2, Recurso::AreaDeDados, kEx);
            CONFERE(!escritor.detida());
            CONFERE_IGUAL(quantosAlocados(g), std::size_t{1});
            // E `tentarAdquirir` que falha NAO deixa pedido no grafo: ela nao
            // espera, logo nao e uma seta que chega ao recurso.
            CONFERE_IGUAL(quantosPedidos(g), std::size_t{0});
        }
        {
            // Escritor primeiro: o leitor nao entra.
            Guarda escritor = g.adquirir(1, Recurso::AreaDeDados, kEx);
            CONFERE(escritor.detida());
            Guarda leitor = g.tentarAdquirir(2, Recurso::AreaDeDados, kCo);
            CONFERE(!leitor.detida());
            Guarda outroEscritor = g.tentarAdquirir(3, Recurso::AreaDeDados, kEx);
            CONFERE(!outroEscritor.detida());
        }
        CONFERE_IGUAL(g.grafoDeAlocacao().size(), std::size_t{0});
    }

    // -----------------------------------------------------------------------
    // A guarda RAII
    // -----------------------------------------------------------------------

    PROVA("mover a guarda transfere a posse sem liberar duas vezes") {
        GerenciadorDeTravas g(semDetectorDeFundo(true));
        {
            Guarda original = g.adquirir(1, Recurso::Volume, kEx);
            CONFERE(original.detida());
            Guarda movida = std::move(original);
            // A origem perde a posse; o destino a ganha. Uma unica liberacao.
            CONFERE(!original.detida());
            CONFERE(movida.detida());
            CONFERE_IGUAL(quantosAlocados(g), std::size_t{1});
        }
        // Se a movida nao liberasse, sobraria aresta; se as duas liberassem, a
        // segunda liberacao nao acharia a posse (tolerada) - o que o caso prova
        // e que o recurso fica livre exatamente uma vez.
        CONFERE_IGUAL(g.grafoDeAlocacao().size(), std::size_t{0});
        CONFERE(g.tentarAdquirir(2, Recurso::Volume, kEx).detida());
    }

    PROVA("atribuir por movimento libera a trava que a guarda ja detinha") {
        GerenciadorDeTravas g(semDetectorDeFundo(true));
        {
            Guarda destino = g.adquirir(1, Recurso::Volume, kEx);
            Guarda origem = g.adquirir(1, Recurso::TabelaDeArquivos, kEx);
            CONFERE_IGUAL(quantosAlocados(g), std::size_t{2});

            destino = std::move(origem);
            // O `volume` que `destino` detinha tem de ter sido liberado na
            // atribuicao: senao ele vazaria, porque ninguem mais o conhece.
            CONFERE(destino.detida());
            CONFERE(!origem.detida());
            CONFERE_IGUAL(quantosAlocados(g), std::size_t{1});
            const auto arestas = g.grafoDeAlocacao();
            CONFERE(temAresta(arestas, 1, Recurso::TabelaDeArquivos, true));
            CONFERE(!temAresta(arestas, 1, Recurso::Volume, true));
        }
        CONFERE_IGUAL(g.grafoDeAlocacao().size(), std::size_t{0});
    }

    PROVA("a auto atribuicao por movimento nao libera a trava") {
        GerenciadorDeTravas g(semDetectorDeFundo(true));
        {
            Guarda guarda = g.adquirir(1, Recurso::Volume, kEx);
            Guarda& mesma = guarda;
            guarda = std::move(mesma);
            CONFERE(guarda.detida());
            CONFERE_IGUAL(quantosAlocados(g), std::size_t{1});
        }
        CONFERE_IGUAL(g.grafoDeAlocacao().size(), std::size_t{0});
    }

    PROVA("liberar explicitamente e idempotente e o destrutor nao repete") {
        GerenciadorDeTravas g(semDetectorDeFundo(true));
        {
            Guarda guarda = g.adquirir(1, Recurso::Volume, kEx);
            guarda.liberar();
            CONFERE(!guarda.detida());
            CONFERE_IGUAL(quantosAlocados(g), std::size_t{0});
            // Uma segunda tarefa pega o recurso ANTES de a guarda morrer: se o
            // destrutor liberasse de novo, tiraria a posse da tarefa 2.
            Guarda outra = g.adquirir(2, Recurso::Volume, kEx);
            CONFERE(outra.detida());
            guarda.liberar();
            CONFERE_IGUAL(quantosAlocados(g), std::size_t{1});
            CONFERE(temAresta(g.grafoDeAlocacao(), 2, Recurso::Volume, true));
        }
        CONFERE_IGUAL(g.grafoDeAlocacao().size(), std::size_t{0});
    }

    PROVA("a guarda vazia nao detem nada e pode ser destruida em paz") {
        GerenciadorDeTravas g(semDetectorDeFundo(true));
        {
            Guarda vazia;
            CONFERE(!vazia.detida());
            vazia.liberar();
            CONFERE(!vazia.detida());
        }
        CONFERE_IGUAL(g.grafoDeAlocacao().size(), std::size_t{0});
    }

    PROVA("a trava e liberada quando uma excecao escapa do escopo") {
        GerenciadorDeTravas g(semDetectorDeFundo(true));
        bool pegou = false;
        try {
            Guarda guarda = g.adquirir(1, Recurso::Volume, kEx);
            CONFERE_IGUAL(quantosAlocados(g), std::size_t{1});
            throw std::runtime_error("falha no meio da edicao");
        } catch (const std::runtime_error&) {
            pegou = true;
        }
        CONFERE(pegou);
        // O destrutor da guarda rodou durante o desenrolar da pilha: e o
        // equivalente, em espaco de usuario, do nucleo recuperar os recursos de
        // um processo que terminou de forma anormal.
        CONFERE_IGUAL(g.grafoDeAlocacao().size(), std::size_t{0});
        CONFERE(g.tentarAdquirir(2, Recurso::Volume, kEx).detida());
    }

    // -----------------------------------------------------------------------
    // O grafo de alocacao: a direcao das setas
    // -----------------------------------------------------------------------

    PROVA("o grafo tem recurso para tarefa no alocado e tarefa para recurso no pedido") {
        GerenciadorDeTravas g(semDetectorDeFundo(false));
        Guarda detida = g.adquirir(1, Recurso::Volume, kEx);

        std::atomic<bool> conseguiu{false};
        std::thread pretendente([&] {
            try {
                Guarda espera = g.adquirir(2, Recurso::Volume, kEx);
                conseguiu.store(true);
            } catch (const std::exception&) {
                // nao e esperado; o caso confere `conseguiu`
            }
        });

        // O pedido entra no grafo ANTES da espera: e isso que torna o impasse
        // visivel enquanto ele acontece.
        const bool viuPedido = esperarAte([&] { return quantosPedidos(g) == 1; });
        CONFERE(viuPedido);
        CONFERE(!conseguiu.load());

        const auto arestas = g.grafoDeAlocacao();
        CONFERE_IGUAL(arestas.size(), std::size_t{2});
        // Seta que SAI do recurso = recurso alocado.
        CONFERE(temAresta(arestas, 1, Recurso::Volume, true));
        // Seta que CHEGA ao recurso = pedido de recurso.
        CONFERE(temAresta(arestas, 2, Recurso::Volume, false));
        // E nao as trocadas.
        CONFERE(!temAresta(arestas, 1, Recurso::Volume, false));
        CONFERE(!temAresta(arestas, 2, Recurso::Volume, true));
        for (const ArestaDoGrafo& a : arestas) {
            CONFERE(a.modo == kEx);
            CONFERE(a.desdeMs >= 0.0);
            CONFERE(!a.nomeDaTarefa.empty());
        }

        detida.liberar();
        pretendente.join();
        CONFERE(conseguiu.load());
        CONFERE_IGUAL(g.grafoDeAlocacao().size(), std::size_t{0});
    }

    PROVA("grafoEmDot produz um digraph com os nos e as arestas do estado") {
        GerenciadorDeTravas g(semDetectorDeFundo(false));
        Guarda detida = g.adquirir(1, Recurso::Volume, kEx);

        std::thread pretendente([&] {
            try {
                Guarda espera = g.adquirir(2, Recurso::Volume, kEx);
            } catch (const std::exception&) {
            }
        });
        CONFERE(esperarAte([&] { return quantosPedidos(g) == 1; }));

        const std::string dot = g.grafoEmDot();
        CONFERE(contem(dot, "digraph"));
        CONFERE(contem(dot, "rankdir=LR"));
        // Os nos, com a forma de cada lado do grafo bipartido.
        CONFERE(contem(dot, "\"R0\""));
        CONFERE(contem(dot, "\"T1\""));
        CONFERE(contem(dot, "\"T2\""));
        CONFERE(contem(dot, "shape=box"));
        CONFERE(contem(dot, "shape=ellipse"));
        CONFERE(contem(dot, "volume"));
        CONFERE(contem(dot, "ordem 0"));
        // As duas setas, nas direcoes do slide.
        CONFERE(contem(dot, "\"R0\" -> \"T1\""));
        CONFERE(contem(dot, "\"T2\" -> \"R0\""));
        CONFERE(contem(dot, "alocado exclusivo"));
        CONFERE(contem(dot, "requisita exclusivo"));
        // Chaves equilibradas: um DOT sintaticamente plausivel.
        CONFERE_IGUAL(std::count(dot.begin(), dot.end(), '{'),
                      std::count(dot.begin(), dot.end(), '}'));
        CONFERE(dot.front() == 'd');
        CONFERE(dot.back() == '\n');

        detida.liberar();
        pretendente.join();

        // Grafo vazio ainda e um DOT valido, so sem nos.
        const std::string vazio = g.grafoEmDot();
        CONFERE(contem(vazio, "digraph"));
        CONFERE(!contem(vazio, "->"));
    }

    // -----------------------------------------------------------------------
    // Prevencao: atacar a espera circular com a ordem total
    // -----------------------------------------------------------------------

    PROVA("com ordem total, a aquisicao em ordem crescente e aceita") {
        GerenciadorDeTravas g(semDetectorDeFundo(true));
        CONFERE(g.prevencaoAtiva());
        Guarda a = g.adquirir(1, Recurso::Volume, kEx);                 // ordem 0
        Guarda b = g.adquirir(1, Recurso::TabelaDeArquivos, kEx);       // ordem 1
        Guarda c = g.adquirir(1, Recurso::MapaDeOcupacao, kEx);         // ordem 3
        Guarda d = g.adquirir(1, Recurso::CacheDeSetoresR, kEx);        // ordem 6
        CONFERE(a.detida());
        CONFERE(b.detida());
        CONFERE(c.detida());
        CONFERE(d.detida());
        CONFERE_IGUAL(quantosAlocados(g), std::size_t{4});
        // Pular ordens e permitido: a exigencia e ser crescente, nao contigua.
    }

    PROVA("com ordem total, pedir recurso de ordem MENOR lanca OrdemDeTravasViolada") {
        GerenciadorDeTravas g(semDetectorDeFundo(true));
        Guarda tabela = g.adquirir(1, Recurso::TabelaDeArquivos, kEx);  // ordem 1
        CONFERE_LANCA(g.adquirir(1, Recurso::Volume, kEx), OrdemDeTravasViolada);
        CONFERE_LANCA(g.tentarAdquirir(1, Recurso::Volume, kEx), OrdemDeTravasViolada);
        // A tentativa recusada nao deixa rastro no grafo.
        CONFERE_IGUAL(quantosAlocados(g), std::size_t{1});
        CONFERE_IGUAL(quantosPedidos(g), std::size_t{0});

        // A mensagem tem de explicar o que aconteceu, com os dois nomes e as
        // duas ordens: e ela que o programador le.
        bool lancou = false;
        try {
            Guarda fora = g.adquirir(1, Recurso::Volume, kEx);
        } catch (const OrdemDeTravasViolada& erro) {
            lancou = true;
            const std::string msg = erro.what();
            CONFERE(contem(msg, "ordem total"));
            CONFERE(contem(msg, "volume"));
            CONFERE(contem(msg, "tabela-de-arquivos"));
            CONFERE(contem(msg, "crescente"));
        }
        CONFERE(lancou);

        // Outra tarefa, sem nada detido, pega o volume sem problema: a ordem e
        // por tarefa, nao global.
        CONFERE(g.tentarAdquirir(2, Recurso::Volume, kEx).detida());
    }

    PROVA("com ordem total, pedir o MESMO recurso de novo tambem e violacao") {
        // "Menor OU IGUAL": a reaquisicao pela mesma tarefa configura espera
        // circular em potencial, porque outra tarefa pode ter entrado na fila
        // entre as duas aquisicoes.
        GerenciadorDeTravas g(semDetectorDeFundo(true));
        Guarda primeira = g.adquirir(1, Recurso::MapaDeOcupacao, kEx);
        CONFERE_LANCA(g.adquirir(1, Recurso::MapaDeOcupacao, kEx), OrdemDeTravasViolada);
        CONFERE_LANCA(g.adquirir(1, Recurso::MapaDeOcupacao, kCo), OrdemDeTravasViolada);
        CONFERE_IGUAL(quantosAlocados(g), std::size_t{1});
    }

    PROVA("liberar o recurso devolve a tarefa o direito de pedir ordem menor") {
        GerenciadorDeTravas g(semDetectorDeFundo(true));
        {
            Guarda tabela = g.adquirir(1, Recurso::TabelaDeArquivos, kEx);
            CONFERE_LANCA(g.adquirir(1, Recurso::Volume, kEx), OrdemDeTravasViolada);
        }
        // Sem nada detido, a tarefa 1 pode comecar de novo pelo volume.
        Guarda volume = g.adquirir(1, Recurso::Volume, kEx);
        CONFERE(volume.detida());
    }

    PROVA("definirPrevencao liga e desliga a exigencia da ordem total") {
        GerenciadorDeTravas g(semDetectorDeFundo(false));
        CONFERE(!g.prevencaoAtiva());
        {
            // Com a prevencao desligada, a ordem decrescente passa: e o que
            // permite reproduzir o impasse de proposito.
            Guarda tabela = g.adquirir(1, Recurso::TabelaDeArquivos, kEx);
            Guarda volume = g.adquirir(1, Recurso::Volume, kEx);
            CONFERE(volume.detida());
        }
        g.definirPrevencao(true);
        CONFERE(g.prevencaoAtiva());
        {
            Guarda tabela = g.adquirir(1, Recurso::TabelaDeArquivos, kEx);
            CONFERE_LANCA(g.adquirir(1, Recurso::Volume, kEx), OrdemDeTravasViolada);
        }
        g.definirPrevencao(false);
        CONFERE(!g.prevencaoAtiva());
    }

    PROVA("com a ordem total ligada o impasse nao se forma: a segunda tarefa e recusada") {
        // A contraprova do caso principal, que e o que a ementa pede: "um teste
        // reproduz o deadlock com a prevencao desligada e comprova a ausencia
        // com ela ligada". Aqui a tarefa que pediria na ordem oposta recebe
        // OrdemDeTravasViolada em vez de dormir para sempre.
        GerenciadorDeTravas g(semDetectorDeFundo(true));
        Guarda a1 = g.adquirir(1, Recurso::Volume, kEx);
        Guarda b1 = g.adquirir(2, Recurso::TabelaDeArquivos, kEx);
        CONFERE_IGUAL(quantosAlocados(g), std::size_t{2});

        // A tarefa 2 detem a tabela (ordem 1) e pediria o volume (ordem 0): e
        // exatamente o pedido que fecharia o ciclo, e e recusado na hora.
        CONFERE_LANCA(g.adquirir(2, Recurso::Volume, kEx), OrdemDeTravasViolada);
        CONFERE_IGUAL(quantosPedidos(g), std::size_t{0});

        const DiagnosticoDeImpasse dg = g.detectar();
        CONFERE(!dg.haImpasse);
        CONFERE(!dg.esperaCircular);
        CONFERE_IGUAL(dg.tarefasEmImpasse.size(), std::size_t{0});
    }

    // -----------------------------------------------------------------------
    // Deteccao sem impasse
    // -----------------------------------------------------------------------

    PROVA("sem nenhuma trava, detectar nao acusa impasse e diz que nada ha a reduzir") {
        GerenciadorDeTravas g(semDetectorDeFundo(true));
        const DiagnosticoDeImpasse dg = g.detectar();
        CONFERE(!dg.haImpasse);
        CONFERE(!dg.esperaCircular);
        CONFERE(dg.ciclo.empty());
        CONFERE(dg.tarefasEmImpasse.empty());
        CONFERE(!dg.exclusaoMutua);
        CONFERE(!dg.esperaPorRecurso);
        CONFERE(!dg.naoPreempcao);
    }

    PROVA("uma espera legitima nao e impasse: o grafo reduz por completo") {
        // A tarefa 2 espera pela 1, mas a 1 nao espera por ninguem: o grafo e
        // uma corrente, nao um ciclo. A reducao do slide o esvazia inteiro.
        GerenciadorDeTravas g(semDetectorDeFundo(false));
        Guarda detida = g.adquirir(1, Recurso::Volume, kEx);

        std::atomic<bool> conseguiu{false};
        std::thread pretendente([&] {
            try {
                Guarda espera = g.adquirir(2, Recurso::Volume, kEx);
                conseguiu.store(true);
            } catch (const std::exception&) {
            }
        });
        CONFERE(esperarAte([&] { return quantosPedidos(g) == 1; }));

        const DiagnosticoDeImpasse dg = g.detectar();
        CONFERE(!dg.haImpasse);
        CONFERE(!dg.esperaCircular);        // a QUARTA condicao e a que falta
        CONFERE(dg.ciclo.empty());
        CONFERE(dg.tarefasEmImpasse.empty());
        // As tres primeiras condicoes estao satisfeitas e isso e normal: sem a
        // quarta, nao ha impasse. O slide e explicito em exigir as quatro.
        CONFERE(dg.exclusaoMutua);
        CONFERE(dg.naoPreempcao);
        // Mas a POSSE E ESPERA nao: a tarefa 1 detem e nao espera, a tarefa 2
        // espera e nao detem. Nenhuma tarefa faz as duas coisas ao mesmo tempo.
        CONFERE(!dg.esperaPorRecurso);
        // Os passos da reducao tem de registrar que o grafo foi todo reduzido.
        CONFERE(!dg.passosDaReducao.empty());
        CONFERE(contem(dg.passosDaReducao.back(), "totalmente reduzido"));

        detida.liberar();
        pretendente.join();
        CONFERE(conseguiu.load());
    }

    PROVA("uma corrente de espera longa reduz por completo, em varias passadas") {
        // T2 espera o volume, que T1 detem; T1 espera a tabela, que T3 detem.
        // E uma corrente, nao um ciclo. Na ordem em que o grafo e montado
        // (volume, T1, T2, tabela, T3), a primeira passada so reduz T2 e T3; o
        // volume, T1 e a tabela so ficam reduziveis DEPOIS disso. Mata dois
        // mutantes da reducao: parar depois de uma passada, e contar as setas
        // de nos ja reduzidos (o que equivale a nunca reavaliar ninguem).
        GerenciadorDeTravas g(semDetectorDeFundo(false));
        Guarda tabela = g.adquirir(3, Recurso::TabelaDeArquivos, kEx);

        std::atomic<bool> t1Detem{false};
        std::atomic<int> concluiram{0};
        std::thread t1([&] {
            try {
                Guarda vol = g.adquirir(1, Recurso::Volume, kEx);
                t1Detem.store(true);
                Guarda tab = g.adquirir(1, Recurso::TabelaDeArquivos, kEx);
                ++concluiram;
            } catch (const std::exception&) {
            }
        });
        CONFERE(esperarAte([&] { return t1Detem.load() && quantosPedidos(g) == 1; }));
        std::thread t2([&] {
            try {
                Guarda vol = g.adquirir(2, Recurso::Volume, kEx);
                ++concluiram;
            } catch (const std::exception&) {
            }
        });
        CONFERE(esperarAte([&] { return quantosPedidos(g) == 2; }));

        const DiagnosticoDeImpasse dg = g.detectar();
        CONFERE(!dg.haImpasse);
        CONFERE(dg.tarefasEmImpasse.empty());
        CONFERE(!dg.passosDaReducao.empty());
        CONFERE(contem(dg.passosDaReducao.back(), "totalmente reduzido"));
        // Cinco nos, cinco passos de reducao, mais a linha do veredito.
        CONFERE_IGUAL(dg.passosDaReducao.size(), std::size_t{6});

        tabela.liberar();
        t1.join();
        t2.join();
        CONFERE_IGUAL(concluiram.load(), 2);
    }

    PROVA("um leitor barrado por um escritor configura exclusao mutua") {
        // A primeira condicao de Coffman nao exige que OS DOIS lados sejam
        // exclusivos: basta um. O leitor pede em modo compartilhado e e barrado
        // pelo escritor que detem em modo exclusivo. Mata o mutante que troca o
        // "||" da conferencia por "&&".
        GerenciadorDeTravas g(semDetectorDeFundo(false));
        Guarda escritor = g.adquirir(1, Recurso::Volume, kEx);

        std::atomic<bool> leu{false};
        std::thread leitor([&] {
            try {
                Guarda l = g.adquirir(2, Recurso::Volume, kCo);
                leu.store(true);
            } catch (const std::exception&) {
            }
        });
        CONFERE(esperarAte([&] { return quantosPedidos(g) == 1; }));

        const DiagnosticoDeImpasse dg = g.detectar();
        CONFERE(!dg.haImpasse);
        CONFERE(dg.exclusaoMutua);

        escritor.liberar();
        leitor.join();
        CONFERE(leu.load());
    }

    PROVA("corrigirImpasse nao escolhe vitima quando nao ha impasse") {
        GerenciadorDeTravas g(semDetectorDeFundo(false));
        CONFERE(!g.corrigirImpasse().has_value());
        Guarda a = g.adquirir(1, Recurso::Volume, kEx);
        Guarda b = g.adquirir(2, Recurso::TabelaDeArquivos, kEx);
        CONFERE(!g.corrigirImpasse().has_value());
        // E nada foi tomado de ninguem.
        CONFERE_IGUAL(quantosAlocados(g), std::size_t{2});
        CONFERE(a.detida());
        CONFERE(b.detida());
    }

    // -----------------------------------------------------------------------
    // O IMPASSE DE VERDADE
    // -----------------------------------------------------------------------

    PROVA("duas tarefas em ordens opostas produzem impasse que a deteccao encontra") {
        GerenciadorDeTravas g(semDetectorDeFundo(false));
        CenarioDeImpasse cenario(g);
        const bool armado = cenario.armar();
        CONFERE(armado);
        if (!armado) break;   // o destrutor do cenario solta as threads

        // Nenhuma das duas terminou: as duas estao dormindo no segundo recurso.
        CONFERE_IGUAL(cenario.resultadoA(), 0);
        CONFERE_IGUAL(cenario.resultadoB(), 0);

        const DiagnosticoDeImpasse dg = g.detectar();
        CONFERE(dg.haImpasse);

        // -- O CICLO: as duas tarefas e os dois recursos ---------------------
        // Um ciclo neste grafo bipartido tem 4 arestas: posse, pedido, posse,
        // pedido, alternando tarefa e recurso.
        CONFERE_IGUAL(dg.ciclo.size(), std::size_t{4});
        std::vector<std::uint64_t> tarefasNoCiclo;
        std::vector<int> recursosNoCiclo;
        std::size_t alocadasNoCiclo = 0;
        for (const ArestaDoGrafo& a : dg.ciclo) {
            tarefasNoCiclo.push_back(a.idDaTarefa);
            recursosNoCiclo.push_back(disco::ordemDoRecurso(a.recurso));
            if (a.alocado) ++alocadasNoCiclo;
        }
        std::sort(tarefasNoCiclo.begin(), tarefasNoCiclo.end());
        tarefasNoCiclo.erase(std::unique(tarefasNoCiclo.begin(), tarefasNoCiclo.end()),
                             tarefasNoCiclo.end());
        std::sort(recursosNoCiclo.begin(), recursosNoCiclo.end());
        recursosNoCiclo.erase(std::unique(recursosNoCiclo.begin(), recursosNoCiclo.end()),
                              recursosNoCiclo.end());
        CONFERE_IGUAL(tarefasNoCiclo.size(), std::size_t{2});
        CONFERE_IGUAL(tarefasNoCiclo[0], std::uint64_t{1});
        CONFERE_IGUAL(tarefasNoCiclo[1], std::uint64_t{2});
        CONFERE_IGUAL(recursosNoCiclo.size(), std::size_t{2});
        CONFERE_IGUAL(recursosNoCiclo[0], disco::ordemDoRecurso(Recurso::Volume));
        CONFERE_IGUAL(recursosNoCiclo[1], disco::ordemDoRecurso(Recurso::TabelaDeArquivos));
        // Duas posses e dois pedidos: o ciclo alterna as duas direcoes.
        CONFERE_IGUAL(alocadasNoCiclo, std::size_t{2});

        // -- AS QUATRO CONDICOES DE COFFMAN, cada uma no seu campo -----------
        CONFERE(dg.exclusaoMutua);      // (1) o recurso nao e compartilhavel
        CONFERE(dg.esperaPorRecurso);   // (2) posse e espera
        CONFERE(dg.naoPreempcao);       // (3) nao-preempcao
        CONFERE(dg.esperaCircular);     // (4) espera circular

        // -- AS TAREFAS IRREDUTIVEIS -----------------------------------------
        std::vector<std::uint64_t> presas = dg.tarefasEmImpasse;
        std::sort(presas.begin(), presas.end());
        CONFERE_IGUAL(presas.size(), std::size_t{2});
        if (presas.size() == 2) {
            CONFERE_IGUAL(presas[0], std::uint64_t{1});
            CONFERE_IGUAL(presas[1], std::uint64_t{2});
        }

        // -- A REDUCAO DE GRAFO ----------------------------------------------
        CONFERE(!dg.passosDaReducao.empty());
        CONFERE(contem(dg.passosDaReducao.back(), "irredutivel"));
        CONFERE(contem(dg.passosDaReducao.back(), "2 tarefa"));

        // -- A CORRECAO ------------------------------------------------------
        const std::optional<std::uint64_t> vitima = g.corrigirImpasse();
        CONFERE(vitima.has_value());
        if (vitima.has_value()) {
            CONFERE(*vitima == 1 || *vitima == 2);
        }
        // E O SISTEMA FICA LIVRE: as duas threads terminam, uma com o trabalho
        // feito e a outra com ImpasseDetectado.
        const bool liberou = esperarAte([&] { return cenario.terminaram(); });
        CONFERE(liberou);
        if (liberou) {
            const int ra = cenario.resultadoA();
            const int rb = cenario.resultadoB();
            // Exatamente uma vitima e exatamente uma sobrevivente.
            CONFERE((ra == 2 && rb == 1) || (ra == 1 && rb == 2));
            if (vitima.has_value()) {
                CONFERE_IGUAL(*vitima == 1 ? ra : rb, 2);
                CONFERE_IGUAL(*vitima == 1 ? rb : ra, 1);
            }
        }

        // Depois de tudo, nenhum impasse sobra e o grafo esvazia.
        CONFERE(esperarAte([&] { return g.grafoDeAlocacao().empty(); }));
        const DiagnosticoDeImpasse depois = g.detectar();
        CONFERE(!depois.haImpasse);
        CONFERE(!depois.esperaCircular);
    }

    PROVA("a tarefa vitima recebe ImpasseDetectado com a explicacao do motivo") {
        GerenciadorDeTravas g(semDetectorDeFundo(false));

        // Cenario controlado a mao para poder ler a mensagem da excecao: as
        // duas tarefas em impasse, e a vitima e identificada pelo retorno de
        // corrigirImpasse.
        std::atomic<bool> chegou1{false};
        std::atomic<bool> chegou2{false};
        Portao portao;
        std::string mensagem1;
        std::string mensagem2;
        std::mutex mtxMsg;

        const auto corpo = [&](std::uint64_t id, Recurso primeiro, Recurso segundo,
                               std::atomic<bool>& chegou, std::string& destino) {
            try {
                Guarda g1 = g.adquirir(id, primeiro, kEx);
                chegou.store(true);
                if (!portao.esperar()) return;
                Guarda g2 = g.adquirir(id, segundo, kEx);
            } catch (const ImpasseDetectado& e) {
                std::lock_guard<std::mutex> trava(mtxMsg);
                destino = e.what();
            } catch (const std::exception&) {
            }
        };

        std::thread t1([&] { corpo(1, Recurso::Volume, Recurso::AreaDeDados,
                                   chegou1, mensagem1); });
        std::thread t2([&] { corpo(2, Recurso::AreaDeDados, Recurso::Volume,
                                   chegou2, mensagem2); });

        CONFERE(esperarAte([&] { return chegou1.load() && chegou2.load(); }));
        CONFERE(esperarAte([&] { return quantosAlocados(g) == 2; }));
        portao.abrir();
        CONFERE(esperarAte([&] { return quantosPedidos(g) == 2; }));

        CONFERE(g.detectar().haImpasse);
        const std::optional<std::uint64_t> vitima = g.corrigirImpasse();
        CONFERE(vitima.has_value());

        t1.join();
        t2.join();

        std::lock_guard<std::mutex> trava(mtxMsg);
        // Exatamente uma das duas recebeu a excecao.
        CONFERE(mensagem1.empty() != mensagem2.empty());
        const std::string& msg = mensagem1.empty() ? mensagem2 : mensagem1;
        CONFERE(!msg.empty());
        CONFERE(contem(msg, "impasse"));
        CONFERE(contem(msg, "vitima"));
        if (vitima.has_value()) {
            // A mensagem nomeia a tarefa escolhida, e e a mesma que
            // corrigirImpasse devolveu.
            CONFERE(contem(msg, std::to_string(*vitima)));
            CONFERE(*vitima == 1 ? !mensagem1.empty() : !mensagem2.empty());
        }
    }

    PROVA("o detector periodico corrige o impasse sozinho depois do limite de espera") {
        // A via automatica: sem ninguem chamar `detectar`, o laco de fundo acha
        // o ciclo e corrige quando a espera passa do limite configurado. O
        // limite aqui e curto de proposito, para o caso nao demorar.
        GerenciadorDeTravas::Config cfg;
        cfg.exigirOrdemTotal = false;
        cfg.detectarPeriodicamente = true;
        cfg.intervaloDeDeteccaoMs = 10;
        cfg.limiteDeEsperaMs = 30;
        GerenciadorDeTravas g(cfg);

        std::atomic<bool> chegou1{false};
        std::atomic<bool> chegou2{false};
        std::atomic<int> r1{0};
        std::atomic<int> r2{0};
        Portao portao;

        const auto corpo = [&](std::uint64_t id, Recurso primeiro, Recurso segundo,
                               std::atomic<bool>& chegou, std::atomic<int>& r) {
            try {
                Guarda g1 = g.adquirir(id, primeiro, kEx);
                chegou.store(true);
                if (!portao.esperar()) { r.store(3); return; }
                Guarda g2 = g.adquirir(id, segundo, kEx);
                r.store(1);
            } catch (const ImpasseDetectado&) {
                r.store(2);
            } catch (const std::exception&) {
                r.store(3);
            }
        };

        std::thread t1([&] { corpo(1, Recurso::Volume, Recurso::MapaDeOcupacao,
                                   chegou1, r1); });
        std::thread t2([&] { corpo(2, Recurso::MapaDeOcupacao, Recurso::Volume,
                                   chegou2, r2); });

        const bool prontas = esperarAte([&] { return chegou1.load() && chegou2.load(); });
        CONFERE(prontas);
        portao.abrir();

        // Ninguem aqui chama detectar nem corrigirImpasse: quem resolve e o
        // detector de fundo.
        const bool resolveu = esperarAte([&] { return r1.load() != 0 && r2.load() != 0; });
        CONFERE(resolveu);
        t1.join();
        t2.join();
        if (resolveu) {
            CONFERE((r1.load() == 2 && r2.load() == 1) ||
                    (r1.load() == 1 && r2.load() == 2));
        }
    }

    PROVA("o detector periodico NAO corrige antes do limite de espera") {
        // O outro lado do caso anterior. O detector roda a cada 5 ms e acha o
        // ciclo logo, mas o limite de espera e longo: antes dele, o impasse
        // ainda pode ser uma espera legitima e demorada, e ninguem pode ser
        // escolhido como vitima. Escrito para matar o mutante que inverte a
        // comparacao com o limite (">=" virando "<"): com ele, o detector
        // corrige justamente as esperas CURTAS, e o caso anterior nao percebe.
        GerenciadorDeTravas::Config cfg;
        cfg.exigirOrdemTotal = false;
        cfg.detectarPeriodicamente = true;
        cfg.intervaloDeDeteccaoMs = 5;
        cfg.limiteDeEsperaMs = 600000;   // dez minutos: nunca vence durante o caso
        GerenciadorDeTravas g(cfg);

        std::atomic<bool> chegou1{false};
        std::atomic<bool> chegou2{false};
        std::atomic<int> r1{0};
        std::atomic<int> r2{0};
        Portao portao;

        const auto corpo = [&](std::uint64_t id, Recurso primeiro, Recurso segundo,
                               std::atomic<bool>& chegou, std::atomic<int>& r) {
            try {
                Guarda g1 = g.adquirir(id, primeiro, kEx);
                chegou.store(true);
                if (!portao.esperar()) { r.store(3); return; }
                Guarda g2 = g.adquirir(id, segundo, kEx);
                r.store(1);
            } catch (const ImpasseDetectado&) {
                r.store(2);
            } catch (const std::exception&) {
                r.store(3);
            }
        };

        std::thread t1([&] { corpo(1, Recurso::Volume, Recurso::MapaDeOcupacao,
                                   chegou1, r1); });
        std::thread t2([&] { corpo(2, Recurso::MapaDeOcupacao, Recurso::Volume,
                                   chegou2, r2); });

        CONFERE(esperarAte([&] { return chegou1.load() && chegou2.load(); }));
        portao.abrir();
        CONFERE(esperarAte([&] { return quantosPedidos(g) == 2; }));

        // Este sleep NAO sincroniza nada: e a janela em que um detector errado
        // teria a chance de agir. 300 ms sao ~60 rodadas de deteccao.
        std::this_thread::sleep_for(std::chrono::milliseconds(300));

        const DiagnosticoDeImpasse dg = g.detectar();
        CONFERE(dg.haImpasse);                        // o impasse continua la
        CONFERE_IGUAL(r1.load(), 0);                  // ninguem foi vitima
        CONFERE_IGUAL(r2.load(), 0);
        CONFERE_IGUAL(quantosAlocados(g), std::size_t{2});

        // Desmontagem: a correcao manual solta as duas, como no caso de uso.
        for (int tentativa = 0; tentativa < 20; ++tentativa) {
            if (r1.load() != 0 && r2.load() != 0) break;
            (void)g.corrigirImpasse();
            (void)esperarAte([&] { return r1.load() != 0 && r2.load() != 0; }, 100);
        }
        t1.join();
        t2.join();
        CONFERE((r1.load() == 2 && r2.load() == 1) ||
                (r1.load() == 1 && r2.load() == 2));
    }

    PROVA("quem soltou tudo e agora espera nao esta em posse e espera") {
        // A segunda condicao de Coffman exige as DUAS coisas ao mesmo tempo:
        // deter algum recurso E esperar por outro. A tarefa 1 deteve o volume,
        // soltou, e agora espera pela tabela de arquivos, que a tarefa 2 detem.
        // Ela ESPERA, mas nao DETEM mais nada - e a tarefa 2 detem sem esperar.
        // Mata a combinacao de dois mutantes que, sozinhos, sao equivalentes:
        // `liberar` deixar a lista vazia em `detidos` e a conferencia de Coffman
        // nao descartar a lista vazia.
        GerenciadorDeTravas g(semDetectorDeFundo(false));
        {
            Guarda passageira = g.adquirir(1, Recurso::Volume, kEx);
        }
        Guarda detida = g.adquirir(2, Recurso::TabelaDeArquivos, kEx);

        std::atomic<bool> conseguiu{false};
        std::thread pretendente([&] {
            try {
                Guarda espera = g.adquirir(1, Recurso::TabelaDeArquivos, kEx);
                conseguiu.store(true);
            } catch (const std::exception&) {
            }
        });
        CONFERE(esperarAte([&] { return quantosPedidos(g) == 1; }));

        const DiagnosticoDeImpasse dg = g.detectar();
        CONFERE(!dg.haImpasse);
        CONFERE(!dg.esperaPorRecurso);

        detida.liberar();
        pretendente.join();
        CONFERE(conseguiu.load());
    }

    PROVA("um impasse de tres tarefas em anel tambem e encontrado e corrigido") {
        // O ciclo nao precisa ter dois nos: tres tarefas em anel satisfazem as
        // mesmas quatro condicoes, e a reducao de grafo tem de deixar as tres.
        GerenciadorDeTravas g(semDetectorDeFundo(false));

        const Recurso r[3] = {Recurso::Volume, Recurso::TabelaDeArquivos,
                              Recurso::IndiceDeDiretorio};
        std::atomic<int> chegaram{0};
        std::atomic<int> terminaram{0};
        std::atomic<int> vitimas{0};
        Portao portao;
        std::thread fios[3];

        for (std::size_t k = 0; k < 3; ++k) {
            const std::uint64_t id = static_cast<std::uint64_t>(k) + 1;
            const Recurso primeiro = r[k];
            const Recurso segundo = r[(k + 1) % 3];
            fios[k] = std::thread([&, id, primeiro, segundo] {
                try {
                    Guarda g1 = g.adquirir(id, primeiro, kEx);
                    chegaram.fetch_add(1);
                    if (!portao.esperar()) return;
                    Guarda g2 = g.adquirir(id, segundo, kEx);
                    terminaram.fetch_add(1);
                } catch (const ImpasseDetectado&) {
                    vitimas.fetch_add(1);
                } catch (const std::exception&) {
                }
            });
        }

        CONFERE(esperarAte([&] { return chegaram.load() == 3; }));
        CONFERE(esperarAte([&] { return quantosAlocados(g) == 3; }));
        portao.abrir();
        CONFERE(esperarAte([&] { return quantosPedidos(g) == 3; }));

        const DiagnosticoDeImpasse dg = g.detectar();
        CONFERE(dg.haImpasse);
        CONFERE(dg.esperaCircular);
        CONFERE(dg.exclusaoMutua);
        CONFERE(dg.esperaPorRecurso);
        CONFERE(dg.naoPreempcao);
        // Anel de tres: 3 posses + 3 pedidos no ciclo.
        CONFERE_IGUAL(dg.ciclo.size(), std::size_t{6});
        CONFERE_IGUAL(dg.tarefasEmImpasse.size(), std::size_t{3});
        CONFERE(contem(dg.passosDaReducao.back(), "3 tarefa"));

        // Uma vitima pode nao bastar num anel de tres: o laco corrige ate o
        // sistema se soltar, com limite de tentativas para nunca ficar preso.
        for (int tentativa = 0; tentativa < 8; ++tentativa) {
            if (terminaram.load() + vitimas.load() == 3) break;
            (void)g.corrigirImpasse();
            (void)esperarAte([&] { return terminaram.load() + vitimas.load() == 3; }, 250);
        }
        const bool soltou = (terminaram.load() + vitimas.load() == 3);
        CONFERE(soltou);
        portao.abrir();
        for (std::thread& f : fios) f.join();
        // Pelo menos uma tarefa concluiu o trabalho: a correcao liberou o
        // sistema em vez de matar todo mundo.
        CONFERE(terminaram.load() >= 1);
        CONFERE(vitimas.load() >= 1);
    }

    PROVA("o ciclo e achado mesmo quando nao passa pela primeira seta do recurso") {
        // Caso construido para separar DUAS armadilhas da deteccao.
        //
        // O `volume` e detido em modo COMPARTILHADO pelas tarefas 1 e 2, logo o
        // no do volume tem DUAS setas saindo. A tarefa 1 nao pede mais nada: ela
        // e um beco sem saida. O ciclo passa pela SEGUNDA seta:
        //
        //      volume -> tarefa 2 -> tabela-de-arquivos -> tarefa 3 -> volume
        //
        // Armadilha 1: uma busca em profundidade que olhasse apenas o primeiro
        // vizinho de cada no cairia na tarefa 1, voltaria sem achar nada e
        // declararia que nao ha impasse.
        //
        // Armadilha 2: a reducao de grafo tem de eliminar a tarefa 1, que SO TEM
        // seta chegando (nao espera por nada, pode concluir). Uma reducao que
        // eliminasse apenas os nos sem seta chegando nunca a removeria, e
        // acusaria TRES tarefas em impasse em vez de duas.
        GerenciadorDeTravas g(semDetectorDeFundo(false));

        Guarda leitor1 = g.tentarAdquirir(1, Recurso::Volume, kCo);
        Guarda leitor2 = g.tentarAdquirir(2, Recurso::Volume, kCo);
        Guarda dono3   = g.tentarAdquirir(3, Recurso::TabelaDeArquivos, kEx);
        CONFERE(leitor1.detida());
        CONFERE(leitor2.detida());
        CONFERE(dono3.detida());

        std::atomic<int> rA{0};
        std::atomic<int> rB{0};
        std::thread fioA([&] {
            try {
                Guarda pedido = g.adquirir(2, Recurso::TabelaDeArquivos, kEx);
                rA.store(1);
            } catch (const ImpasseDetectado&) {
                rA.store(2);
            } catch (const std::exception&) {
                rA.store(3);
            }
        });
        std::thread fioB([&] {
            try {
                Guarda pedido = g.adquirir(3, Recurso::Volume, kEx);
                rB.store(1);
            } catch (const ImpasseDetectado&) {
                rB.store(2);
            } catch (const std::exception&) {
                rB.store(3);
            }
        });
        CONFERE(esperarAte([&] { return quantosPedidos(g) == 2; }));

        const DiagnosticoDeImpasse dg = g.detectar();
        CONFERE(dg.haImpasse);
        CONFERE(dg.esperaCircular);
        // Quatro arestas: duas posses e dois pedidos.
        CONFERE_IGUAL(dg.ciclo.size(), std::size_t{4});
        // A tarefa 1, que nao espera por nada, NAO esta no ciclo.
        CONFERE(!std::any_of(dg.ciclo.begin(), dg.ciclo.end(),
                             [](const ArestaDoGrafo& a) { return a.idDaTarefa == 1; }));

        // A reducao elimina a tarefa 1 e sobra exatamente com as duas presas.
        std::vector<std::uint64_t> presas = dg.tarefasEmImpasse;
        std::sort(presas.begin(), presas.end());
        CONFERE_IGUAL(presas.size(), std::size_t{2});
        if (presas.size() == 2) {
            CONFERE_IGUAL(presas[0], std::uint64_t{2});
            CONFERE_IGUAL(presas[1], std::uint64_t{3});
        }
        CONFERE(contem(dg.passosDaReducao.back(), "irredutivel"));
        CONFERE(contem(dg.passosDaReducao.back(), "2 tarefa"));
        // E o passo que a eliminou tem de estar registrado, com o motivo do
        // slide: "so tem setas que chegam".
        CONFERE(std::any_of(dg.passosDaReducao.begin(), dg.passosDaReducao.end(),
                            [](const std::string& passo) {
                                return passo.find("tarefa 1") != std::string::npos &&
                                       passo.find("setas que chegam") != std::string::npos;
                            }));

        // -- desmontagem, sempre com limite de tentativas --------------------
        const std::optional<std::uint64_t> vitima = g.corrigirImpasse();
        CONFERE(vitima.has_value());
        if (vitima.has_value()) CONFERE(*vitima == 2 || *vitima == 3);
        leitor1.liberar();
        leitor2.liberar();
        dono3.liberar();
        for (int tentativa = 0; tentativa < 20; ++tentativa) {
            if (esperarAte([&] { return rA.load() != 0 && rB.load() != 0; }, 100)) break;
            (void)g.corrigirImpasse();
        }
        const bool soltou = (rA.load() != 0 && rB.load() != 0);
        CONFERE(soltou);
        fioA.join();
        fioB.join();
        if (soltou) {
            // Uma foi vitima, a outra concluiu.
            CONFERE((rA.load() == 2 && rB.load() == 1) ||
                    (rA.load() == 1 && rB.load() == 2));
        }
    }

    PROVA("sem ordem total, a mesma tarefa readquire o recurso sem se bloquear") {
        // A reaquisicao pela propria tarefa e contada e liberada uma vez por
        // guarda. `tentarAdquirir` e usada de proposito: se a tarefa se
        // bloqueasse a si mesma, a resposta seria imediata e negativa, em vez
        // de pendurar o caso num auto-impasse.
        GerenciadorDeTravas g(semDetectorDeFundo(false));
        Guarda primeira = g.adquirir(1, Recurso::Volume, kEx);
        Guarda segunda = g.tentarAdquirir(1, Recurso::Volume, kEx);
        CONFERE(primeira.detida());
        CONFERE(segunda.detida());
        CONFERE_IGUAL(quantosAlocados(g), std::size_t{2});

        // Soltar uma das guardas nao entrega o recurso a outra tarefa: a
        // tarefa 1 ainda o detem pela outra.
        segunda.liberar();
        CONFERE_IGUAL(quantosAlocados(g), std::size_t{1});
        CONFERE(!g.tentarAdquirir(2, Recurso::Volume, kEx).detida());

        primeira.liberar();
        CONFERE_IGUAL(g.grafoDeAlocacao().size(), std::size_t{0});
        CONFERE(g.tentarAdquirir(2, Recurso::Volume, kEx).detida());
    }

    PROVA("quem espera sem deter nada e reduzido e fica fora do impasse") {
        // O impasse classico de duas tarefas, mais uma TERCEIRA que espera o
        // volume sem deter nada. Ela fica bloqueada, mas nao faz parte do
        // ciclo: o no dela so tem seta saindo (ninguem espera por ela), e a
        // reducao do slide a elimina. Uma reducao que so eliminasse nos sem
        // seta saindo nunca a removeria, e acusaria tres tarefas em impasse.
        GerenciadorDeTravas g(semDetectorDeFundo(false));
        CenarioDeImpasse cenario(g);
        const bool armado = cenario.armar();
        CONFERE(armado);
        if (!armado) break;

        std::atomic<int> r3{0};
        std::thread terceira([&] {
            try {
                Guarda espera = g.adquirir(3, Recurso::Volume, kEx);
                r3.store(1);
            } catch (const ImpasseDetectado&) {
                r3.store(2);
            } catch (const std::exception&) {
                r3.store(3);
            }
        });
        CONFERE(esperarAte([&] { return quantosPedidos(g) == 3; }));

        const DiagnosticoDeImpasse dg = g.detectar();
        CONFERE(dg.haImpasse);
        CONFERE(dg.esperaCircular);
        CONFERE(dg.esperaPorRecurso);
        CONFERE_IGUAL(dg.ciclo.size(), std::size_t{4});
        CONFERE(!std::any_of(dg.ciclo.begin(), dg.ciclo.end(),
                             [](const ArestaDoGrafo& a) { return a.idDaTarefa == 3; }));
        std::vector<std::uint64_t> presas = dg.tarefasEmImpasse;
        std::sort(presas.begin(), presas.end());
        CONFERE_IGUAL(presas.size(), std::size_t{2});
        if (presas.size() == 2) {
            CONFERE_IGUAL(presas[0], std::uint64_t{1});
            CONFERE_IGUAL(presas[1], std::uint64_t{2});
        }
        CONFERE(contem(dg.passosDaReducao.back(), "2 tarefa"));
        CONFERE(std::any_of(dg.passosDaReducao.begin(), dg.passosDaReducao.end(),
                            [](const std::string& passo) {
                                return passo.find("tarefa 3") != std::string::npos &&
                                       passo.find("setas que saem") != std::string::npos;
                            }));

        // -- desmontagem: a terceira tarefa nunca e vitima, e quando o ciclo
        // se desfaz ela tambem consegue o volume.
        for (int tentativa = 0; tentativa < 20; ++tentativa) {
            if (esperarAte([&] { return cenario.terminaram() && r3.load() != 0; }, 100)) break;
            (void)g.corrigirImpasse();
        }
        terceira.join();
        CONFERE(cenario.terminaram());
        CONFERE_IGUAL(r3.load(), 1);
    }

    PROVA("a correcao toma a forca os recursos da vitima de menor custo") {
        // Separa tres armadilhas da correcao.
        //
        //   tarefa 1: UM recurso (volume), detido ha mais tempo;
        //   tarefa 2: DOIS recursos (tabela e indice), recentes.
        //
        // O custo e o trabalho investido: cada recurso detido pesa mais do que
        // qualquer tempo de espera plausivel, entao a vitima tem de ser a 1.
        // Escolher a de MAIOR custo daria a 2. Medir o custo SO pelo tempo
        // tambem daria a 2, porque a posse da tarefa 1 e a mais antiga.
        //
        // E o volume da tarefa 1 e detido por uma guarda da thread PRINCIPAL,
        // que nao desenrola quando a vitima recebe a excecao. Se a correcao so
        // marcasse a vitima sem lhe tomar os recursos, a tarefa 2 ficaria
        // presa para sempre: e a "liberacao forcada" do slide que a solta.
        GerenciadorDeTravas g(semDetectorDeFundo(false));
        Guarda volumeDe1 = g.adquirir(1, Recurso::Volume, kEx);
        // Esta espera NAO sincroniza nada: ela apenas envelhece a posse da
        // tarefa 1, para que um custo medido so pelo tempo escolhesse a outra.
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        Guarda tabelaDe2 = g.adquirir(2, Recurso::TabelaDeArquivos, kEx);
        Guarda indiceDe2 = g.adquirir(2, Recurso::IndiceDeDiretorio, kEx);

        std::atomic<int> r1{0};
        std::atomic<int> r2{0};
        const auto pedir = [&](std::uint64_t id, Recurso rec, std::atomic<int>& r) {
            try {
                Guarda pedido = g.adquirir(id, rec, kEx);
                r.store(1);
            } catch (const ImpasseDetectado&) {
                r.store(2);
            } catch (const std::exception&) {
                r.store(3);
            }
        };
        std::thread fio1([&] { pedir(1, Recurso::TabelaDeArquivos, r1); });
        std::thread fio2([&] { pedir(2, Recurso::Volume, r2); });
        CONFERE(esperarAte([&] { return quantosPedidos(g) == 2; }));
        CONFERE(g.detectar().haImpasse);

        const std::optional<std::uint64_t> vitima = g.corrigirImpasse();
        CONFERE(vitima.has_value());
        if (vitima.has_value()) CONFERE_IGUAL(*vitima, std::uint64_t{1});
        // Logo depois da correcao, a posse da vitima ja nao esta no grafo,
        // mesmo com a guarda dela ainda viva na thread principal.
        CONFERE(!temAresta(g.grafoDeAlocacao(), 1, Recurso::Volume, true));

        const bool soltou = esperarAte([&] { return r1.load() != 0 && r2.load() != 0; });
        CONFERE(soltou);
        CONFERE_IGUAL(r1.load(), 2);   // a vitima desistiu
        CONFERE_IGUAL(r2.load(), 1);   // a outra concluiu com o volume tomado

        // -- desmontagem: soltar tudo o que a thread principal detem garante
        // que as duas threads terminam, mesmo se a correcao tiver falhado.
        volumeDe1.liberar();
        tabelaDe2.liberar();
        indiceDe2.liberar();
        fio1.join();
        fio2.join();
        CONFERE_IGUAL(g.grafoDeAlocacao().size(), std::size_t{0});
    }

    PROVA("o impasse volta a ser detectavel depois de corrigido, sem vitima presa") {
        // Confere que a correcao nao deixa resto: a mesma instancia serve para
        // um segundo impasse, e a tarefa que foi vitima antes nao recebe
        // ImpasseDetectado por engano na rodada seguinte.
        GerenciadorDeTravas g(semDetectorDeFundo(false));
        for (int rodada = 0; rodada < 3; ++rodada) {
            CenarioDeImpasse cenario(g);
            CONFERE(cenario.armar());
            const DiagnosticoDeImpasse dg = g.detectar();
            CONFERE(dg.haImpasse);
            CONFERE(g.corrigirImpasse().has_value());
            CONFERE(esperarAte([&] { return cenario.terminaram(); }));
            const int ra = cenario.resultadoA();
            const int rb = cenario.resultadoB();
            CONFERE((ra == 2 && rb == 1) || (ra == 1 && rb == 2));
        }
        CONFERE(esperarAte([&] { return g.grafoDeAlocacao().empty(); }));
        CONFERE(!g.detectar().haImpasse);
    }

    PROVA("o encerramento acorda com erro quem estava dormindo num pedido") {
        // O destrutor nao pode travar nem pode destruir o estado debaixo de uma
        // thread que ainda esta dentro de `adquirir`: ela acordaria para tocar
        // numa trava e numa fila que deixaram de existir. O caso provoca
        // exatamente essa situacao.
        auto gerenciador =
            std::make_unique<GerenciadorDeTravas>(semDetectorDeFundo(false));

        // A posse e VAZADA de proposito. Ela tem de continuar valendo durante a
        // destruicao do gerenciador, para que o pretendente ainda esteja
        // dormindo nesse momento; e destruir a guarda DEPOIS do gerenciador
        // seria acesso a objeto morto. Vazar uma guarda e a forma honesta de
        // prender o recurso ate o fim do caso.
        auto* posseVazada =
            new Guarda(gerenciador->adquirir(1, Recurso::Volume, kEx));
        CONFERE(posseVazada->detida());

        std::atomic<int> resultado{0};
        std::thread pretendente([&] {
            try {
                Guarda espera = gerenciador->adquirir(2, Recurso::Volume, kEx);
                resultado.store(1);
            } catch (const ImpasseDetectado&) {
                resultado.store(2);
            } catch (const std::exception&) {
                resultado.store(3);
            }
        });

        CONFERE(esperarAte([&] { return quantosPedidos(*gerenciador) == 1; }));
        CONFERE_IGUAL(resultado.load(), 0);

        gerenciador.reset();      // nao pode travar aqui
        const bool acordou = esperarAte([&] { return resultado.load() != 0; });
        CONFERE(acordou);
        pretendente.join();
        // Acordou com o erro de encerramento, nao com a trava concedida: o
        // recurso continuava preso pela posse vazada.
        CONFERE_IGUAL(resultado.load(), 3);
    }

    return prova::resultado();
}
