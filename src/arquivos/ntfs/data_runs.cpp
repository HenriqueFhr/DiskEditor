// ---------------------------------------------------------------------------
// src/arquivos/ntfs/data_runs.cpp  -  a lista de data runs
//
// A lista de data runs e a ALOCACAO INDEXADA do slide 15 em sua forma mais
// economica. Em vez de uma tabela com um ponteiro por bloco (como o i-node do
// UNIX) ou de um ponteiro por bloco espalhado pelos proprios blocos (como a
// FAT), o NTFS guarda uma lista de PARES (comprimento, deslocamento) - isto e,
// uma tabela de extensoes, exatamente a "tabela de segmentos" que os slides
// apresentam como terceira forma de anotar espaco.
//
// O formato e compacto a ponto de ser hostil:
//
//   byte de cabecalho:  nibble alto = largura, em bytes, do DESLOCAMENTO
//                       nibble baixo = largura, em bytes, do COMPRIMENTO
//   depois:             comprimento (sem sinal, little-endian)
//                       deslocamento (COM SINAL, little-endian)
//   cabecalho 0x00:     fim da lista
//
// Tres surpresas:
//
//  1. o deslocamento e RELATIVO ao LCN do run ANTERIOR, e tem sinal. Um
//     arquivo pode voltar no disco: 0x21 0x02 0xFC 0xFF e "2 clusters, 4
//     clusters ANTES do run anterior". Interpretar como absoluto apontaria
//     para um LCN gigantesco;
//  2. largura de deslocamento igual a ZERO significa BURACO de arquivo
//     esparso. Nao e um run no LCN 0 (que pertence ao $Boot): e a ausencia de
//     alocacao. O arquivo ocupa VCN, mas nao ocupa cluster;
//  3. as larguras sao minimas, nao fixas - cada run pode ter larguras
//     diferentes, o que e o motivo de `leLeLargura` existir.
// ---------------------------------------------------------------------------
#include "disco/arquivos/ntfs.hpp"

#include <algorithm>
#include <cstdio>
#include <limits>

