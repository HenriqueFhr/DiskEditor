// ---------------------------------------------------------------------------
// src/arquivos/ntfs/setor_de_boot.cpp  -  o setor de boot do NTFS ($Boot)
//
// O setor 0 do volume e, ao mesmo tempo, o primeiro setor do arquivo de
// metadados $Boot (registro MFT 7): no NTFS, ate o codigo de inicializacao e
// um arquivo. Ele e a UNICA estrutura do volume cuja posicao e fixa - tudo o
// mais e encontrado a partir daqui, comecando pelo LCN do $MFT.
//
// Duas particularidades deste setor rendem comentario:
//
//  * "setores por cluster" com valor acima de 0x80 nao e uma quantidade: e um
//    expoente em complemento de dois. 0xF4, por exemplo, e -12, e significa
//    2^12 = 4096 setores por cluster. A codificacao existe para que clusters
//    gigantes (acima de 64 KiB) caibam em um byte so. Ler o byte como
//    quantidade daria 244 setores por cluster, um numero que nem e potencia de
//    dois - e o volume inteiro seria interpretado no lugar errado.
//
//  * "clusters por registro MFT" e "clusters por bloco de indice" usam a mesma
//    convencao, e no caso MAIS COMUM o valor e negativo: num volume com
//    cluster de 4 KiB, o registro MFT tem 1 KiB, que e MENOR que um cluster, e
//    nao haveria como expressar isso em clusters. Por isso o campo vale 0xF6 =
//    -10 -> 2^10 = 1024 bytes. O `C:` deste computador e exatamente este caso.
// ---------------------------------------------------------------------------
#include "disco/arquivos/ntfs.hpp"

#include <cstdio>

