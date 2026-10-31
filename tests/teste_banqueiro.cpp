// ---------------------------------------------------------------------------
// tests/teste_banqueiro.cpp  -  o algoritmo do banqueiro (slide 09)
//
// O exercicio do slide tem 1 recurso de 10 unidades e 3 processos, nas colunas
// P (processo), T (tem) e M (maximo), com o saldo. Este arquivo reproduz esse
// exercicio sobre o tipo `MolduraDeCache` e confere nao apenas o veredito mas
// tambem a PROVA que o veredito carrega: a sequencia segura. A sequencia e
// reconferida AQUI, por simulacao independente, para que o teste nao acredite
// na palavra do codigo sob teste.
//
// Nenhum caso aqui bloqueia: o banqueiro nao tem espera, ele responde na hora.
// Mesmo assim o arquivo tem cao de guarda, pela mesma razao do teste de
// tarefas: um teste nunca pode ficar pendurado no ctest.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "disco/nucleo/gerenciador_travas.hpp"
#include "prova.hpp"

namespace {

using disco::Banqueiro;
using disco::LinhaDoBanqueiro;
using disco::RecursoContavel;
using disco::VereditoDoBanqueiro;

constexpr int kTipos = static_cast<int>(RecursoContavel::Contagem);
constexpr RecursoContavel kMoldura = RecursoContavel::MolduraDeCache;
constexpr RecursoContavel kBuffer  = RecursoContavel::BufferDeLeitura;
constexpr RecursoContavel kDescritor = RecursoContavel::DescritorAberto;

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
                             "FALHOU  teste_banqueiro travou: passou de %d segundos\n",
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

/// Monta o vetor de quota de um unico tipo, zerando os demais.
[[nodiscard]] std::vector<int> soMoldura(int quantas) {
    std::vector<int> v(static_cast<std::size_t>(kTipos), 0);
    v[static_cast<std::size_t>(kMoldura)] = quantas;
    return v;
}

[[nodiscard]] const LinhaDoBanqueiro* linhaDe(const std::vector<LinhaDoBanqueiro>& tab,
                                              std::uint64_t id) {
    const auto it = std::find_if(tab.begin(), tab.end(), [id](const LinhaDoBanqueiro& l) {
        return l.idDaTarefa == id;
    });
    return it == tab.end() ? nullptr : &*it;
}

/// A CONFERENCIA INDEPENDENTE da sequencia segura. Nao chama o codigo sob
/// teste: refaz a simulacao do slide a partir da tabela devolvida por
/// `tabela()` e do saldo devolvido por `disponivel()`. Para cada tarefa, na
/// ordem da sequencia, exige que o maximo que ela ainda pode pedir caiba no
/// saldo do momento; depois soma de volta o que ela possui.
[[nodiscard]] bool sequenciaRealmenteSegura(const std::vector<LinhaDoBanqueiro>& tab,
                                            const std::vector<int>& saldoInicial,
                                            const std::vector<std::uint64_t>& seq) {
    if (seq.size() != tab.size()) return false;
    std::vector<int> trabalho = saldoInicial;
    std::vector<std::uint64_t> vistas;
    for (const std::uint64_t id : seq) {
        if (std::find(vistas.begin(), vistas.end(), id) != vistas.end()) return false;
        vistas.push_back(id);
        const LinhaDoBanqueiro* l = linhaDe(tab, id);
        if (l == nullptr) return false;
        for (int i = 0; i < kTipos; ++i) {
            const int falta = l->totalMaximo[i] - l->possui[i];
            if (falta > trabalho[static_cast<std::size_t>(i)]) return false;
        }
        for (int i = 0; i < kTipos; ++i) {
            trabalho[static_cast<std::size_t>(i)] += l->possui[i];
        }
    }
    return true;
}

[[nodiscard]] bool explicacaoDizNaoSeguro(const std::string& explicacao) {
    return explicacao.find("NAO SEGURO") != std::string::npos;
}

/// O estado classico do exercicio: 10 molduras, tres tarefas que ja receberam
/// 4, 2 e 2, com maximos 8, 4 e 6. Saldo disponivel = 2.
[[nodiscard]] std::unique_ptr<Banqueiro> montarExemploClassico() {
    const std::vector<int> inicial = soMoldura(10);
    auto b = std::make_unique<Banqueiro>(inicial.data());

    const std::vector<int> max1 = soMoldura(8);
    const std::vector<int> max2 = soMoldura(4);
    const std::vector<int> max3 = soMoldura(6);
    b->registrarTarefa(1, "varredura A", max1.data());
    b->registrarTarefa(2, "varredura B", max2.data());
    b->registrarTarefa(3, "varredura C", max3.data());

    (void)b->pedir(1, kMoldura, 4);
    (void)b->pedir(2, kMoldura, 2);
    (void)b->pedir(3, kMoldura, 2);
    return b;
}

}  // namespace

