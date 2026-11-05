// ---------------------------------------------------------------------------
// src/nucleo/gerenciador_travas.cpp  -  camada 0: deadlock de verdade
//
// Este arquivo faz a unidade de deadlock inteira com recursos que existem no
// programa, e nao com um exemplo de brinquedo. A correspondencia com o slide 09
// e literal:
//
//      grafo de alocacao ...... Impl::travas (posses e pedidos)
//      seta que SAI do recurso  posse        (recurso -> tarefa: alocado)
//      seta que CHEGA ao rec.   pedido       (tarefa -> recurso: requisitado)
//      reducao de grafo ....... Impl::reduzir, com os passos registrados
//      deteccao ............... Impl::procurarCiclo (busca em profundidade)
//      as quatro condicoes .... Impl::conferirCoffman, uma a uma, no estado atual
//      prevencao .............. conferirOrdemTotal: ataca a ESPERA CIRCULAR
//      correcao ............... corrigirImpasse: elimina a vitima de menor custo
//
// A prevencao ataca a quarta condicao, a ESPERA CIRCULAR. ATENCAO: a tecnica
// nao e a do slide. O slide 09 propoe, para a espera circular, "usar apenas um
// recurso por vez; se precisar de outro, liberar o primeiro". Aqui se usa a
// variante classica da literatura (Silberschatz, Tanenbaum): impor uma ORDEM
// TOTAL de aquisicao, que impede o ciclo sem obrigar a soltar o que se detem -
// e soltar o volume no meio de uma edicao nao e aceitavel. Atacar a espera
// circular e a unica das quatro vias cujo efeito colateral o programa pode
// pagar: atacar a exclusao mutua exigiria recurso compartilhavel (o volume nao
// e), atacar a posse-e-espera exigiria pedir tudo de uma vez (e o volume ficaria
// travado durante toda a edicao) e atacar a nao-preempcao significaria tomar a
// MFT de quem esta no meio de uma escrita.
//
// A ordem total vale como ordem CRESCENTE: Volume (0) antes de TabelaDeArquivos
// (1) antes de IndiceDeDiretorio (2)... Pedir algo de ordem menor ou igual a de
// um recurso ja detido e um erro de programacao, e e recusado na hora - nao se
// espera o impasse acontecer para descobrir.
// ---------------------------------------------------------------------------
#include "disco/nucleo/gerenciador_travas.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <utility>

