#pragma once
// ---------------------------------------------------------------------------
// disco/dispositivo/cache_setores.hpp  -  CAMADA 1 (decorador)
//
// Cache de setores. E, ao mesmo tempo, tres coisas da ementa:
//
//  * o BUFFER CACHE da unidade de gerencia de arquivos ("verificar o cache
//    antes de ir ao disco"), com write-through ou atualizacao periodica;
//  * a MEMORIA VIRTUAL da unidade de gerencia de memoria: o cache tem um
//    numero fixo de MOLDURAS (frames); cada moldura guarda um BLOCO de
//    setores, que faz o papel da PAGINA; a tabela de molduras e a ETP, com
//    bit de validade, bit de modificacao (dirty) e bit de referencia;
//  * a FALTA DE PAGINA (page fault): um bloco pedido e ausente provoca ida ao
//    meio fisico (page in) e, se nao houver moldura livre, a escolha de uma
//    vitima por um algoritmo de SUBSTITUICAO, com eventual page out.
//
// Por isso o cache mede e expoe tudo: e dele que o modo didatico tira os
// numeros de taxa de acerto, de substituicoes e de conjunto de trabalho.
// ---------------------------------------------------------------------------

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "disco/dispositivo/dispositivo.hpp"

namespace disco {

/// Algoritmo de substituicao da moldura vitima. Os nomes seguem os slides da
/// unidade de gerencia de memoria.
enum class PoliticaDeSubstituicao {
    Aleatoria,      ///< Random: barato, sem criterio
    Fifo,           ///< primeiro a entrar, primeiro a sair
    Lru,            ///< menos recentemente usado
    Nru,            ///< nao recentemente usado (bits de referencia/modificacao)
    Lfu,            ///< menos frequentemente usado
    SegundaChance,  ///< FIFO com bit de referencia (algoritmo do relogio)
};

[[nodiscard]] std::string nomeDaPolitica(PoliticaDeSubstituicao p);
[[nodiscard]] PoliticaDeSubstituicao politicaPorNome(const std::string& nome);

/// Momento de propagar uma escrita ao meio fisico.
enum class PoliticaDeEscrita {
    WriteThrough,   ///< grava no cache e no meio, na mesma operacao
    Preguicosa,     ///< marca a moldura como modificada; grava na substituicao
                    ///< ou em sincronizar() - a "atualizacao periodica"
};

/// Numeros medidos pelo cache. Sao a materia-prima do modo didatico.
struct EstatisticasDeCache {
    std::uint64_t consultas{0};         ///< referencias a blocos
    std::uint64_t acertos{0};           ///< encontrados em moldura valida
    std::uint64_t faltas{0};            ///< faltas de pagina (page fault)
    std::uint64_t substituicoes{0};     ///< molduras tomadas de outro bloco
    std::uint64_t escritasDeVolta{0};   ///< page out de moldura modificada
    std::uint64_t blocosLidosDoMeio{0};
    std::uint64_t bytesLidosDoMeio{0};
    std::uint64_t bytesServidosDoCache{0};
    std::size_t molduras{0};
    std::size_t moldurasOcupadas{0};
    std::size_t blocosDistintosReferenciados{0};  ///< estimativa do conjunto de trabalho

    [[nodiscard]] double taxaDeAcerto() const {
        return consultas ? static_cast<double>(acertos) / static_cast<double>(consultas) : 0.0;
    }
    /// Bytes que o cache evitou de buscar no meio fisico.
    [[nodiscard]] std::uint64_t bytesEconomizados() const { return bytesServidosDoCache; }
};

/// Estado de uma moldura, para a tela que mostra a "tabela de paginas".
struct MolduraDeCache {
    std::size_t indice{0};
    bool valida{false};         ///< bit de validade da ETP
    bool modificada{false};     ///< dirty bit
    bool referenciada{false};   ///< bit de referencia (NRU / segunda chance)
    Lba primeiroSetor{0};       ///< "numero da pagina virtual" residente
    std::uint64_t acessos{0};   ///< contador do LFU
    std::uint64_t ultimoAcesso{0};  ///< marca de tempo logica do LRU
};

/// Cache de setores que envolve outro `Dispositivo`.
/// E seguro para uso por varias threads ao mesmo tempo: a tabela de molduras e
/// a REGIAO CRITICA do programa, protegida por exclusao mutua.
class CacheDeSetores final : public Dispositivo {
public:
    struct Config {
        std::size_t setoresPorBloco{8};     ///< 8 x 512 B = 4 KiB (o cluster do C:)
        std::size_t molduras{1024};         ///< 1024 x 4 KiB = 4 MiB de cache
        PoliticaDeSubstituicao substituicao{PoliticaDeSubstituicao::Lru};
        PoliticaDeEscrita escrita{PoliticaDeEscrita::WriteThrough};
    };

    CacheDeSetores(DispositivoPtr abaixo, Config config);
    ~CacheDeSetores() override;

    [[nodiscard]] const InfoDispositivo& info() const override;

    void lerSetores(Lba inicio, std::size_t quantidade, std::span<std::byte> destino,
                    Prioridade prioridade) override;
    void escreverSetores(Lba inicio, std::size_t quantidade,
                         std::span<const std::byte> origem, Prioridade prioridade) override;
    void sincronizar() override;

    [[nodiscard]] EstatisticasDeCache estatisticas() const;
    [[nodiscard]] std::vector<MolduraDeCache> molduras() const;
    [[nodiscard]] const Config& config() const;

    /// Troca o algoritmo de substituicao em tempo de execucao, para que a tela
    /// possa comparar politicas sobre a mesma sequencia de referencias.
    void trocarPolitica(PoliticaDeSubstituicao nova);
    /// Esvazia o cache (grava as molduras modificadas) e zera as estatisticas.
    void esvaziar();
    void zerarEstatisticas();

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

}  // namespace disco
