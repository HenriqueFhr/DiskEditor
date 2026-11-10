// ---------------------------------------------------------------------------
// src/arquivos/fat32/bpb.cpp  -  decodificacao do setor de boot e do FSInfo
//
// O setor de boot de um volume FAT e o lugar onde o sistema de arquivos se
// descreve: tamanho do setor, tamanho do cluster, onde comeca a FAT, quantas
// copias dela existem, onde esta o diretorio raiz. Sem ele, os bytes seguintes
// sao ruido - e esse e, literalmente, o argumento do slide 16 de que "o SO,
// conhecendo o sistema de arquivos, DECODIFICA os dados".
//
// Duas decisoes importantes estao aqui:
//
//  * a leitura e por DESLOCAMENTO EXPLICITO, com `leLe<T>`. Os campos do BPB
//    nao sao alinhados (`BPB_BytsPerSec` esta no offset 11, `BPB_TotSec32` no
//    32), e sobrepor um struct ao buffer dependeria de `#pragma pack`, que e
//    suposicao nao portavel sobre o compilador;
//
//  * o TIPO DE FAT vem da CONTAGEM DE CLUSTERS, nunca da string
//    `BS_FilSysType`. A especificacao da Microsoft e explicita: aquela string
//    "nao e usada pelo Microsoft Windows para determinar o tipo de FAT", e os
//    slides fazem a mesma observacao. Ha volumes FAT32 reais com "FAT16   "
//    gravado ali, e aceitar a string levaria o programa a decodificar a tabela
//    com a largura errada.
// ---------------------------------------------------------------------------
#include <cstdio>
#include <string>

#include "disco/arquivos/fat32.hpp"
#include "disco/nucleo/bytes.hpp"