namespace disco {

const char* nomeDoRecurso(Recurso r) {
    switch (r) {
        case Recurso::Volume:              return "volume";
        case Recurso::TabelaDeArquivos:    return "tabela-de-arquivos";
        case Recurso::IndiceDeDiretorio:   return "indice-de-diretorio";
        case Recurso::MapaDeOcupacao:      return "mapa-de-ocupacao";
        case Recurso::AreaDeDados:         return "area-de-dados";
        case Recurso::RegistroDeDesfazerR: return "registro-de-desfazer";
        case Recurso::CacheDeSetoresR:     return "cache-de-setores";
    }
    return "?";
}

int ordemDoRecurso(Recurso r) {
    // A ordem total E o valor do enum: as camadas de cima para baixo. Deixar a
    // ordem ser o proprio valor evita que uma tabela paralela se desatualize.
    return static_cast<int>(r);
}

namespace {

using Relogio = std::chrono::steady_clock;

[[nodiscard]] double emMs(Relogio::time_point de, Relogio::time_point ate) {
    return std::chrono::duration<double, std::milli>(ate - de).count();
}

constexpr std::size_t kQuantosRecursos = 7;

constexpr Recurso kRecursos[kQuantosRecursos] = {
    Recurso::Volume,          Recurso::TabelaDeArquivos,  Recurso::IndiceDeDiretorio,
    Recurso::MapaDeOcupacao,  Recurso::AreaDeDados,       Recurso::RegistroDeDesfazerR,
    Recurso::CacheDeSetoresR,
};

[[nodiscard]] const char* nomeDoModo(ModoDeTrava m) {
    return m == ModoDeTrava::Exclusivo ? "exclusivo" : "compartilhado";
}

/// Uma posse (recurso -> tarefa) ou um pedido (tarefa -> recurso).
struct Elo {
    std::uint64_t tarefa{0};
    ModoDeTrava modo{};
    Relogio::time_point desde{};
};

/// O estado de um recurso: quem o detem e quem esta na fila por ele.
struct TravaDeRecurso {
    std::vector<Elo> posses;    ///< varias se compartilhado
    std::vector<Elo> pedidos;   ///< fila de espera
};

/// No do grafo de alocacao. O grafo e BIPARTIDO: recursos de um lado, tarefas
/// do outro, como no desenho do slide.
struct No {
    bool ehRecurso{false};
    Recurso recurso{};
    std::uint64_t tarefa{0};
    [[nodiscard]] std::string rotulo() const {
        return ehRecurso ? std::string("recurso ") + nomeDoRecurso(recurso)
                         : "tarefa " + std::to_string(tarefa);
    }
};

struct ArestaInterna {
    std::size_t de{0};
    std::size_t para{0};
    ArestaDoGrafo dado;
};

/// O grafo montado a partir do estado das travas.
struct Grafo {
    std::vector<No> nos;
    std::vector<ArestaInterna> arestas;
    std::vector<std::vector<std::size_t>> saindo;  ///< indices de arestas
};

[[nodiscard]] std::string nomeDeTarefa(std::uint64_t id) {
    return "tarefa " + std::to_string(id);
}

}  // namespace

namespace {

/// Conta quem esta dormindo dentro de `adquirir`, para que o destrutor do
/// gerenciador nao destrua o estado debaixo de uma thread que ainda vai acordar.
/// O decremento e a notificacao acontecem COM A TRAVA AINDA SEGURA (este objeto
/// e declarado depois do `unique_lock`, logo e destruido antes dele), e o
/// destrutor do gerenciador so consegue reavancar depois que a trava e solta -
/// e nesse ponto a thread que dormia nao toca mais em nada.
template <typename ImplT>
class ContagemDeEspera {
public:
    explicit ContagemDeEspera(ImplT& impl) : impl_(impl) { ++impl_.dormindoEmAdquirir; }
    ~ContagemDeEspera() {
        if (--impl_.dormindoEmAdquirir == 0) impl_.semEsperas.notify_all();
    }
    ContagemDeEspera(const ContagemDeEspera&)            = delete;
    ContagemDeEspera& operator=(const ContagemDeEspera&) = delete;

private:
    ImplT& impl_;
};

}  // namespace

// ---------------------------------------------------------------------------

struct GerenciadorDeTravas::Impl {
    Config cfg;

    mutable std::mutex mtx;
    std::condition_variable mudou;          ///< o estado das travas mudou
    std::condition_variable relogio;        ///< so para a deteccao periodica
    std::condition_variable semEsperas;     ///< ninguem mais dormindo em adquirir
    std::size_t dormindoEmAdquirir{0};      ///< quantos estao dentro do wait
    TravaDeRecurso travas[kQuantosRecursos];
    std::map<std::uint64_t, std::vector<Recurso>> detidos;  ///< para a ordem total
    std::set<std::uint64_t> vitimas;        ///< escolhidas pela correcao
    bool encerrando{false};
    std::thread detector;
    Relogio::time_point nascimento{Relogio::now()};
    DiagnosticoDeImpasse ultimoDiagnostico;
    std::uint64_t deteccoes{0};
    std::uint64_t impassesCorrigidos{0};

    [[nodiscard]] TravaDeRecurso& estadoDe(Recurso r) {
        return travas[static_cast<std::size_t>(ordemDoRecurso(r))];
    }
    [[nodiscard]] const TravaDeRecurso& estadoDe(Recurso r) const {
        return travas[static_cast<std::size_t>(ordemDoRecurso(r))];
    }

