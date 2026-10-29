// ---------------------------------------------------------------------------
// src/dispositivo/cache_setores.cpp  -  camada 1: o cache como memoria virtual
//
// Este arquivo e a unidade de gerencia de memoria do trabalho, aplicada ao
// disco. A correspondencia com os slides e literal, e os nomes foram escolhidos
// para que ela seja verificavel linha a linha:
//
//      pagina virtual ....... BLOCO de `setoresPorBloco` setores
//      moldura (frame) ...... uma entrada de `quadros_`
//      tabela de paginas .... o vetor `quadros_` inteiro
//      ETP .................. MolduraDeCache: valida, modificada, referenciada
//      page fault ........... EstatisticasDeCache::faltas
//      page in .............. blocosLidosDoMeio
//      page out ............. escritasDeVolta
//      working set .......... blocosDistintosReferenciados
//
// A tabela de molduras e a REGIAO CRITICA do programa: varias tarefas do
// GerenciadorDeTarefas consultam o mesmo cache ao mesmo tempo. Ela e protegida
// por um unico mutex, e a ida ao meio fisico acontece COM a trava na mao - de
// proposito. Soltar a trava durante o page in deixaria duas tarefas carregarem
// o mesmo bloco em molduras diferentes, e a tabela de paginas passaria a ter
// duas entradas para a mesma pagina, o que nenhuma MMU admite.
// ---------------------------------------------------------------------------
#include "disco/dispositivo/cache_setores.hpp"

#include <algorithm>
#include <cstdio>
#include <mutex>
#include <random>
#include <set>
#include <utility>

namespace disco {

std::string nomeDaPolitica(PoliticaDeSubstituicao p) {
    switch (p) {
        case PoliticaDeSubstituicao::Aleatoria:     return "aleatoria";
        case PoliticaDeSubstituicao::Fifo:          return "fifo";
        case PoliticaDeSubstituicao::Lru:           return "lru";
        case PoliticaDeSubstituicao::Nru:           return "nru";
        case PoliticaDeSubstituicao::Lfu:           return "lfu";
        case PoliticaDeSubstituicao::SegundaChance: return "segunda-chance";
    }
    return "?";
}

PoliticaDeSubstituicao politicaPorNome(const std::string& nome) {
    if (nome == "aleatoria" || nome == "random")       return PoliticaDeSubstituicao::Aleatoria;
    if (nome == "fifo")                                return PoliticaDeSubstituicao::Fifo;
    if (nome == "lru")                                 return PoliticaDeSubstituicao::Lru;
    if (nome == "nru")                                 return PoliticaDeSubstituicao::Nru;
    if (nome == "lfu")                                 return PoliticaDeSubstituicao::Lfu;
    if (nome == "segunda-chance" || nome == "relogio" || nome == "clock")
        return PoliticaDeSubstituicao::SegundaChance;
    throw ErroDeDispositivo("politica de substituicao desconhecida: '" + nome + "'");
}

namespace {

/// Uma moldura: a ETP (`meta`) mais a pagina residente (`dados`).
struct Quadro {
    MolduraDeCache meta;
    std::vector<std::byte> dados;
    std::size_t setores{0};         ///< pode ser < setoresPorBloco no fim do meio
    std::uint64_t ordemDeEntrada{0};///< marca de carga, usada pelo FIFO
};

}  // namespace

// ---------------------------------------------------------------------------

struct CacheDeSetores::Impl {
    DispositivoPtr abaixo;
    Config cfg;
    InfoDispositivo info;

    mutable std::mutex mtx;             ///< REGIAO CRITICA: a tabela de molduras
    std::vector<Quadro> quadros;
    std::uint64_t relogioLogico{0};     ///< marca de tempo do LRU
    std::uint64_t cargas{0};            ///< marca de entrada do FIFO
    std::size_t agulha{0};              ///< ponteiro do relogio (segunda chance)
    std::mt19937 sorteio{0xD15C0DEu};   ///< semente fixa: o experimento e repetivel
    EstatisticasDeCache est;
    std::set<Lba> blocosVistos;         ///< estimativa do conjunto de trabalho

    [[nodiscard]] std::size_t bytesPorSetor() const { return info.bytesPorSetorLogico; }

    /// Primeiro setor do bloco que contem `lba`. E o "numero da pagina".
    [[nodiscard]] Lba inicioDoBloco(Lba lba) const {
        const auto spb = static_cast<std::uint64_t>(cfg.setoresPorBloco);
        return (lba / spb) * spb;
    }

