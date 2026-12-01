// ---------------------------------------------------------------------------
// src/dispositivo/dispositivo.cpp  -  conveniencias da camada 1
//
// Aqui vive a resolucao do ALINHAMENTO, num lugar so. As camadas de cima
// pedem "offset 1234, 7 bytes"; este arquivo transforma isso nas leituras de
// setores inteiros que o dispositivo exige e recorta o resultado em memoria.
// ---------------------------------------------------------------------------
#include "disco/dispositivo/dispositivo.hpp"
#include "disco/nucleo/diario.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace disco {

bool alvoEhDispositivo(const std::string& caminho) {
    const auto ehBarra = [](char c) { return c == '\\' || c == '/'; };
    // Prefixo de namespace: duas barras, '.' ou '?', barra.
    if (caminho.size() < 5 || !ehBarra(caminho[0]) || !ehBarra(caminho[1]) ||
        (caminho[2] != '.' && caminho[2] != '?') || !ehBarra(caminho[3])) {
        return false;   // inclui \\servidor\pasta\x.img (rede)
    }
    const std::string resto = caminho.substr(4);
    // \\?\UNC\servidor\... e caminho longo de REDE.
    if (resto.size() >= 4 && std::toupper(static_cast<unsigned char>(resto[0])) == 'U' &&
        std::toupper(static_cast<unsigned char>(resto[1])) == 'N' &&
        std::toupper(static_cast<unsigned char>(resto[2])) == 'C' && ehBarra(resto[3])) {
        return false;
    }
    // \\?\C:\imagens\x.img e caminho longo de ARQUIVO: letra, dois-pontos,
    // barra e mais alguma coisa. Ja \\.\C: sozinho (ou com barra final) e o
    // VOLUME, um dispositivo.
    if (resto.size() > 3 && std::isalpha(static_cast<unsigned char>(resto[0])) &&
        resto[1] == ':' && ehBarra(resto[2])) {
        return false;
    }
    return true;
}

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
        diario::aviso("recusa", "escrita em '" + info().descricao +
                                    "' recusada: aberto em somente leitura");
        throw EscritaNegada(
            "dispositivo aberto em modo somente leitura - a escrita precisa ser "
            "liberada explicitamente ao abrir o alvo");
    }
}

std::vector<std::byte> Dispositivo::ler(Lba inicio, std::size_t quantidade,
                                        Prioridade prioridade) {
    // Os limites sao conferidos ANTES de alocar. A quantidade costuma vir de um
    // campo lido do disco (tamanho de registro MFT, de bloco de indice, de
    // cluster); conferir so depois, em lerSetores, deixava um campo forjado
    // alocar e zerar gigabytes para entao descobrir que o pedido nao cabia.
    exigeSetoresValidos(inicio, quantidade);
    std::vector<std::byte> buffer(quantidade * bytesPorSetor());
    lerSetores(inicio, quantidade, buffer, prioridade);
    return buffer;
}

std::vector<std::byte> Dispositivo::lerFaixa(std::uint64_t offsetEmBytes,
                                             std::size_t tamanho,
                                             Prioridade prioridade) {
    if (tamanho == 0) return {};
    if (tamanho - 1 > ~std::uint64_t{0} - offsetEmBytes) {
        throw ErroDeDispositivo("faixa de bytes fora do meio: offset + tamanho "
                                "estoura 64 bits");
    }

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
    if (dados.size() - 1 > ~std::uint64_t{0} - offsetEmBytes) {
        throw ErroDeDispositivo("faixa de bytes fora do meio: offset + tamanho "
                                "estoura 64 bits");
    }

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