    void conferirOrdemTotal(std::uint64_t id, Recurso r) const;
    [[nodiscard]] bool podeConceder(Recurso r, std::uint64_t id, ModoDeTrava m) const;
    void conceder(std::uint64_t id, Recurso r, ModoDeTrava m);
    void removerPedido(std::uint64_t id, Recurso r);
    [[nodiscard]] Grafo montarGrafo() const;
    [[nodiscard]] DiagnosticoDeImpasse diagnosticar() const;
    void conferirCoffman(const std::set<std::uint64_t>& envolvidas,
                         DiagnosticoDeImpasse& dg) const;
    [[nodiscard]] std::optional<std::uint64_t> corrigir();
    void lacoDeDeteccao();
};

// ---------------------------------------------------------------------------
// Prevencao: atacar a espera circular
// ---------------------------------------------------------------------------

void GerenciadorDeTravas::Impl::conferirOrdemTotal(std::uint64_t id, Recurso r) const {
    if (!cfg.exigirOrdemTotal) return;
    const auto it = detidos.find(id);
    if (it == detidos.end()) return;
    for (const Recurso detido : it->second) {
        // "Menor OU IGUAL": pedir de novo o mesmo recurso tambem configura
        // espera circular em potencial, porque uma segunda tarefa pode ter
        // entrado na fila entre as duas aquisicoes.
        if (ordemDoRecurso(detido) >= ordemDoRecurso(r)) {
            std::ostringstream m;
            m << "ordem total de aquisicao violada: a tarefa " << id << " detem '"
              << nomeDoRecurso(detido) << "' (ordem " << ordemDoRecurso(detido)
              << ") e pediu '" << nomeDoRecurso(r) << "' (ordem " << ordemDoRecurso(r)
              << "); a aquisicao tem de ser em ordem crescente";
            throw OrdemDeTravasViolada(m.str());
        }
    }
}

bool GerenciadorDeTravas::Impl::podeConceder(Recurso r, std::uint64_t id,
                                             ModoDeTrava m) const {
    for (const Elo& p : estadoDe(r).posses) {
        // A propria tarefa nao se bloqueia: a reaquisicao e contada e liberada
        // uma vez por guarda.
        if (p.tarefa == id) continue;
        if (m == ModoDeTrava::Exclusivo || p.modo == ModoDeTrava::Exclusivo) return false;
    }
    return true;
}

void GerenciadorDeTravas::Impl::conceder(std::uint64_t id, Recurso r, ModoDeTrava m) {
    estadoDe(r).posses.push_back(Elo{id, m, Relogio::now()});
    detidos[id].push_back(r);
}

void GerenciadorDeTravas::Impl::removerPedido(std::uint64_t id, Recurso r) {
    std::vector<Elo>& fila = estadoDe(r).pedidos;
    const auto onde = std::find_if(fila.begin(), fila.end(),
                                   [id](const Elo& e) { return e.tarefa == id; });
    if (onde != fila.end()) fila.erase(onde);
}

// ---------------------------------------------------------------------------
// O grafo de alocacao
// ---------------------------------------------------------------------------

Grafo GerenciadorDeTravas::Impl::montarGrafo() const {
    Grafo g;
    std::map<std::uint64_t, std::size_t> indiceDaTarefa;
    std::map<int, std::size_t> indiceDoRecurso;

    const auto noDoRecurso = [&](Recurso r) {
        const auto it = indiceDoRecurso.find(ordemDoRecurso(r));
        if (it != indiceDoRecurso.end()) return it->second;
        No n;
        n.ehRecurso = true;
        n.recurso = r;
        g.nos.push_back(n);
        const std::size_t i = g.nos.size() - 1;
        indiceDoRecurso.emplace(ordemDoRecurso(r), i);
        return i;
    };
    const auto noDaTarefa = [&](std::uint64_t id) {
        const auto it = indiceDaTarefa.find(id);
        if (it != indiceDaTarefa.end()) return it->second;
        No n;
        n.ehRecurso = false;
        n.tarefa = id;
        g.nos.push_back(n);
        const std::size_t i = g.nos.size() - 1;
        indiceDaTarefa.emplace(id, i);
        return i;
    };

    for (const Recurso r : kRecursos) {
        const TravaDeRecurso& t = estadoDe(r);
        for (const Elo& p : t.posses) {
            ArestaDoGrafo a;
            a.idDaTarefa = p.tarefa;
            a.nomeDaTarefa = nomeDeTarefa(p.tarefa);
            a.recurso = r;
            a.modo = p.modo;
            a.alocado = true;   // seta que SAI do recurso
            a.desdeMs = emMs(p.desde, Relogio::now());
            g.arestas.push_back(ArestaInterna{noDoRecurso(r), noDaTarefa(p.tarefa), a});
        }
        for (const Elo& q : t.pedidos) {
            ArestaDoGrafo a;
            a.idDaTarefa = q.tarefa;
            a.nomeDaTarefa = nomeDeTarefa(q.tarefa);
            a.recurso = r;
            a.modo = q.modo;
            a.alocado = false;  // seta que CHEGA ao recurso
            a.desdeMs = emMs(q.desde, Relogio::now());
            g.arestas.push_back(ArestaInterna{noDaTarefa(q.tarefa), noDoRecurso(r), a});
        }
    }

    g.saindo.assign(g.nos.size(), {});
    for (std::size_t i = 0; i < g.arestas.size(); ++i) {
        g.saindo[g.arestas[i].de].push_back(i);
    }
    return g;
}

// ---------------------------------------------------------------------------
// Deteccao
// ---------------------------------------------------------------------------

DiagnosticoDeImpasse GerenciadorDeTravas::Impl::diagnosticar() const {
    DiagnosticoDeImpasse dg;
    const Grafo g = montarGrafo();
    if (g.nos.empty()) {
        dg.passosDaReducao.emplace_back("grafo vazio: nada a reduzir");
        return dg;
    }

    // -- 1. busca de ciclo em profundidade --------------------------------
    // Num grafo de alocacao com um recurso de uma instancia por vez, ciclo e
    // condicao suficiente de impasse - e o caso aqui, porque toda posse
    // exclusiva e unica e o modo compartilhado nunca bloqueia outro leitor.
    enum class Cor { Branco, Cinza, Negro };
    std::vector<Cor> cor(g.nos.size(), Cor::Branco);
    std::vector<std::size_t> pilha;    ///< nos no caminho atual (cinzas)
    std::vector<std::size_t> caminho;  ///< caminho[j] = aresta que entra em pilha[j]
    std::vector<std::size_t> cicloDeArestas;

    const auto visitar = [&](auto&& eu, std::size_t atual) -> bool {
        cor[atual] = Cor::Cinza;
        pilha.push_back(atual);
        for (const std::size_t ia : g.saindo[atual]) {
            const std::size_t vizinho = g.arestas[ia].para;
            if (cor[vizinho] == Cor::Cinza) {
                // Aresta de retorno: fechou ciclo. O ciclo e o trecho da pilha
                // a partir de `vizinho`, mais a propria aresta de retorno.
                const auto inicio = std::find(pilha.begin(), pilha.end(), vizinho);
                const auto k = static_cast<std::size_t>(
                    std::distance(pilha.begin(), inicio));
                for (std::size_t j = k + 1; j < pilha.size(); ++j) {
                    cicloDeArestas.push_back(caminho[j]);
                }
                cicloDeArestas.push_back(ia);
                return true;
            }
            if (cor[vizinho] == Cor::Branco) {
                caminho.push_back(ia);
                if (eu(eu, vizinho)) return true;
                caminho.pop_back();
            }
        }
        pilha.pop_back();
        cor[atual] = Cor::Negro;
        return false;
    };

    for (std::size_t i = 0; i < g.nos.size() && cicloDeArestas.empty(); ++i) {
        if (cor[i] != Cor::Branco) continue;
        pilha.clear();
        caminho.assign(1, 0);   // posicao 0 e a raiz: nenhuma aresta entra nela
        (void)visitar(visitar, i);
    }

    for (const std::size_t ia : cicloDeArestas) dg.ciclo.push_back(g.arestas[ia].dado);
    dg.haImpasse = !cicloDeArestas.empty();

    // -- 2. reducao de grafo (o metodo do slide) ---------------------------
    // "Eliminar sucessivamente os nos cujas setas so saem ou so chegam": um no
    // sem setas chegando nao e esperado por ninguem; um no sem setas saindo nao
    // espera por ninguem, logo pode concluir e devolver o que detem. O que
    // sobra e irredutivel - e o impasse.
    std::vector<bool> vivo(g.nos.size(), true);
    bool reduziu = true;
    while (reduziu) {
        reduziu = false;
        for (std::size_t i = 0; i < g.nos.size(); ++i) {
            if (!vivo[i]) continue;
            std::size_t entram = 0;
            std::size_t saem = 0;
            for (const ArestaInterna& a : g.arestas) {
                if (!vivo[a.de] || !vivo[a.para]) continue;
                if (a.para == i) ++entram;
                if (a.de == i) ++saem;
            }
            if (entram != 0 && saem != 0) continue;
            vivo[i] = false;
            reduziu = true;
            std::ostringstream passo;
            passo << "reduzido " << g.nos[i].rotulo() << ": ";
            if (entram == 0 && saem == 0) {
                passo << "sem setas restantes";
            } else if (entram == 0) {
                passo << "so tem setas que saem (ninguem espera por ele)";
            } else {
                passo << "so tem setas que chegam (nao espera por nada, pode concluir)";
            }
            dg.passosDaReducao.push_back(passo.str());
        }
    }

    std::set<std::uint64_t> irredutiveis;
    for (std::size_t i = 0; i < g.nos.size(); ++i) {
        if (!vivo[i] || g.nos[i].ehRecurso) continue;
        irredutiveis.insert(g.nos[i].tarefa);
        dg.tarefasEmImpasse.push_back(g.nos[i].tarefa);
    }
    // ATENCAO: o veredito da reducao NAO pode sair de `passosDaReducao` estar
    // vazia. Um grafo que e um ciclo puro - o impasse classico das duas tarefas
    // - nao reduz NENHUM no, logo nao gera nenhum passo. Quem decide e o que
    // sobrou vivo: `irredutiveis`. O caso do grafo vazio ja saiu la em cima.
    if (irredutiveis.empty()) {
        dg.passosDaReducao.emplace_back(
            "grafo totalmente reduzido: nao ha impasse");
    } else {
        dg.passosDaReducao.emplace_back(
            "grafo irredutivel: " + std::to_string(irredutiveis.size()) +
            " tarefa(s) em espera circular");
    }

    // -- 3. as quatro condicoes de Coffman ---------------------------------
    std::set<std::uint64_t> envolvidas = irredutiveis;
    if (envolvidas.empty()) {
        for (const ArestaDoGrafo& a : dg.ciclo) envolvidas.insert(a.idDaTarefa);
    }
    conferirCoffman(envolvidas, dg);
    return dg;
}

void GerenciadorDeTravas::Impl::conferirCoffman(const std::set<std::uint64_t>& envolvidas,
                                                DiagnosticoDeImpasse& dg) const {
    // Cada condicao e CONFERIDA no estado atual das travas, uma a uma. Quando
    // ha impasse, a conferencia e restrita as tarefas irredutiveis; sem
    // impasse, vale para o sistema todo (e normal que as tres primeiras sejam
    // verdadeiras sem que haja impasse: falta a quarta).
    const auto interessa = [&](std::uint64_t id) {
        return envolvidas.empty() || envolvidas.count(id) != 0;
    };

    for (const Recurso r : kRecursos) {
        const TravaDeRecurso& t = estadoDe(r);

        // (1) EXCLUSAO MUTUA: existe recurso que nao pode ser compartilhado -
        // ha um pedido que nao pode ser atendido por causa de quem o detem.
        for (const Elo& q : t.pedidos) {
            if (!interessa(q.tarefa)) continue;
            for (const Elo& p : t.posses) {
                if (p.tarefa == q.tarefa) continue;
                if (q.modo == ModoDeTrava::Exclusivo || p.modo == ModoDeTrava::Exclusivo) {
                    dg.exclusaoMutua = true;
                }
                // (3) NAO-PREEMPCAO: o recurso nao foi retirado do detentor,
                // mesmo havendo um pedido anterior a agora pendente. Como so o
                // detentor libera (nao ha preempcao de trava neste nucleo), a
                // condicao se confirma observando que a posse e MAIS ANTIGA que
                // o pedido e continua la.
                if (p.desde <= q.desde) dg.naoPreempcao = true;
            }
        }
    }

    // (2) POSSE E ESPERA: alguma tarefa detem recurso e espera por outro.
    for (const auto& [id, lista] : detidos) {
        if (!interessa(id) || lista.empty()) continue;
        for (const Recurso r : kRecursos) {
            for (const Elo& q : estadoDe(r).pedidos) {
                if (q.tarefa == id) dg.esperaPorRecurso = true;
            }
        }
    }

    // (4) ESPERA CIRCULAR: o ciclo encontrado pela busca em profundidade.
    dg.esperaCircular = dg.haImpasse;
}

std::optional<std::uint64_t> GerenciadorDeTravas::Impl::corrigir() {
    const DiagnosticoDeImpasse dg = diagnosticar();
    ultimoDiagnostico = dg;
    if (!dg.haImpasse) return std::nullopt;

    // CORRECAO do slide 09: "liberacao de apenas alguns recursos" aplicada a
    // VITIMA DE MENOR CUSTO. O custo aproximado e o trabalho ja investido:
    // quantos recursos a tarefa detem (cada um e um passo de edicao concluido)
    // e por quanto tempo os detem. Escolher a de menor custo e o que o slide
    // pede ao criticar a eliminacao de "processos criticos de atualizacao".
    std::optional<std::uint64_t> escolhida;
    double menorCusto = 0.0;
    for (const std::uint64_t id : dg.tarefasEmImpasse) {
        // So pode ser vitima quem esta efetivamente esperando: e quem vai
        // acordar e receber a excecao.
        bool esperando = false;
        for (const Recurso r : kRecursos) {
            for (const Elo& q : estadoDe(r).pedidos) {
                if (q.tarefa == id) esperando = true;
            }
        }
        if (!esperando) continue;

        double tempoDetido = 0.0;
        std::size_t quantos = 0;
        const auto agora = Relogio::now();
        for (const Recurso r : kRecursos) {
            for (const Elo& p : estadoDe(r).posses) {
                if (p.tarefa != id) continue;
                ++quantos;
                tempoDetido += emMs(p.desde, agora);
            }
        }
        const double custo = static_cast<double>(quantos) * 1.0e6 + tempoDetido;
        if (!escolhida || custo < menorCusto) {
            escolhida = id;
            menorCusto = custo;
        }
    }
    if (!escolhida) return std::nullopt;

    const std::uint64_t vitima = *escolhida;
    vitimas.insert(vitima);
    // Forca a liberacao: as guardas da vitima continuam existindo, e os
    // destrutores delas vao chamar `liberar` de novo - `liberar` tolera nao
    // achar a posse, exatamente por isso.
    for (const Recurso r : kRecursos) {
        TravaDeRecurso& t = estadoDe(r);
        std::erase_if(t.posses, [vitima](const Elo& p) { return p.tarefa == vitima; });
    }
    detidos.erase(vitima);
    ++impassesCorrigidos;
    mudou.notify_all();
    return vitima;
}

void GerenciadorDeTravas::Impl::lacoDeDeteccao() {
    std::unique_lock<std::mutex> trava(mtx);
    while (!encerrando) {
        relogio.wait_for(trava, std::chrono::milliseconds(cfg.intervaloDeDeteccaoMs),
                         [this] { return encerrando; });
        if (encerrando) return;

        ultimoDiagnostico = diagnosticar();
        ++deteccoes;
        if (!ultimoDiagnostico.haImpasse) continue;

        // Percorrer o grafo custa, e o slide avisa disso. Por isso a CORRECAO
        // automatica so entra quando a espera ja passou do limite configurado:
        // antes disso o impasse pode ser apenas uma espera legitima e longa.
        bool esperaDemais = false;
        const auto agora = Relogio::now();
        for (const Recurso r : kRecursos) {
            for (const Elo& q : estadoDe(r).pedidos) {
                if (emMs(q.desde, agora) >= static_cast<double>(cfg.limiteDeEsperaMs)) {
                    esperaDemais = true;
                }
            }
        }
        if (esperaDemais) (void)corrigir();
    }
}

// ---------------------------------------------------------------------------
// Interface publica
// ---------------------------------------------------------------------------

GerenciadorDeTravas::GerenciadorDeTravas() : GerenciadorDeTravas(Config{}) {}

GerenciadorDeTravas::GerenciadorDeTravas(Config config) : d(std::make_unique<Impl>()) {
    d->cfg = config;
    if (d->cfg.intervaloDeDeteccaoMs == 0) d->cfg.intervaloDeDeteccaoMs = 1;
    if (d->cfg.detectarPeriodicamente) {
        d->detector = std::thread([impl = d.get()] { impl->lacoDeDeteccao(); });
    }
}

GerenciadorDeTravas::~GerenciadorDeTravas() {
    {
        std::unique_lock<std::mutex> trava(d->mtx);
        d->encerrando = true;
        d->relogio.notify_all();
        // Ninguem pode ficar dormindo num pedido que nunca sera atendido.
        d->mudou.notify_all();
        // E ninguem pode ainda estar DENTRO de `adquirir` quando o estado for
        // destruido: esperar o esvaziamento e o que impede a thread que acorda
        // de tocar numa trava e numa fila que ja deixaram de existir.
        d->semEsperas.wait(trava, [this] { return d->dormindoEmAdquirir == 0; });
    }
    if (d->detector.joinable()) d->detector.join();
}

GerenciadorDeTravas::Guarda GerenciadorDeTravas::adquirir(std::uint64_t idDaTarefa,
                                                          Recurso r, ModoDeTrava m) {
    std::unique_lock<std::mutex> trava(d->mtx);
    d->conferirOrdemTotal(idDaTarefa, r);   // lanca OrdemDeTravasViolada
    if (d->encerrando) {
        throw std::runtime_error("gerenciador de travas em encerramento");
    }

    if (!d->podeConceder(r, idDaTarefa, m)) {
        // A aresta tarefa -> recurso (requisitado) nasce AQUI, antes da espera:
        // e o que torna o impasse visivel no grafo enquanto ele acontece.
        d->estadoDe(r).pedidos.push_back(Elo{idDaTarefa, m, Relogio::now()});
        d->mudou.notify_all();
        // Declarada DEPOIS do unique_lock: destruida antes dele, portanto com a
        // trava ainda segura. Ver ContagemDeEspera.
        ContagemDeEspera conta(*d);
        for (;;) {
            // A MARCA DE VITIMA E CONFERIDA ANTES da disponibilidade, e nao
            // depois. Se a ordem fosse a inversa, a vitima cuja espera por acaso
            // se tornasse atendivel - o que acontece justamente quando a
            // correcao solta o grafo - sairia do laco com a trava concedida,
            // sem nunca saber que foi escolhida. Dois males de uma vez: a
            // correcao do impasse perderia o efeito pretendido (ninguem
            // desistiria do trabalho) e a marca ficaria em `vitimas` para
            // envenenar a PROXIMA espera da mesma tarefa, com um
            // ImpasseDetectado sem impasse algum.
            if (d->vitimas.count(idDaTarefa) != 0) {
                d->vitimas.erase(idDaTarefa);
                d->removerPedido(idDaTarefa, r);
                d->mudou.notify_all();
                std::ostringstream msg;
                msg << "impasse detectado: a tarefa " << idDaTarefa
                    << " foi escolhida como vitima e teve os recursos liberados ao pedir '"
                    << nomeDoRecurso(r) << "'";
                throw ImpasseDetectado(msg.str());
            }
            if (d->podeConceder(r, idDaTarefa, m)) break;
            if (d->encerrando) {
                d->removerPedido(idDaTarefa, r);
                throw std::runtime_error("gerenciador de travas em encerramento");
            }
            d->mudou.wait(trava);
        }
        d->removerPedido(idDaTarefa, r);
    }

    d->conceder(idDaTarefa, r, m);
    return Guarda(*this, idDaTarefa, r, m);
}

GerenciadorDeTravas::Guarda GerenciadorDeTravas::tentarAdquirir(std::uint64_t idDaTarefa,
                                                                Recurso r, ModoDeTrava m) {
    std::lock_guard<std::mutex> trava(d->mtx);
    d->conferirOrdemTotal(idDaTarefa, r);
    if (d->encerrando || !d->podeConceder(r, idDaTarefa, m)) return Guarda{};
    d->conceder(idDaTarefa, r, m);
    return Guarda(*this, idDaTarefa, r, m);
}

void GerenciadorDeTravas::liberar(std::uint64_t idDaTarefa, Recurso r) {
    {
        std::lock_guard<std::mutex> trava(d->mtx);
        std::vector<Elo>& posses = d->estadoDe(r).posses;
        const auto onde = std::find_if(posses.begin(), posses.end(), [&](const Elo& p) {
            return p.tarefa == idDaTarefa;
        });
        // Pode nao achar: a correcao do impasse ja tomou o recurso da vitima, e
        // o destrutor da guarda dela chega depois. Nao e erro.
        if (onde != posses.end()) posses.erase(onde);

        const auto lista = d->detidos.find(idDaTarefa);
        if (lista != d->detidos.end()) {
            const auto qual = std::find(lista->second.begin(), lista->second.end(), r);
            if (qual != lista->second.end()) lista->second.erase(qual);
            if (lista->second.empty()) d->detidos.erase(lista);
        }
    }
    d->mudou.notify_all();
}

std::vector<ArestaDoGrafo> GerenciadorDeTravas::grafoDeAlocacao() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    const Grafo g = d->montarGrafo();
    std::vector<ArestaDoGrafo> saida;
    saida.reserve(g.arestas.size());
    for (const ArestaInterna& a : g.arestas) saida.push_back(a.dado);
    return saida;
}