    /// Quantos setores o bloco realmente tem. O ultimo bloco do meio pode ser
    /// PARCIAL: num meio de 1003 setores com bloco de 8, o bloco que comeca no
    /// LBA 1000 tem apenas 3 setores. Pedir os 8 estouraria o fim da midia e
    /// faria o dispositivo de baixo lancar - por isso o bloco e truncado aqui.
    [[nodiscard]] std::size_t setoresDoBloco(Lba inicio) const {
        const std::uint64_t restante = info.totalDeSetores - inicio;
        const auto spb = static_cast<std::uint64_t>(cfg.setoresPorBloco);
        return static_cast<std::size_t>(std::min(spb, restante));
    }

    [[nodiscard]] std::size_t localizar(Lba inicioDeBloco) const {
        for (std::size_t i = 0; i < quadros.size(); ++i) {
            if (quadros[i].meta.valida && quadros[i].meta.primeiroSetor == inicioDeBloco) {
                return i;
            }
        }
        return quadros.size();
    }

    /// Escolhe a moldura vitima. Cada ramo e um algoritmo dos slides.
    [[nodiscard]] std::size_t escolherVitima() {
        // Enquanto houver moldura invalida (livre) nao ha substituicao: e a
        // fase de carga, aquela em que a taxa de page fault e maxima.
        for (std::size_t i = 0; i < quadros.size(); ++i) {
            if (!quadros[i].meta.valida) return i;
        }

        switch (cfg.substituicao) {
            case PoliticaDeSubstituicao::Aleatoria: {
                std::uniform_int_distribution<std::size_t> dist(0, quadros.size() - 1);
                return dist(sorteio);
            }
            case PoliticaDeSubstituicao::Fifo: {
                std::size_t melhor = 0;
                for (std::size_t i = 1; i < quadros.size(); ++i) {
                    if (quadros[i].ordemDeEntrada < quadros[melhor].ordemDeEntrada) melhor = i;
                }
                return melhor;
            }
            case PoliticaDeSubstituicao::Lru: {
                std::size_t melhor = 0;
                for (std::size_t i = 1; i < quadros.size(); ++i) {
                    if (quadros[i].meta.ultimoAcesso < quadros[melhor].meta.ultimoAcesso) {
                        melhor = i;
                    }
                }
                return melhor;
            }
            case PoliticaDeSubstituicao::Nru: {
                // NRU classifica em quatro classes por (referenciada, modificada).
                // O bit de referencia so faz sentido se alguem o apagar de vez em
                // quando - num SO real e o temporizador. Aqui a varredura de
                // limpeza acontece quando TODAS as molduras estao referenciadas,
                // que e justamente o instante em que o bit perdeu poder de
                // discriminacao.
                const bool todasReferenciadas =
                    std::all_of(quadros.begin(), quadros.end(),
                                [](const Quadro& q) { return q.meta.referenciada; });
                if (todasReferenciadas) {
                    for (Quadro& q : quadros) q.meta.referenciada = false;
                }
                for (int classe = 0; classe < 4; ++classe) {
                    const bool ref = (classe & 0b10) != 0;
                    const bool mod = (classe & 0b01) != 0;
                    for (std::size_t i = 0; i < quadros.size(); ++i) {
                        if (quadros[i].meta.referenciada == ref &&
                            quadros[i].meta.modificada == mod) {
                            return i;
                        }
                    }
                }
                return 0;
            }
            case PoliticaDeSubstituicao::Lfu: {
                std::size_t melhor = 0;
                for (std::size_t i = 1; i < quadros.size(); ++i) {
                    if (quadros[i].meta.acessos < quadros[melhor].meta.acessos) melhor = i;
                }
                return melhor;
            }
            case PoliticaDeSubstituicao::SegundaChance: {
                // Algoritmo do relogio: FIFO que perdoa quem foi referenciado,
                // ao custo de apagar o bit. Em no maximo uma volta completa
                // alguma moldura tem o bit zerado, logo o laco termina.
                for (std::size_t voltas = 0; voltas < 2 * quadros.size() + 1; ++voltas) {
                    Quadro& q = quadros[agulha];
                    const std::size_t aqui = agulha;
                    agulha = (agulha + 1) % quadros.size();
                    if (!q.meta.referenciada) return aqui;
                    q.meta.referenciada = false;
                }
                return agulha;
            }
        }
        return 0;
    }

    /// Page out: devolve ao meio uma moldura modificada.
    void gravarQuadro(Quadro& q) {
        if (!q.meta.valida || !q.meta.modificada) return;
        abaixo->escreverSetores(q.meta.primeiroSetor, q.setores, q.dados,
                                Prioridade::Normal);
        q.meta.modificada = false;
        ++est.escritasDeVolta;
    }

