// ---------------------------------------------------------------------------
// src/nucleo/bytes.cpp  -  interpretacao de campos crus
// ---------------------------------------------------------------------------
#include "disco/nucleo/bytes.hpp"

#include <array>
#include <cstdio>
#include <ctime>
#include <string>

namespace disco {

// ---------------------------------------------------------------------------
// Limites
// ---------------------------------------------------------------------------
void exigeFaixa(std::span<const std::byte> buf, std::size_t offset,
                std::size_t tamanho, const char* contexto) {
    if (offset > buf.size() || tamanho > buf.size() - offset) {
        char msg[220];
        std::snprintf(msg, sizeof msg,
                      "%s: leitura fora dos limites - pedidos %zu bytes no "
                      "deslocamento %zu, buffer tem %zu",
                      contexto, tamanho, offset, buf.size());
        throw ErroDeEstrutura(msg);
    }
}

std::uint64_t leLeLargura(std::span<const std::byte> buf, std::size_t offset,
                          std::size_t largura) {
    if (largura > 8) throw ErroDeEstrutura("leLeLargura: largura maior que 8 bytes");
    exigeFaixa(buf, offset, largura, "leLeLargura");
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < largura; ++i) {
        v |= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(buf[offset + i]))
             << (8 * i);
    }
    return v;
}

std::int64_t leLeLarguraComSinal(std::span<const std::byte> buf, std::size_t offset,
                                 std::size_t largura) {
    if (largura == 0) return 0;
    const std::uint64_t bruto = leLeLargura(buf, offset, largura);
    if (largura == 8) return static_cast<std::int64_t>(bruto);
    // Extensao de sinal: se o bit mais alto da largura usada estiver ligado,
    // preenche os bytes de cima com 0xFF.
    const std::uint64_t bitDeSinal = std::uint64_t{1} << (8 * largura - 1);
    if (bruto & bitDeSinal) {
        const std::uint64_t mascara = ~((std::uint64_t{1} << (8 * largura)) - 1);
        return static_cast<std::int64_t>(bruto | mascara);
    }
    return static_cast<std::int64_t>(bruto);
}

// ---------------------------------------------------------------------------
// CRC-32 (polinomio refletido 0xEDB88320), exigido pela GPT
// ---------------------------------------------------------------------------
namespace {

std::array<std::uint32_t, 256> montaTabelaCrc32() {
    std::array<std::uint32_t, 256> t{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        t[i] = c;
    }
    return t;
}

const std::array<std::uint32_t, 256>& tabelaCrc32() {
    static const std::array<std::uint32_t, 256> t = montaTabelaCrc32();
    return t;
}

}  // namespace