DiagnosticoDeImpasse GerenciadorDeTravas::detectar() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    d->ultimoDiagnostico = d->diagnosticar();
    ++d->deteccoes;
    return d->ultimoDiagnostico;
}

std::optional<std::uint64_t> GerenciadorDeTravas::corrigirImpasse() {
    std::lock_guard<std::mutex> trava(d->mtx);
    return d->corrigir();
}

void GerenciadorDeTravas::definirPrevencao(bool exigirOrdemTotal) {
    std::lock_guard<std::mutex> trava(d->mtx);
    d->cfg.exigirOrdemTotal = exigirOrdemTotal;
}

bool GerenciadorDeTravas::prevencaoAtiva() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    return d->cfg.exigirOrdemTotal;
}

std::string GerenciadorDeTravas::grafoEmDot() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    const Grafo g = d->montarGrafo();
    std::ostringstream dot;
    dot << "digraph alocacao {\n";
    dot << "  rankdir=LR;\n";
    // A convencao e a do slide: seta que SAI do recurso = recurso alocado;
    // seta que CHEGA ao recurso = pedido pendente.
    for (const No& n : g.nos) {
        if (n.ehRecurso) {
            dot << "  \"R" << ordemDoRecurso(n.recurso) << "\" [shape=box,label=\""
                << nomeDoRecurso(n.recurso) << "\\n(ordem " << ordemDoRecurso(n.recurso)
                << ")\"];\n";
        } else {
            dot << "  \"T" << n.tarefa << "\" [shape=ellipse,label=\"tarefa " << n.tarefa
                << "\"];\n";
        }
    }
    for (const ArestaInterna& a : g.arestas) {
        if (a.dado.alocado) {
            dot << "  \"R" << ordemDoRecurso(a.dado.recurso) << "\" -> \"T"
                << a.dado.idDaTarefa << "\" [label=\"alocado " << nomeDoModo(a.dado.modo)
                << "\"];\n";
        } else {
            dot << "  \"T" << a.dado.idDaTarefa << "\" -> \"R"
                << ordemDoRecurso(a.dado.recurso) << "\" [style=dashed,label=\"requisita "
                << nomeDoModo(a.dado.modo) << "\"];\n";
        }
    }
    dot << "}\n";
    return dot.str();
}