    /// Devolve o indice da moldura que contem o bloco, carregando-o se preciso.
    /// Contabiliza acerto ou FALTA DE PAGINA. Chamar com a trava na mao.
    std::size_t residir(Lba inicioDeBloco, bool contarConsulta) {
        if (contarConsulta) {
            ++est.consultas;
            blocosVistos.insert(inicioDeBloco);
        }

        const std::size_t achado = localizar(inicioDeBloco);
        if (achado != quadros.size()) {
            ++est.acertos;
            Quadro& q = quadros[achado];
            q.meta.referenciada = true;         // bit de referencia (NRU/relogio)
            ++q.meta.acessos;                   // contador do LFU
            q.meta.ultimoAcesso = ++relogioLogico;  // marca de tempo do LRU
            return achado;
        }

        ++est.faltas;                           // page fault
        const std::size_t vitima = escolherVitima();
        Quadro& q = quadros[vitima];
        if (q.meta.valida) {
            ++est.substituicoes;
            gravarQuadro(q);                    // page out, se estava suja
        }

        const std::size_t setores = setoresDoBloco(inicioDeBloco);
        q.dados.assign(setores * bytesPorSetor(), std::byte{});
        abaixo->lerSetores(inicioDeBloco, setores, q.dados, Prioridade::Normal);  // page in
        ++est.blocosLidosDoMeio;
        est.bytesLidosDoMeio += q.dados.size();

        q.setores = setores;
        q.ordemDeEntrada = ++cargas;
        q.meta.valida = true;
        q.meta.modificada = false;
        q.meta.referenciada = true;
        q.meta.primeiroSetor = inicioDeBloco;
        q.meta.acessos = 1;
        q.meta.ultimoAcesso = ++relogioLogico;
        return vitima;
    }
};

// ---------------------------------------------------------------------------

CacheDeSetores::CacheDeSetores(DispositivoPtr abaixo, Config config)
    : d(std::make_unique<Impl>()) {
    if (!abaixo) throw ErroDeDispositivo("cache de setores sem dispositivo abaixo");
    if (config.setoresPorBloco == 0) {
        throw ErroDeDispositivo("o bloco do cache precisa ter ao menos um setor");
    }
    d->abaixo = std::move(abaixo);
    d->cfg = config;
    d->info = d->abaixo->info();
    d->quadros.resize(config.molduras);
    for (std::size_t i = 0; i < d->quadros.size(); ++i) {
        d->quadros[i].meta.indice = i;
    }
    d->est.molduras = config.molduras;
}

CacheDeSetores::~CacheDeSetores() {
    // Um cache preguicoso com molduras sujas que desaparece perde dados do
    // usuario; o destrutor e a ultima chance de fazer o page out.
    try {
        sincronizar();
    } catch (...) {
        // Destrutor nao propaga: o meio ja pode ter sido fechado.
    }
}

const InfoDispositivo& CacheDeSetores::info() const { return d->info; }

const CacheDeSetores::Config& CacheDeSetores::config() const { return d->cfg; }

void CacheDeSetores::lerSetores(Lba inicio, std::size_t quantidade,
                                std::span<std::byte> destino, Prioridade prioridade) {
    exigeSetoresValidos(inicio, quantidade);
    exigeBufferDeSetores(destino.size(), quantidade);

    const std::size_t bps = d->bytesPorSetor();

    if (d->cfg.molduras == 0) {
        // "Sem cache": o decorador continua na pilha (as telas de metrica
        // existem), mas nenhuma moldura significa nenhum acerto possivel -
        // toda referencia e falta de pagina. E a linha de base da comparacao.
        {
            std::lock_guard<std::mutex> trava(d->mtx);
            const Lba fim = inicio + quantidade;
            for (Lba b = d->inicioDoBloco(inicio); b < fim;
                 b += d->cfg.setoresPorBloco) {
                ++d->est.consultas;
                ++d->est.faltas;
                d->blocosVistos.insert(b);
            }
            ++d->est.blocosLidosDoMeio;
            d->est.bytesLidosDoMeio += destino.size();
        }
        d->abaixo->lerSetores(inicio, quantidade, destino, prioridade);
        return;
    }

    std::lock_guard<std::mutex> trava(d->mtx);
    std::size_t escrito = 0;
    Lba atual = inicio;
    while (escrito < quantidade * bps) {
        const Lba bloco = d->inicioDoBloco(atual);
        const std::size_t idx = d->residir(bloco, true);
        const Quadro& q = d->quadros[idx];

        const auto dentro = static_cast<std::size_t>(atual - bloco);
        const std::size_t disponiveis = q.setores - dentro;
        const std::size_t faltam = quantidade - static_cast<std::size_t>(atual - inicio);
        const std::size_t pegar = std::min(disponiveis, faltam);

        std::copy_n(q.dados.begin() + static_cast<std::ptrdiff_t>(dentro * bps),
                    pegar * bps,
                    destino.begin() + static_cast<std::ptrdiff_t>(escrito));

        // Bytes que o cache entregou sem ir ao meio: a economia da hierarquia
        // de memoria da unidade 2, medida em bytes.
        d->est.bytesServidosDoCache += pegar * bps;

        escrito += pegar * bps;
        atual += pegar;
    }
}

void CacheDeSetores::escreverSetores(Lba inicio, std::size_t quantidade,
                                     std::span<const std::byte> origem,
                                     Prioridade prioridade) {
    exigePermissaoDeEscrita();
    exigeSetoresValidos(inicio, quantidade);
    exigeBufferDeSetores(origem.size(), quantidade);

    if (d->cfg.molduras == 0) {
        d->abaixo->escreverSetores(inicio, quantidade, origem, prioridade);
        return;
    }

    const std::size_t bps = d->bytesPorSetor();
    std::lock_guard<std::mutex> trava(d->mtx);

    std::size_t consumido = 0;
    Lba atual = inicio;
    while (consumido < quantidade * bps) {
        const Lba bloco = d->inicioDoBloco(atual);
        // A moldura e trazida ao meio ANTES de ser alterada, mesmo numa
        // escrita: e o ciclo de gravacao da unidade 2 ("le o bloco inteiro,
        // altera os bytes, grava o bloco inteiro"), e e o que preserva os
        // setores vizinhos dentro do mesmo bloco.
        const std::size_t idx = d->residir(bloco, true);
        Quadro& q = d->quadros[idx];

        const auto dentro = static_cast<std::size_t>(atual - bloco);
        const std::size_t disponiveis = q.setores - dentro;
        const std::size_t faltam = quantidade - static_cast<std::size_t>(atual - inicio);
        const std::size_t pegar = std::min(disponiveis, faltam);

        std::copy_n(origem.begin() + static_cast<std::ptrdiff_t>(consumido), pegar * bps,
                    q.dados.begin() + static_cast<std::ptrdiff_t>(dentro * bps));
        q.meta.modificada = true;   // dirty bit

        if (d->cfg.escrita == PoliticaDeEscrita::WriteThrough) {
            // Grava so os setores pedidos, nao o bloco todo: write-through
            // propaga a alteracao, nao a moldura.
            d->abaixo->escreverSetores(
                atual, pegar,
                origem.subspan(consumido, pegar * bps), prioridade);
            q.meta.modificada = false;
        }

        consumido += pegar * bps;
        atual += pegar;
    }
}

void CacheDeSetores::sincronizar() {
    {
        std::lock_guard<std::mutex> trava(d->mtx);
        for (Quadro& q : d->quadros) d->gravarQuadro(q);
    }
    d->abaixo->sincronizar();
}

EstatisticasDeCache CacheDeSetores::estatisticas() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    EstatisticasDeCache copia = d->est;
    copia.molduras = d->cfg.molduras;
    copia.moldurasOcupadas = static_cast<std::size_t>(
        std::count_if(d->quadros.begin(), d->quadros.end(),
                      [](const Quadro& q) { return q.meta.valida; }));
    copia.blocosDistintosReferenciados = d->blocosVistos.size();
    return copia;
}

