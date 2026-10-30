// ---------------------------------------------------------------------------
// src/nucleo/banqueiro.cpp  -  camada 0: o algoritmo do banqueiro
//
// A tabela P / T / M dos exercicios do slide 09, aplicada as quotas reais do
// programa: molduras do cache de setores, buffers de 1 MiB da varredura e
// descritores abertos ao mesmo tempo.
//
//      P ... a tarefa (o "processo" da coluna P dos exercicios)
//      T ... quanto ela TEM agora            -> LinhaDoBanqueiro::possui
//      M ... o MAXIMO que ela declarou       -> LinhaDoBanqueiro::totalMaximo
//      saldo ... o que ainda pode pedir      -> aindaPodePedir() = M - T
//
// A regra e a do slide: supoe-se o atendimento da requisicao e supoe-se que
// TODAS as tarefas nao bloqueadas, inclusive a pedinte, requisitem o maximo que
// ainda possam; se nessa situacao - a pior possivel - ainda existe uma ordem em
// que todas terminam, o estado e SEGURO e o recurso e entregue. Senao a tarefa
// espera, MESMO HAVENDO RECURSO DISPONIVEL. E esse o "carater conservativo"
// que os slides criticam, e o veredito guarda a explicacao para que a critica
// apareca na tela em vez de ficar implicita.
//
// A sequencia segura devolvida e a PROVA do veredito: e exatamente a ordem de
// termino que o exercicio pede que o aluno escreva.
// ---------------------------------------------------------------------------
#include "disco/nucleo/gerenciador_travas.hpp"

#include <algorithm>
#include <mutex>
#include <sstream>
#include <utility>
#include <vector>

namespace disco {

const char* nomeDoRecursoContavel(RecursoContavel r) {
    switch (r) {
        case RecursoContavel::MolduraDeCache:  return "moldura-de-cache";
        case RecursoContavel::BufferDeLeitura: return "buffer-de-leitura";
        case RecursoContavel::DescritorAberto: return "descritor-aberto";
        case RecursoContavel::Contagem:        return "?";
    }
    return "?";
}

namespace {

constexpr int kTipos = static_cast<int>(RecursoContavel::Contagem);

[[nodiscard]] std::string listaDeIds(const std::vector<std::uint64_t>& ids) {
    std::ostringstream s;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (i != 0) s << " -> ";
        s << ids[i];
    }
    return s.str();
}

[[nodiscard]] std::string vetorEmTexto(const int* v) {
    std::ostringstream s;
    s << "(";
    for (int i = 0; i < kTipos; ++i) {
        if (i != 0) s << ", ";
        s << v[i];
    }
    s << ")";
    return s.str();
}

}  // namespace

// ---------------------------------------------------------------------------

struct Banqueiro::Impl {
    mutable std::mutex mtx;
    int disponivel[kTipos]{};
    std::vector<LinhaDoBanqueiro> linhas;

    [[nodiscard]] LinhaDoBanqueiro* achar(std::uint64_t id) {
        const auto it = std::find_if(linhas.begin(), linhas.end(),
                                     [id](const LinhaDoBanqueiro& l) {
                                         return l.idDaTarefa == id;
                                     });
        return it == linhas.end() ? nullptr : &*it;
    }

    /// O algoritmo de seguranca. Devolve a sequencia segura como prova.
    [[nodiscard]] bool ehSeguro(const int* disp, const std::vector<LinhaDoBanqueiro>& tab,
                                std::vector<std::uint64_t>& sequencia) const {
        int trabalho[kTipos];
        for (int i = 0; i < kTipos; ++i) trabalho[i] = disp[i];

        std::vector<bool> concluida(tab.size(), false);
        std::size_t faltam = tab.size();
        sequencia.clear();

        bool avancou = true;
        while (avancou && faltam > 0) {
            avancou = false;
            for (std::size_t j = 0; j < tab.size(); ++j) {
                if (concluida[j]) continue;
                // A tarefa cabe no saldo se o MAXIMO que ela ainda pode pedir
                // for atendivel agora - a hipotese pessimista do slide.
                bool cabe = true;
                for (int i = 0; i < kTipos; ++i) {
                    const int falta = tab[j].totalMaximo[i] - tab[j].possui[i];
                    if (falta > trabalho[i]) cabe = false;
                }
                if (!cabe) continue;
                // Ela termina e DEVOLVE tudo o que tem (nao o maximo: o que tem).
                for (int i = 0; i < kTipos; ++i) trabalho[i] += tab[j].possui[i];
                concluida[j] = true;
                --faltam;
                sequencia.push_back(tab[j].idDaTarefa);
                avancou = true;
            }
        }
        if (faltam != 0) sequencia.clear();
        return faltam == 0;
    }

    [[nodiscard]] VereditoDoBanqueiro avaliar() const {
        VereditoDoBanqueiro v;
        v.estadoSeguro = ehSeguro(disponivel, linhas, v.sequenciaSegura);
        v.concedido = false;
        std::ostringstream m;
        m << "saldo disponivel " << vetorEmTexto(disponivel) << " com "
          << linhas.size() << " tarefa(s): ";
        if (v.estadoSeguro) {
            m << "estado SEGURO, sequencia segura " << listaDeIds(v.sequenciaSegura);
        } else {
            m << "estado NAO SEGURO: nao existe ordem em que todas as tarefas "
                 "consigam o maximo que declararam";
        }
        v.explicacao = m.str();
        return v;
    }
};

// ---------------------------------------------------------------------------

Banqueiro::Banqueiro(const int disponivelInicial[kTipos]) : d(std::make_unique<Impl>()) {
    for (int i = 0; i < kTipos; ++i) {
        d->disponivel[i] = disponivelInicial ? disponivelInicial[i] : 0;
    }
}

