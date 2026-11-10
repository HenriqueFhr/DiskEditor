// ---------------------------------------------------------------------------
// src/cli/comandos_cpu.cpp  -  cpu: escalonamento de PROCESSOS (slide 10)
//
//      cpu [--politica=NOME] [--quantum=N] [--carga=ARQUIVO|exemplo|cpu-io|starvation]
//          [--comparar] [--eventos] [--envelhecimento --intervalo=N] ...
//      cpu <imagem> --medir [--particao=N] [--politica=NOME | --comparar] ...
//
// Sem alvo, o comando resolve um exercicio: le a carga (processo, chegada,
// rajadas, prioridade, fila), executa o escalonador de CPU deterministico da
// camada 0 e imprime o diagrama de Gantt e a tabela turnaround / espera /
// resposta, com as medias, a utilizacao da CPU e o throughput.
//
// Com --medir, a carga nao e inventada: tres tarefas REAIS do DiskEditor sao
// executadas sobre a imagem, uma de cada vez, e as suas rajadas de CPU e de
// E/S sao CRONOMETRADAS. A fronteira entre as duas e exata: um decorador de
// dispositivo (`DispositivoCronometrado`, abaixo) anota o inicio e o fim de
// cada `lerSetores`; o tempo dentro das leituras e E/S, o tempo entre elas e
// CPU. As rajadas medidas sao entao convertidas em unidades de tempo e
// REPRODUZIDAS no simulador. Fica assim:
//
//      MEDIDO      a duracao de cada leitura e de cada trecho de processamento
//                  das tres tarefas, numa execucao sequencial, sem concorrencia
//      SIMULADO    a disputa das tres pela CPU sob cada politica: o simulador
//                  nao executa as tarefas de novo, so reproduz as rajadas
//
// As tarefas medidas:
//      TABELA   percorre a tabela de arquivos (decodifica diretorios ou a MFT)
//      LEITURA  le o primeiro cluster de cada arquivo e soma o slack - quase
//               tudo E/S: o I/O-bound
//      CRC32    le blocos do volume e calcula o CRC32 de cada um - quase tudo
//               processamento: o CPU-bound
// ---------------------------------------------------------------------------
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "disco/cli/comando.hpp"
#include "disco/nucleo/bytes.hpp"
#include "disco/nucleo/escalonador_cpu.hpp"

namespace disco::cli {
namespace {

using Relogio = std::chrono::steady_clock;

// ===========================================================================
// Medicao
// ===========================================================================

/// Decorador que cronometra as leituras. Fica no TOPO da pilha, e o volume e
/// montado sobre ele: toda leitura que as tarefas fazem passa por aqui. Nao
/// le nada por conta propria - so repassa ao dispositivo de baixo -, de modo
/// que a regra de que so a camada 1 toca o alvo continua valendo.
class DispositivoCronometrado final : public Dispositivo {
public:
    struct Intervalo {
        Relogio::time_point inicio;
        Relogio::time_point fim;
    };

    explicit DispositivoCronometrado(DispositivoPtr abaixo) : abaixo_(std::move(abaixo)) {}

    [[nodiscard]] const InfoDispositivo& info() const override { return abaixo_->info(); }

    void lerSetores(Lba inicio, std::size_t quantidade, std::span<std::byte> destino,
                    Prioridade prioridade) override {
        const auto t0 = Relogio::now();
        abaixo_->lerSetores(inicio, quantidade, destino, prioridade);
        if (gravando_) intervalos_.push_back({t0, Relogio::now()});
    }

    void escreverSetores(Lba inicio, std::size_t quantidade, std::span<const std::byte> origem,
                         Prioridade prioridade) override {
        abaixo_->escreverSetores(inicio, quantidade, origem, prioridade);
    }

    void sincronizar() override { abaixo_->sincronizar(); }