std::vector<MolduraDeCache> CacheDeSetores::molduras() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    std::vector<MolduraDeCache> retrato;
    retrato.reserve(d->quadros.size());
    for (const Quadro& q : d->quadros) retrato.push_back(q.meta);
    return retrato;
}

void CacheDeSetores::trocarPolitica(PoliticaDeSubstituicao nova) {
    std::lock_guard<std::mutex> trava(d->mtx);
    d->cfg.substituicao = nova;
    d->agulha = 0;
}

void CacheDeSetores::esvaziar() {
    {
        std::lock_guard<std::mutex> trava(d->mtx);
        for (Quadro& q : d->quadros) {
            d->gravarQuadro(q);
            const std::size_t indice = q.meta.indice;
            q = Quadro{};
            q.meta.indice = indice;
        }
        d->agulha = 0;
        d->relogioLogico = 0;
        d->cargas = 0;
        d->blocosVistos.clear();
        const EstatisticasDeCache zerada{};
        d->est = zerada;
        d->est.molduras = d->cfg.molduras;
    }
    d->abaixo->sincronizar();
}

void CacheDeSetores::zerarEstatisticas() {
    std::lock_guard<std::mutex> trava(d->mtx);
    const EstatisticasDeCache zerada{};
    d->est = zerada;
    d->est.molduras = d->cfg.molduras;
    d->blocosVistos.clear();
}

}  // namespace disco
