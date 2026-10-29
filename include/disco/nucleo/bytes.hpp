#pragma once
// ---------------------------------------------------------------------------
// disco/nucleo/bytes.hpp  -  leitura e escrita de campos crus
//
// Todo o programa interpreta bytes vindos do disco. Este cabecalho concentra
// essa interpretacao num lugar so, por tres motivos academicos:
//
//  1. o disco grava inteiros em LITTLE-ENDIAN; o codigo nao assume que a
//     maquina tambem seja, e monta o valor byte a byte;
//  2. os campos das estruturas de disco (MBR, GPT, BPB, registro MFT) NAO sao
//     alinhados, logo nao se pode sobrepor um struct do C a eles com seguranca
//     portavel - le-se por deslocamento explicito;
//  3. toda leitura confere limites e lanca excecao, em vez de ler lixo. E o
//     equivalente, em espaco de usuario, da "violacao de limites" (access
//     violation) estudada na unidade de gerencia de memoria.
// ---------------------------------------------------------------------------

#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace disco {

/// Endereco de setor, contado a partir de zero (Logical Block Addressing).
using Lba = std::uint64_t;

/// Erro de interpretacao de uma estrutura de disco.
class ErroDeEstrutura : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// Confere se [offset, offset+tamanho) cabe no buffer. Lanca se nao couber.
void exigeFaixa(std::span<const std::byte> buf, std::size_t offset,
                std::size_t tamanho, const char* contexto);

/// Le um inteiro little-endian de `sizeof(T)` bytes no deslocamento dado.
template <typename T>
[[nodiscard]] T leLe(std::span<const std::byte> buf, std::size_t offset) {
    static_assert(std::is_integral_v<T>, "leLe serve para tipos inteiros");
    exigeFaixa(buf, offset, sizeof(T), "leLe");
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        v |= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(buf[offset + i]))
             << (8 * i);
    }
    return static_cast<T>(v);
}

/// Le um inteiro little-endian de largura arbitraria (1 a 8 bytes).
/// Usado pelos `data runs` do NTFS, cujos campos tem largura variavel.
[[nodiscard]] std::uint64_t leLeLargura(std::span<const std::byte> buf,
                                        std::size_t offset, std::size_t largura);

/// Idem, porem com extensao de sinal - os deslocamentos de LCN do NTFS sao
/// inteiros com sinal de largura variavel.
[[nodiscard]] std::int64_t leLeLarguraComSinal(std::span<const std::byte> buf,
                                               std::size_t offset, std::size_t largura);

/// Grava um inteiro little-endian no deslocamento dado.
template <typename T>
void escreveLe(std::span<std::byte> buf, std::size_t offset, T valor) {
    static_assert(std::is_integral_v<T>, "escreveLe serve para tipos inteiros");
    exigeFaixa({buf.data(), buf.size()}, offset, sizeof(T), "escreveLe");
    auto v = static_cast<std::uint64_t>(valor);
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        buf[offset + i] = static_cast<std::byte>((v >> (8 * i)) & 0xFF);
    }
}

/// CRC-32 (polinomio 0xEDB88320, o mesmo do zlib). Exigido pela GPT, que
/// guarda o CRC do proprio cabecalho e o do vetor de entradas de particao.
[[nodiscard]] std::uint32_t crc32(std::span<const std::byte> dados);

/// GUID de 16 bytes, no formato misto da especificacao UEFI: os tres
/// primeiros campos sao little-endian, os dois ultimos sao big-endian.
struct Guid {
    std::uint8_t octetos[16]{};

    [[nodiscard]] static Guid ler(std::span<const std::byte> buf, std::size_t offset);
    /// Formato canonico 8-4-4-4-12, em maiusculas.
    [[nodiscard]] std::string texto() const;
    [[nodiscard]] bool nulo() const;
    [[nodiscard]] bool operator==(const Guid& outro) const;
};

/// Converte UTF-16LE (nomes de particao da GPT, nomes longos de FAT e NTFS)
/// para UTF-8. `unidades` e a quantidade de unidades de 16 bits, nao de bytes.
[[nodiscard]] std::string utf16ParaUtf8(std::span<const std::byte> buf,
                                        std::size_t offset, std::size_t unidades);

/// Converte um timestamp do Windows (100 ns desde 01/01/1601 UTC) para texto
/// ISO 8601. Usado pelo NTFS. Devolve "-" para zero.
[[nodiscard]] std::string dataHoraWindows(std::uint64_t cemNanos);

/// Converte data e hora no formato da FAT (dois campos de 16 bits) para texto.
[[nodiscard]] std::string dataHoraFat(std::uint16_t data, std::uint16_t hora);

/// Formata uma quantidade de bytes de forma legivel (KiB, MiB, GiB, TiB).
[[nodiscard]] std::string tamanhoLegivel(std::uint64_t bytes);

}  // namespace disco
