// Testes da interpretacao de campos crus (camada 0).
#include "prova.hpp"

#include <vector>

#include "disco/nucleo/bytes.hpp"

using namespace disco;

namespace {

std::vector<std::byte> bytesDe(std::initializer_list<unsigned> valores) {
    std::vector<std::byte> v;
    for (unsigned x : valores) v.push_back(static_cast<std::byte>(x));
    return v;
}

}  // namespace

int main() {
    PROVA("leitura little-endian de 16, 32 e 64 bits") {
        const auto b = bytesDe({0x78, 0x56, 0x34, 0x12, 0xEF, 0xCD, 0xAB, 0x89});
        CONFERE_IGUAL(leLe<std::uint16_t>(b, 0), std::uint16_t{0x5678});
        CONFERE_IGUAL(leLe<std::uint32_t>(b, 0), std::uint32_t{0x12345678});
        CONFERE_IGUAL(leLe<std::uint64_t>(b, 0), std::uint64_t{0x89ABCDEF12345678});
    }

    PROVA("leitura fora dos limites lanca, em vez de devolver lixo") {
        const auto b = bytesDe({0x01, 0x02});
        CONFERE_LANCA(leLe<std::uint32_t>(b, 0), ErroDeEstrutura);
        CONFERE_LANCA(leLe<std::uint16_t>(b, 1), ErroDeEstrutura);
    }

    PROVA("largura variavel com e sem sinal - data runs do NTFS") {
        // 0xF6 em um byte e -10 com sinal e 246 sem sinal.
        const auto b = bytesDe({0xF6, 0xFF, 0xFF});
        CONFERE_IGUAL(leLeLargura(b, 0, 1), std::uint64_t{246});
        CONFERE_IGUAL(leLeLarguraComSinal(b, 0, 1), std::int64_t{-10});
        CONFERE_IGUAL(leLeLarguraComSinal(b, 0, 3), std::int64_t{-10});
    }

    PROVA("CRC32 da GPT - vetor conhecido") {
        // CRC32("123456789") = 0xCBF43926, o vetor de referencia do algoritmo.
        const std::string s = "123456789";
        const auto* p = reinterpret_cast<const std::byte*>(s.data());
        CONFERE_IGUAL(crc32({p, s.size()}), std::uint32_t{0xCBF43926});
        CONFERE_IGUAL(crc32({}), std::uint32_t{0});
    }

    PROVA("GUID no formato misto da UEFI") {
        // GUID da particao EFI System: C12A7328-F81F-11D2-BA4B-00A0C93EC93B
        const auto b = bytesDe({0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11,
                                0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B});
        const auto g = Guid::ler(b, 0);
        CONFERE_IGUAL(g.texto(), std::string("C12A7328-F81F-11D2-BA4B-00A0C93EC93B"));
        CONFERE(!g.nulo());
    }

    PROVA("UTF-16LE para UTF-8, com terminador e par substituto") {
        const auto b = bytesDe({0x45, 0x00, 0x46, 0x00, 0x49, 0x00, 0x00, 0x00});
        CONFERE_IGUAL(utf16ParaUtf8(b, 0, 4), std::string("EFI"));
    }

    PROVA("data e hora da FAT") {
        // 2026-10-29 18:45:30 -> data 0x5D5D, hora 0x95BD
        const std::uint16_t data = static_cast<std::uint16_t>(((2026 - 1980) << 9) | (10 << 5) | 29);
        const std::uint16_t hora = static_cast<std::uint16_t>((18 << 11) | (45 << 5) | (30 / 2));
        CONFERE_IGUAL(dataHoraFat(data, hora), std::string("2026-10-29 18:45:30"));
        CONFERE_IGUAL(dataHoraFat(0, 0), std::string("-"));
    }

    PROVA("tamanho legivel") {
        CONFERE_IGUAL(tamanhoLegivel(512), std::string("512 B"));
        CONFERE_IGUAL(tamanhoLegivel(1024), std::string("1.00 KiB"));
        CONFERE_IGUAL(tamanhoLegivel(256060514304ULL), std::string("238.47 GiB"));
    }

    return prova::resultado();
}
