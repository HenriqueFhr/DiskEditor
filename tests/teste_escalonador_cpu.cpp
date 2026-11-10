// ---------------------------------------------------------------------------
// tests/teste_escalonador_cpu.cpp  -  escalonamento de processos (slide 10)
//
// Cada politica e conferida contra a conta feita A MAO, que vai no comentario
// de cada caso, no formato dos exercicios de prova: a linha de tempo (Gantt)
// e a tabela turnaround / espera / resposta. O simulador e deterministico, de
// modo que nao ha thread, relogio nem sleep aqui: o mesmo caso da sempre o
// mesmo resultado.
//
// A carga "exemplo" (cargaDeDemonstracao), usada na maior parte dos casos:
//
//     processo  chegada  rajada  prioridade  fila
//     P1        0        8       3           2 (lote)
//     P2        1        4       1           1 (interativo)
//     P3        2        9       2           2 (lote)
//     P4        3        5       4           1 (interativo)
//     P5        4        2       0           0 (sistema)
//
// Prioridade: menor numero = maior prioridade.
// ---------------------------------------------------------------------------
#include <cmath>
#include <string>
#include <vector>

#include "disco/nucleo/escalonador_cpu.hpp"
#include "prova.hpp"

using namespace disco;

namespace {

ResultadoDeEscalonamento rodar(const std::vector<ProcessoDeCpu>& carga, PoliticaDeCpu p,
                               std::uint32_t quantum = 4) {
    ConfigDoEscalonadorDeCpu cfg;
    cfg.politica = p;
    cfg.quantum = quantum;
    return escalonarCpu(carga, cfg);
}

bool perto(double a, double b) { return std::fabs(a - b) < 1e-9; }

/// Turnaround, espera e resposta de cada processo, em ordem da carga.
struct Esperado {
    std::uint32_t turnaround, espera, resposta;
};

bool confere(const ResultadoDeEscalonamento& r, const std::vector<Esperado>& e) {
    if (r.processos.size() != e.size()) return false;
    for (std::size_t i = 0; i < e.size(); ++i) {
        const auto& m = r.processos[i];
        if (m.turnaround != e[i].turnaround || m.espera != e[i].espera ||
            m.resposta != e[i].resposta) {
            std::fprintf(stderr, "        %s: turnaround %u espera %u resposta %u\n",
                         m.nome.c_str(), m.turnaround, m.espera, m.resposta);
            return false;
        }
    }
    return true;
}

std::size_t contar(const ResultadoDeEscalonamento& r, TransicaoDaTarefa t) {
    std::size_t n = 0;
    for (const auto& ev : r.eventos) n += ev.transicao == t ? 1u : 0u;
    return n;
}

}  // namespace