int main() {
    CaoDeGuarda cao(60);

    PROVA("nomeDoRecursoContavel da um nome a cada tipo de quota") {
        CONFERE_IGUAL(std::string(disco::nomeDoRecursoContavel(kMoldura)),
                      std::string("moldura-de-cache"));
        CONFERE_IGUAL(std::string(disco::nomeDoRecursoContavel(kBuffer)),
                      std::string("buffer-de-leitura"));
        CONFERE_IGUAL(std::string(disco::nomeDoRecursoContavel(kDescritor)),
                      std::string("descritor-aberto"));
        // Os tres nomes sao distintos, senao a tabela na tela confundiria colunas.
        CONFERE(std::string(disco::nomeDoRecursoContavel(kMoldura)) !=
                std::string(disco::nomeDoRecursoContavel(kBuffer)));
        CONFERE(std::string(disco::nomeDoRecursoContavel(kBuffer)) !=
                std::string(disco::nomeDoRecursoContavel(kDescritor)));
    }

    PROVA("o banqueiro nasce com o disponivel declarado e sem tarefas") {
        const std::vector<int> inicial = soMoldura(10);
        Banqueiro b(inicial.data());
        CONFERE_IGUAL(b.disponivel().size(), std::size_t{kTipos});
        CONFERE_IGUAL(b.disponivel()[static_cast<std::size_t>(kMoldura)], 10);
        CONFERE_IGUAL(b.disponivel()[static_cast<std::size_t>(kBuffer)], 0);
        CONFERE_IGUAL(b.tabela().size(), std::size_t{0});
        // Sem tarefa nenhuma o estado e trivialmente seguro.
        CONFERE(b.avaliarEstado().estadoSeguro);
    }

    PROVA("registrarTarefa cria a linha com T zerado e M igual ao declarado") {
        const std::vector<int> inicial = soMoldura(10);
        Banqueiro b(inicial.data());
        const std::vector<int> maximo = soMoldura(8);
        b.registrarTarefa(7, "varredura", maximo.data());

        const auto tab = b.tabela();
        CONFERE_IGUAL(tab.size(), std::size_t{1});
        const LinhaDoBanqueiro* l = linhaDe(tab, 7);
        CONFERE(l != nullptr);
        if (l != nullptr) {
            CONFERE_IGUAL(l->nomeDaTarefa, std::string("varredura"));
            CONFERE_IGUAL(l->possui[static_cast<int>(kMoldura)], 0);
            CONFERE_IGUAL(l->totalMaximo[static_cast<int>(kMoldura)], 8);
            CONFERE_IGUAL(l->aindaPodePedir(kMoldura), 8);
        }
        // Registrar o mesmo id de novo atualiza em vez de duplicar a linha.
        const std::vector<int> outro = soMoldura(5);
        b.registrarTarefa(7, "varredura renomeada", outro.data());
        const auto tab2 = b.tabela();
        CONFERE_IGUAL(tab2.size(), std::size_t{1});
        CONFERE_IGUAL(tab2[0].nomeDaTarefa, std::string("varredura renomeada"));
        CONFERE_IGUAL(tab2[0].totalMaximo[static_cast<int>(kMoldura)], 5);
    }

    PROVA("pedir de tarefa nao registrada e recusado com explicacao") {
        const std::vector<int> inicial = soMoldura(10);
        Banqueiro b(inicial.data());
        const VereditoDoBanqueiro v = b.pedir(99, kMoldura, 1);
        CONFERE(!v.concedido);
        CONFERE(!v.explicacao.empty());
        CONFERE_IGUAL(b.disponivel()[static_cast<std::size_t>(kMoldura)], 10);
    }

    PROVA("o exemplo classico monta a tabela P/T/M com o saldo certo") {
        const auto b = montarExemploClassico();
        const auto tab = b->tabela();
        CONFERE_IGUAL(tab.size(), std::size_t{3});

        const int tem[3]    = {4, 2, 2};
        const int maximo[3] = {8, 4, 6};
        for (std::uint64_t id = 1; id <= 3; ++id) {
            const LinhaDoBanqueiro* l = linhaDe(tab, id);
            CONFERE(l != nullptr);
            if (l == nullptr) continue;
            const std::size_t k = static_cast<std::size_t>(id - 1);
            CONFERE_IGUAL(l->possui[static_cast<int>(kMoldura)], tem[k]);
            CONFERE_IGUAL(l->totalMaximo[static_cast<int>(kMoldura)], maximo[k]);
            // M dos slides: o saldo que ainda pode ser pedido.
            CONFERE_IGUAL(l->aindaPodePedir(kMoldura), maximo[k] - tem[k]);
            // Os tipos que a tarefa nao usa ficam em zero nas tres colunas.
            CONFERE_IGUAL(l->possui[static_cast<int>(kBuffer)], 0);
            CONFERE_IGUAL(l->totalMaximo[static_cast<int>(kBuffer)], 0);
            CONFERE_IGUAL(l->aindaPodePedir(kBuffer), 0);
        }
        // 10 - (4 + 2 + 2) = 2
        CONFERE_IGUAL(b->disponivel()[static_cast<std::size_t>(kMoldura)], 2);
    }

    PROVA("o estado seguro e concedido e a sequencia devolvida e de fato segura") {
        const std::vector<int> inicial = soMoldura(10);
        Banqueiro b(inicial.data());
        const std::vector<int> max1 = soMoldura(8);
        const std::vector<int> max2 = soMoldura(4);
        const std::vector<int> max3 = soMoldura(6);
        b.registrarTarefa(1, "A", max1.data());
        b.registrarTarefa(2, "B", max2.data());
        b.registrarTarefa(3, "C", max3.data());

        // Cada concessao vem com a prova: a sequencia segura. O teste a
        // reconfere por simulacao propria sobre o estado RESULTANTE.
        const struct { std::uint64_t id; int quanto; } passos[3] = {{1, 4}, {2, 2}, {3, 2}};
        for (const auto& p : passos) {
            const VereditoDoBanqueiro v = b.pedir(p.id, kMoldura, p.quanto);
            CONFERE(v.concedido);
            CONFERE(v.estadoSeguro);
            CONFERE(!v.explicacao.empty());
            CONFERE_IGUAL(v.sequenciaSegura.size(), std::size_t{3});
            CONFERE(sequenciaRealmenteSegura(b.tabela(), b.disponivel(),
                                             v.sequenciaSegura));
        }

        // E a avaliacao do estado parado tambem traz uma sequencia segura, que
        // e exatamente a ordem de termino que o exercicio pede.
        const VereditoDoBanqueiro estado = b.avaliarEstado();
        CONFERE(estado.estadoSeguro);
        CONFERE(!estado.concedido);   // avaliar nao concede nada
        CONFERE(sequenciaRealmenteSegura(b.tabela(), b.disponivel(), estado.sequenciaSegura));
        // No exercicio classico so a tarefa 2 (saldo 2) cabe no saldo 2: ela
        // tem de vir primeiro em qualquer sequencia segura.
        CONFERE(!estado.sequenciaSegura.empty());
        if (!estado.sequenciaSegura.empty()) {
            CONFERE_IGUAL(estado.sequenciaSegura.front(), std::uint64_t{2});
        }
    }

    PROVA("o pedido que levaria a estado nao seguro e recusado com explicacao") {
        const auto b = montarExemploClassico();
        CONFERE_IGUAL(b->disponivel()[static_cast<std::size_t>(kMoldura)], 2);

        // Conceder 2 a tarefa 1 zeraria o saldo com todas as tres ainda
        // precisando pedir mais: nao sobra ordem em que todas terminem.
        const VereditoDoBanqueiro v = b->pedir(1, kMoldura, 2);
        CONFERE(!v.concedido);
        CONFERE(!v.estadoSeguro);
        CONFERE(!v.explicacao.empty());
        CONFERE(v.sequenciaSegura.empty());
        // A recusa nao pode ter mexido em nada: o recurso continua livre - e
        // esse o carater conservativo que os slides criticam.
        CONFERE_IGUAL(b->disponivel()[static_cast<std::size_t>(kMoldura)], 2);
        const LinhaDoBanqueiro* l = linhaDe(b->tabela(), 1);
        CONFERE(l != nullptr);
        if (l != nullptr) CONFERE_IGUAL(l->possui[static_cast<int>(kMoldura)], 4);
        // E o estado em que ficamos continua seguro.
        CONFERE(b->avaliarEstado().estadoSeguro);
    }

    PROVA("devolver reabre a concessao: o mesmo pedido recusado passa depois") {
        const auto b = montarExemploClassico();
        CONFERE(!b->pedir(1, kMoldura, 2).concedido);

        // A tarefa 3 devolve as duas molduras que tinha.
        b->devolver(3, kMoldura, 2);
        CONFERE_IGUAL(b->disponivel()[static_cast<std::size_t>(kMoldura)], 4);
        const LinhaDoBanqueiro* l3 = linhaDe(b->tabela(), 3);
        CONFERE(l3 != nullptr);
        if (l3 != nullptr) {
            CONFERE_IGUAL(l3->possui[static_cast<int>(kMoldura)], 0);
            CONFERE_IGUAL(l3->aindaPodePedir(kMoldura), 6);
        }

        const VereditoDoBanqueiro v = b->pedir(1, kMoldura, 2);
        CONFERE(v.concedido);
        CONFERE(v.estadoSeguro);
        CONFERE(sequenciaRealmenteSegura(b->tabela(), b->disponivel(), v.sequenciaSegura));
        CONFERE_IGUAL(b->disponivel()[static_cast<std::size_t>(kMoldura)], 2);
    }

    PROVA("devolver nunca devolve mais do que a tarefa possui") {
        const auto b = montarExemploClassico();
        b->devolver(2, kMoldura, 50);     // tem 2, pediu devolver 50
        CONFERE_IGUAL(b->disponivel()[static_cast<std::size_t>(kMoldura)], 4);
        const LinhaDoBanqueiro* l = linhaDe(b->tabela(), 2);
        CONFERE(l != nullptr);
        if (l != nullptr) CONFERE_IGUAL(l->possui[static_cast<int>(kMoldura)], 0);

        // Devolver de tarefa inexistente, ou quantidade nao positiva, nao mexe
        // no saldo.
        b->devolver(404, kMoldura, 1);
        b->devolver(2, kMoldura, 0);
        b->devolver(2, kMoldura, -3);
        CONFERE_IGUAL(b->disponivel()[static_cast<std::size_t>(kMoldura)], 4);
    }

    PROVA("pedir acima do totalMaximo declarado e erro, nao espera") {
        const auto b = montarExemploClassico();
        // A tarefa 2 tem 2 e declarou no maximo 4: pedir 3 passa do maximo.
        const VereditoDoBanqueiro v = b->pedir(2, kMoldura, 3);
        CONFERE(!v.concedido);
        CONFERE(!v.explicacao.empty());
        CONFERE(v.explicacao.find("maximo") != std::string::npos);
        CONFERE_IGUAL(b->disponivel()[static_cast<std::size_t>(kMoldura)], 2);

        // Pedir exatamente o saldo declarado (4 - 2 = 2) e legitimo, e neste
        // estado tambem e seguro: a tarefa 2 passa a nao precisar de mais nada.
        const VereditoDoBanqueiro w = b->pedir(2, kMoldura, 2);
        CONFERE(w.concedido);
        CONFERE(w.estadoSeguro);
        CONFERE(sequenciaRealmenteSegura(b->tabela(), b->disponivel(), w.sequenciaSegura));
        CONFERE_IGUAL(b->disponivel()[static_cast<std::size_t>(kMoldura)], 0);

        // Quantidade nao positiva tambem e erro de uso.
        const VereditoDoBanqueiro z = b->pedir(2, kMoldura, 0);
        CONFERE(!z.concedido);
        CONFERE(!z.explicacao.empty());
        const VereditoDoBanqueiro n = b->pedir(2, kMoldura, -1);
        CONFERE(!n.concedido);
        CONFERE(!n.explicacao.empty());
    }

    PROVA("o pedido maior que o disponivel nao e atendido e a tarefa espera") {
        const std::vector<int> inicial = soMoldura(3);
        Banqueiro b(inicial.data());
        const std::vector<int> maximo = soMoldura(10);
        b.registrarTarefa(1, "A", maximo.data());

        // Declarou 10, ha 3: pedir 5 nao cabe no saldo, mas nao passa do maximo.
        const VereditoDoBanqueiro v = b.pedir(1, kMoldura, 5);
        CONFERE(!v.concedido);
        CONFERE(!v.explicacao.empty());
        CONFERE(v.explicacao.find("espera") != std::string::npos);
        CONFERE_IGUAL(b.disponivel()[static_cast<std::size_t>(kMoldura)], 3);
    }

    PROVA("avaliarEstado nao altera o saldo nem a tabela") {
        const auto b = montarExemploClassico();
        const auto saldoAntes = b->disponivel();
        const auto tabelaAntes = b->tabela();

        for (int i = 0; i < 3; ++i) {
            const VereditoDoBanqueiro v = b->avaliarEstado();
            CONFERE(!v.concedido);
            CONFERE(v.estadoSeguro);
            CONFERE(!v.explicacao.empty());
        }

        const auto saldoDepois = b->disponivel();
        const auto tabelaDepois = b->tabela();
        CONFERE_IGUAL(saldoDepois.size(), saldoAntes.size());
        for (std::size_t i = 0; i < saldoAntes.size(); ++i) {
            CONFERE_IGUAL(saldoDepois[i], saldoAntes[i]);
        }
        CONFERE_IGUAL(tabelaDepois.size(), tabelaAntes.size());
        for (std::size_t i = 0; i < tabelaAntes.size(); ++i) {
            CONFERE_IGUAL(tabelaDepois[i].idDaTarefa, tabelaAntes[i].idDaTarefa);
            for (int k = 0; k < kTipos; ++k) {
                CONFERE_IGUAL(tabelaDepois[i].possui[k], tabelaAntes[i].possui[k]);
                CONFERE_IGUAL(tabelaDepois[i].totalMaximo[k], tabelaAntes[i].totalMaximo[k]);
            }
        }
    }

    PROVA("avaliarEstado reconhece um estado nao seguro e diz por que") {
        // Estado nao seguro montado a mao, sem passar pelo banqueiro: ele so
        // recusa pedidos, mas um estado ruim pode chegar de outro jeito (por
        // exemplo, uma tarefa que declara menos do que precisa depois).
        const std::vector<int> inicial = soMoldura(2);
        Banqueiro b(inicial.data());
        const std::vector<int> max1 = soMoldura(1);
        const std::vector<int> max2 = soMoldura(1);
        b.registrarTarefa(1, "A", max1.data());
        b.registrarTarefa(2, "B", max2.data());
        CONFERE(b.pedir(1, kMoldura, 1).concedido);
        CONFERE(b.pedir(2, kMoldura, 1).concedido);
        // Agora o saldo e zero, mas ninguem precisa de mais nada: SEGURO.
        CONFERE(b.avaliarEstado().estadoSeguro);

        // Subir o maximo das duas sem lhes dar recurso cria o estado nao seguro.
        const std::vector<int> max3 = soMoldura(3);
        b.registrarTarefa(1, "A", max3.data());
        b.registrarTarefa(2, "B", max3.data());
        const VereditoDoBanqueiro v = b.avaliarEstado();
        CONFERE(!v.estadoSeguro);
        CONFERE(v.sequenciaSegura.empty());
        CONFERE(!v.explicacao.empty());
        CONFERE(v.explicacao.find("NAO SEGURO") != std::string::npos);
    }

    PROVA("a tarefa que termina devolve o que TEM, nao o maximo que declarou") {
        // A distincao e o coracao do algoritmo de seguranca. Quando uma tarefa
        // cabe no saldo, supoe-se que ela termina e devolve ao sistema o que
        // ELA POSSUI - nao o maximo que declarou, que ela nunca chegou a ter.
        // Confundir os dois torna o banqueiro otimista e faz um estado nao
        // seguro passar por seguro.
        const std::vector<int> inicial = soMoldura(6);
        Banqueiro b(inicial.data());
        const std::vector<int> pequeno1 = soMoldura(2);
        const std::vector<int> pequeno2 = soMoldura(1);
        b.registrarTarefa(1, "A", pequeno1.data());
        b.registrarTarefa(2, "B", pequeno2.data());
        CONFERE(b.pedir(1, kMoldura, 2).concedido);
        CONFERE(b.pedir(2, kMoldura, 1).concedido);
        CONFERE_IGUAL(b.disponivel()[static_cast<std::size_t>(kMoldura)], 3);

        // As duas sobem o maximo declarado sem receber recurso novo: a tarefa 1
        // passa a precisar de 3 (tem 2, declarou 5) e a tarefa 2 de 8 (tem 1,
        // declarou 9). O saldo e 3.
        const std::vector<int> grande1 = soMoldura(5);
        const std::vector<int> grande2 = soMoldura(9);
        b.registrarTarefa(1, "A", grande1.data());
        b.registrarTarefa(2, "B", grande2.data());

        const VereditoDoBanqueiro v = b.avaliarEstado();
        // A tarefa 1 cabe no saldo (falta 3, saldo 3) e termina. Ao terminar
        // devolve os 2 que TEM, deixando o saldo em 5 - e nao em 8, que e o que
        // daria se ela devolvesse o maximo de 5 que declarou. Com 5 a tarefa 2,
        // que ainda precisa de 8, nao termina: o estado e NAO SEGURO.
        CONFERE(!v.estadoSeguro);
        CONFERE(v.sequenciaSegura.empty());
        CONFERE(explicacaoDizNaoSeguro(v.explicacao));
    }

    PROVA("removerTarefa devolve ao disponivel tudo o que a tarefa possuia") {
        const auto b = montarExemploClassico();
        CONFERE_IGUAL(b->disponivel()[static_cast<std::size_t>(kMoldura)], 2);

        b->removerTarefa(1);            // possuia 4
        CONFERE_IGUAL(b->tabela().size(), std::size_t{2});
        CONFERE(linhaDe(b->tabela(), 1) == nullptr);
        CONFERE_IGUAL(b->disponivel()[static_cast<std::size_t>(kMoldura)], 6);

        b->removerTarefa(2);            // possuia 2
        b->removerTarefa(3);            // possuia 2
        CONFERE_IGUAL(b->tabela().size(), std::size_t{0});
        // Todas as 10 molduras voltaram ao sistema: nenhuma quota vazou junto
        // com a tarefa destruida.
        CONFERE_IGUAL(b->disponivel()[static_cast<std::size_t>(kMoldura)], 10);

        // Remover quem nao existe nao mexe em nada.
        b->removerTarefa(1);
        CONFERE_IGUAL(b->disponivel()[static_cast<std::size_t>(kMoldura)], 10);
    }

    PROVA("o banqueiro trata os tres tipos de quota ao mesmo tempo") {
        // Exercicio do slide estendido a tres tipos: o vetor de disponivel e o
        // de maximo passam a ser vetores, e a seguranca e conferida em todos os
        // tipos ao mesmo tempo.
        const int inicial[kTipos] = {10, 5, 3};
        Banqueiro b(inicial);
        const int max1[kTipos] = {7, 5, 3};
        const int max2[kTipos] = {4, 2, 2};
        b.registrarTarefa(1, "A", max1);
        b.registrarTarefa(2, "B", max2);

        CONFERE(b.pedir(1, kMoldura, 3).concedido);
        CONFERE(b.pedir(1, kBuffer, 2).concedido);
        CONFERE(b.pedir(2, kDescritor, 1).concedido);

        const auto saldo = b.disponivel();
        CONFERE_IGUAL(saldo[static_cast<std::size_t>(kMoldura)], 7);
        CONFERE_IGUAL(saldo[static_cast<std::size_t>(kBuffer)], 3);
        CONFERE_IGUAL(saldo[static_cast<std::size_t>(kDescritor)], 2);

        const VereditoDoBanqueiro v = b.avaliarEstado();
        CONFERE(v.estadoSeguro);
        CONFERE(sequenciaRealmenteSegura(b.tabela(), b.disponivel(), v.sequenciaSegura));

        // Agora um pedido que estoura a seguranca num tipo so: os descritores.
        // Dar os 2 restantes a tarefa 1 (max 3, tem 0) deixa a tarefa 2
        // precisando de 1 descritor sem nenhum sobrando, e a tarefa 1 ainda
        // precisando de 1: ninguem termina.
        const VereditoDoBanqueiro w = b.pedir(1, kDescritor, 2);
        CONFERE(!w.concedido);
        CONFERE(!w.estadoSeguro);
        CONFERE(!w.explicacao.empty());
        CONFERE_IGUAL(b.disponivel()[static_cast<std::size_t>(kDescritor)], 2);
    }

    PROVA("conceder tudo ate o maximo faz a tarefa terminar e liberar o saldo") {
        // O ciclo completo: pedir ate o maximo, devolver tudo, e o saldo volta
        // ao valor inicial. Prova que nao ha vazamento de contagem.
        const std::vector<int> inicial = soMoldura(6);
        Banqueiro b(inicial.data());
        const std::vector<int> maximo = soMoldura(6);
        b.registrarTarefa(1, "A", maximo.data());

        for (int i = 0; i < 6; ++i) {
            const VereditoDoBanqueiro v = b.pedir(1, kMoldura, 1);
            CONFERE(v.concedido);
            CONFERE_IGUAL(b.disponivel()[static_cast<std::size_t>(kMoldura)], 5 - i);
        }
        const LinhaDoBanqueiro* l = linhaDe(b.tabela(), 1);
        CONFERE(l != nullptr);
        if (l != nullptr) {
            CONFERE_IGUAL(l->possui[static_cast<int>(kMoldura)], 6);
            CONFERE_IGUAL(l->aindaPodePedir(kMoldura), 0);
        }
        // Chegou ao maximo: qualquer pedido a mais e erro.
        CONFERE(!b.pedir(1, kMoldura, 1).concedido);

        b.devolver(1, kMoldura, 6);
        CONFERE_IGUAL(b.disponivel()[static_cast<std::size_t>(kMoldura)], 6);
    }

    return prova::resultado();
}
