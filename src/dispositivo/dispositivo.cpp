// ---------------------------------------------------------------------------
// src/dispositivo/dispositivo.cpp  -  conveniencias da camada 1
//
// Aqui vive a resolucao do ALINHAMENTO, num lugar so. As camadas de cima
// pedem "offset 1234, 7 bytes"; este arquivo transforma isso nas leituras de
// setores inteiros que o dispositivo exige e recorta o resultado em memoria.
// ---------------------------------------------------------------------------
#include "disco/dispositivo/dispositivo.hpp"

#include <algorithm>
#include <cstdio>

namespace disco {

void Dispositivo::exigeSetoresValidos(Lba inicio, std::size_t quantidade) const {
    const std::uint64_t total = totalDeSetores();
    if (quantidade == 0) {
        throw ErroDeDispositivo("pedido de zero setores");
    }
    if (inicio >= total || quantidade > total - inicio) {
        char msg[200];
        std::snprintf(msg, sizeof msg,
                      "faixa de setores fora do meio: LBA %llu + %zu setores, "
                      "o meio tem %llu setores",
                      static_cast<unsigned long long>(inicio), quantidade,
                      static_cast<unsigned long long>(total));
        throw ErroDeDispositivo(msg);
    }
}

void Dispositivo::exigeBufferDeSetores(std::size_t bytesDoBuffer,
                                       std::size_t quantidade) const {
    const std::size_t esperado = quantidade * bytesPorSetor();
    if (bytesDoBuffer != esperado) {
        char msg[180];
        std::snprintf(msg, sizeof msg,
                      "buffer de %zu bytes para %zu setores de %zu bytes "
                      "(esperado %zu)",
                      bytesDoBuffer, quantidade, bytesPorSetor(), esperado);
        throw ErroDeDispositivo(msg);
    }
}

void Dispositivo::exigePermissaoDeEscrita() const {
    if (somenteLeitura()) {
        throw EscritaNegada(
            "dispositivo aberto em modo somente leitura - a escrita precisa ser "
            "liberada explicitamente ao abrir o alvo");
    }
}

std::vector<std::byte> Dispositivo::ler(Lba inicio, std::size_t quantidade,
                                        Prioridade prioridade) {
    std::vector<std::byte> buffer(quantidade * bytesPorSetor());
    lerSetores(inicio, quantidade, buffer, prioridade);
    return buffer;
}

std::vector<std::byte> Dispositivo::lerFaixa(std::uint64_t offsetEmBytes,
                                             std::size_t tamanho,
                                             Prioridade prioridade) {
    if (tamanho == 0) return {};

    const std::uint64_t bps = bytesPorSetor();
    const Lba primeiro = offsetEmBytes / bps;
    const Lba ultimo = (offsetEmBytes + tamanho - 1) / bps;
    const std::size_t setores = static_cast<std::size_t>(ultimo - primeiro + 1);

    std::vector<std::byte> bruto = ler(primeiro, setores, prioridade);

    const std::size_t dentro = static_cast<std::size_t>(offsetEmBytes - primeiro * bps);
    return {bruto.begin() + static_cast<std::ptrdiff_t>(dentro),
            bruto.begin() + static_cast<std::ptrdiff_t>(dentro + tamanho)};
}

void Dispositivo::escreverFaixa(std::uint64_t offsetEmBytes,
                                std::span<const std::byte> dados,
                                Prioridade prioridade) {
    if (dados.empty()) return;
    exigePermissaoDeEscrita();

    const std::uint64_t bps = bytesPorSetor();
    const Lba primeiro = offsetEmBytes / bps;
    const Lba ultimo = (offsetEmBytes + dados.size() - 1) / bps;
    const std::size_t setores = static_cast<std::size_t>(ultimo - primeiro + 1);

    // Leitura-modificacao-escrita: o meio so aceita setores inteiros, logo os
    // bytes vizinhos aos alterados precisam ser preservados exatamente.
    std::vector<std::byte> buffer = ler(primeiro, setores, prioridade);
    const std::size_t dentro = static_cast<std::size_t>(offsetEmBytes - primeiro * bps);
    std::copy(dados.begin(), dados.end(),
              buffer.begin() + static_cast<std::ptrdiff_t>(dentro));

    escreverSetores(primeiro, setores, buffer, prioridade);
}

}  // namespace disco