namespace disco::ntfs {
namespace {

std::string dec(std::int64_t v) {
    char s[32];
    std::snprintf(s, sizeof s, "%lld", static_cast<long long>(v));
    return s;
}

/// Quantos bytes, no minimo, bastam para representar `v` sem sinal.
std::size_t larguraSemSinal(std::uint64_t v) {
    std::size_t n = 1;
    while (n < 8 && (v >> (8 * n)) != 0) ++n;
    return n;
}

/// Quantos bytes, no minimo, bastam para representar `v` COM sinal. Precisa de
/// um byte a mais quando o bit mais alto do ultimo byte usado esta ligado, ou
/// o valor seria lido com o sinal trocado.
std::size_t larguraComSinal(std::int64_t v) {
    std::size_t n = 1;
    while (n < 8) {
        const std::int64_t min = -(std::int64_t{1} << (8 * n - 1));
        const std::int64_t max = (std::int64_t{1} << (8 * n - 1)) - 1;
        if (v >= min && v <= max) break;
        ++n;
    }
    return n;
}

}  // namespace

std::vector<FaixaDeClusters> decodificarDataRuns(std::span<const std::byte> lista,
                                                 std::uint64_t vcnInicial,
                                                 std::uint32_t bytesPorCluster,
                                                 std::vector<std::string>& achados) {
    std::vector<FaixaDeClusters> faixas;
    std::size_t p = 0;
    std::int64_t lcnCorrente = 0;   // acumulador dos deslocamentos relativos
    std::uint64_t vcn = vcnInicial;

    while (p < lista.size()) {
        const auto cabecalho = std::to_integer<std::uint8_t>(lista[p]);
        if (cabecalho == 0) break;  // fim normal da lista

        const std::size_t larguraDoComprimento = cabecalho & 0x0F;
        const std::size_t larguraDoDeslocamento = (cabecalho >> 4) & 0x0F;
        ++p;

        if (larguraDoComprimento == 0) {
            achados.push_back(
                "data run com largura de comprimento zero: lista truncada");
            break;
        }
        if (larguraDoComprimento > 8 || larguraDoDeslocamento > 8) {
            achados.push_back("data run com largura maior que 8 bytes: lista invalida");
            break;
        }
        if (p + larguraDoComprimento + larguraDoDeslocamento > lista.size()) {
            achados.push_back("lista de data runs termina no meio de um run");
            break;
        }

        const std::uint64_t comprimento = leLeLargura(lista, p, larguraDoComprimento);
        p += larguraDoComprimento;

        FaixaDeClusters faixa;
        faixa.quantidadeDeClusters = comprimento;
        faixa.offsetNoArquivo = vcn * bytesPorCluster;

        if (larguraDoDeslocamento == 0) {
            // BURACO. O arquivo esparso reserva VCN sem reservar cluster: ler
            // aqui deve devolver zeros, e o espaco nao conta como ocupado.
            faixa.esparsa = true;
            faixa.primeiroCluster = 0;
        } else {
            const std::int64_t delta =
                leLeLarguraComSinal(lista, p, larguraDoDeslocamento);
            p += larguraDoDeslocamento;
            // A soma e feita com conferencia de estouro: somar dois int64 que
            // estouram e comportamento indefinido em C++, e um deslocamento
            // forjado de +2^63-1 basta para isso.
            constexpr std::int64_t kMaior = std::numeric_limits<std::int64_t>::max();
            constexpr std::int64_t kMenor = std::numeric_limits<std::int64_t>::min();
            if ((delta > 0 && lcnCorrente > kMaior - delta) ||
                (delta < 0 && lcnCorrente < kMenor - delta)) {
                achados.push_back("data run com deslocamento que estoura 64 bits: "
                                  "lista invalida");
                break;
            }
            lcnCorrente += delta;
            if (lcnCorrente < 0) {
                achados.push_back("data run aponta para LCN negativo (" +
                                  dec(lcnCorrente) +
                                  "): deslocamento relativo inconsistente");
                break;
            }
            faixa.primeiroCluster = static_cast<Cluster>(lcnCorrente);
        }

        if (comprimento == 0) {
            achados.push_back("data run de comprimento zero ignorado");
            continue;
        }
        if (comprimento > ~std::uint64_t{0} - vcn) {
            achados.push_back("data runs cujo VCN acumulado estoura 64 bits: "
                              "lista invalida");
            break;
        }
        vcn += comprimento;
        faixas.push_back(faixa);
    }

    return faixas;
}

std::vector<std::byte> codificarDataRuns(const std::vector<FaixaDeClusters>& faixas) {
    std::vector<std::byte> saida;
    std::int64_t lcnCorrente = 0;

    for (const auto& faixa : faixas) {
        if (faixa.quantidadeDeClusters == 0) continue;

        const std::size_t lc = larguraSemSinal(faixa.quantidadeDeClusters);
        std::size_t ld = 0;
        std::int64_t delta = 0;
        if (!faixa.esparsa) {
            delta = static_cast<std::int64_t>(faixa.primeiroCluster) - lcnCorrente;
            ld = larguraComSinal(delta);
            lcnCorrente = static_cast<std::int64_t>(faixa.primeiroCluster);
        }

        saida.push_back(static_cast<std::byte>((ld << 4) | lc));
        for (std::size_t i = 0; i < lc; ++i) {
            saida.push_back(
                static_cast<std::byte>((faixa.quantidadeDeClusters >> (8 * i)) & 0xFF));
        }
        for (std::size_t i = 0; i < ld; ++i) {
            saida.push_back(static_cast<std::byte>(
                (static_cast<std::uint64_t>(delta) >> (8 * i)) & 0xFF));
        }
    }
    saida.push_back(std::byte{0});   // cabecalho zero: fim da lista
    return saida;
}

}  // namespace disco::ntfs
