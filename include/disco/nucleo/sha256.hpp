#pragma once
// ---------------------------------------------------------------------------
// disco/nucleo/sha256.hpp  -  CAMADA 0
//
// SHA-256 (FIPS 180-4), sem biblioteca externa.
//
// Para que serve aqui: provar que um disco voltou a ser, bit a bit, o que era.
// O ciclo editar -> desfazer do roteiro e do teste em alvo fisico termina com
// "o SHA-256 depois de desfazer e IDENTICO ao original"; ate 01/12/2026 esse
// hash era calculado FORA do programa (Get-FileHash no PowerShell). Com o
// comando `hash`, a prova sai do proprio programa, e o script passa a
// conferir um contra o outro.
//
// Diferenca para o CRC32 da GPT, que o programa ja tinha: o CRC detecta erro
// ACIDENTAL (um bit trocado no setor), mas e facil fabricar outro conteudo com
// o mesmo CRC. O SHA-256 e um hash CRIPTOGRAFICO: achar dois conteudos com o
// mesmo resumo e inviavel, e por isso "mesmo SHA-256" vale como "mesmo
// conteudo". Nenhum dos dois, sozinho, impede adulteracao: quem altera o dado
// recalcula o resumo. Para isso seria preciso uma chave (HMAC, assinatura).
// ---------------------------------------------------------------------------

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace disco {

class Sha256 {
public:
    Sha256();

    /// Acrescenta bytes ao resumo. Pode ser chamado quantas vezes for preciso:
    /// o resultado e o mesmo de uma chamada so com tudo concatenado.
    void atualizar(std::span<const std::byte> dados);
    void atualizar(const std::string& texto);

    /// Fecha o resumo (preenchimento e comprimento) e devolve os 32 bytes.
    /// Depois disto o objeto volta ao estado inicial.
    [[nodiscard]] std::array<std::uint8_t, 32> finalizar();

    /// Os 32 bytes em 64 digitos hexadecimais MAIUSCULOS - o formato do
    /// Get-FileHash, para comparar a olho e em script.
    [[nodiscard]] static std::string emHexadecimal(const std::array<std::uint8_t, 32>& resumo);

private:
    void processarBloco(const std::uint8_t* bloco);
    void reiniciar();

    std::array<std::uint32_t, 8> estado_{};
    std::array<std::uint8_t, 64> pendente_{};
    std::size_t usados_{0};
    std::uint64_t totalDeBytes_{0};
};

/// Atalho: SHA-256 de um bloco, em hexadecimal.
[[nodiscard]] std::string sha256Hex(std::span<const std::byte> dados);

}  // namespace disco
