// ---------------------------------------------------------------------------
// src/nucleo/sha256.cpp  -  camada 0: SHA-256 (FIPS 180-4)
//
// O algoritmo, em quatro passos:
//
//   1. a mensagem e dividida em blocos de 64 bytes;
//   2. cada bloco vira 64 palavras de 32 bits (as 16 primeiras sao o bloco,
//      em BIG-endian; as demais misturam as anteriores com rotacoes);
//   3. 64 rodadas embaralham oito acumuladores (a..h) com essas palavras e
//      com 64 constantes (a parte fracionaria da raiz cubica dos 64 primeiros
//      primos), e o resultado e somado ao estado;
//   4. no fim, a mensagem e completada com um bit 1, zeros e o comprimento em
//      BITS (64 bits, big-endian), ate fechar um bloco.
//
// Atencao ao contraste com o resto do programa: as estruturas de disco sao
// little-endian (leLe<T>), e o SHA-256 e big-endian. Trocar um pelo outro
// produz um resumo que nunca confere com nenhuma outra ferramenta.
// ---------------------------------------------------------------------------
#include "disco/nucleo/sha256.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace disco {

namespace {

constexpr std::array<std::uint32_t, 64> kConstantes = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
    0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
    0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
    0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
    0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
    0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
    0xc67178f2};

/// Estado inicial: parte fracionaria da raiz quadrada dos 8 primeiros primos.
constexpr std::array<std::uint32_t, 8> kEstadoInicial = {
    0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
    0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

constexpr std::uint32_t rotr(std::uint32_t x, unsigned n) {
    return (x >> n) | (x << (32u - n));
}

}  // namespace

Sha256::Sha256() { reiniciar(); }

void Sha256::reiniciar() {
    estado_ = kEstadoInicial;
    usados_ = 0;
    totalDeBytes_ = 0;
}

void Sha256::processarBloco(const std::uint8_t* bloco) {
    std::array<std::uint32_t, 64> w{};
    for (std::size_t i = 0; i < 16; ++i) {
        w[i] = (std::uint32_t{bloco[i * 4]} << 24) | (std::uint32_t{bloco[i * 4 + 1]} << 16) |
               (std::uint32_t{bloco[i * 4 + 2]} << 8) | std::uint32_t{bloco[i * 4 + 3]};
    }
    for (std::size_t i = 16; i < 64; ++i) {
        const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    std::uint32_t a = estado_[0], b = estado_[1], c = estado_[2], d = estado_[3];
    std::uint32_t e = estado_[4], f = estado_[5], g = estado_[6], h = estado_[7];
    for (std::size_t i = 0; i < 64; ++i) {
        const std::uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        const std::uint32_t escolha = (e & f) ^ (~e & g);
        const std::uint32_t t1 = h + S1 + escolha + kConstantes[i] + w[i];
        const std::uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        const std::uint32_t maioria = (a & b) ^ (a & c) ^ (b & c);
        const std::uint32_t t2 = S0 + maioria;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    estado_[0] += a;
    estado_[1] += b;
    estado_[2] += c;
    estado_[3] += d;
    estado_[4] += e;
    estado_[5] += f;
    estado_[6] += g;
    estado_[7] += h;
}

void Sha256::atualizar(std::span<const std::byte> dados) {
    const auto* p = reinterpret_cast<const std::uint8_t*>(dados.data());
    std::size_t resta = dados.size();
    totalDeBytes_ += resta;

    // Completa um bloco que ficou pela metade na chamada anterior.
    if (usados_ > 0) {
        const std::size_t cabe = std::min(resta, pendente_.size() - usados_);
        std::memcpy(pendente_.data() + usados_, p, cabe);
        usados_ += cabe;
        p += cabe;
        resta -= cabe;
        if (usados_ < pendente_.size()) return;
        processarBloco(pendente_.data());
        usados_ = 0;
    }
    // Blocos inteiros direto da entrada, sem copiar.
    while (resta >= 64) {
        processarBloco(p);
        p += 64;
        resta -= 64;
    }
    if (resta > 0) {
        std::memcpy(pendente_.data(), p, resta);
        usados_ = resta;
    }
}

void Sha256::atualizar(const std::string& texto) {
    atualizar(std::span<const std::byte>(reinterpret_cast<const std::byte*>(texto.data()),
                                         texto.size()));
}

std::array<std::uint8_t, 32> Sha256::finalizar() {
    const std::uint64_t bits = totalDeBytes_ * 8;

    // Bit 1 (o byte 0x80), zeros ate faltarem 8 bytes no bloco, e o
    // comprimento em bits, big-endian. Se nao couber, vai para um bloco extra.
    pendente_[usados_++] = 0x80;
    if (usados_ > 56) {
        std::memset(pendente_.data() + usados_, 0, pendente_.size() - usados_);
        processarBloco(pendente_.data());
        usados_ = 0;
    }
    std::memset(pendente_.data() + usados_, 0, 56 - usados_);
    for (int i = 0; i < 8; ++i) {
        pendente_[56 + static_cast<std::size_t>(i)] =
            static_cast<std::uint8_t>(bits >> (56 - 8 * i));
    }
    processarBloco(pendente_.data());

    std::array<std::uint8_t, 32> resumo{};
    for (std::size_t i = 0; i < 8; ++i) {
        resumo[i * 4] = static_cast<std::uint8_t>(estado_[i] >> 24);
        resumo[i * 4 + 1] = static_cast<std::uint8_t>(estado_[i] >> 16);
        resumo[i * 4 + 2] = static_cast<std::uint8_t>(estado_[i] >> 8);
        resumo[i * 4 + 3] = static_cast<std::uint8_t>(estado_[i]);
    }
    reiniciar();
    return resumo;
}

std::string Sha256::emHexadecimal(const std::array<std::uint8_t, 32>& resumo) {
    std::string texto;
    texto.reserve(64);
    char par[3];
    for (const std::uint8_t b : resumo) {
        std::snprintf(par, sizeof par, "%02X", static_cast<unsigned>(b));
        texto += par;
    }
    return texto;
}

std::string sha256Hex(std::span<const std::byte> dados) {
    Sha256 h;
    h.atualizar(dados);
    return Sha256::emHexadecimal(h.finalizar());
}

}  // namespace disco