Banqueiro::~Banqueiro() = default;

void Banqueiro::registrarTarefa(std::uint64_t id, std::string nome,
                                const int totalMaximo[kTipos]) {
    std::lock_guard<std::mutex> trava(d->mtx);
    // "Todos os processos declaram o maximo de recursos que vao usar": sem essa
    // declaracao o banqueiro nao tem como existir, e e a primeira das criticas
    // que os slides fazem a ele (e dificil prever esse maximo).
    if (LinhaDoBanqueiro* ja = d->achar(id)) {
        ja->nomeDaTarefa = std::move(nome);
        for (int i = 0; i < kTipos; ++i) {
            ja->totalMaximo[i] = totalMaximo ? totalMaximo[i] : 0;
        }
        return;
    }
    LinhaDoBanqueiro l;
    l.idDaTarefa = id;
    l.nomeDaTarefa = std::move(nome);
    for (int i = 0; i < kTipos; ++i) {
        l.totalMaximo[i] = totalMaximo ? totalMaximo[i] : 0;
        l.possui[i] = 0;
    }
    d->linhas.push_back(std::move(l));
}

void Banqueiro::removerTarefa(std::uint64_t id) {
    std::lock_guard<std::mutex> trava(d->mtx);
    LinhaDoBanqueiro* l = d->achar(id);
    if (l == nullptr) return;
    // Destruicao de processo (slide 08): "retornar o controle dos recursos ao
    // SO". Sem isso, a quota sumiria do sistema junto com a tarefa.
    for (int i = 0; i < kTipos; ++i) d->disponivel[i] += l->possui[i];
    std::erase_if(d->linhas,
                  [id](const LinhaDoBanqueiro& x) { return x.idDaTarefa == id; });
}

VereditoDoBanqueiro Banqueiro::pedir(std::uint64_t id, RecursoContavel r, int quantidade) {
    std::lock_guard<std::mutex> trava(d->mtx);
    VereditoDoBanqueiro v;
    const int i = static_cast<int>(r);

    LinhaDoBanqueiro* l = d->achar(id);
    if (l == nullptr) {
        v.explicacao = "tarefa " + std::to_string(id) +
                       " nao registrada no banqueiro: o maximo nao foi declarado";
        return v;
    }
    if (quantidade <= 0) {
        v.explicacao = "pedido de quantidade nao positiva de " +
                       std::string(nomeDoRecursoContavel(r));
        return v;
    }
    if (quantidade > l->aindaPodePedir(r)) {
        std::ostringstream m;
        m << "pedido recusado: a tarefa " << id << " pediu " << quantidade << " de "
          << nomeDoRecursoContavel(r) << " mas ja tem " << l->possui[i]
          << " e declarou no maximo " << l->totalMaximo[i]
          << "; pedir acima do maximo declarado quebra a hipotese do banqueiro";
        v.explicacao = m.str();
        return v;
    }
    if (quantidade > d->disponivel[i]) {
        std::ostringstream m;
        m << "pedido nao atendido agora: " << quantidade << " de "
          << nomeDoRecursoContavel(r) << " pedidos, " << d->disponivel[i]
          << " disponiveis; a tarefa espera";
        v.explicacao = m.str();
        v.estadoSeguro = d->ehSeguro(d->disponivel, d->linhas, v.sequenciaSegura);
        return v;
    }

    // Supoe o atendimento e avalia o estado RESULTANTE.
    int tentativa[kTipos];
    for (int k = 0; k < kTipos; ++k) tentativa[k] = d->disponivel[k];
    tentativa[i] -= quantidade;
    std::vector<LinhaDoBanqueiro> tabela = d->linhas;
    for (LinhaDoBanqueiro& x : tabela) {
        if (x.idDaTarefa == id) x.possui[i] += quantidade;
    }

    v.estadoSeguro = d->ehSeguro(tentativa, tabela, v.sequenciaSegura);
    std::ostringstream m;
    if (v.estadoSeguro) {
        d->disponivel[i] -= quantidade;
        l->possui[i] += quantidade;
        v.concedido = true;
        m << "concedido: " << quantidade << " de " << nomeDoRecursoContavel(r)
          << " para a tarefa " << id << "; saldo " << vetorEmTexto(d->disponivel)
          << "; o estado resultante e SEGURO, com a sequencia segura "
          << listaDeIds(v.sequenciaSegura);
    } else {
        v.concedido = false;
        m << "recusado: conceder " << quantidade << " de " << nomeDoRecursoContavel(r)
          << " para a tarefa " << id << " deixaria o saldo em "
          << vetorEmTexto(tentativa)
          << " e o estado NAO seria SEGURO (nao ha ordem em que todas as tarefas "
             "alcancem o maximo declarado). O recurso existe e esta livre: a recusa "
             "e o carater conservativo do banqueiro, apontado nos slides";
    }
    v.explicacao = m.str();
    return v;
}

void Banqueiro::devolver(std::uint64_t id, RecursoContavel r, int quantidade) {
    std::lock_guard<std::mutex> trava(d->mtx);
    LinhaDoBanqueiro* l = d->achar(id);
    if (l == nullptr || quantidade <= 0) return;
    const int i = static_cast<int>(r);
    const int devolvido = std::min(quantidade, l->possui[i]);
    l->possui[i] -= devolvido;
    d->disponivel[i] += devolvido;
}

std::vector<LinhaDoBanqueiro> Banqueiro::tabela() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    return d->linhas;
}

std::vector<int> Banqueiro::disponivel() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    return {d->disponivel, d->disponivel + kTipos};
}

VereditoDoBanqueiro Banqueiro::avaliarEstado() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    return d->avaliar();
}

}  // namespace disco
