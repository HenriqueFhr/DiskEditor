// ---------------------------------------------------------------------------
// src/arquivos/ntfs/registro_mft.cpp  -  registro da MFT e o FIXUP
//
// O FIXUP (update sequence array) e a armadilha numero um do NTFS, e tambem a
// ideia mais bonita do formato.
//
// O problema: um disco garante atomicidade de UM setor, nunca de um registro
// de 1024 bytes espalhado por dois setores. Se a energia cair entre o primeiro
// e o segundo setor, metade do registro e nova e metade e velha - e nada no
// conteudo denuncia isso.
//
// A solucao do NTFS: reservar os DOIS ULTIMOS BYTES DE CADA SETOR do registro.
// Antes de gravar, o valor verdadeiro desses bytes e copiado para um vetor no
// cabecalho e, no lugar deles, grava-se o "numero de sequencia de atualizacao"
// do registro, que muda a cada gravacao. Ao ler, se o fim de algum setor NAO
// contiver o numero de sequencia, aquele setor ficou de uma gravacao anterior:
// o registro esta rasgado. Se contiver, o leitor restaura os bytes verdadeiros
// a partir do vetor.
//
// Consequencia pratica: qualquer campo lido antes de desfazer o fixup pode
// estar corrompido - silenciosamente, porque os bytes trocados sao validos.
// Os slides chamam isso de "o NTFS transforma cada cluster em partes de 512
// bytes"; e o mecanismo de integridade que fundamenta o journaling do
// $LogFile.
//
// Os blocos de indice (INDX) do $INDEX_ALLOCATION usam o MESMO mecanismo, com
// o mesmo formato de vetor - por isso estas funcoes nao conhecem "FILE" nem
// "INDX": trabalham sobre qualquer registro com vetor de atualizacao.
// ---------------------------------------------------------------------------
#include "disco/arquivos/ntfs.hpp"

#include <cstdio>