namespace disco {
namespace {

std::string dec(std::uint64_t v) { return std::to_string(v); }

std::string hexa(std::uint64_t v, int digitos) {
    char s[32];
    std::snprintf(s, sizeof s, "0x%0*llX", digitos, static_cast<unsigned long long>(v));
    return s;
}

/// Texto ASCII de um campo de largura fixa, sem os espacos do fim. Usado pelos
/// campos declaratorios (BS_OEMName, BS_VolLab, BS_FilSysType), que sao
/// preenchidos com espacos a direita e NAO terminam em zero.
std::string textoFixo(std::span<const std::byte> buf, std::size_t offset,
                      std::size_t tamanho) {
    exigeFaixa(buf, offset, tamanho, "textoFixo");
    std::string s;
    s.reserve(tamanho);
    for (std::size_t i = 0; i < tamanho; ++i) {
        const auto c = std::to_integer<std::uint8_t>(buf[offset + i]);
        s.push_back(c >= 0x20 && c < 0x7F ? static_cast<char>(c) : ' ');
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

bool potenciaDeDois(std::uint32_t v) { return v != 0 && (v & (v - 1)) == 0; }

InfoVolume::Campo campo(std::string nome, std::uint32_t offset, std::uint32_t tamanho,
                        std::string valor, std::string observacao) {
    InfoVolume::Campo c;
    c.nome = std::move(nome);
    c.offset = offset;
    c.tamanho = tamanho;
    c.valor = std::move(valor);
    c.observacao = std::move(observacao);
    return c;
}

}  // namespace

const char* nomeDoTipoDeFat(TipoDeFat t) {
    switch (t) {
        case TipoDeFat::Fat12: return "FAT12";
        case TipoDeFat::Fat16: return "FAT16";
        case TipoDeFat::Fat32: return "FAT32";
    }
    return "FAT?";
}

Bpb decodificarBpb(std::span<const std::byte> setorDeBoot) {
    if (setorDeBoot.size() < 512) {
        throw ErroDeEstrutura("setor de boot menor que 512 bytes");
    }

    Bpb b;
    for (std::size_t i = 0; i < 3; ++i) {
        b.saltoDeBoot[i] = std::to_integer<std::uint8_t>(setorDeBoot[i]);
    }
    b.nomeOem             = textoFixo(setorDeBoot, 3, 8);
    b.bytesPorSetor       = leLe<std::uint16_t>(setorDeBoot, 11);
    b.setoresPorCluster   = leLe<std::uint8_t>(setorDeBoot, 13);
    b.setoresReservados   = leLe<std::uint16_t>(setorDeBoot, 14);
    b.numeroDeFats        = leLe<std::uint8_t>(setorDeBoot, 16);
    b.entradasDaRaizFat16 = leLe<std::uint16_t>(setorDeBoot, 17);
    b.totalDeSetores16    = leLe<std::uint16_t>(setorDeBoot, 19);
    b.descritorDeMidia    = leLe<std::uint8_t>(setorDeBoot, 21);
    b.setoresPorFat16     = leLe<std::uint16_t>(setorDeBoot, 22);
    b.setoresPorTrilha    = leLe<std::uint16_t>(setorDeBoot, 24);
    b.numeroDeCabecas     = leLe<std::uint16_t>(setorDeBoot, 26);
    b.setoresOcultos      = leLe<std::uint32_t>(setorDeBoot, 28);
    b.totalDeSetores32    = leLe<std::uint32_t>(setorDeBoot, 32);

    b.setoresPorFat32       = leLe<std::uint32_t>(setorDeBoot, 36);
    b.sinalizadoresDeFat    = leLe<std::uint16_t>(setorDeBoot, 40);
    b.versaoDoSistema       = leLe<std::uint16_t>(setorDeBoot, 42);
    b.clusterDaRaiz         = leLe<std::uint32_t>(setorDeBoot, 44);
    b.setorDoFsInfo         = leLe<std::uint16_t>(setorDeBoot, 48);
    b.setorDeBootDeReserva  = leLe<std::uint16_t>(setorDeBoot, 50);
    b.numeroDaUnidade       = leLe<std::uint8_t>(setorDeBoot, 64);
    b.assinaturaEstendida   = leLe<std::uint8_t>(setorDeBoot, 66);
    b.numeroDeSerie         = leLe<std::uint32_t>(setorDeBoot, 67);
    b.rotulo                = textoFixo(setorDeBoot, 71, 11);
    b.tipoDeclarado         = textoFixo(setorDeBoot, 82, 8);
    b.assinatura            = leLe<std::uint16_t>(setorDeBoot, 510);

    // -- recusa do que nao e FAT32 -----------------------------------------
    //
    // Estas excecoes nao sao "estrutura corrompida relatada": sao a resposta
    // de "este volume e seu?". `montar()` conta com elas para tentar o proximo
    // candidato, e por isso toda recusa precisa ser uma excecao, nao um campo.
    if (b.assinatura != 0xAA55) {
        throw ErroDeEstrutura("setor de boot sem a assinatura 0xAA55 (lido " +
                              hexa(b.assinatura, 4) + ")");
    }
    if (b.bytesPorSetor != 512 && b.bytesPorSetor != 1024 &&
        b.bytesPorSetor != 2048 && b.bytesPorSetor != 4096) {
        throw ErroDeEstrutura("BPB_BytsPerSec invalido: " + dec(b.bytesPorSetor));
    }
    if (!potenciaDeDois(b.setoresPorCluster) || b.setoresPorCluster > 128) {
        throw ErroDeEstrutura("BPB_SecPerClus invalido: " +
                              dec(b.setoresPorCluster));
    }
    if (b.setoresReservados == 0) {
        throw ErroDeEstrutura("BPB_RsvdSecCnt igual a zero: nao haveria setor de boot");
    }
    if (b.numeroDeFats == 0) {
        throw ErroDeEstrutura("BPB_NumFATs igual a zero: volume sem tabela de alocacao");
    }
    // Na FAT32 estes tres campos sao OBRIGATORIAMENTE zero, porque foram
    // substituidos pelas versoes de 32 bits. Um valor diferente de zero aqui
    // significa FAT12/FAT16, nao FAT32.
    if (b.entradasDaRaizFat16 != 0 || b.setoresPorFat16 != 0) {
        throw ErroDeEstrutura(
            "BPB_RootEntCnt/BPB_FATSz16 diferentes de zero: o volume e FAT12 ou FAT16");
    }
    if (b.setoresPorFat32 == 0) {
        throw ErroDeEstrutura("BPB_FATSz32 igual a zero: tabela de alocacao vazia");
    }
    // A posicao da area de dados e calculada em 32 bits em primeiroSetorDeDados.
    // Confere-se aqui, em 64, que ela nao estoura: FATSz32 = 0x80000000 + n com
    // duas FAT dava o MESMO inicio de dados que FATSz32 = n, e o volume montava
    // com uma FAT1 de 2^31 setores e a FAT2 fora do volume.
    const std::uint64_t inicioDosDados =
        static_cast<std::uint64_t>(b.setoresReservados) +
        static_cast<std::uint64_t>(b.numeroDeFats) * b.setoresPorFat32;
    if (inicioDosDados > 0xFFFFFFFFull) {
        throw ErroDeEstrutura("BPB_RsvdSecCnt + BPB_NumFATs x BPB_FATSz32 = " +
                              dec(inicioDosDados) +
                              " setores: a area de dados estaria alem dos 32 bits "
                              "de setor que a FAT32 endereca");
    }
    if (b.totalDeSetores() == 0) {
        throw ErroDeEstrutura("volume com zero setores (BPB_TotSec16 e BPB_TotSec32 nulos)");
    }
    if (b.setoresDeDados() == 0) {
        throw ErroDeEstrutura("area de dados vazia: a area reservada e as FAT "
                              "ocupam o volume inteiro");
    }

    // A DECISAO DO TIPO. E a contagem de clusters que manda - ver o cabecalho
    // deste arquivo. Se a conta der FAT12 ou FAT16, este montador recusa o
    // volume mesmo que BS_FilSysType diga "FAT32".
    const TipoDeFat tipo = b.tipo();
    if (tipo != TipoDeFat::Fat32) {
        throw ErroDeEstrutura(
            std::string("a contagem de clusters (") + dec(b.contagemDeClusters()) +
            ") classifica o volume como " + nomeDoTipoDeFat(tipo) +
            ", nao FAT32 - BS_FilSysType diz \"" + b.tipoDeclarado +
            "\", mas a string e meramente informativa");
    }
    if (b.clusterDaRaiz < kPrimeiroClusterDeDados ||
        b.clusterDaRaiz > b.ultimoCluster()) {
        throw ErroDeEstrutura("BPB_RootClus fora da area de dados: " +
                              dec(b.clusterDaRaiz));
    }
    return b;
}

std::vector<InfoVolume::Campo> descreverBpb(const Bpb& b,
                                            std::span<const std::byte> setorDeBoot) {
    std::vector<InfoVolume::Campo> c;
    c.reserve(32);

    c.push_back(campo("BS_jmpBoot", 0, 3,
                      hexa(b.saltoDeBoot[0], 2) + " " + hexa(b.saltoDeBoot[1], 2) +
                          " " + hexa(b.saltoDeBoot[2], 2),
                      "salto para o codigo de inicializacao; EB..90 ou E9...."));
    c.push_back(campo("BS_OEMName", 3, 8, "\"" + b.nomeOem + "\"",
                      "meramente informativo; nao identifica o sistema de arquivos"));
    c.push_back(campo("BPB_BytsPerSec", 11, 2, dec(b.bytesPorSetor),
                      "tamanho do setor; 512 e o valor historico do PC"));
    c.push_back(campo("BPB_SecPerClus", 13, 1, dec(b.setoresPorCluster),
                      "setores por CLUSTER (unidade de alocacao) = " +
                          tamanhoLegivel(b.bytesPorCluster()) +
                          " por cluster; potencia de dois, no maximo 128"));
    c.push_back(campo("BPB_RsvdSecCnt", 14, 2, dec(b.setoresReservados),
                      "setores antes da FAT1: setor de boot, FSInfo e as copias"));
    c.push_back(campo("BPB_NumFATs", 16, 1, dec(b.numeroDeFats),
                      "copias da tabela de alocacao; 2 e a \"copia de seguranca "
                      "da propria FAT\""));
    c.push_back(campo("BPB_RootEntCnt", 17, 2, dec(b.entradasDaRaizFat16),
                      "zero na FAT32: a raiz nao tem tamanho fixo, e um arquivo comum"));
    c.push_back(campo("BPB_TotSec16", 19, 2, dec(b.totalDeSetores16),
                      "zero na FAT32: o total vai em BPB_TotSec32, de 32 bits"));
    c.push_back(campo("BPB_Media", 21, 1, hexa(b.descritorDeMidia, 2),
                      "descritor de midia; 0xF8 = disco fixo, 0xF0 = disquete. "
                      "O mesmo valor aparece na entrada 0 da FAT"));
    c.push_back(campo("BPB_FATSz16", 22, 2, dec(b.setoresPorFat16),
                      "zero na FAT32: substituido por BPB_FATSz32"));
    c.push_back(campo("BPB_SecPerTrk", 24, 2, dec(b.setoresPorTrilha),
                      "geometria CHS, legado; o LBA a substituiu"));
    c.push_back(campo("BPB_NumHeads", 26, 2, dec(b.numeroDeCabecas),
                      "geometria CHS, legado"));
    c.push_back(campo("BPB_HiddSec", 28, 4, dec(b.setoresOcultos),
                      "setores antes do volume no disco; igual ao LBA inicial da particao"));
    c.push_back(campo("BPB_TotSec32", 32, 4, dec(b.totalDeSetores32),
                      "setores do volume = " +
                          tamanhoLegivel(b.totalDeSetores() * b.bytesPorSetor)));
    c.push_back(campo("BPB_FATSz32", 36, 4, dec(b.setoresPorFat32),
                      "setores de UMA copia da FAT = " +
                          tamanhoLegivel(static_cast<std::uint64_t>(b.setoresPorFat32) *
                                         b.bytesPorSetor) +
                          "; e o \"espaco gasto com o endereco do proximo bloco\""));
    c.push_back(campo("BPB_ExtFlags", 40, 2, hexa(b.sinalizadoresDeFat, 4),
                      (b.sinalizadoresDeFat & 0x0080u)
                          ? "bit 7 ligado: apenas UMA copia da FAT esta ativa"
                          : "as copias da FAT sao espelhadas em tempo real"));
    c.push_back(campo("BPB_FSVer", 42, 2, hexa(b.versaoDoSistema, 4),
                      "versao da estrutura; 0x0000 e a unica definida"));
    c.push_back(campo("BPB_RootClus", 44, 4, dec(b.clusterDaRaiz),
                      "cluster do diretorio raiz - a FAT32 \"aloca o diretorio raiz "
                      "em qualquer parte do disco\""));
    c.push_back(campo("BPB_FSInfo", 48, 2, dec(b.setorDoFsInfo),
                      "setor do FSInfo, que guarda o cache de clusters livres"));
    c.push_back(campo("BPB_BkBootSec", 50, 2, dec(b.setorDeBootDeReserva),
                      "copia de seguranca do setor de boot, normalmente o setor 6"));
    c.push_back(campo("BS_DrvNum", 64, 1, hexa(b.numeroDaUnidade, 2),
                      "unidade para a INT 13h; 0x80 = primeiro disco fixo"));
    c.push_back(campo("BS_BootSig", 66, 1, hexa(b.assinaturaEstendida, 2),
                      b.assinaturaEstendida == 0x29
                          ? "0x29: os tres campos seguintes sao validos"
                          : "diferente de 0x29: serie, rotulo e tipo podem ser lixo"));
    c.push_back(campo("BS_VolID", 67, 4, hexa(b.numeroDeSerie, 8),
                      "numero de serie do volume, sorteado na formatacao"));
    c.push_back(campo("BS_VolLab", 71, 11, "\"" + b.rotulo + "\"",
                      "rotulo; o valor autoritativo e a entrada de rotulo do "
                      "diretorio raiz"));
    c.push_back(campo("BS_FilSysType", 82, 8, "\"" + b.tipoDeclarado + "\"",
                      "MERAMENTE INFORMATIVO: o tipo de FAT vem da contagem de "
                      "clusters, que aqui da " + dec(b.contagemDeClusters()) +
                      " clusters = " + nomeDoTipoDeFat(b.tipo())));
    c.push_back(campo("Signature_word", 510, 2, hexa(b.assinatura, 4),
                      "0xAA55 obrigatorio, nos dois ultimos bytes do setor"));

    // Campos derivados: nao estao no disco, e por isso recebem tamanho zero.
    // Entram na mesma tabela porque sao o que a camada de cima realmente usa.
    c.push_back(campo("(derivado) primeiroSetorDeDados", 0, 0,
                      dec(b.primeiroSetorDeDados()),
                      "RsvdSecCnt + NumFATs x FATSz32"));
    c.push_back(campo("(derivado) setoresDeDados", 0, 0, dec(b.setoresDeDados()),
                      "TotSec32 - primeiroSetorDeDados"));
    c.push_back(campo("(derivado) contagemDeClusters", 0, 0,
                      dec(b.contagemDeClusters()),
                      "setoresDeDados / SecPerClus; DECIDE o tipo de FAT"));
    c.push_back(campo("(derivado) tipoDeFat", 0, 0, nomeDoTipoDeFat(b.tipo()),
                      "FAT12 se <= 4084 clusters, FAT16 se <= 65524, FAT32 acima"));

    // O setor de boot e tambem o primeiro setor de codigo de inicializacao do
    // volume; registrar o tamanho lido deixa claro que nada foi suposto.
    c.push_back(campo("(leitura)", 0, static_cast<std::uint32_t>(setorDeBoot.size()),
                      dec(setorDeBoot.size()) + " bytes",
                      "tamanho do buffer efetivamente lido do dispositivo"));
    return c;
}

FsInfo decodificarFsInfo(std::span<const std::byte> setor) {
    FsInfo f;
    if (setor.size() < 512) return f;
    f.presente = true;
    f.assinaturaInicial    = leLe<std::uint32_t>(setor, 0);
    f.assinaturaDoMeio     = leLe<std::uint32_t>(setor, 484);
    f.clustersLivres       = leLe<std::uint32_t>(setor, 488);
    f.proximoClusterLivre  = leLe<std::uint32_t>(setor, 492);
    f.assinaturaFinal      = leLe<std::uint32_t>(setor, 508);
    // "RRaA", "rrAa" e 0xAA550000, em little-endian.
    f.assinaturasValidas = f.assinaturaInicial == 0x41615252u &&
                           f.assinaturaDoMeio == 0x61417272u &&
                           f.assinaturaFinal == 0xAA550000u;
    return f;
}

std::vector<InfoVolume::Campo> descreverFsInfo(const FsInfo& f) {
    std::vector<InfoVolume::Campo> c;
    if (!f.presente) {
        c.push_back(campo("FSInfo", 0, 0, "ausente",
                          "BPB_FSInfo nulo ou setor ilegivel"));
        return c;
    }
    c.push_back(campo("FSI_LeadSig", 0, 4, hexa(f.assinaturaInicial, 8),
                      "0x41615252 = \"RRaA\""));
    c.push_back(campo("FSI_StrucSig", 484, 4, hexa(f.assinaturaDoMeio, 8),
                      "0x61417272 = \"rrAa\""));
    c.push_back(campo("FSI_Free_Count", 488, 4,
                      f.clustersLivres == 0xFFFFFFFFu ? "desconhecido (0xFFFFFFFF)"
                                                      : dec(f.clustersLivres),
                      "CACHE da contagem de clusters livres; a especificacao "
                      "admite que esteja errada - a FAT e quem manda"));
    c.push_back(campo("FSI_Nxt_Free", 492, 4,
                      f.proximoClusterLivre == 0xFFFFFFFFu
                          ? "desconhecido (0xFFFFFFFF)"
                          : dec(f.proximoClusterLivre),
                      "ponta da LISTA DE BLOCOS LIVRES: por onde o driver comeca "
                      "a procurar cluster livre"));
    c.push_back(campo("FSI_TrailSig", 508, 4, hexa(f.assinaturaFinal, 8),
                      "0xAA550000"));
    return c;
}

}  // namespace disco
