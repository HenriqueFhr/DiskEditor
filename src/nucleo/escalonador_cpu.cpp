// ---------------------------------------------------------------------------
// src/nucleo/escalonador_cpu.cpp  -  CAMADA 0: escalonamento de processos
//
// Simulacao em tempo discreto. A cada instante inteiro t o escalonador toma as
// decisoes do instante (fim de rajada, chegadas, fim de E/S, fim de quantum,
// preempcao, dispatch), na ordem fixada no cabecalho; depois o intervalo
// [t, t+1) e "executado": o processo na CPU consome uma unidade da rajada,
// quem esta em E/S consome uma unidade da rajada de E/S e quem esta na fila de
// prontos acumula uma unidade de espera (e de envelhecimento).
//
// Avancar de unidade em unidade, em vez de saltar de evento em evento, e mais
// lento e muito mais simples de conferir: cada linha do laco corresponde a uma
// frase da conta feita a mao. As cargas da disciplina tem dezenas de unidades;
// as medidas, poucas centenas.
// ---------------------------------------------------------------------------
#include "disco/nucleo/escalonador_cpu.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <sstream>
#include <stdexcept>

namespace disco {

// ---------------------------------------------------------------------------
// Nomes
// ---------------------------------------------------------------------------
const char* nomeDaPoliticaDeCpu(PoliticaDeCpu p) {
    switch (p) {
        case PoliticaDeCpu::Fifo:                        return "fifo";
        case PoliticaDeCpu::Sjf:                         return "sjf";
        case PoliticaDeCpu::Srtf:                        return "srtf";
        case PoliticaDeCpu::Circular:                    return "circular";
        case PoliticaDeCpu::PrioridadeNaoPreemptiva:     return "prioridade";
        case PoliticaDeCpu::PrioridadePreemptiva:        return "prioridade-preemptiva";
        case PoliticaDeCpu::MultiplasFilas:              return "multiplas-filas";
        case PoliticaDeCpu::MultiplasFilasRealimentadas: return "realimentacao";
    }
    return "?";
}

PoliticaDeCpu politicaDeCpuPorNome(const std::string& nomeOriginal) {
    std::string nome;
    for (const char c : nomeOriginal) {
        nome += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (nome == "fifo" || nome == "fcfs") return PoliticaDeCpu::Fifo;
    if (nome == "sjf") return PoliticaDeCpu::Sjf;
    if (nome == "srtf" || nome == "sjf-preemptivo") return PoliticaDeCpu::Srtf;
    if (nome == "circular" || nome == "rr" || nome == "round-robin") return PoliticaDeCpu::Circular;
    if (nome == "prioridade" || nome == "prioridade-nao-preemptiva") {
        return PoliticaDeCpu::PrioridadeNaoPreemptiva;
    }
    if (nome == "prioridade-preemptiva" || nome == "prioridade-p") {
        return PoliticaDeCpu::PrioridadePreemptiva;
    }
    if (nome == "multiplas-filas" || nome == "mf" || nome == "multifilas") {
        return PoliticaDeCpu::MultiplasFilas;
    }
    if (nome == "realimentacao" || nome == "mlfq" || nome == "multiplas-filas-realimentadas") {
        return PoliticaDeCpu::MultiplasFilasRealimentadas;
    }
    throw std::invalid_argument("politica de CPU desconhecida: '" + nomeOriginal + "'");
}

bool politicaDeCpuEhPreemptiva(PoliticaDeCpu p) {
    switch (p) {
        case PoliticaDeCpu::Fifo:
        case PoliticaDeCpu::Sjf:
        case PoliticaDeCpu::PrioridadeNaoPreemptiva:
            return false;
        case PoliticaDeCpu::Srtf:
        case PoliticaDeCpu::Circular:
        case PoliticaDeCpu::PrioridadePreemptiva:
        case PoliticaDeCpu::MultiplasFilas:
        case PoliticaDeCpu::MultiplasFilasRealimentadas:
            return true;
    }
    return false;
}

std::vector<PoliticaDeCpu> todasAsPoliticasDeCpu() {
    return {PoliticaDeCpu::Fifo,
            PoliticaDeCpu::Sjf,
            PoliticaDeCpu::Srtf,
            PoliticaDeCpu::Circular,
            PoliticaDeCpu::PrioridadeNaoPreemptiva,
            PoliticaDeCpu::PrioridadePreemptiva,
            PoliticaDeCpu::MultiplasFilas,
            PoliticaDeCpu::MultiplasFilasRealimentadas};
}

std::uint32_t ProcessoDeCpu::totalDeCpu() const {
    std::uint32_t s = 0;
    for (std::size_t i = 0; i < rajadas.size(); i += 2) s += rajadas[i];
    return s;
}

std::uint32_t ProcessoDeCpu::totalDeEs() const {
    std::uint32_t s = 0;
    for (std::size_t i = 1; i < rajadas.size(); i += 2) s += rajadas[i];
    return s;
}

double ResultadoDeEscalonamento::utilizacao() const {
    const auto duracao = fim > inicio ? fim - inicio : 0u;
    return duracao ? static_cast<double>(tempoOcupado) / static_cast<double>(duracao) : 0.0;
}

double ResultadoDeEscalonamento::throughput() const {
    const auto duracao = fim > inicio ? fim - inicio : 0u;
    std::size_t terminados = 0;
    for (const auto& p : processos) terminados += p.terminou ? 1u : 0u;
    return duracao ? static_cast<double>(terminados) / static_cast<double>(duracao) : 0.0;
}

std::string ResultadoDeEscalonamento::ordemDeExecucao() const {
    std::string s;
    for (const auto& trecho : gantt) {
        if (trecho.processo < 0) continue;
        if (!s.empty()) s += ' ';
        s += processos[static_cast<std::size_t>(trecho.processo)].nome;
    }
    return s;
}

// ---------------------------------------------------------------------------
// Simulacao
// ---------------------------------------------------------------------------
namespace {

/// O PCB da simulacao: o descritor imutavel da carga mais o estado dinamico.
struct Pcb {
    const ProcessoDeCpu* processo{nullptr};
    EstadoDaTarefa estado{EstadoDaTarefa::Nova};
    std::size_t rajada{0};          ///< indice da rajada corrente
    std::uint32_t restante{0};      ///< u.t. que faltam na rajada corrente
    int prioridadeDinamica{0};
    int nivel{0};                   ///< multiplas filas
    std::uint32_t quantumUsado{0};
    std::uint32_t esperaContinua{0};
    std::uint32_t contadorDeEnvelhecimento{0};
    bool jaExecutou{false};
    MetricasDeProcesso m;
};

class Simulacao {
public:
    Simulacao(const std::vector<ProcessoDeCpu>& carga, const ConfigDoEscalonadorDeCpu& cfg)
        : cfg_(cfg) {
        r_.politica = cfg.politica;
        r_.config = cfg;
        prepararNiveis();
        primeiraChegada_ = carga.front().chegada;
        for (const auto& p : carga) primeiraChegada_ = std::min(primeiraChegada_, p.chegada);
        pcbs_.resize(carga.size());
        for (std::size_t i = 0; i < carga.size(); ++i) {
            Pcb& p = pcbs_[i];
            p.processo = &carga[i];
            p.prioridadeDinamica = carga[i].prioridade;
            p.m.nome = carga[i].nome;
            p.m.chegada = carga[i].chegada;
            p.m.prioridadeDinamicaMinima = carga[i].prioridade;
            if (cfg.politica == PoliticaDeCpu::MultiplasFilas) {
                p.nivel = std::clamp(carga[i].fila, 0, static_cast<int>(niveis_.size()) - 1);
            }
        }
    }

    ResultadoDeEscalonamento executar() {
        std::uint32_t t = 0;
        std::size_t terminados = 0;
        while (terminados < pcbs_.size()) {
            if (t >= cfg_.limiteDeTempo) {
                r_.interrompidoPeloLimite = true;
                break;
            }
            terminados += decidirNoInstante(t);
            if (terminados == pcbs_.size()) break;
            executarIntervalo(t);
            ++t;
        }
        r_.fim = t;
        fecharMetricas();
        return std::move(r_);
    }

private:
    // -- auxiliares de politica --------------------------------------------
    void prepararNiveis() {
        niveis_ = cfg_.niveis;
        if (!niveis_.empty()) return;
        const auto q = cfg_.quantum;
        if (cfg_.politica == PoliticaDeCpu::MultiplasFilas) {
            niveis_ = {{q}, {q}, {0}};
        } else {
            niveis_ = {{q}, {2 * q}, {4 * q}};
        }
    }

    [[nodiscard]] bool usaNiveis() const {
        return cfg_.politica == PoliticaDeCpu::MultiplasFilas ||
               cfg_.politica == PoliticaDeCpu::MultiplasFilasRealimentadas;
    }

    [[nodiscard]] bool usaPrioridade() const {
        return cfg_.politica == PoliticaDeCpu::PrioridadeNaoPreemptiva ||
               cfg_.politica == PoliticaDeCpu::PrioridadePreemptiva;
    }

    [[nodiscard]] std::uint32_t quantumDe(const Pcb& p) const {
        if (cfg_.politica == PoliticaDeCpu::Circular) return cfg_.quantum;
        if (usaNiveis()) return niveis_[static_cast<std::size_t>(p.nivel)].quantum;
        return 0;
    }

    /// Chave de prioridade normalizada: MENOR chave = mais prioritario.
    [[nodiscard]] int chave(const Pcb& p) const {
        return cfg_.maiorNumeroEhMaiorPrioridade ? -p.prioridadeDinamica : p.prioridadeDinamica;
    }

    /// Melhora a prioridade dinamica em `pontos`, no sentido da convencao.
    void melhorar(Pcb& p, int pontos) {
        p.prioridadeDinamica += cfg_.maiorNumeroEhMaiorPrioridade ? pontos : -pontos;
        if (chave(p) < (cfg_.maiorNumeroEhMaiorPrioridade ? -p.m.prioridadeDinamicaMinima
                                                          : p.m.prioridadeDinamicaMinima)) {
            p.m.prioridadeDinamicaMinima = p.prioridadeDinamica;
        }
    }

    /// `a` deve ser escolhido antes de `b`? Estrito: empate devolve falso, e
    /// o empate e resolvido pela posicao na fila (quem entrou antes).
    [[nodiscard]] bool melhorQue(const Pcb& a, const Pcb& b) const {
        switch (cfg_.politica) {
            case PoliticaDeCpu::Fifo:
            case PoliticaDeCpu::Circular:
                return false;
            case PoliticaDeCpu::Sjf:
            case PoliticaDeCpu::Srtf:
                return a.restante < b.restante;
            case PoliticaDeCpu::PrioridadeNaoPreemptiva:
            case PoliticaDeCpu::PrioridadePreemptiva:
                return chave(a) < chave(b);
            case PoliticaDeCpu::MultiplasFilas:
            case PoliticaDeCpu::MultiplasFilasRealimentadas:
                return a.nivel < b.nivel;
        }
        return false;
    }

    /// Posicao, na fila de prontos, do processo a despachar.
    [[nodiscard]] std::size_t escolher() const {
        std::size_t melhor = 0;
        for (std::size_t i = 1; i < prontos_.size(); ++i) {
            if (melhorQue(pcbs_[static_cast<std::size_t>(prontos_[i])],
                          pcbs_[static_cast<std::size_t>(prontos_[melhor])])) {
                melhor = i;
            }
        }
        return melhor;
    }

    void registrar(std::uint32_t t, int i, TransicaoDaTarefa tr, EstadoDaTarefa para,
                   std::string detalhe) {
        Pcb& p = pcbs_[static_cast<std::size_t>(i)];
        r_.eventos.push_back({t, i, tr, p.estado, para, std::move(detalhe)});
        p.estado = para;
    }

    void entrarNaFila(int i) {
        Pcb& p = pcbs_[static_cast<std::size_t>(i)];
        p.esperaContinua = 0;
        p.contadorDeEnvelhecimento = 0;
        prontos_.push_back(i);
    }

    /// Ao deixar a CPU, a prioridade ganha por envelhecimento ou por acrescimo
    /// volta a estatica: o premio era para conseguir a CPU, nao para ficar
    /// com ela.
    void restaurarPrioridade(Pcb& p) { p.prioridadeDinamica = p.processo->prioridade; }

    // -- o instante t ------------------------------------------------------
    std::size_t decidirNoInstante(std::uint32_t t) {
        std::size_t terminadosAgora = 0;
        bool quantumEsgotado = false;

        // (1) o processo na CPU: terminou a rajada? esgotou o quantum?
        if (executando_ >= 0 && trocaRestante_ == 0) {
            Pcb& e = pcbs_[static_cast<std::size_t>(executando_)];
            const auto& rajadas = e.processo->rajadas;
            if (e.restante == 0) {
                if (e.rajada + 1 < rajadas.size()) {
                    ++e.rajada;
                    e.restante = rajadas[e.rajada];
                    registrar(t, executando_, TransicaoDaTarefa::PedidoDeEntradaSaida,
                              EstadoDaTarefa::Espera, "rajada de E/S de " +
                                                          std::to_string(e.restante) + " u.t.");
                    restaurarPrioridade(e);
                    // Realimentacao: largou a CPU por conta propria, antes de
                    // ser tirada por quantum - comportamento de I/O-bound.
                    if (cfg_.politica == PoliticaDeCpu::MultiplasFilasRealimentadas &&
                        cfg_.promoverAoSairDaEspera && e.nivel > 0) {
                        --e.nivel;
                        ++e.m.promocoes;
                    }
                } else {
                    e.m.termino = t;
                    e.m.terminou = true;
                    registrar(t, executando_, TransicaoDaTarefa::Termino,
                              EstadoDaTarefa::Terminada, "");
                    ++terminadosAgora;
                }
                executando_ = -1;
            } else {
                const auto q = quantumDe(e);
                if (q > 0 && e.quantumUsado >= q) quantumEsgotado = true;
            }
        }

        // (2a) chegadas
        for (std::size_t i = 0; i < pcbs_.size(); ++i) {
            Pcb& p = pcbs_[i];
            if (p.estado == EstadoDaTarefa::Nova && p.processo->chegada == t) {
                p.restante = p.processo->rajadas[0];
                registrar(t, static_cast<int>(i), TransicaoDaTarefa::Criacao,
                          EstadoDaTarefa::Pronta, "chegada");
                entrarNaFila(static_cast<int>(i));
            }
        }

        // (2b) fim de E/S
        for (std::size_t i = 0; i < pcbs_.size(); ++i) {
            Pcb& p = pcbs_[i];
            if (p.estado == EstadoDaTarefa::Espera && p.restante == 0) {
                ++p.rajada;
                p.restante = p.processo->rajadas[p.rajada];
                registrar(t, static_cast<int>(i), TransicaoDaTarefa::WakeUp,
                          EstadoDaTarefa::Pronta, "fim da E/S");
                if (usaPrioridade() && cfg_.acrescimoAoSairDaEspera != 0) {
                    melhorar(p, cfg_.acrescimoAoSairDaEspera);
                }
                entrarNaFila(static_cast<int>(i));
            }
        }

        // (2c) fim de quantum: o processo vai para o fim da fila DEPOIS de quem
        // chegou neste instante. Se for escolhido de novo (fila vazia, ou ele
        // continua sendo o melhor), nao ha troca de contexto: continua.
        int devolvido = -1;
        if (quantumEsgotado) {
            Pcb& e = pcbs_[static_cast<std::size_t>(executando_)];
            if (cfg_.politica == PoliticaDeCpu::MultiplasFilasRealimentadas &&
                e.nivel + 1 < static_cast<int>(niveis_.size())) {
                ++e.nivel;
                ++e.m.rebaixamentos;
            }
            devolvido = executando_;
            executando_ = -1;
            prontos_.push_back(devolvido);
        }

        // (3) preempcao por quem e estritamente melhor que o processo na CPU.
        // Durante a troca de contexto nao se preempta: a troca e indivisivel.
        if (executando_ >= 0 && trocaRestante_ == 0 && !prontos_.empty()) {
            const bool preemptaPorEscolha =
                cfg_.politica == PoliticaDeCpu::Srtf ||
                cfg_.politica == PoliticaDeCpu::PrioridadePreemptiva || usaNiveis();
            if (preemptaPorEscolha) {
                const auto pos = escolher();
                const int candidato = prontos_[pos];
                Pcb& e = pcbs_[static_cast<std::size_t>(executando_)];
                if (melhorQue(pcbs_[static_cast<std::size_t>(candidato)], e)) {
                    const char* motivo = cfg_.politica == PoliticaDeCpu::Srtf
                                             ? "preempcao: chegou rajada menor"
                                         : usaNiveis() ? "preempcao: fila mais prioritaria"
                                                       : "preempcao: prioridade maior";
                    registrar(t, executando_, TransicaoDaTarefa::TimeRunOut,
                              EstadoDaTarefa::Pronta, motivo);
                    ++e.m.preempcoes;
                    ++r_.preempcoes;
                    restaurarPrioridade(e);
                    const int saiu = executando_;
                    executando_ = -1;
                    entrarNaFila(saiu);
                }
            }
        }

        // (4) dispatch
        if (executando_ < 0 && !prontos_.empty()) {
            const auto pos = escolher();
            const int escolhido = prontos_[pos];
            prontos_.erase(prontos_.begin() + static_cast<std::ptrdiff_t>(pos));
            Pcb& p = pcbs_[static_cast<std::size_t>(escolhido)];

            if (escolhido == devolvido) {
                // Continua sem mudanca de contexto: so renova o quantum.
                p.quantumUsado = 0;
                executando_ = escolhido;
            } else {
                if (devolvido >= 0) {
                    Pcb& d = pcbs_[static_cast<std::size_t>(devolvido)];
                    registrar(t, devolvido, TransicaoDaTarefa::TimeRunOut,
                              EstadoDaTarefa::Pronta, "quantum esgotado");
                    ++d.m.preempcoes;
                    ++r_.preempcoes;
                    restaurarPrioridade(d);
                    d.esperaContinua = 0;
                    d.contadorDeEnvelhecimento = 0;
                }
                registrar(t, escolhido, TransicaoDaTarefa::Dispatch, EstadoDaTarefa::Execucao,
                          "");
                ++p.m.despachos;
                p.quantumUsado = 0;
                if (ultimoNaCpu_ >= 0 && ultimoNaCpu_ != escolhido) {
                    ++r_.trocasDeContexto;
                    trocaRestante_ = cfg_.custoDaTrocaDeContexto;
                }
                ultimoNaCpu_ = escolhido;
                executando_ = escolhido;
            }
        }
        return terminadosAgora;
    }

    // -- o intervalo [t, t+1) ----------------------------------------------
    void executarIntervalo(std::uint32_t t) {
        int rotulo = TrechoDeGantt::kOcioso;
        if (executando_ >= 0) {
            if (trocaRestante_ > 0) {
                --trocaRestante_;
                ++r_.tempoEmTroca;
                rotulo = TrechoDeGantt::kTroca;
            } else {
                Pcb& e = pcbs_[static_cast<std::size_t>(executando_)];
                if (!e.jaExecutou) {
                    e.jaExecutou = true;
                    e.m.inicio = t;
                }
                --e.restante;
                ++e.quantumUsado;
                ++e.m.tempoDeCpu;
                ++r_.tempoOcupado;
                rotulo = executando_;
            }
        } else if (t >= primeiraChegada_) {
            ++r_.tempoOcioso;
        }

        if (!r_.gantt.empty() && r_.gantt.back().processo == rotulo) {
            r_.gantt.back().fim = t + 1;
        } else {
            r_.gantt.push_back({rotulo, t, t + 1});
        }

        for (Pcb& p : pcbs_) {
            if (p.estado == EstadoDaTarefa::Espera) {
                --p.restante;
                ++p.m.tempoDeEs;
            }
        }
        for (const int i : prontos_) {
            Pcb& p = pcbs_[static_cast<std::size_t>(i)];
            ++p.esperaContinua;
            p.m.maiorEsperaContinua = std::max(p.m.maiorEsperaContinua, p.esperaContinua);
            if (cfg_.envelhecimento && usaPrioridade() && cfg_.intervaloDeEnvelhecimento > 0 &&
                ++p.contadorDeEnvelhecimento >= cfg_.intervaloDeEnvelhecimento) {
                p.contadorDeEnvelhecimento = 0;
                melhorar(p, 1);
            }
        }
    }

    void fecharMetricas() {
        r_.inicio = primeiraChegada_;
        double somaT = 0.0, somaE = 0.0, somaR = 0.0;
        std::size_t n = 0;
        for (Pcb& p : pcbs_) {
            MetricasDeProcesso& m = p.m;
            if (m.terminou) {
                m.turnaround = m.termino - m.chegada;
                m.espera = m.turnaround - m.tempoDeCpu - m.tempoDeEs;
                m.resposta = m.inicio - m.chegada;
                somaT += m.turnaround;
                somaE += m.espera;
                somaR += m.resposta;
                r_.maiorEspera = std::max(r_.maiorEspera, m.espera);
                ++n;
            }
            r_.processos.push_back(m);
        }
        if (n > 0) {
            r_.turnaroundMedio = somaT / static_cast<double>(n);
            r_.esperaMedia = somaE / static_cast<double>(n);
            r_.respostaMedia = somaR / static_cast<double>(n);
        }
    }

    const ConfigDoEscalonadorDeCpu& cfg_;
    std::uint32_t primeiraChegada_{0};
    std::vector<NivelDeFila> niveis_;
    std::vector<Pcb> pcbs_;
    std::vector<int> prontos_;      ///< a fila de prontos, na ordem de entrada
    int executando_{-1};
    int ultimoNaCpu_{-1};
    std::uint32_t trocaRestante_{0};
    ResultadoDeEscalonamento r_;
};

void validarCarga(const std::vector<ProcessoDeCpu>& carga, const ConfigDoEscalonadorDeCpu& cfg) {
    if (carga.empty()) throw std::invalid_argument("carga vazia");
    for (const auto& p : carga) {
        if (p.rajadas.empty() || p.rajadas.size() % 2 == 0) {
            throw std::invalid_argument("processo '" + p.nome +
                                        "': as rajadas devem ser CPU,E/S,...,CPU (numero impar)");
        }
        for (const auto r : p.rajadas) {
            if (r == 0) {
                throw std::invalid_argument("processo '" + p.nome + "': rajada de duracao zero");
            }
        }
    }
    if (cfg.politica == PoliticaDeCpu::Circular && cfg.quantum == 0) {
        throw std::invalid_argument("o circular exige quantum maior que zero");
    }
    if (cfg.politica == PoliticaDeCpu::MultiplasFilasRealimentadas) {
        const bool algumZero = cfg.niveis.empty()
                                   ? cfg.quantum == 0
                                   : std::any_of(cfg.niveis.begin(), cfg.niveis.end(),
                                                 [](const NivelDeFila& n) { return n.quantum == 0; });
        if (algumZero) {
            throw std::invalid_argument("a realimentacao exige quantum maior que zero em todas as filas");
        }
    }
}

}  // namespace

ResultadoDeEscalonamento escalonarCpu(const std::vector<ProcessoDeCpu>& carga,
                                      const ConfigDoEscalonadorDeCpu& config) {
    validarCarga(carga, config);
    Simulacao s(carga, config);
    return s.executar();
}

// ---------------------------------------------------------------------------
// Gantt em texto
// ---------------------------------------------------------------------------
std::string ganttEmTexto(const ResultadoDeEscalonamento& r, std::size_t larguraMaxima) {
    if (r.gantt.empty()) return "(diagrama vazio)\n";
    const std::uint32_t total = r.gantt.back().fim;
    if (larguraMaxima < 20) larguraMaxima = 20;

    // Colunas por unidade: 3 se couber, depois 2, depois 1; acima disso, cada
    // coluna representa varias unidades.
    std::size_t colunas = 1;
    std::uint32_t unidadesPorColuna = 1;
    for (std::size_t c : {std::size_t{3}, std::size_t{2}, std::size_t{1}}) {
        colunas = c;
        if (static_cast<std::size_t>(total) * c + 1 <= larguraMaxima) break;
    }
    if (static_cast<std::size_t>(total) * colunas + 1 > larguraMaxima) {
        unidadesPorColuna = static_cast<std::uint32_t>(
            (total + larguraMaxima - 2) / (larguraMaxima - 1));
    }
    auto coluna = [&](std::uint32_t instante) -> std::size_t {
        return unidadesPorColuna > 1
                   ? static_cast<std::size_t>(instante / unidadesPorColuna)
                   : static_cast<std::size_t>(instante) * colunas;
    };

    std::string barra;
    std::string escala;
    std::size_t fimDaUltimaMarca = 0;
    auto marcar = [&](std::uint32_t instante, std::size_t col) {
        const std::string numero = std::to_string(instante);
        if (col < fimDaUltimaMarca && col != 0) return;
        if (escala.size() < col) escala.append(col - escala.size(), ' ');
        escala.resize(col);
        escala += numero;
        fimDaUltimaMarca = escala.size() + 1;
    };

    for (const auto& trecho : r.gantt) {
        std::size_t c0 = coluna(trecho.inicio);
        std::size_t c1 = coluna(trecho.fim);
        if (c0 < barra.size()) c0 = barra.size();
        if (c1 <= c0) c1 = c0 + 1;   // trecho curto em escala reduzida: ao menos a borda
        std::string rotulo;
        char preenchimento = ' ';
        if (trecho.processo == TrechoDeGantt::kOcioso) {
            preenchimento = '-';
        } else if (trecho.processo == TrechoDeGantt::kTroca) {
            preenchimento = '#';
        } else {
            rotulo = r.processos[static_cast<std::size_t>(trecho.processo)].nome;
        }
        barra.resize(c0, ' ');
        marcar(trecho.inicio, c0);
        barra += '|';
        std::string corpo(c1 - c0 - 1, preenchimento);
        for (std::size_t i = 0; i < rotulo.size() && i < corpo.size(); ++i) corpo[i] = rotulo[i];
        barra += corpo;
    }
    marcar(total, barra.size());
    barra += '|';

    std::string saida = barra + "\n" + escala + "\n";
    if (unidadesPorColuna > 1) {
        saida += "(escala reduzida: cada coluna vale " + std::to_string(unidadesPorColuna) +
                 " u.t.; trechos curtos aparecem so como borda)\n";
    }
    return saida;
}

// ---------------------------------------------------------------------------
// Carga em texto
// ---------------------------------------------------------------------------
namespace {

std::uint32_t lerNatural(const std::string& texto, std::size_t linha, const char* campo) {
    std::size_t usados = 0;
    unsigned long v = 0;
    try {
        if (texto.empty() || texto[0] == '-' || texto[0] == '+') throw std::invalid_argument("");
        v = std::stoul(texto, &usados, 10);
    } catch (const std::exception&) {
        usados = 0;
    }
    if (usados == 0 || usados != texto.size() || v > 0xFFFFFFFFul) {
        throw std::invalid_argument("linha " + std::to_string(linha) + ": " + campo + " '" +
                                    texto + "' nao e um numero natural");
    }
    return static_cast<std::uint32_t>(v);
}

int lerInteiro(const std::string& texto, std::size_t linha, const char* campo) {
    std::size_t usados = 0;
    int v = 0;
    try {
        v = std::stoi(texto, &usados, 10);
    } catch (const std::exception&) {
        usados = 0;
    }
    if (usados == 0 || usados != texto.size()) {
        throw std::invalid_argument("linha " + std::to_string(linha) + ": " + campo + " '" +
                                    texto + "' nao e um numero inteiro");
    }
    return v;
}

}  // namespace

std::vector<ProcessoDeCpu> lerCargaDeCpu(const std::string& texto) {
    std::vector<ProcessoDeCpu> carga;
    std::istringstream entrada(texto);
    std::string linha;
    std::size_t numero = 0;
    while (std::getline(entrada, linha)) {
        ++numero;
        const auto comentario = linha.find('#');
        if (comentario != std::string::npos) linha.resize(comentario);
        std::istringstream campos(linha);
        std::vector<std::string> t;
        for (std::string c; campos >> c;) t.push_back(c);
        if (t.empty()) continue;
        if (t.size() < 3 || t.size() > 5) {
            throw std::invalid_argument("linha " + std::to_string(numero) +
                                        ": esperado 'nome chegada rajadas [prioridade] [fila]'");
        }
        ProcessoDeCpu p;
        p.nome = t[0];
        p.chegada = lerNatural(t[1], numero, "chegada");
        std::size_t inicio = 0;
        while (true) {
            const auto virgula = t[2].find(',', inicio);
            const auto pedaco = t[2].substr(inicio, virgula == std::string::npos
                                                        ? std::string::npos
                                                        : virgula - inicio);
            const auto r = lerNatural(pedaco, numero, "rajada");
            if (r == 0) {
                throw std::invalid_argument("linha " + std::to_string(numero) +
                                            ": rajada de duracao zero");
            }
            p.rajadas.push_back(r);
            if (virgula == std::string::npos) break;
            inicio = virgula + 1;
        }
        if (p.rajadas.size() % 2 == 0) {
            throw std::invalid_argument("linha " + std::to_string(numero) +
                                        ": as rajadas devem ser CPU,E/S,...,CPU (numero impar)");
        }
        if (t.size() >= 4) p.prioridade = lerInteiro(t[3], numero, "prioridade");
        if (t.size() >= 5) p.fila = lerInteiro(t[4], numero, "fila");
        carga.push_back(std::move(p));
    }
    if (carga.empty()) throw std::invalid_argument("a carga nao tem nenhum processo");
    return carga;
}

// ---------------------------------------------------------------------------
// Cargas de demonstracao
// ---------------------------------------------------------------------------
std::vector<std::string> nomesDasCargasDeDemonstracao() {
    return {"exemplo", "cpu-io", "starvation"};
}

std::vector<ProcessoDeCpu> cargaDeDemonstracao(const std::string& nome) {
    if (nome == "exemplo") {
        // Cinco processos de rajada unica, chegadas escalonadas: a forma dos
        // exercicios de prova. Prioridade: menor numero = maior prioridade.
        // A fila (multiplas filas) separa sistema (0), interativos (1) e lote (2).
        return {
            {"P1", 0, {8}, 3, 2},
            {"P2", 1, {4}, 1, 1},
            {"P3", 2, {9}, 2, 2},
            {"P4", 3, {5}, 4, 1},
            {"P5", 4, {2}, 0, 0},
        };
    }
    if (nome == "cpu-io") {
        // Um CPU-bound (rajada longa unica) contra dois I/O-bound (rajadas de
        // CPU curtas separadas por esperas de E/S longas). E o par do slide 08:
        // a politica decide se o I/O-bound fica na fila atras do CPU-bound.
        return {
            {"CPU", 0, {18}, 2, 2},
            {"IO1", 0, {2, 5, 2, 5, 2, 5, 2}, 1, 1},
            {"IO2", 1, {1, 6, 1, 6, 1, 6, 1}, 1, 1},
        };
    }
    if (nome == "starvation") {
        // Um processo de lote (prioridade 4) e uma corrente de dez processos
        // de prioridade 1, um a cada 3 u.t., cada um com 3 u.t. de CPU: sempre
        // ha alguem melhor que o lote na fila. Sem envelhecimento, ele so roda
        // depois que a corrente acaba; com envelhecimento a cada 3 u.t., sua
        // prioridade chega a 1 no instante 9 e, no empate, vence por estar na
        // fila ha mais tempo.
        std::vector<ProcessoDeCpu> c;
        c.push_back({"LOTE", 0, {2}, 4, 2});
        for (std::uint32_t i = 0; i < 10; ++i) {
            c.push_back({"H" + std::to_string(i + 1), 3 * i, {3}, 1, 0});
        }
        return c;
    }
    throw std::invalid_argument("carga de demonstracao desconhecida: '" + nome +
                                "' (use exemplo, cpu-io ou starvation)");
}

}  // namespace disco