namespace disco::ntfs {
namespace {

std::string dec(std::uint64_t v) {
    char s[32];
    std::snprintf(s, sizeof s, "%llu", static_cast<unsigned long long>(v));
    return s;
}

/// Posicao, dentro do vetor de atualizacao, e validade dos parametros comuns a
/// `aplicarFixup` e `reaplicarFixup`.
struct Vetor {
    std::size_t offset{0};      ///< deslocamento do vetor no registro
    std::size_t palavras{0};    ///< tamanho em palavras de 16 bits
    std::size_t setores{0};     ///< quantos setores o registro cobre
    bool valido{false};
    std::string erro;
};

Vetor localizarVetor(std::span<const std::byte> registro, std::size_t bytesPorSetor) {
    Vetor v;
    if (bytesPorSetor < 4 || registro.size() < bytesPorSetor) {
        v.erro = "registro menor que um setor";
        return v;
    }
    if (registro.size() % bytesPorSetor != 0) {
        v.erro = "o registro (" + dec(registro.size()) +
                 " bytes) nao e multiplo do setor (" + dec(bytesPorSetor) + ")";
        return v;
    }
    v.offset = leLe<std::uint16_t>(registro, 0x04);
    v.palavras = leLe<std::uint16_t>(registro, 0x06);
    v.setores = registro.size() / bytesPorSetor;

    // O vetor tem uma palavra para o numero de sequencia mais uma por setor.
    // Um valor menor significaria que algum setor ficaria sem conferencia.
    if (v.palavras < v.setores + 1) {
        v.erro = "vetor de atualizacao curto: " + dec(v.palavras) +
                 " palavras para " + dec(v.setores) + " setores";
        return v;
    }
    if (v.offset < 0x04 || v.offset + v.palavras * 2 > registro.size()) {
        v.erro = "vetor de atualizacao fora do registro (offset " + dec(v.offset) +
                 ", " + dec(v.palavras) + " palavras)";
        return v;
    }
    v.valido = true;
    return v;
}

}  // namespace

ResultadoDeFixup aplicarFixup(std::span<std::byte> registro, std::size_t bytesPorSetor) {
    ResultadoDeFixup r;
    const Vetor v = localizarVetor({registro.data(), registro.size()}, bytesPorSetor);
    if (!v.valido) {
        r.achados.push_back("fixup nao aplicado: " + v.erro);
        return r;
    }

    const std::span<const std::byte> cru{registro.data(), registro.size()};
    r.numeroDeSequencia = leLe<std::uint16_t>(cru, v.offset);

    // Numero de sequencia zero significa "registro nunca gravado"; 0xFFFF e
    // reservado. Nos dois casos o fixup nao deve ser desfeito.
    if (r.numeroDeSequencia == 0 || r.numeroDeSequencia == 0xFFFF) {
        r.achados.push_back("numero de sequencia de atualizacao reservado (" +
                            dec(r.numeroDeSequencia) +
                            "): o registro nunca foi gravado");
        return r;
    }

    for (std::size_t i = 0; i < v.setores; ++i) {
        const std::size_t fim = (i + 1) * bytesPorSetor - 2;
        const auto encontrado = leLe<std::uint16_t>(cru, fim);
        const auto verdadeiro = leLe<std::uint16_t>(cru, v.offset + 2 + i * 2);

        if (encontrado != r.numeroDeSequencia) {
            // Escrita interrompida no meio do registro, ou registro corrompido.
            // Relata-se e NAO se restaura: inventar o byte seria pior.
            r.setoresInconsistentes.push_back(i);
            r.achados.push_back(
                "setor " + dec(i) + " do registro termina em 0x" +
                [&] {
                    char s[8];
                    std::snprintf(s, sizeof s, "%04X", encontrado);
                    return std::string(s);
                }() +
                ", mas o numero de sequencia e 0x" +
                [&] {
                    char s[8];
                    std::snprintf(s, sizeof s, "%04X", r.numeroDeSequencia);
                    return std::string(s);
                }() +
                ": escrita interrompida (torn write) ou registro corrompido");
            continue;
        }
        escreveLe<std::uint16_t>(registro, fim, verdadeiro);
        ++r.setoresCorrigidos;
    }
    r.aplicado = true;
    return r;
}

void reaplicarFixup(std::span<std::byte> registro, std::size_t bytesPorSetor,
                    std::uint16_t numeroDeSequencia) {
    const Vetor v = localizarVetor({registro.data(), registro.size()}, bytesPorSetor);
    if (!v.valido) {
        throw ErroDeEstrutura("reaplicarFixup: " + v.erro);
    }
    if (numeroDeSequencia == 0 || numeroDeSequencia == 0xFFFF) {
        throw ErroDeEstrutura("reaplicarFixup: numero de sequencia reservado");
    }
    escreveLe<std::uint16_t>(registro, v.offset, numeroDeSequencia);
    for (std::size_t i = 0; i < v.setores; ++i) {
        const std::size_t fim = (i + 1) * bytesPorSetor - 2;
        const auto verdadeiro =
            leLe<std::uint16_t>({registro.data(), registro.size()}, fim);
        escreveLe<std::uint16_t>(registro, v.offset + 2 + i * 2, verdadeiro);
        escreveLe<std::uint16_t>(registro, fim, numeroDeSequencia);
    }
}

CabecalhoDeRegistro lerCabecalhoDeRegistro(std::span<const std::byte> registro) {
    CabecalhoDeRegistro c;
    exigeFaixa(registro, 0, 0x30, "cabecalho de registro MFT");

    c.assinatura.assign(4, ' ');
    for (std::size_t i = 0; i < 4; ++i) {
        c.assinatura[i] = static_cast<char>(std::to_integer<std::uint8_t>(registro[i]));
    }
    c.assinaturaValida = c.assinatura == "FILE";

    c.offsetDoVetorDeFixup = leLe<std::uint16_t>(registro, 0x04);
    c.palavrasDoVetorDeFixup = leLe<std::uint16_t>(registro, 0x06);
    c.lsnDoLogFile = leLe<std::uint64_t>(registro, 0x08);
    c.numeroDeSequencia = leLe<std::uint16_t>(registro, 0x10);
    c.contagemDeLinks = leLe<std::uint16_t>(registro, 0x12);
    c.offsetDoPrimeiroAtributo = leLe<std::uint16_t>(registro, 0x14);
    c.flags = leLe<std::uint16_t>(registro, 0x16);
    c.tamanhoUsado = leLe<std::uint32_t>(registro, 0x18);
    c.tamanhoAlocado = leLe<std::uint32_t>(registro, 0x1C);
    c.referenciaDoRegistroBase = leLe<std::uint64_t>(registro, 0x20);
    c.proximoIdDeAtributo = leLe<std::uint16_t>(registro, 0x28);
    // 0x2A sao dois bytes de alinhamento; 0x2C existe a partir do NTFS 3.1 e
    // repete o proprio numero do registro - redundancia util para detectar que
    // um registro foi lido do lugar errado.
    if (registro.size() >= 0x30) {
        c.numeroDesteRegistro = leLe<std::uint32_t>(registro, 0x2C);
    }

    c.emUso = (c.flags & 0x0001) != 0;
    c.ehDiretorio = (c.flags & 0x0002) != 0;
    return c;
}

ReferenciaDeArquivo ReferenciaDeArquivo::de(std::uint64_t bruto) {
    ReferenciaDeArquivo r;
    // 48 bits de numero e 16 de sequencia: a sequencia detecta referencia a um
    // registro que foi liberado e reutilizado por outro arquivo.
    r.numeroDoRegistro = bruto & 0x0000FFFFFFFFFFFFULL;
    r.sequencia = static_cast<std::uint16_t>(bruto >> 48);
    return r;
}

std::uint64_t ReferenciaDeArquivo::bruto() const {
    return (numeroDoRegistro & 0x0000FFFFFFFFFFFFULL) |
           (static_cast<std::uint64_t>(sequencia) << 48);
}

}  // namespace disco::ntfs