namespace disco::ntfs {
namespace {

std::string hex(std::uint64_t v, int digitos = 0) {
    char s[40];
    if (digitos > 0) {
        std::snprintf(s, sizeof s, "0x%0*llX", digitos,
                      static_cast<unsigned long long>(v));
    } else {
        std::snprintf(s, sizeof s, "0x%llX", static_cast<unsigned long long>(v));
    }
    return s;
}

std::string dec(std::uint64_t v) {
    char s[32];
    std::snprintf(s, sizeof s, "%llu", static_cast<unsigned long long>(v));
    return s;
}

void campo(SetorDeBoot& b, const char* nome, std::uint32_t offset,
           std::uint32_t tamanho, std::string valor, std::string observacao = {}) {
    b.campos.push_back(InfoVolume::Campo{nome, offset, tamanho, std::move(valor),
                                         std::move(observacao)});
}

bool potenciaDeDois(std::uint64_t v) { return v != 0 && (v & (v - 1)) == 0; }

/// Maior cluster que o NTFS formata (Windows 10 1709 em diante).
constexpr std::uint64_t kMaximoBytesPorCluster = 2u * 1024 * 1024;
/// Teto para registro MFT e bloco de indice; os valores reais sao 1 e 4 KiB.
constexpr std::uint32_t kMaximoBytesPorRegistro = 64u * 1024;

}  // namespace

std::string SetorDeBoot::numeroDeSerieTexto() const {
    // O Windows mostra o numero de serie do volume em dois grupos de 4 digitos
    // hexadecimais, tomando apenas os 32 bits de baixo dos 64 gravados.
    const auto baixo = static_cast<std::uint32_t>(numeroDeSerie);
    char s[16];
    std::snprintf(s, sizeof s, "%04X-%04X", (baixo >> 16) & 0xFFFFu, baixo & 0xFFFFu);
    return s;
}

std::uint32_t tamanhoComSinal(std::int8_t bruto, std::uint32_t bytesPorCluster) {
    if (bruto > 0) {
        return static_cast<std::uint32_t>(bruto) * bytesPorCluster;
    }
    // Negativo: o modulo e o EXPOENTE de dois, em bytes. Expoente acima de 31
    // nao caberia num uint32 e so pode ser corrupcao.
    const int expoente = -static_cast<int>(bruto);
    if (expoente <= 0 || expoente > 31) return 0;
    return std::uint32_t{1} << expoente;
}

SetorDeBoot lerSetorDeBoot(std::span<const std::byte> setor) {
    if (setor.size() < 512) {
        throw ErroDeEstrutura("setor de boot do NTFS: menos de 512 bytes lidos");
    }

    SetorDeBoot b;

    // 1. A identificacao. Regra 6 da arquitetura: o tipo vem do CONTEUDO do
    // setor de boot, nunca do byte de tipo do MBR nem do GUID da GPT.
    b.oem.assign(8, ' ');
    for (std::size_t i = 0; i < 8; ++i) {
        b.oem[i] = static_cast<char>(std::to_integer<std::uint8_t>(setor[3 + i]));
    }
    if (b.oem != "NTFS    ") {
        throw ErroDeEstrutura("este volume nao e NTFS: o campo OEM vale '" + b.oem +
                              "', nao 'NTFS    '");
    }

    b.bytesPorSetor = leLe<std::uint16_t>(setor, 0x0B);
    b.setoresPorClusterBruto = leLe<std::uint8_t>(setor, 0x0D);
    b.descritorDeMidia = leLe<std::uint8_t>(setor, 0x15);
    b.totalDeSetores = leLe<std::uint64_t>(setor, 0x28);
    b.lcnDoMft = leLe<std::uint64_t>(setor, 0x30);
    b.lcnDoMftMirr = leLe<std::uint64_t>(setor, 0x38);
    b.descritorDoRegistroMft = leLe<std::int8_t>(setor, 0x40);
    b.descritorDoIndice = leLe<std::int8_t>(setor, 0x44);
    b.numeroDeSerie = leLe<std::uint64_t>(setor, 0x48);
    b.assinaturaDeBootPresente = leLe<std::uint16_t>(setor, 0x1FE) == 0xAA55;

    // -- setores por cluster, na codificacao que engana ---------------------
    if (b.setoresPorClusterBruto > 0x80) {
        const int expoente = 0x100 - static_cast<int>(b.setoresPorClusterBruto);
        if (expoente > 0 && expoente <= 24) {
            b.setoresPorCluster = std::uint32_t{1} << expoente;
        } else {
            b.achados.push_back("setores por cluster: expoente " + dec(
                                    static_cast<std::uint64_t>(expoente)) +
                                " fora de faixa");
        }
    } else {
        b.setoresPorCluster = b.setoresPorClusterBruto;
    }

    // -- conferencias. Estrutura invalida RELATA, so lanca o que impede ler --
    if (b.bytesPorSetor < 256 || b.bytesPorSetor > 4096 ||
        !potenciaDeDois(b.bytesPorSetor)) {
        throw ErroDeEstrutura("setor de boot do NTFS: bytes por setor impossivel (" +
                              dec(b.bytesPorSetor) + ")");
    }
    if (!potenciaDeDois(b.setoresPorCluster)) {
        throw ErroDeEstrutura(
            "setor de boot do NTFS: setores por cluster impossivel (bruto " +
            hex(b.setoresPorClusterBruto, 2) + ")");
    }

    // O tamanho do cluster e calculado em 64 bits e limitado a 2 MiB, o maior
    // que o Windows formata. Em 32 bits, 512 x 2^23 estoura para ZERO, e zero
    // entraria como divisor e multiplicador em toda conta LCN -> byte.
    const std::uint64_t bytesPorCluster64 =
        static_cast<std::uint64_t>(b.bytesPorSetor) * b.setoresPorCluster;
    if (bytesPorCluster64 > kMaximoBytesPorCluster) {
        throw ErroDeEstrutura("setor de boot do NTFS: cluster de " +
                              dec(bytesPorCluster64) + " bytes, acima do maximo de " +
                              dec(kMaximoBytesPorCluster) + " que o formato usa");
    }

    b.bytesPorRegistroMft = tamanhoComSinal(b.descritorDoRegistroMft, b.bytesPorCluster());
    b.bytesPorRegistroDeIndice =
        tamanhoComSinal(b.descritorDoIndice, b.bytesPorCluster());

    // Teto de 64 KiB: o Windows usa 1 ou 4 KiB. Sem teto, o descritor aceitava
    // expoente ate 31, e CADA registro lido alocava 2 GiB.
    if (b.bytesPorRegistroMft < b.bytesPorSetor ||
        b.bytesPorRegistroMft > kMaximoBytesPorRegistro ||
        !potenciaDeDois(b.bytesPorRegistroMft)) {
        throw ErroDeEstrutura(
            "setor de boot do NTFS: tamanho de registro MFT impossivel (" +
            dec(b.bytesPorRegistroMft) + " bytes, campo " +
            hex(static_cast<std::uint8_t>(b.descritorDoRegistroMft), 2) + ")");
    }
    if (b.bytesPorRegistroDeIndice < b.bytesPorSetor ||
        b.bytesPorRegistroDeIndice > kMaximoBytesPorRegistro ||
        !potenciaDeDois(b.bytesPorRegistroDeIndice)) {
        b.achados.push_back("tamanho de bloco de indice impossivel (" +
                            dec(b.bytesPorRegistroDeIndice) + " bytes)");
    }
    if (b.totalDeSetores == 0) {
        b.achados.push_back("total de setores igual a zero");
    }
    if (b.lcnDoMft == 0) {
        b.achados.push_back("LCN do $MFT igual a zero: o cluster 0 e do $Boot");
    }
    if (!b.assinaturaDeBootPresente) {
        b.achados.push_back("assinatura 0x55AA ausente no fim do setor");
    }
    if (b.descritorDeMidia != 0xF8) {
        b.achados.push_back("descritor de midia " + hex(b.descritorDeMidia, 2) +
                            " (o esperado em disco rigido e 0xF8)");
    }
    // Campos que a especificacao exige zerados. Valor diferente de zero aqui
    // costuma indicar que o setor foi reconstruido por ferramenta de terceiro.
    if (leLe<std::uint16_t>(setor, 0x0E) != 0 || leLe<std::uint16_t>(setor, 0x13) != 0 ||
        leLe<std::uint16_t>(setor, 0x16) != 0 || leLe<std::uint32_t>(setor, 0x20) != 0) {
        b.achados.push_back(
            "campos herdados do BPB da FAT deveriam estar zerados no NTFS");
    }

    // -- a tabela campo a campo, na ordem do disco -------------------------
    campo(b, "JumpInstruction", 0x00, 3, hex(leLeLargura(setor, 0, 3), 6),
          "salto para o codigo de inicializacao em 0x54");
    campo(b, "OEMID", 0x03, 8, "'" + b.oem + "'",
          "a identificacao do sistema de arquivos: vem do CONTEUDO, nao da "
          "tabela de particoes");
    campo(b, "BytesPerSector", 0x0B, 2, dec(b.bytesPorSetor), "setor logico");
    campo(b, "SectorsPerCluster", 0x0D, 1, dec(b.setoresPorCluster),
          b.setoresPorClusterBruto > 0x80
              ? "byte cru " + hex(b.setoresPorClusterBruto, 2) +
                    ": acima de 0x80 e EXPOENTE em complemento de dois, nao "
                    "quantidade"
              : "byte cru " + hex(b.setoresPorClusterBruto, 2) +
                    ": abaixo de 0x80 e a propria quantidade");
    campo(b, "ReservedSectors", 0x0E, 2, dec(leLe<std::uint16_t>(setor, 0x0E)),
          "herdado do BPB da FAT; o NTFS exige zero");
    campo(b, "MediaDescriptor", 0x15, 1, hex(b.descritorDeMidia, 2),
          "0xF8 = disco rigido");
    campo(b, "SectorsPerTrack", 0x18, 2, dec(leLe<std::uint16_t>(setor, 0x18)),
          "geometria CHS, obsoleta: o acesso e por LBA");
    campo(b, "NumberOfHeads", 0x1A, 2, dec(leLe<std::uint16_t>(setor, 0x1A)),
          "geometria CHS, obsoleta");
    campo(b, "HiddenSectors", 0x1C, 4, dec(leLe<std::uint32_t>(setor, 0x1C)),
          "setores antes do volume; o recorte do volume ja cuida disso");
    campo(b, "TotalSectors", 0x28, 8, dec(b.totalDeSetores),
          "do VOLUME, nao do disco; costuma ser o total menos um, porque o "
          "ultimo setor guarda a copia deste setor de boot");
    campo(b, "MftClusterNumber", 0x30, 8, dec(b.lcnDoMft),
          "LCN do $MFT: a partir daqui todo o resto do volume e encontrado");
    campo(b, "MftMirrClusterNumber", 0x38, 8, dec(b.lcnDoMftMirr),
          "LCN do $MFTMirr: copia dos primeiros registros da MFT, usada quando "
          "a MFT esta ilegivel");
    campo(b, "ClustersPerMftRecord", 0x40, 1,
          dec(b.bytesPorRegistroMft) + " bytes",
          "byte cru " + hex(static_cast<std::uint8_t>(b.descritorDoRegistroMft), 2) +
              (b.descritorDoRegistroMft < 0
                   ? ": NEGATIVO significa 2^|v| BYTES, nao clusters"
                   : ": positivo significa esta quantidade de clusters"));
    campo(b, "ClustersPerIndexBuffer", 0x44, 1,
          dec(b.bytesPorRegistroDeIndice) + " bytes",
          "byte cru " + hex(static_cast<std::uint8_t>(b.descritorDoIndice), 2) +
              ": mesma convencao com sinal");
    campo(b, "VolumeSerialNumber", 0x48, 8, hex(b.numeroDeSerie, 16),
          "o Windows mostra so os 32 bits de baixo: " + b.numeroDeSerieTexto());
    campo(b, "Checksum", 0x4C, 4, hex(leLe<std::uint32_t>(setor, 0x4C), 8),
          "nao verificado pelo Windows na pratica");
    campo(b, "BootstrapCode", 0x54, 426, "(codigo)",
          "o carregador do NTLDR/BOOTMGR: o mesmo papel dos 440 bytes do MBR");
    campo(b, "EndOfSectorMarker", 0x1FE, 2,
          hex(leLe<std::uint16_t>(setor, 0x1FE), 4), "0xAA55 em little-endian");

    return b;
}

}  // namespace disco::ntfs