    void iniciar() {
        intervalos_.clear();
        gravando_ = true;
    }
    std::vector<Intervalo> parar() {
        gravando_ = false;
        return std::move(intervalos_);
    }

private:
    DispositivoPtr abaixo_;
    bool gravando_{false};
    std::vector<Intervalo> intervalos_;
};

/// Linha de tempo medida de uma tarefa: c0, e1, c1, e2, c2, ..., eN, cN, em
/// nanossegundos. Comeca e termina em CPU, como o modelo exige; um trecho de
/// CPU entre duas leituras seguidas pode ser quase zero.
struct TarefaMedida {
    std::string nome;
    std::string descricao;
    std::vector<std::uint64_t> linha;
    std::uint64_t nsDeCpu{0};
    std::uint64_t nsDeEs{0};
    std::size_t leituras{0};
    int prioridade{1};
    int fila{1};
};

template <typename Trabalho>
TarefaMedida medir(DispositivoCronometrado& cron, std::string nome, std::string descricao,
                   Trabalho&& trabalho) {
    TarefaMedida m;
    m.nome = std::move(nome);
    m.descricao = std::move(descricao);

    cron.iniciar();
    const auto t0 = Relogio::now();
    trabalho();
    const auto t1 = Relogio::now();
    const auto intervalos = cron.parar();

    auto ns = [](Relogio::duration d) {
        return static_cast<std::uint64_t>(
            std::max<std::int64_t>(0, std::chrono::duration_cast<std::chrono::nanoseconds>(d).count()));
    };
    auto cursor = t0;
    for (const auto& iv : intervalos) {
        const auto cpu = ns(iv.inicio - cursor);
        const auto es = ns(iv.fim - iv.inicio);
        m.linha.push_back(cpu);
        m.linha.push_back(es);
        m.nsDeCpu += cpu;
        m.nsDeEs += es;
        cursor = iv.fim;
    }
    const auto ultimo = ns(t1 - cursor);
    m.linha.push_back(ultimo);
    m.nsDeCpu += ultimo;
    m.leituras = intervalos.size();
    return m;
}

/// Reduz a linha de tempo a `grupos` pares (E/S, CPU), somando trechos
/// consecutivos, e converte para unidades de tempo. A agregacao e necessaria
/// porque uma tarefa real faz centenas de leituras; o que se preserva e a
/// PROPORCAO entre CPU e E/S de cada trecho e a ordem em que se alternam.
/// Rajadas menores que 1 u.t. sao arredondadas para 1, porque o modelo nao
/// admite rajada de duracao zero.
ProcessoDeCpu paraProcesso(const TarefaMedida& m, std::size_t grupos, double nsPorUnidade) {
    ProcessoDeCpu p;
    p.nome = m.nome;
    p.prioridade = m.prioridade;
    p.fila = m.fila;
    auto ut = [&](std::uint64_t ns) {
        const auto v = std::llround(static_cast<double>(ns) / nsPorUnidade);
        return static_cast<std::uint32_t>(std::max<long long>(1, v));
    };

    // linha = c0, e1, c1, ..., eN, cN: cada par (e_k, c_k) e uma leitura
    // seguida do processamento ate a proxima. Somando os pares de cada grupo,
    // c0, E1, C1, ..., EG, CG ja comeca e termina em CPU.
    const std::size_t pares = (m.linha.size() - 1) / 2;
    p.rajadas.push_back(ut(m.linha[0]));
    if (pares == 0) return p;
    grupos = std::max<std::size_t>(1, std::min(grupos, pares));
    std::vector<std::uint64_t> es(grupos, 0), cpu(grupos, 0);
    for (std::size_t k = 0; k < pares; ++k) {
        const std::size_t g = k * grupos / pares;
        es[g] += m.linha[1 + 2 * k];
        cpu[g] += m.linha[2 + 2 * k];
    }
    for (std::size_t g = 0; g < grupos; ++g) {
        p.rajadas.push_back(ut(es[g]));
        p.rajadas.push_back(ut(cpu[g]));
    }
    return p;
}

const char* perfilMedido(const TarefaMedida& m) {
    const auto total = m.nsDeCpu + m.nsDeEs;
    if (total == 0) return "indefinido";
    // O mesmo criterio do PCB do GerenciadorDeTarefas (slide 08): I/O-bound
    // e quem passa a maior parte do tempo esperando E/S.
    return static_cast<double>(m.nsDeEs) / static_cast<double>(total) >= 0.5 ? "I/O-bound"
                                                                              : "CPU-bound";
}

std::string textoDasRajadas(const ProcessoDeCpu& p) {
    std::string s;
    for (std::size_t i = 0; i < p.rajadas.size(); ++i) {
        if (i) s += ',';
        s += std::to_string(p.rajadas[i]);
    }
    return s;
}

/// Executa as tres tarefas sobre o alvo e devolve a carga medida.
std::vector<ProcessoDeCpu> medirCarga(const Argumentos& argsOriginais, double& nsPorUnidade) {
    // Sem cache de setores, por padrao: com o cache, a segunda leitura do
    // mesmo setor e uma copia em memoria, e o cronometro a contaria como E/S.
    Argumentos args = argsOriginais;
    if (!args.temOpcao("cache")) args.opcoes["cache"] = "0";

    auto pilha = abrirAlvo(args);
    auto cron = std::make_shared<DispositivoCronometrado>(pilha.topo);
    PilhaDeDispositivos cronometrada = pilha;
    cronometrada.topo = cron;
    auto volume = montarDaLinhaDeComando(args, cronometrada);
    const auto& v = volume.sistema->info();

    const auto grupos = static_cast<std::size_t>(std::max<long long>(1, args.opcaoNumero("grupos", 4)));
    const auto limiteMiB = static_cast<std::uint64_t>(std::max<long long>(1, args.opcaoNumero("limite-mib", 4)));

    std::vector<EntradaDeDiretorio> arquivos;
    std::vector<TarefaMedida> medidas;

    // TABELA: a travessia, com a decodificacao das entradas de diretorio.
    medidas.push_back(medir(*cron, "TABELA", "percorre a tabela de arquivos (decodifica diretorios)",
                            [&] {
                                volume.sistema->percorrerTudo([&](const EntradaDeDiretorio& e) {
                                    if (!e.ehDiretorio) arquivos.push_back(e);
                                    return true;
                                });
                            }));
    medidas.back().prioridade = 1;
    medidas.back().fila = 0;

    // LEITURA: o primeiro cluster de cada arquivo com dados, somando o slack.
    const auto spc = std::max<std::size_t>(1, static_cast<std::size_t>(v.setoresPorCluster));
    std::uint64_t slack = 0;
    std::size_t lidos = 0;
    std::size_t naoNulos = 0;
    medidas.push_back(medir(*cron, "LEITURA", "le o 1o cluster de cada arquivo e soma o slack", [&] {
        for (const auto& e : arquivos) {
            slack += e.slack();
            if (e.residente || e.primeiroCluster == 0 || e.tamanhoAlocadoEmBytes == 0) continue;
            const auto bytes = volume.dispositivo->ler(volume.sistema->lbaDoCluster(e.primeiroCluster),
                                                       spc, Prioridade::Lote);
            naoNulos += bytes[0] != std::byte{0} ? 1u : 0u;
            ++lidos;
        }
    }));
    medidas.back().prioridade = 1;
    medidas.back().fila = 1;

    // CRC32: blocos de 64 setores a partir do inicio do volume, ate o limite.
    const std::size_t setoresPorBloco = 64;
    const auto bps = volume.dispositivo->bytesPorSetor();
    const std::uint64_t totalDeSetores = std::min<std::uint64_t>(
        volume.dispositivo->totalDeSetores(), limiteMiB * 1024 * 1024 / bps);
    std::uint32_t crcAcumulado = 0;
    medidas.push_back(medir(*cron, "CRC32", "le blocos do volume e calcula o CRC32 de cada um", [&] {
        for (Lba l = 0; l + setoresPorBloco <= totalDeSetores; l += setoresPorBloco) {
            const auto bloco = volume.dispositivo->ler(l, setoresPorBloco, Prioridade::Lote);
            crcAcumulado ^= crc32(bloco);
        }
    }));
    medidas.back().prioridade = 2;
    medidas.back().fila = 2;

    // Unidade de tempo: por padrao, a que deixa a tarefa mais longa com cerca
    // de 40 u.t. - tamanho de exercicio, legivel no Gantt.
    std::uint64_t maior = 1;
    for (const auto& m : medidas) maior = std::max(maior, m.nsDeCpu + m.nsDeEs);
    nsPorUnidade = args.temOpcao("unidade-us")
                       ? 1000.0 * static_cast<double>(std::max<long long>(1, args.opcaoNumero("unidade-us", 1)))
                       : std::max(1.0, std::ceil(static_cast<double>(maior) / 40.0));

    std::printf("MEDICAO REAL sobre %s (%s, %s)\n", argsOriginais.posicionais[0].c_str(),
                v.sistemaDeArquivos.c_str(), tamanhoLegivel(volume.dispositivo->info().tamanhoEmBytes()).c_str());
    std::printf("  cache de setores %s\n  arquivos %zu, lidos %zu (%zu com 1o byte nao nulo), slack %s;"
                " CRC32 sobre %s (resultado %08X)\n",
                pilha.cache ? "LIGADO (as leituras repetidas sao copias em memoria)"
                            : "desligado (toda leitura vai ao arquivo de imagem)",
                arquivos.size(), lidos, naoNulos, tamanhoLegivel(slack).c_str(),
                tamanhoLegivel(totalDeSetores / setoresPorBloco * setoresPorBloco * bps).c_str(),
                crcAcumulado);
    std::printf("\n  %-8s %-48s %8s %11s %11s %7s %s\n", "tarefa", "o que faz", "leituras",
                "CPU (us)", "E/S (us)", "E/S %", "perfil medido");
    for (const auto& m : medidas) {
        const auto total = m.nsDeCpu + m.nsDeEs;
        std::printf("  %-8s %-48s %8zu %11.1f %11.1f %6.1f%% %s\n", m.nome.c_str(),
                    m.descricao.c_str(), m.leituras, static_cast<double>(m.nsDeCpu) / 1000.0,
                    static_cast<double>(m.nsDeEs) / 1000.0,
                    total ? 100.0 * static_cast<double>(m.nsDeEs) / static_cast<double>(total) : 0.0,
                    perfilMedido(m));
    }

    std::vector<ProcessoDeCpu> carga;
    for (const auto& m : medidas) carga.push_back(paraProcesso(m, grupos, nsPorUnidade));

    // A conversao para u.t. inteiras distorce as rajadas curtas: uma rajada de
    // poucos microssegundos vira 1 u.t. inteira. A tabela mostra o quanto.
    std::printf("\n  %-8s %22s %22s\n", "tarefa", "CPU u.t. medida/simul.",
                "E/S u.t. medida/simul.");
    for (std::size_t i = 0; i < medidas.size(); ++i) {
        std::printf("  %-8s %13.2f / %-6u %13.2f / %-6u\n", medidas[i].nome.c_str(),
                    static_cast<double>(medidas[i].nsDeCpu) / nsPorUnidade, carga[i].totalDeCpu(),
                    static_cast<double>(medidas[i].nsDeEs) / nsPorUnidade, carga[i].totalDeEs());
    }

    std::printf(
        "\n  1 u.t. = %.1f us. As linhas de tempo foram agregadas em ate %zu pares (E/S, CPU)\n"
        "  por tarefa, somando trechos consecutivos; rajadas abaixo de 1 u.t. viram 1 u.t.\n"
        "  Daqui em diante e SIMULACAO: as rajadas medidas acima sao reproduzidas no\n"
        "  escalonador de CPU, como se as tres tarefas disputassem um unico processador.\n",
        nsPorUnidade / 1000.0, grupos);
    return carga;
}

// ===========================================================================
// Impressao
// ===========================================================================

void imprimirCarga(const std::vector<ProcessoDeCpu>& carga) {
    std::printf("\nCARGA (formato de arquivo aceito por --carga)\n");
    std::printf("  # %-8s %-8s %-28s %-10s %s\n", "processo", "chegada", "rajadas CPU,E/S,...",
                "prioridade", "fila");
    for (const auto& p : carga) {
        std::printf("    %-8s %-8u %-28s %-10d %d\n", p.nome.c_str(), p.chegada,
                    textoDasRajadas(p).c_str(), p.prioridade, p.fila);
    }
}

std::string descreverConfig(const ConfigDoEscalonadorDeCpu& cfg) {
    std::string s = nomeDaPoliticaDeCpu(cfg.politica);
    s += politicaDeCpuEhPreemptiva(cfg.politica) ? " (preemptiva" : " (nao preemptiva";
    if (cfg.politica == PoliticaDeCpu::Circular) s += ", quantum " + std::to_string(cfg.quantum);
    if (cfg.politica == PoliticaDeCpu::MultiplasFilas ||
        cfg.politica == PoliticaDeCpu::MultiplasFilasRealimentadas) {
        std::vector<NivelDeFila> niveis = cfg.niveis;
        if (niveis.empty()) {
            const auto q = cfg.quantum;
            niveis = cfg.politica == PoliticaDeCpu::MultiplasFilas
                         ? std::vector<NivelDeFila>{{q}, {q}, {0}}
                         : std::vector<NivelDeFila>{{q}, {2 * q}, {4 * q}};
        }
        s += ", filas";
        for (std::size_t i = 0; i < niveis.size(); ++i) {
            s += i ? "/" : " ";
            s += niveis[i].quantum ? "q" + std::to_string(niveis[i].quantum) : "fifo";
        }
    }
    if (cfg.politica == PoliticaDeCpu::PrioridadeNaoPreemptiva ||
        cfg.politica == PoliticaDeCpu::PrioridadePreemptiva) {
        s += cfg.maiorNumeroEhMaiorPrioridade ? ", maior numero = maior prioridade"
                                              : ", menor numero = maior prioridade";
        if (cfg.envelhecimento) {
            s += ", envelhecimento a cada " + std::to_string(cfg.intervaloDeEnvelhecimento) + " u.t.";
        }
        if (cfg.acrescimoAoSairDaEspera) {
            s += ", acrescimo de " + std::to_string(cfg.acrescimoAoSairDaEspera) + " ao sair da espera";
        }
    }
    if (cfg.custoDaTrocaDeContexto) {
        s += ", troca de contexto custa " + std::to_string(cfg.custoDaTrocaDeContexto) + " u.t.";
    }
    return s + ")";
}

void imprimirTabela(const ResultadoDeEscalonamento& r) {
    std::printf("\n  %-8s %7s %6s %7s %5s %5s %10s %7s %8s %9s %6s\n", "processo", "chegada",
                "inicio", "termino", "CPU", "E/S", "turnaround", "espera", "resposta",
                "espera max", "preemp");
    for (const auto& m : r.processos) {
        std::printf("  %-8s %7u %6u %7u %5u %5u %10u %7u %8u %9u %6u\n", m.nome.c_str(), m.chegada,
                    m.inicio, m.termino, m.tempoDeCpu, m.tempoDeEs, m.turnaround, m.espera,
                    m.resposta, m.maiorEsperaContinua, m.preempcoes);
    }
    std::printf("  %-8s %7s %6s %7s %5s %5s %10.2f %7.2f %8.2f\n", "media", "", "", "", "", "",
                r.turnaroundMedio, r.esperaMedia, r.respostaMedia);
}

void imprimirResumo(const ResultadoDeEscalonamento& r) {
    const auto duracao = r.fim - r.inicio;
    std::printf("\n  utilizacao da CPU ........ %.1f%%  (%u u.t. ocupada de %u, de %u a %u)\n",
                100.0 * r.utilizacao(), r.tempoOcupado, duracao, r.inicio, r.fim);
    std::printf("  throughput ............... %.4f processos/u.t.  (%zu em %u u.t.)\n",
                r.throughput(), r.processos.size(), duracao);
    std::printf("  mudancas de contexto ..... %u%s\n", r.trocasDeContexto,
                r.tempoEmTroca ? (" (" + std::to_string(r.tempoEmTroca) + " u.t. em troca)").c_str()
                               : "");
    std::printf("  preempcoes ............... %u\n", r.preempcoes);
    std::printf("  CPU ociosa ............... %u u.t.\n", r.tempoOcioso);
    std::uint32_t promocoes = 0, rebaixamentos = 0;
    for (const auto& m : r.processos) {
        promocoes += m.promocoes;
        rebaixamentos += m.rebaixamentos;
    }
    if (r.politica == PoliticaDeCpu::MultiplasFilasRealimentadas) {
        std::printf("  realimentacao ............ %u rebaixamento(s), %u promocao(oes)\n",
                    rebaixamentos, promocoes);
    }
    if (r.interrompidoPeloLimite) {
        std::printf("  ATENCAO: simulacao interrompida no limite de tempo.\n");
    }
}

void imprimirEventos(const ResultadoDeEscalonamento& r) {
    std::printf("\nTRANSICOES DE ESTADO (nomes do slide 07)\n");
    for (const auto& ev : r.eventos) {
        std::printf("  t=%-5u %-8s %-22s %-9s -> %-9s %s\n", ev.instante,
                    r.processos[static_cast<std::size_t>(ev.processo)].nome.c_str(),
                    nomeDaTransicao(ev.transicao), nomeDoEstado(ev.de), nomeDoEstado(ev.para),
                    ev.detalhe.c_str());
    }
}

void imprimirComparacao(const std::vector<ProcessoDeCpu>& carga,
                        const ConfigDoEscalonadorDeCpu& base, std::size_t largura) {
    std::vector<ResultadoDeEscalonamento> resultados;
    for (const auto p : todasAsPoliticasDeCpu()) {
        ConfigDoEscalonadorDeCpu cfg = base;
        cfg.politica = p;
        cfg.niveis.clear();
        resultados.push_back(escalonarCpu(carga, cfg));
    }

    std::printf("\nDIAGRAMAS DE GANTT\n");
    for (const auto& r : resultados) {
        std::printf("\n  %s\n", descreverConfig(r.config).c_str());
        std::istringstream linhas(ganttEmTexto(r, largura));
        for (std::string l; std::getline(linhas, l);) std::printf("  %s\n", l.c_str());
    }

    std::printf("\nCOMPARACAO (mesma carga, %zu processos)\n\n", carga.size());
    std::printf("  %-22s %-6s %10s %8s %9s %9s %6s %7s %7s %10s\n", "politica", "preem.",
                "turnaround", "espera", "resposta", "espera max", "trocas", "preemp", "util.",
                "throughput");
    for (const auto& r : resultados) {
        std::uint32_t maxSeguida = 0;
        for (const auto& m : r.processos) maxSeguida = std::max(maxSeguida, m.maiorEsperaContinua);
        std::printf("  %-22s %-6s %10.2f %8.2f %9.2f %9u %6u %7u %6.1f%% %10.4f\n",
                    nomeDaPoliticaDeCpu(r.politica),
                    politicaDeCpuEhPreemptiva(r.politica) ? "sim" : "nao", r.turnaroundMedio,
                    r.esperaMedia, r.respostaMedia, maxSeguida, r.trocasDeContexto, r.preempcoes,
                    100.0 * r.utilizacao(), r.throughput());
    }
    std::printf(
        "\n  turnaround, espera e resposta sao medias em u.t.; 'espera max' e a maior\n"
        "  permanencia SEGUIDA de um processo na fila de prontos (indicio de starvation).\n");
}

// ===========================================================================
// O comando
// ===========================================================================

std::vector<NivelDeFila> lerNiveis(const std::string& texto) {
    std::vector<NivelDeFila> niveis;
    std::size_t inicio = 0;
    while (inicio <= texto.size()) {
        const auto virgula = texto.find(',', inicio);
        const auto pedaco = texto.substr(inicio, virgula == std::string::npos ? std::string::npos
                                                                               : virgula - inicio);
        niveis.push_back({static_cast<std::uint32_t>(Argumentos::numero(pedaco))});
        if (virgula == std::string::npos) break;
        inicio = virgula + 1;
    }
    return niveis;
}

std::vector<ProcessoDeCpu> carregar(const std::string& nome, std::string& origem) {
    for (const auto& demo : nomesDasCargasDeDemonstracao()) {
        if (demo == nome) {
            origem = "carga de demonstracao '" + nome + "'";
            return cargaDeDemonstracao(nome);
        }
    }
    // A carga e um arquivo de texto do usuario, nao o alvo: le-lo com
    // <fstream> nao fere a regra de que so a camada 1 toca o disco examinado.
    std::ifstream entrada(nome);
    if (!entrada) {
        throw std::invalid_argument("nao foi possivel abrir a carga '" + nome +
                                    "' (nem e uma das cargas exemplo, cpu-io, starvation)");
    }
    std::ostringstream texto;
    texto << entrada.rdbuf();
    origem = "arquivo '" + nome + "'";
    return lerCargaDeCpu(texto.str());
}

int comandoCpu(const Argumentos& args) {
    ConfigDoEscalonadorDeCpu cfg;
    cfg.politica = politicaDeCpuPorNome(args.opcao("politica", "fifo"));
    cfg.quantum = static_cast<std::uint32_t>(std::max<long long>(1, args.opcaoNumero("quantum", 4)));
    cfg.maiorNumeroEhMaiorPrioridade = args.temOpcao("maior-primeiro");
    cfg.envelhecimento = args.temOpcao("envelhecimento");
    cfg.intervaloDeEnvelhecimento =
        static_cast<std::uint32_t>(std::max<long long>(1, args.opcaoNumero("intervalo", 5)));
    cfg.acrescimoAoSairDaEspera = static_cast<int>(args.opcaoNumero("acrescimo", 0));
    cfg.custoDaTrocaDeContexto =
        static_cast<std::uint32_t>(std::max<long long>(0, args.opcaoNumero("troca", 0)));
    if (args.temOpcao("niveis")) cfg.niveis = lerNiveis(args.opcao("niveis"));
    const auto largura = static_cast<std::size_t>(std::max<long long>(40, args.opcaoNumero("largura", 100)));

    std::vector<ProcessoDeCpu> carga;
    std::string origem;
    if (args.temOpcao("medir")) {
        double nsPorUnidade = 1.0;
        carga = medirCarga(args, nsPorUnidade);
        char texto[64];
        std::snprintf(texto, sizeof texto, "medida (1 u.t. = %.1f us)", nsPorUnidade / 1000.0);
        origem = texto;
        if (args.temOpcao("salvar-carga")) {
            std::ofstream saida(args.opcao("salvar-carga"));
            saida << "# carga medida pelo disco-cli cpu --medir; 1 u.t. = " << nsPorUnidade / 1000.0
                  << " us\n# processo chegada rajadas prioridade fila\n";
            for (const auto& p : carga) {
                saida << p.nome << ' ' << p.chegada << ' ' << textoDasRajadas(p) << ' '
                      << p.prioridade << ' ' << p.fila << '\n';
            }
            std::printf("  carga gravada em %s\n", args.opcao("salvar-carga").c_str());
        }
    } else {
        carga = carregar(args.opcao("carga", "exemplo"), origem);
    }

    std::printf("\nESCALONAMENTO DE CPU - simulacao deterministica em unidades de tempo (u.t.)\n");
    std::printf("carga: %s, %zu processo(s)\n", origem.c_str(), carga.size());
    imprimirCarga(carga);

    if (args.temOpcao("comparar")) {
        imprimirComparacao(carga, cfg, largura);
    } else {
        const auto r = escalonarCpu(carga, cfg);
        std::printf("\nPOLITICA: %s\n", descreverConfig(cfg).c_str());
        std::printf("\nDIAGRAMA DE GANTT\n");
        std::istringstream linhas(ganttEmTexto(r, largura));
        for (std::string l; std::getline(linhas, l);) std::printf("  %s\n", l.c_str());
        std::printf("\nTABELA (turnaround = termino - chegada; espera = turnaround - CPU - E/S;\n"
                    "        resposta = inicio - chegada)\n");
        imprimirTabela(r);
        imprimirResumo(r);
        if (args.temOpcao("eventos")) imprimirEventos(r);
    }

    if (args.temOpcao("didatico")) {
        std::printf(
            "\nO slide 10 define o escalonador como a parte do sistema que escolhe, na\n"
            "fila de prontos, quem ocupa a CPU quando ela vaga. As nao preemptivas (FIFO,\n"
            "SJF, prioridade nao preemptiva) so decidem quando o processo larga a CPU; as\n"
            "preemptivas (SRTF, circular, prioridade preemptiva, multiplas filas) tambem a\n"
            "tomam: no fim do quantum ou quando chega alguem melhor. Cada mudanca de\n"
            "contexto e o overhead do slide; o tempo de espera e o turnaround sao os\n"
            "numeros cobrados nos exercicios.\n");
    }
    return 0;
}

const RegistraComando registro{{
    "cpu",
    "escalonamento de processos: Gantt e metricas das politicas do slide 10",
    "cpu [--politica=fifo|sjf|srtf|circular|prioridade|prioridade-preemptiva|multiplas-filas|"
    "realimentacao] [--quantum=N] [--carga=ARQUIVO|exemplo|cpu-io|starvation] [--comparar] "
    "[--eventos] [--envelhecimento --intervalo=N] [--acrescimo=N] [--troca=N] [--niveis=Q1,Q2,..] "
    "[--maior-primeiro] | cpu <imagem> --medir [--particao=N] [--unidade-us=N] [--grupos=N] "
    "[--limite-mib=N] [--salvar-carga=ARQ]",
    comandoCpu,
}};

}  // namespace
}  // namespace disco::cli