int main() {
    const auto exemplo = cargaDeDemonstracao("exemplo");

    // ----------------------------------------------------------------------
    PROVA("FIFO: ordem de chegada, sem preempcao") {
        // |P1      |P2  |P3       |P4   |P5|
        // 0        8    12        21    26 28
        // turnaround: P1 8-0=8, P2 12-1=11, P3 21-2=19, P4 26-3=23, P5 28-4=24
        //             soma 85, media 17,0
        // espera (= turnaround - rajada): 0, 7, 10, 18, 22; soma 57, media 11,4
        // resposta = espera (rajada unica, nao preemptivo)
        const auto r = rodar(exemplo, PoliticaDeCpu::Fifo);
        CONFERE_IGUAL(r.ordemDeExecucao(), std::string("P1 P2 P3 P4 P5"));
        CONFERE(confere(r, {{8, 0, 0}, {11, 7, 7}, {19, 10, 10}, {23, 18, 18}, {24, 22, 22}}));
        CONFERE(perto(r.turnaroundMedio, 17.0));
        CONFERE(perto(r.esperaMedia, 11.4));
        CONFERE_IGUAL(r.trocasDeContexto, 4u);
        CONFERE_IGUAL(r.preempcoes, 0u);
        CONFERE_IGUAL(r.fim, 28u);
        CONFERE(perto(r.utilizacao(), 1.0));
        CONFERE(perto(r.throughput(), 5.0 / 28.0));
    }

    PROVA("SJF nao preemptivo: a menor rajada da fila, quando a CPU vaga") {
        // t=0 so P1 esta pronto: roda ate 8, sem ser interrompido.
        // t=8 fila {P2:4, P3:9, P4:5, P5:2} -> P5, depois P2, P4, P3.
        // |P1      |P5|P2  |P4   |P3       |
        // 0        8  10   14    19        28
        // turnaround: P1 8, P2 13, P3 26, P4 16, P5 6   -> 69, media 13,8
        // espera:     P1 0, P2 9,  P3 17, P4 11, P5 4   -> 41, media 8,2
        const auto r = rodar(exemplo, PoliticaDeCpu::Sjf);
        CONFERE_IGUAL(r.ordemDeExecucao(), std::string("P1 P5 P2 P4 P3"));
        CONFERE(confere(r, {{8, 0, 0}, {13, 9, 9}, {26, 17, 17}, {16, 11, 11}, {6, 4, 4}}));
        CONFERE(perto(r.turnaroundMedio, 13.8));
        CONFERE(perto(r.esperaMedia, 8.2));
        CONFERE_IGUAL(r.preempcoes, 0u);
    }

    PROVA("SRTF: a chegada de rajada menor que o RESTANTE toma a CPU") {
        // t=0 P1(8). t=1 chega P2(4) < restante de P1 (7): PREEMPCAO.
        // t=2 P3(9) e t=3 P4(5) nao superam o restante de P2 (2, depois 1).
        // t=4 P5(2) > restante de P2 (1): nao preempta.
        // t=5 P2 termina; fila {P1:7, P3:9, P4:5, P5:2} -> P5, P4, P1, P3.
        // |P1|P2  |P5|P4   |P1     |P3       |
        // 0  1    5  7     12      19        28
        // turnaround: P1 19, P2 4, P3 26, P4 9, P5 3  -> 61, media 12,2
        // espera:     P1 11, P2 0, P3 17, P4 4, P5 1  -> 33, media 6,6
        // resposta:   P1 0,  P2 0, P3 17, P4 4, P5 1  -> 22, media 4,4
        const auto r = rodar(exemplo, PoliticaDeCpu::Srtf);
        CONFERE_IGUAL(r.ordemDeExecucao(), std::string("P1 P2 P5 P4 P1 P3"));
        CONFERE(confere(r, {{19, 11, 0}, {4, 0, 0}, {26, 17, 17}, {9, 4, 4}, {3, 1, 1}}));
        CONFERE(perto(r.turnaroundMedio, 12.2));
        CONFERE(perto(r.esperaMedia, 6.6));
        CONFERE(perto(r.respostaMedia, 4.4));
        CONFERE_IGUAL(r.preempcoes, 1u);
        CONFERE_IGUAL(r.processos[0].preempcoes, 1u);
        CONFERE_IGUAL(r.trocasDeContexto, 5u);
        // a preempcao e registrada como timerunout (execucao -> pronta) em t=1
        bool achou = false;
        for (const auto& ev : r.eventos) {
            if (ev.transicao == TransicaoDaTarefa::TimeRunOut && ev.processo == 0 &&
                ev.instante == 1 && ev.de == EstadoDaTarefa::Execucao &&
                ev.para == EstadoDaTarefa::Pronta) {
                achou = true;
            }
        }
        CONFERE(achou);
    }

    PROVA("SRTF: restante IGUAL a rajada que chega nao preempta (desigualdade estrita)") {
        // A(4) em 0; B(2) chega em 2, quando A ainda tem 2: empate, A continua.
        // |A   |B |
        // 0    4  6
        const std::vector<ProcessoDeCpu> c{{"A", 0, {4}, 0, 0}, {"B", 2, {2}, 0, 0}};
        const auto r = rodar(c, PoliticaDeCpu::Srtf);
        CONFERE_IGUAL(r.ordemDeExecucao(), std::string("A B"));
        CONFERE_IGUAL(r.preempcoes, 0u);
        CONFERE(confere(r, {{4, 0, 0}, {4, 2, 2}}));
    }

    PROVA("circular, quantum 4") {
        // t=0 P1 roda 0-4. Chegam P2(1), P3(2), P4(3) e, em t=4, P5.
        // Em t=4: fila = P2 P3 P4 + P5 (chegou agora) + P1 (quantum esgotado).
        // P2 4-8 (termina). P3 8-12 (resta 5) -> fila P4 P5 P1 P3.
        // P4 12-16 (resta 1) -> P5 P1 P3 P4. P5 16-18 (termina).
        // P1 18-22 (termina). P3 22-26 (resta 1) -> P4 P3. P4 26-27. P3 27-28.
        // |P1  |P2  |P3  |P4  |P5|P1  |P3  |P4|P3|
        // 0    4    8    12   16 18   22   26 27 28
        // turnaround: P1 22, P2 7, P3 26, P4 24, P5 14 -> 93, media 18,6
        // espera:     P1 14, P2 3, P3 17, P4 19, P5 12 -> 65, media 13,0
        // resposta:   P1 0,  P2 3, P3 6,  P4 9,  P5 12 -> 30, media 6,0
        const auto r = rodar(exemplo, PoliticaDeCpu::Circular, 4);
        CONFERE_IGUAL(r.ordemDeExecucao(), std::string("P1 P2 P3 P4 P5 P1 P3 P4 P3"));
        CONFERE(confere(r, {{22, 14, 0}, {7, 3, 3}, {26, 17, 6}, {24, 19, 9}, {14, 12, 12}}));
        CONFERE(perto(r.turnaroundMedio, 18.6));
        CONFERE(perto(r.esperaMedia, 13.0));
        CONFERE(perto(r.respostaMedia, 6.0));
        CONFERE_IGUAL(r.preempcoes, 4u);   // P1@4, P3@12, P4@16, P3@26
        CONFERE_IGUAL(r.trocasDeContexto, 8u);
        CONFERE_IGUAL(contar(r, TransicaoDaTarefa::TimeRunOut), 4u);
    }

    PROVA("circular: no mesmo instante, quem chega entra na fila ANTES de quem perdeu o quantum") {
        // A(4) em 0, quantum 2. Em t=2 chega B(2) e o quantum de A esgota.
        // Convencao: B entra primeiro. |A |B |A |
        //                              0  2  4  6
        // (se A entrasse antes, seria |A   |B | e B esperaria 2 a mais)
        const std::vector<ProcessoDeCpu> c{{"A", 0, {4}, 0, 0}, {"B", 2, {2}, 0, 0}};
        const auto r = rodar(c, PoliticaDeCpu::Circular, 2);
        CONFERE_IGUAL(r.ordemDeExecucao(), std::string("A B A"));
        CONFERE(confere(r, {{6, 2, 0}, {2, 0, 0}}));
    }

    PROVA("circular com quantum maior que qualquer rajada degenera em FIFO") {
        // maior rajada da carga: 9. Com quantum 10 nenhum quantum esgota, e a
        // linha de tempo e a tabela sao exatamente as do FIFO.
        const auto fifo = rodar(exemplo, PoliticaDeCpu::Fifo);
        const auto rr = rodar(exemplo, PoliticaDeCpu::Circular, 10);
        CONFERE_IGUAL(rr.ordemDeExecucao(), fifo.ordemDeExecucao());
        CONFERE(perto(rr.turnaroundMedio, fifo.turnaroundMedio));
        CONFERE(perto(rr.esperaMedia, fifo.esperaMedia));
        CONFERE_IGUAL(rr.preempcoes, 0u);
        CONFERE_IGUAL(rr.trocasDeContexto, fifo.trocasDeContexto);
        bool iguais = rr.gantt.size() == fifo.gantt.size();
        for (std::size_t i = 0; iguais && i < rr.gantt.size(); ++i) {
            iguais = rr.gantt[i].processo == fifo.gantt[i].processo &&
                     rr.gantt[i].inicio == fifo.gantt[i].inicio &&
                     rr.gantt[i].fim == fifo.gantt[i].fim;
        }
        CONFERE(iguais);
    }

    PROVA("circular: fim de quantum com a fila vazia nao muda contexto") {
        // A(5) sozinho, quantum 2: o quantum esgota em 2 e 4, mas nao ha mais
        // ninguem: A continua. Nenhuma preempcao, nenhuma troca, um dispatch.
        const std::vector<ProcessoDeCpu> c{{"A", 0, {5}, 0, 0}};
        const auto r = rodar(c, PoliticaDeCpu::Circular, 2);
        CONFERE_IGUAL(r.gantt.size(), std::size_t{1});
        CONFERE_IGUAL(r.preempcoes, 0u);
        CONFERE_IGUAL(r.trocasDeContexto, 0u);
        CONFERE_IGUAL(r.processos[0].despachos, 1u);
    }

    PROVA("prioridade nao preemptiva") {
        // t=0 so P1: roda 0-8 mesmo com P2 (prioridade 1) chegando em 1.
        // t=8 fila {P2:1, P3:2, P4:4, P5:0} -> P5, P2, P3, P4.
        // |P1      |P5|P2  |P3       |P4   |
        // 0        8  10   14        23    28
        // turnaround: P1 8, P2 13, P3 21, P4 25, P5 6  -> 73, media 14,6
        // espera:     P1 0, P2 9,  P3 12, P4 20, P5 4  -> 45, media 9,0
        const auto r = rodar(exemplo, PoliticaDeCpu::PrioridadeNaoPreemptiva);
        CONFERE_IGUAL(r.ordemDeExecucao(), std::string("P1 P5 P2 P3 P4"));
        CONFERE(confere(r, {{8, 0, 0}, {13, 9, 9}, {21, 12, 12}, {25, 20, 20}, {6, 4, 4}}));
        CONFERE(perto(r.turnaroundMedio, 14.6));
        CONFERE(perto(r.esperaMedia, 9.0));
        CONFERE_IGUAL(r.preempcoes, 0u);
    }

    PROVA("prioridade preemptiva") {
        // t=0 P1(3). t=1 P2(1) melhor: preempta P1. t=2 P3(2), t=3 P4(4): nao.
        // t=4 P5(0) melhor que P2(1): preempta P2 (resta 1). P5 4-6.
        // t=6 fila P1(3) P3(2) P4(4) P2(1) -> P2 6-7, P3 7-16, P1 16-23, P4 23-28.
        // |P1|P2 |P5|P2|P3       |P1     |P4   |
        // 0  1   4  6  7         16      23    28
        // turnaround: P1 23, P2 6, P3 14, P4 25, P5 2 -> 70, media 14,0
        // espera:     P1 15, P2 2, P3 5,  P4 20, P5 0 -> 42, media 8,4
        // resposta:   P1 0,  P2 0, P3 5,  P4 20, P5 0 -> 25, media 5,0
        const auto r = rodar(exemplo, PoliticaDeCpu::PrioridadePreemptiva);
        CONFERE_IGUAL(r.ordemDeExecucao(), std::string("P1 P2 P5 P2 P3 P1 P4"));
        CONFERE(confere(r, {{23, 15, 0}, {6, 2, 0}, {14, 5, 5}, {25, 20, 20}, {2, 0, 0}}));
        CONFERE(perto(r.turnaroundMedio, 14.0));
        CONFERE(perto(r.esperaMedia, 8.4));
        CONFERE(perto(r.respostaMedia, 5.0));
        CONFERE_IGUAL(r.preempcoes, 2u);
        CONFERE_IGUAL(r.trocasDeContexto, 6u);
    }

    PROVA("prioridade: maiorNumeroEhMaiorPrioridade inverte a convencao") {
        // Com maior = melhor, em t=8 a fila {P2:1, P3:2, P4:4, P5:0} da P4,
        // P3, P2, P5.
        ConfigDoEscalonadorDeCpu cfg;
        cfg.politica = PoliticaDeCpu::PrioridadeNaoPreemptiva;
        cfg.maiorNumeroEhMaiorPrioridade = true;
        const auto r = escalonarCpu(exemplo, cfg);
        CONFERE_IGUAL(r.ordemDeExecucao(), std::string("P1 P4 P3 P2 P5"));
    }

    PROVA("multiplas filas: sistema > interativos (circular q=4) > lote (FIFO)") {
        // filas: P5 na 0; P2 e P4 na 1; P1 e P3 na 2. Fila superior preempta.
        // t=0 P1 (fila 2). t=1 P2 (fila 1): preempta P1. t=3 P4, mesma fila
        // de P2: nao preempta. t=4 P5 (fila 0): preempta P2 (resta 1).
        // P5 4-6. t=6 fila P1 P3 P4 P2: a fila 1 e a melhor, P4 entrou antes
        // de P2 -> P4 6-10, esgota o quantum (resta 1) e vai ao fim: P2 10-11,
        // P4 11-12. Sobra a fila 2, em FIFO: P1 12-19, P3 19-28.
        // |P1|P2 |P5|P4  |P2|P4|P1     |P3       |
        // 0  1   4  6    10 11 12      19        28
        // turnaround: P1 19, P2 10, P3 26, P4 9, P5 2 -> 66, media 13,2
        // espera:     P1 11, P2 6,  P3 17, P4 4, P5 0 -> 38, media 7,6
        // resposta:   P1 0,  P2 0,  P3 17, P4 3, P5 0 -> 20, media 4,0
        const auto r = rodar(exemplo, PoliticaDeCpu::MultiplasFilas, 4);
        CONFERE_IGUAL(r.ordemDeExecucao(), std::string("P1 P2 P5 P4 P2 P4 P1 P3"));
        CONFERE(confere(r, {{19, 11, 0}, {10, 6, 0}, {26, 17, 17}, {9, 4, 3}, {2, 0, 0}}));
        CONFERE(perto(r.turnaroundMedio, 13.2));
        CONFERE(perto(r.esperaMedia, 7.6));
        CONFERE_IGUAL(r.preempcoes, 3u);
    }

    PROVA("multiplas filas com realimentacao: quem esgota o quantum desce") {
        // niveis 4, 8, 16; todos comecam no nivel 0.
        // P1 0-4 esgota -> nivel 1. Em t=4 a fila e P2 P3 P4 P5 (nivel 0) e P1.
        // P2 4-8 termina (rajada 4 = quantum: termina antes de ser rebaixado).
        // P3 8-12 esgota -> nivel 1 (resta 5). P4 12-16 esgota -> nivel 1 (resta 1).
        // P5 16-18 termina. Nivel 1, em ordem: P1 18-22, P3 22-27, P4 27-28.
        // |P1  |P2  |P3  |P4  |P5|P1  |P3   |P4|
        // 0    4    8    12   16 18   22    27 28
        // turnaround: P1 22, P2 7, P3 25, P4 25, P5 14 -> 93, media 18,6
        // espera:     P1 14, P2 3, P3 16, P4 20, P5 12 -> 65, media 13,0
        const auto r = rodar(exemplo, PoliticaDeCpu::MultiplasFilasRealimentadas, 4);
        CONFERE_IGUAL(r.ordemDeExecucao(), std::string("P1 P2 P3 P4 P5 P1 P3 P4"));
        CONFERE(confere(r, {{22, 14, 0}, {7, 3, 3}, {25, 16, 6}, {25, 20, 9}, {14, 12, 12}}));
        std::uint32_t rebaixamentos = 0;
        for (const auto& m : r.processos) rebaixamentos += m.rebaixamentos;
        CONFERE_IGUAL(rebaixamentos, 3u);
        CONFERE_IGUAL(r.processos[1].rebaixamentos, 0u);
    }

    PROVA("realimentacao: o processo que larga a CPU para E/S sobe de fila") {
        // X: CPU 3, E/S 2, CPU 1; niveis 2 e 4. Sozinho:
        // 0-2 esgota o quantum do nivel 0 -> desce ao 1 (rebaixamento), mas
        // como a fila esta vazia continua sem troca: 2-3, e larga a CPU para
        // E/S antes de esgotar o quantum de 4 -> sobe ao 0 (promocao).
        // E/S 3-5; 5-6 termina.
        // |X  |------|X|
        // 0   3      5 6
        ConfigDoEscalonadorDeCpu cfg;
        cfg.politica = PoliticaDeCpu::MultiplasFilasRealimentadas;
        cfg.niveis = {{2}, {4}};
        const auto r = escalonarCpu({{"X", 0, {3, 2, 1}, 0, 0}}, cfg);
        CONFERE_IGUAL(r.ordemDeExecucao(), std::string("X X"));
        CONFERE_IGUAL(r.processos[0].rebaixamentos, 1u);
        CONFERE_IGUAL(r.processos[0].promocoes, 1u);
        CONFERE_IGUAL(r.trocasDeContexto, 0u);
        CONFERE_IGUAL(r.tempoOcioso, 2u);
        CONFERE(confere(r, {{6, 0, 0}}));
    }

    PROVA("realimentacao: o I/O-bound que volta da E/S preempta o CPU-bound rebaixado") {
        // C: CPU 6. I: CPU 1, E/S 2, CPU 1, E/S 2, CPU 1. Niveis 2 e 4.
        // C 0-2 esgota -> nivel 1. I 2-3 vai para E/S (3-5). C 3-5 (nivel 1).
        // t=5 I volta, nivel 0 < 1: PREEMPTA C. I 5-6, E/S 6-8. C 6-8 termina.
        // t=8 I volta: I 8-9 termina.
        // |C |I|C |I|C |I|
        // 0  2 3  5 6  8 9
        // C: turnaround 8, espera 2. I: turnaround 9, CPU 3, E/S 4, espera 2.
        ConfigDoEscalonadorDeCpu cfg;
        cfg.politica = PoliticaDeCpu::MultiplasFilasRealimentadas;
        cfg.niveis = {{2}, {4}};
        const auto r = escalonarCpu({{"C", 0, {6}, 0, 0}, {"I", 0, {1, 2, 1, 2, 1}, 0, 0}}, cfg);
        CONFERE_IGUAL(r.ordemDeExecucao(), std::string("C I C I C I"));
        CONFERE(confere(r, {{8, 2, 0}, {9, 2, 2}}));
        CONFERE_IGUAL(r.processos[0].preempcoes, 2u);   // quantum em 2, preempcao em 5
        CONFERE(perto(r.utilizacao(), 1.0));
    }

    PROVA("CPU-bound x I/O-bound: o circular sobrepoe a E/S e sobe a utilizacao") {
        // CPU: rajada 6. IO: CPU 1, E/S 3, CPU 1.
        // FIFO: |CPU   |IO|---|IO|   a CPU fica ociosa durante a E/S de IO.
        //       0      6  7   10 11  utilizacao 8/11; IO espera 6.
        // Circular q=2: |CPU|IO|CPU    |IO|
        //               0   2  3       7  8
        //   em t=5 o quantum de CPU esgota com a fila vazia (IO esta em E/S):
        //   continua. IO volta em 6 e espera CPU terminar em 7.
        //   utilizacao 8/8; IO espera 3 e responde em 2.
        const std::vector<ProcessoDeCpu> c{{"CPU", 0, {6}, 0, 0}, {"IO", 0, {1, 3, 1}, 0, 0}};
        const auto fifo = rodar(c, PoliticaDeCpu::Fifo);
        CONFERE_IGUAL(fifo.ordemDeExecucao(), std::string("CPU IO IO"));
        CONFERE(confere(fifo, {{6, 0, 0}, {11, 6, 6}}));
        CONFERE_IGUAL(fifo.tempoOcioso, 3u);
        CONFERE(perto(fifo.utilizacao(), 8.0 / 11.0));

        const auto rr = rodar(c, PoliticaDeCpu::Circular, 2);
        CONFERE_IGUAL(rr.ordemDeExecucao(), std::string("CPU IO CPU IO"));
        CONFERE(confere(rr, {{7, 1, 0}, {8, 3, 2}}));
        CONFERE_IGUAL(rr.tempoOcioso, 0u);
        CONFERE(perto(rr.utilizacao(), 1.0));
        CONFERE_IGUAL(rr.preempcoes, 1u);
        CONFERE(rr.throughput() > fifo.throughput());
    }

    PROVA("starvation sem envelhecimento: o lote so roda quando a corrente acaba") {
        // LOTE(prio 4, rajada 2) em 0; H1..H10 (prio 1, rajada 3) em 0,3,...,27.
        // Sempre que a CPU vaga ha um H recem-chegado, melhor que o LOTE:
        // H1 0-3, H2 3-6, ..., H10 27-30, LOTE 30-32. Espera do LOTE: 30.
        const auto carga = cargaDeDemonstracao("starvation");
        for (const auto p : {PoliticaDeCpu::PrioridadeNaoPreemptiva,
                             PoliticaDeCpu::PrioridadePreemptiva}) {
            const auto r = rodar(carga, p);
            CONFERE_IGUAL(r.processos[0].espera, 30u);
            CONFERE_IGUAL(r.processos[0].maiorEsperaContinua, 30u);
            CONFERE_IGUAL(r.processos[0].termino, 32u);
            CONFERE_IGUAL(r.ordemDeExecucao(),
                          std::string("H1 H2 H3 H4 H5 H6 H7 H8 H9 H10 LOTE"));
        }
    }

    PROVA("envelhecimento acaba com a starvation") {
        // Envelhecimento a cada 3 u.t. na fila: o LOTE passa de 4 a 3 em t=3,
        // a 2 em t=6 e a 1 em t=9. Em t=9 H3 termina e H4 chega: empate de
        // prioridade 1, e o LOTE vence por estar na fila desde 0.
        // |H1 |H2 |H3 |LOTE|H4 |H5 |...|H10|
        // 0   3   6   9    11  14  17  29  32
        // LOTE: espera 9, turnaround 11. H4..H10 esperam 2 cada (chegam em
        // 3k e entram em 3k+2). Espera total: 9 + 7*2 = 23, media 23/11.
        const auto carga = cargaDeDemonstracao("starvation");
        for (const auto p : {PoliticaDeCpu::PrioridadeNaoPreemptiva,
                             PoliticaDeCpu::PrioridadePreemptiva}) {
            ConfigDoEscalonadorDeCpu cfg;
            cfg.politica = p;
            cfg.envelhecimento = true;
            cfg.intervaloDeEnvelhecimento = 3;
            const auto r = escalonarCpu(carga, cfg);
            CONFERE_IGUAL(r.ordemDeExecucao(),
                          std::string("H1 H2 H3 LOTE H4 H5 H6 H7 H8 H9 H10"));
            CONFERE_IGUAL(r.processos[0].espera, 9u);
            CONFERE_IGUAL(r.processos[0].turnaround, 11u);
            CONFERE_IGUAL(r.processos[0].prioridadeDinamicaMinima, 1);
            CONFERE(perto(r.esperaMedia, 23.0 / 11.0));
            CONFERE_IGUAL(r.processos[10].espera, 2u);
        }
    }

    PROVA("acrescimo de prioridade ao sair da espera favorece o I/O-bound") {
        // Preemptiva. A em 0 (prio 2: CPU 1, E/S 1, CPU 1); B em 1 (prio 1, CPU 4).
        //   sem acrescimo: A 0-1, E/S 1-2; B 1-5; em t=2 A volta com prio 2,
        //   pior que B: espera; A 5-6. A: turnaround 6, espera 3.
        //   |A|B   |A|
        //   0 1    5 6
        //   com acrescimo 2: A volta em t=2 com prio 0 < 1: PREEMPTA B.
        //   A 2-3 termina; B 3-6. A: turnaround 3, espera 0; B: espera 1.
        //   |A|B|A|B  |
        //   0 1 2 3   6
        const std::vector<ProcessoDeCpu> c{{"A", 0, {1, 1, 1}, 2, 0}, {"B", 1, {4}, 1, 0}};
        ConfigDoEscalonadorDeCpu cfg;
        cfg.politica = PoliticaDeCpu::PrioridadePreemptiva;
        const auto sem = escalonarCpu(c, cfg);
        CONFERE_IGUAL(sem.ordemDeExecucao(), std::string("A B A"));
        CONFERE(confere(sem, {{6, 3, 0}, {4, 0, 0}}));
        cfg.acrescimoAoSairDaEspera = 2;
        const auto com = escalonarCpu(c, cfg);
        CONFERE_IGUAL(com.ordemDeExecucao(), std::string("A B A B"));
        CONFERE(confere(com, {{3, 0, 0}, {5, 1, 0}}));
    }

    PROVA("empate: mesma chegada e mesma rajada, vence a ordem da carga") {
        // A(5) em 0; B(2) e C(2) em 1. SJF: A 0-5, depois B e C empatados em
        // rajada e em entrada na fila -> B (indice menor) 5-7, C 7-9.
        const std::vector<ProcessoDeCpu> c{
            {"A", 0, {5}, 0, 0}, {"B", 1, {2}, 0, 0}, {"C", 1, {2}, 0, 0}};
        CONFERE_IGUAL(rodar(c, PoliticaDeCpu::Sjf).ordemDeExecucao(), std::string("A B C"));
        CONFERE_IGUAL(rodar(c, PoliticaDeCpu::Fifo).ordemDeExecucao(), std::string("A B C"));
        // mesma prioridade: idem
        CONFERE_IGUAL(rodar(c, PoliticaDeCpu::PrioridadePreemptiva).ordemDeExecucao(),
                      std::string("A B C"));
        // ordem invertida na carga, mesma conta: agora C vem antes
        const std::vector<ProcessoDeCpu> d{
            {"A", 0, {5}, 0, 0}, {"C", 1, {2}, 0, 0}, {"B", 1, {2}, 0, 0}};
        CONFERE_IGUAL(rodar(d, PoliticaDeCpu::Sjf).ordemDeExecucao(), std::string("A C B"));
    }

    PROVA("custo de troca de contexto ocupa a CPU sem trabalho util") {
        // FIFO, A(2) e B(2) em 0, troca de 1 u.t.:
        // |A  |##|B  |      B: turnaround 5, espera 3 (2 na fila + 1 na troca)
        // 0   2  3   5      utilizacao 4/5
        ConfigDoEscalonadorDeCpu cfg;
        cfg.custoDaTrocaDeContexto = 1;
        const auto r = escalonarCpu({{"A", 0, {2}, 0, 0}, {"B", 0, {2}, 0, 0}}, cfg);
        CONFERE_IGUAL(r.gantt.size(), std::size_t{3});
        CONFERE_IGUAL(r.gantt[1].processo, TrechoDeGantt::kTroca);
        CONFERE_IGUAL(r.tempoEmTroca, 1u);
        CONFERE(confere(r, {{2, 0, 0}, {5, 3, 3}}));
        CONFERE(perto(r.utilizacao(), 0.8));
    }

    PROVA("quantum pequeno: mais trocas e, com custo de troca, menos utilizacao") {
        // O trade-off do slide 10, em numeros: mesma carga, quantum 1 x 4.
        ConfigDoEscalonadorDeCpu cfg;
        cfg.politica = PoliticaDeCpu::Circular;
        cfg.custoDaTrocaDeContexto = 1;
        cfg.quantum = 1;
        const auto pequeno = escalonarCpu(exemplo, cfg);
        cfg.quantum = 4;
        const auto medio = escalonarCpu(exemplo, cfg);
        CONFERE(pequeno.trocasDeContexto > medio.trocasDeContexto);
        CONFERE(pequeno.utilizacao() < medio.utilizacao());
        CONFERE(pequeno.respostaMedia < medio.respostaMedia);
    }

    PROVA("CPU ociosa entre chegadas aparece no Gantt e nao conta na utilizacao") {
        // |A |------|B|   ociosa 2-5; utilizacao 3/6; uma troca (A -> B)
        // 0  2      5 6
        const auto r = rodar({{"A", 0, {2}, 0, 0}, {"B", 5, {1}, 0, 0}}, PoliticaDeCpu::Fifo);
        CONFERE_IGUAL(r.gantt.size(), std::size_t{3});
        CONFERE_IGUAL(r.gantt[1].processo, TrechoDeGantt::kOcioso);
        CONFERE_IGUAL(r.tempoOcioso, 3u);
        CONFERE(perto(r.utilizacao(), 0.5));
        CONFERE_IGUAL(r.trocasDeContexto, 1u);
    }

    PROVA("invariantes em todas as politicas e cargas de demonstracao") {
        for (const auto& nome : nomesDasCargasDeDemonstracao()) {
            const auto carga = cargaDeDemonstracao(nome);
            for (const auto p : todasAsPoliticasDeCpu()) {
                ConfigDoEscalonadorDeCpu cfg;
                cfg.politica = p;
                cfg.quantum = 3;
                cfg.envelhecimento = true;
                const auto r = escalonarCpu(carga, cfg);
                CONFERE(!r.interrompidoPeloLimite);
                // Gantt contiguo, de 0 ao fim
                std::uint32_t t = 0, ocupado = 0;
                bool contiguo = true;
                for (const auto& tr : r.gantt) {
                    contiguo = contiguo && tr.inicio == t && tr.fim > tr.inicio;
                    if (tr.processo >= 0) ocupado += tr.fim - tr.inicio;
                    t = tr.fim;
                }
                CONFERE(contiguo);
                CONFERE_IGUAL(t, r.fim);
                CONFERE_IGUAL(ocupado, r.tempoOcupado);
                // cada processo recebeu exatamente a sua CPU e a sua E/S
                std::uint32_t despachos = 0;
                for (std::size_t i = 0; i < carga.size(); ++i) {
                    const auto& m = r.processos[i];
                    CONFERE(m.terminou);
                    CONFERE_IGUAL(m.tempoDeCpu, carga[i].totalDeCpu());
                    CONFERE_IGUAL(m.tempoDeEs, carga[i].totalDeEs());
                    CONFERE_IGUAL(m.turnaround, m.tempoDeCpu + m.tempoDeEs + m.espera);
                    CONFERE(m.inicio >= m.chegada);
                    despachos += m.despachos;
                }
                // o diagrama de estados do slide 07: criacao e termino uma vez
                // por processo, dispatch casando com despachos, e nenhuma
                // passagem direta de espera para execucao
                CONFERE_IGUAL(contar(r, TransicaoDaTarefa::Criacao), carga.size());
                CONFERE_IGUAL(contar(r, TransicaoDaTarefa::Termino), carga.size());
                CONFERE_IGUAL(contar(r, TransicaoDaTarefa::Dispatch), std::size_t{despachos});
                CONFERE_IGUAL(contar(r, TransicaoDaTarefa::WakeUp),
                              contar(r, TransicaoDaTarefa::PedidoDeEntradaSaida));
                bool esperaParaExecucao = false;
                for (const auto& ev : r.eventos) {
                    esperaParaExecucao = esperaParaExecucao ||
                                         (ev.de == EstadoDaTarefa::Espera &&
                                          ev.para == EstadoDaTarefa::Execucao);
                }
                CONFERE(!esperaParaExecucao);
                if (!politicaDeCpuEhPreemptiva(p)) CONFERE_IGUAL(r.preempcoes, 0u);
            }
        }
    }

    PROVA("Gantt em texto: barras e escala alinhadas") {
        // A(2), B(1): 3 colunas por u.t.
        const auto r = rodar({{"A", 0, {2}, 0, 0}, {"B", 0, {1}, 0, 0}}, PoliticaDeCpu::Fifo);
        // |A    |B |   A ocupa as colunas 0-5, B as 6-8; a escala marca os
        // 0     2  3   INSTANTES 0, 2 e 3 sob as bordas correspondentes.
        CONFERE_IGUAL(ganttEmTexto(r), std::string("|A    |B |\n0     2  3\n"));
    }

    PROVA("carga em texto: comentarios, rajadas com E/S, prioridade e fila") {
        const auto c = lerCargaDeCpu(
            "# processo chegada rajadas prioridade fila\n"
            "P1 0 10 3\n"
            "\n"
            "P2   1   4,6,2   1   1   # I/O-bound\n");
        CONFERE_IGUAL(c.size(), std::size_t{2});
        CONFERE_IGUAL(c[0].nome, std::string("P1"));
        CONFERE_IGUAL(c[0].rajadas.size(), std::size_t{1});
        CONFERE_IGUAL(c[0].prioridade, 3);
        CONFERE_IGUAL(c[1].chegada, 1u);
        CONFERE_IGUAL(c[1].rajadas.size(), std::size_t{3});
        CONFERE_IGUAL(c[1].rajadas[1], 6u);
        CONFERE_IGUAL(c[1].fila, 1);
        CONFERE_IGUAL(c[1].totalDeCpu(), 6u);
        CONFERE_IGUAL(c[1].totalDeEs(), 6u);
    }

    PROVA("carga em texto: erros relatados com o numero da linha") {
        CONFERE_LANCA((void)lerCargaDeCpu("P1 0 4,2\n"), std::invalid_argument);   // par
        CONFERE_LANCA((void)lerCargaDeCpu("P1 0 0\n"), std::invalid_argument);     // zero
        CONFERE_LANCA((void)lerCargaDeCpu("P1 x 3\n"), std::invalid_argument);
        CONFERE_LANCA((void)lerCargaDeCpu("P1 -1 3\n"), std::invalid_argument);
        CONFERE_LANCA((void)lerCargaDeCpu("# so comentario\n"), std::invalid_argument);
        std::string mensagem;
        try {
            (void)lerCargaDeCpu("P1 0 3\nP2 1 abc\n");
        } catch (const std::invalid_argument& e) {
            mensagem = e.what();
        }
        CONFERE(mensagem.find("linha 2") != std::string::npos);
    }

    PROVA("configuracao invalida e recusada") {
        CONFERE_LANCA((void)rodar(exemplo, PoliticaDeCpu::Circular, 0), std::invalid_argument);
        CONFERE_LANCA((void)rodar({}, PoliticaDeCpu::Fifo), std::invalid_argument);
        CONFERE_LANCA((void)politicaDeCpuPorNome("loteria"), std::invalid_argument);
        CONFERE(politicaDeCpuPorNome("RR") == PoliticaDeCpu::Circular);
        CONFERE(politicaDeCpuPorNome("mlfq") == PoliticaDeCpu::MultiplasFilasRealimentadas);
        for (const auto p : todasAsPoliticasDeCpu()) {
            CONFERE(politicaDeCpuPorNome(nomeDaPoliticaDeCpu(p)) == p);
        }
    }

    return prova::resultado();
}