// ---------------------------------------------------------------------------
// Guarda (RAII)
// ---------------------------------------------------------------------------

GerenciadorDeTravas::Guarda::Guarda(GerenciadorDeTravas& g, std::uint64_t idDaTarefa,
                                    Recurso r, ModoDeTrava m)
    : gerenciador_(&g), idDaTarefa_(idDaTarefa), recurso_(r) {
    (void)m;  // o modo ja esta registrado na posse; a guarda so precisa liberar
}

GerenciadorDeTravas::Guarda::~Guarda() { liberar(); }

GerenciadorDeTravas::Guarda::Guarda(Guarda&& outro) noexcept
    : gerenciador_(outro.gerenciador_),
      idDaTarefa_(outro.idDaTarefa_),
      recurso_(outro.recurso_) {
    outro.gerenciador_ = nullptr;
}

GerenciadorDeTravas::Guarda& GerenciadorDeTravas::Guarda::operator=(Guarda&& outro) noexcept {
    if (this != &outro) {
        liberar();   // a trava que esta guarda detinha nao pode vazar
        gerenciador_ = outro.gerenciador_;
        idDaTarefa_ = outro.idDaTarefa_;
        recurso_ = outro.recurso_;
        outro.gerenciador_ = nullptr;
    }
    return *this;
}

void GerenciadorDeTravas::Guarda::liberar() {
    if (gerenciador_ == nullptr) return;
    GerenciadorDeTravas* g = gerenciador_;
    gerenciador_ = nullptr;   // antes de liberar: o destrutor nao repete
    g->liberar(idDaTarefa_, recurso_);
}

}  // namespace disco