std::uint32_t crc32(std::span<const std::byte> dados) {
    const auto& t = tabelaCrc32();
    std::uint32_t c = 0xFFFFFFFFu;
    for (std::byte b : dados) {
        c = t[(c ^ std::to_integer<std::uint8_t>(b)) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

// ---------------------------------------------------------------------------
// GUID no formato misto da UEFI
// ---------------------------------------------------------------------------
Guid Guid::ler(std::span<const std::byte> buf, std::size_t offset) {
    exigeFaixa(buf, offset, 16, "Guid::ler");
    Guid g{};
    for (std::size_t i = 0; i < 16; ++i) {
        g.octetos[i] = std::to_integer<std::uint8_t>(buf[offset + i]);
    }
    return g;
}

std::string Guid::texto() const {
    // Os tres primeiros campos sao little-endian no disco, os dois ultimos
    // big-endian. Por isso a ordem de impressao nao e sequencial.
    char s[40];
    std::snprintf(s, sizeof s,
                  "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-"
                  "%02X%02X%02X%02X%02X%02X",
                  octetos[3], octetos[2], octetos[1], octetos[0],
                  octetos[5], octetos[4],
                  octetos[7], octetos[6],
                  octetos[8], octetos[9],
                  octetos[10], octetos[11], octetos[12],
                  octetos[13], octetos[14], octetos[15]);
    return s;
}

bool Guid::nulo() const {
    for (std::uint8_t o : octetos) {
        if (o != 0) return false;
    }
    return true;
}

bool Guid::operator==(const Guid& outro) const {
    for (std::size_t i = 0; i < 16; ++i) {
        if (octetos[i] != outro.octetos[i]) return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// UTF-16LE -> UTF-8
// ---------------------------------------------------------------------------
namespace {

void acrescentaUtf8(std::string& saida, std::uint32_t cp) {
    if (cp < 0x80) {
        saida.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        saida.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        saida.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        saida.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        saida.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        saida.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        saida.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        saida.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        saida.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        saida.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

}  // namespace

std::string utf16ParaUtf8(std::span<const std::byte> buf, std::size_t offset,
                          std::size_t unidades) {
    exigeFaixa(buf, offset, unidades * 2, "utf16ParaUtf8");
    std::string saida;
    saida.reserve(unidades);
    for (std::size_t i = 0; i < unidades; ++i) {
        const auto u = leLe<std::uint16_t>(buf, offset + i * 2);
        if (u == 0) break;   // terminador
        if (u >= 0xD800 && u <= 0xDBFF && i + 1 < unidades) {
            const auto baixo = leLe<std::uint16_t>(buf, offset + (i + 1) * 2);
            if (baixo >= 0xDC00 && baixo <= 0xDFFF) {
                const std::uint32_t cp =
                    0x10000u + ((static_cast<std::uint32_t>(u) - 0xD800u) << 10) +
                    (static_cast<std::uint32_t>(baixo) - 0xDC00u);
                acrescentaUtf8(saida, cp);
                ++i;
                continue;
            }
        }
        acrescentaUtf8(saida, u);
    }
    return saida;
}

// ---------------------------------------------------------------------------
// Datas
// ---------------------------------------------------------------------------
std::string dataHoraWindows(std::uint64_t cemNanos) {
    if (cemNanos == 0) return "-";
    // 11644473600 segundos entre 01/01/1601 e 01/01/1970.
    constexpr std::uint64_t kDiferenca = 116444736000000000ULL;
    if (cemNanos < kDiferenca) return "antes de 1970";
    const std::uint64_t cemNanosUnix = cemNanos - kDiferenca;
    const auto segundos = static_cast<std::time_t>(cemNanosUnix / 10000000ULL);
    const auto fracao = static_cast<unsigned>((cemNanosUnix % 10000000ULL) / 10000ULL);

    std::tm tm{};
#if defined(_WIN32)
    if (gmtime_s(&tm, &segundos) != 0) return "data invalida";
#else
    if (gmtime_r(&segundos, &tm) == nullptr) return "data invalida";
#endif
    char s[48];
    std::snprintf(s, sizeof s, "%04d-%02d-%02d %02d:%02d:%02d.%03u UTC",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec, fracao);
    return s;
}

std::string dataHoraFat(std::uint16_t data, std::uint16_t hora) {
    if (data == 0) return "-";
    const int ano = ((data >> 9) & 0x7F) + 1980;
    const int mes = (data >> 5) & 0x0F;
    const int dia = data & 0x1F;
    const int h = (hora >> 11) & 0x1F;
    const int m = (hora >> 5) & 0x3F;
    const int s = (hora & 0x1F) * 2;   // a FAT guarda os segundos em pares
    char texto[40];
    std::snprintf(texto, sizeof texto, "%04d-%02d-%02d %02d:%02d:%02d",
                  ano, mes, dia, h, m, s);
    return texto;
}

std::string tamanhoLegivel(std::uint64_t bytes) {
    static const char* const unidades[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB"};
    if (bytes < 1024) {
        char s[32];
        std::snprintf(s, sizeof s, "%llu B", static_cast<unsigned long long>(bytes));
        return s;
    }
    double v = static_cast<double>(bytes);
    std::size_t u = 0;
    while (v >= 1024.0 && u + 1 < sizeof(unidades) / sizeof(unidades[0])) {
        v /= 1024.0;
        ++u;
    }
    char s[48];
    std::snprintf(s, sizeof s, "%.2f %s", v, unidades[u]);
    return s;
}

}  // namespace disco
