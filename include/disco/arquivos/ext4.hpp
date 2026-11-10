#pragma once
// ---------------------------------------------------------------------------
// disco/arquivos/ext4.hpp  -  CAMADA 3: SUPERBLOCO do ext2/ext3/ext4
//
// ESCOPO DECLARADO: este modulo le SOMENTE o superbloco. Ele identifica o
// sistema de arquivos, decodifica os campos e confere a soma de verificacao,
// mas NAO percorre diretorios, NAO le i-nodes e NAO segue extents. Um leitor
// completo de ext4 (descritores de grupo, bitmaps, tabela de i-nodes, arvore de
// extents, diretorios com hash) esta fora do escopo do trabalho. Por isso o
// ext4 NAO implementa `SistemaDeArquivos`: fingir que implementa, devolvendo
// listas vazias, seria pior do que dizer que nao implementa.
//
// Ainda assim, ler o superbloco e mais honesto que relatar "particao
// desconhecida": o programa sabe dizer QUE sistema de arquivos esta ali, de que
// tamanho, com que bloco, quantos i-nodes, qual rotulo e quais caracteristicas
// o nucleo do Linux vai exigir para monta-lo.
//
// FONTE DO LAYOUT. Os deslocamentos seguem a documentacao do nucleo do Linux,
// "ext4 Data Structures and Algorithms", secao "Super Block"
// (Documentation/filesystems/ext4/super.rst), e a `struct ext4_super_block` de
// fs/ext4/ext4.h. A soma de verificacao segue `ext4_superblock_csum()` do mesmo
// arquivo e `ext2fs_superblock_csum()` do e2fsprogs. O leitor foi conferido
// contra um superbloco REAL, gravado pelo mke2fs 1.47.0 com as opcoes do
// Raspberry Pi OS (ver tests/teste_ext4.cpp).
//
// Tres particularidades da estrutura, comentadas onde aparecem:
//
//  1. o superbloco fica no BYTE 1024 do volume, qualquer que seja o tamanho do
//     bloco: os primeiros 1024 bytes sao reservados para um setor de boot de
//     outro sistema (e por isso a mesma particao pode ter os dois);
//  2. o tamanho do bloco nao e gravado: grava-se o EXPOENTE, e o bloco vale
//     2^(10 + s_log_block_size) bytes;
//  3. as caracteristicas vem em tres mascaras com semanticas diferentes -
//     compat (pode ignorar), incompat (nao pode montar se nao conhecer) e
//     ro_compat (pode montar somente leitura se nao conhecer). E a forma de o
//     formato evoluir sem quebrar leitores antigos, e e ela que distingue ext2,
//     ext3 e ext4, que compartilham o mesmo numero magico.
// ---------------------------------------------------------------------------

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "disco/arquivos/sistema_arquivos.hpp"
#include "disco/dispositivo/dispositivo.hpp"

namespace disco {

// ---------------------------------------------------------------------------
// Constantes da estrutura de disco
// ---------------------------------------------------------------------------

/// O superbloco comeca no byte 1024 do volume, sempre.
inline constexpr std::uint64_t kOffsetDoSuperblocoExt = 1024;
inline constexpr std::size_t kTamanhoDoSuperblocoExt = 1024;
/// s_magic, no offset 0x38. O mesmo valor para ext2, ext3 e ext4.
inline constexpr std::uint16_t kMagicaExt = 0xEF53;
inline constexpr std::size_t kOffsetDaMagicaNoSuperbloco = 0x38;
/// s_checksum: os ultimos 4 bytes do superbloco, cobrindo tudo o que vem antes.
inline constexpr std::size_t kOffsetDoChecksumNoSuperbloco = 0x3FC;

// Caracteristicas COMPAT: um nucleo que nao as conheca pode montar normalmente.
inline constexpr std::uint32_t kExtCompatDirPrealloc  = 0x0001;
inline constexpr std::uint32_t kExtCompatImagicInodes = 0x0002;
inline constexpr std::uint32_t kExtCompatHasJournal   = 0x0004;
inline constexpr std::uint32_t kExtCompatExtAttr      = 0x0008;
inline constexpr std::uint32_t kExtCompatResizeInode  = 0x0010;
inline constexpr std::uint32_t kExtCompatDirIndex     = 0x0020;
inline constexpr std::uint32_t kExtCompatSparseSuper2 = 0x0200;
inline constexpr std::uint32_t kExtCompatFastCommit   = 0x0400;
inline constexpr std::uint32_t kExtCompatOrphanFile   = 0x1000;

// Caracteristicas INCOMPAT: um nucleo que nao as conheca RECUSA montar.
inline constexpr std::uint32_t kExtIncompatCompression = 0x00001;
inline constexpr std::uint32_t kExtIncompatFiletype    = 0x00002;
inline constexpr std::uint32_t kExtIncompatRecover     = 0x00004;
inline constexpr std::uint32_t kExtIncompatJournalDev  = 0x00008;
inline constexpr std::uint32_t kExtIncompatMetaBg      = 0x00010;
inline constexpr std::uint32_t kExtIncompatExtents     = 0x00040;
inline constexpr std::uint32_t kExtIncompat64Bit       = 0x00080;
inline constexpr std::uint32_t kExtIncompatMmp         = 0x00100;
inline constexpr std::uint32_t kExtIncompatFlexBg      = 0x00200;
inline constexpr std::uint32_t kExtIncompatEaInode     = 0x00400;
inline constexpr std::uint32_t kExtIncompatDirData     = 0x01000;
inline constexpr std::uint32_t kExtIncompatCsumSeed    = 0x02000;
inline constexpr std::uint32_t kExtIncompatLargeDir    = 0x04000;
inline constexpr std::uint32_t kExtIncompatInlineData  = 0x08000;
inline constexpr std::uint32_t kExtIncompatEncrypt     = 0x10000;
inline constexpr std::uint32_t kExtIncompatCasefold    = 0x20000;

// Caracteristicas RO_COMPAT: sem conhece-las, so e permitido montar para
// leitura - escrever poderia deixar a estrutura inconsistente.
inline constexpr std::uint32_t kExtRoCompatSparseSuper   = 0x0001;
inline constexpr std::uint32_t kExtRoCompatLargeFile     = 0x0002;
inline constexpr std::uint32_t kExtRoCompatBtreeDir      = 0x0004;
inline constexpr std::uint32_t kExtRoCompatHugeFile      = 0x0008;
inline constexpr std::uint32_t kExtRoCompatGdtCsum       = 0x0010;
inline constexpr std::uint32_t kExtRoCompatDirNlink      = 0x0020;
inline constexpr std::uint32_t kExtRoCompatExtraIsize    = 0x0040;
inline constexpr std::uint32_t kExtRoCompatQuota         = 0x0100;
inline constexpr std::uint32_t kExtRoCompatBigalloc      = 0x0200;
inline constexpr std::uint32_t kExtRoCompatMetadataCsum  = 0x0400;
inline constexpr std::uint32_t kExtRoCompatReadonly      = 0x1000;
inline constexpr std::uint32_t kExtRoCompatProject       = 0x2000;
inline constexpr std::uint32_t kExtRoCompatVerity        = 0x8000;
inline constexpr std::uint32_t kExtRoCompatOrphanPresent = 0x10000;

/// ext2, ext3 e ext4 tem o MESMO numero magico. Quem os distingue sao as
/// caracteristicas: journal sem nada de ext4 e ext3; qualquer caracteristica
/// introduzida pelo ext4 (extents, flex_bg, 64bit, metadata_csum, ...) e ext4.
/// E o mesmo criterio do `blkid`.
enum class VarianteExt { Ext2, Ext3, Ext4 };
[[nodiscard]] const char* nomeDaVarianteExt(VarianteExt v);

// ---------------------------------------------------------------------------
// O superbloco
// ---------------------------------------------------------------------------

/// Os campos do superbloco, com o nome oficial e o offset em comentario. Os
/// campos de 64 bits do ext4 sao gravados em DUAS metades (`_lo` na parte
/// antiga do superbloco, `_hi` na parte acrescentada depois): aqui ja vem
/// recompostos, e so usam a metade alta quando a caracteristica 64bit esta
/// ligada, como faz o nucleo.
struct SuperblocoExt4 {
    std::uint32_t inodes{0};                  ///< 0x00  s_inodes_count
    std::uint64_t blocos{0};                  ///< 0x04  s_blocks_count_lo (+0x150 _hi)
    std::uint64_t blocosReservados{0};        ///< 0x08  s_r_blocks_count_lo (+0x154 _hi)
    std::uint64_t blocosLivres{0};            ///< 0x0C  s_free_blocks_count_lo (+0x158 _hi)
    std::uint32_t inodesLivres{0};            ///< 0x10  s_free_inodes_count
    std::uint32_t primeiroBlocoDeDados{0};    ///< 0x14  s_first_data_block
    std::uint32_t logDoTamanhoDoBloco{0};     ///< 0x18  s_log_block_size
    std::uint32_t logDoTamanhoDoCluster{0};   ///< 0x1C  s_log_cluster_size
    std::uint32_t blocosPorGrupo{0};          ///< 0x20  s_blocks_per_group
    std::uint32_t clustersPorGrupo{0};        ///< 0x24  s_clusters_per_group
    std::uint32_t inodesPorGrupo{0};          ///< 0x28  s_inodes_per_group
    std::uint32_t ultimaMontagem{0};          ///< 0x2C  s_mtime (Unix)
    std::uint32_t ultimaEscrita{0};           ///< 0x30  s_wtime
    std::uint16_t montagens{0};               ///< 0x34  s_mnt_count
    std::int16_t  maximoDeMontagens{0};       ///< 0x36  s_max_mnt_count (-1 = sem limite)
    std::uint16_t magica{0};                  ///< 0x38  s_magic 0xEF53
    std::uint16_t estado{0};                  ///< 0x3A  s_state
    std::uint16_t comportamentoEmErro{0};     ///< 0x3C  s_errors
    std::uint16_t revisaoMenor{0};            ///< 0x3E  s_minor_rev_level
    std::uint32_t ultimaVerificacao{0};       ///< 0x40  s_lastcheck
    std::uint32_t intervaloDeVerificacao{0};  ///< 0x44  s_checkinterval
    std::uint32_t sistemaCriador{0};          ///< 0x48  s_creator_os (0 = Linux)
    std::uint32_t revisao{0};                 ///< 0x4C  s_rev_level (1 = dinamica)
    std::uint16_t uidReservado{0};            ///< 0x50  s_def_resuid
    std::uint16_t gidReservado{0};            ///< 0x52  s_def_resgid
    std::uint32_t primeiroInodeLivre{0};      ///< 0x54  s_first_ino
    std::uint16_t tamanhoDoInode{0};          ///< 0x58  s_inode_size
    std::uint16_t grupoDesteSuperbloco{0};    ///< 0x5A  s_block_group_nr
    std::uint32_t compat{0};                  ///< 0x5C  s_feature_compat
    std::uint32_t incompat{0};                ///< 0x60  s_feature_incompat
    std::uint32_t roCompat{0};                ///< 0x64  s_feature_ro_compat
    std::array<std::uint8_t, 16> uuid{};      ///< 0x68  s_uuid
    std::string   rotulo;                     ///< 0x78  s_volume_name (16 bytes)
    std::string   ultimoPontoDeMontagem;      ///< 0x88  s_last_mounted (64 bytes)
    std::uint16_t blocosGdtReservados{0};     ///< 0xCE  s_reserved_gdt_blocks
    std::uint32_t inodeDoJournal{0};          ///< 0xE0  s_journal_inum
    std::array<std::uint8_t, 16> sementeDeHash{};  ///< 0xEC s_hash_seed
    std::uint8_t  versaoDeHashPadrao{0};      ///< 0xFC  s_def_hash_version
    std::uint8_t  tipoDeCopiaDoJournal{0};    ///< 0xFD  s_jnl_backup_type (1 = blocos do i-node)
    std::uint16_t tamanhoDoDescritor{0};      ///< 0xFE  s_desc_size (0 = 32 bytes)
    std::uint32_t opcoesPadraoDeMontagem{0};  ///< 0x100 s_default_mount_opts
    std::uint32_t criacao{0};                 ///< 0x108 s_mkfs_time
    /// 0x10C s_jnl_blocks: COPIA do mapa de blocos do i-node 8 (os 15 valores
    /// de i_block[]) mais i_size alto e baixo. Se a tabela de i-nodes se
    /// perder, o journal ainda e localizavel pelo superbloco. Com extents, o
    /// primeiro valor comeca com 0xF30A, o numero magico do cabecalho da arvore
    /// de extents - a alocacao indexada do ext4 aparece ate aqui.
    std::array<std::uint32_t, 17> copiaDoJournal{};
    std::uint16_t extraIsizeMinimo{0};        ///< 0x15C s_min_extra_isize
    std::uint16_t extraIsizeDesejado{0};      ///< 0x15E s_want_extra_isize
    std::uint32_t sinalizadores{0};           ///< 0x160 s_flags
    std::uint8_t  logDeGruposPorFlex{0};      ///< 0x174 s_log_groups_per_flex
    std::uint8_t  tipoDeChecksum{0};          ///< 0x175 s_checksum_type (1 = crc32c)
    std::uint64_t kibEscritos{0};             ///< 0x178 s_kbytes_written
    std::uint32_t clustersDeSobrecarga{0};    ///< 0x248 s_overhead_clusters
    std::uint32_t checksum{0};                ///< 0x3FC s_checksum

    // -- conferencias feitas na decodificacao (regra 4: relata, nao lanca) --
    /// metadata_csum ligado: so entao s_checksum tem significado.
    [[nodiscard]] bool temChecksum() const {
        return (roCompat & kExtRoCompatMetadataCsum) != 0;
    }
    std::uint32_t checksumCalculado{0};
    bool checksumConfere{false};
    /// Problemas encontrados: campos incoerentes, caracteristica incompativel
    /// desconhecida, soma que nao confere, superbloco maior que a particao.
    std::vector<std::string> achados;

    // -- grandezas derivadas -------------------------------------------------
    /// 2^(10 + s_log_block_size): o tamanho do bloco nao e gravado, o expoente
    /// e. 1024 (log 0), 2048, 4096 (log 2, o padrao), ate 65536 (log 6).
    [[nodiscard]] std::uint64_t tamanhoDoBloco() const {
        return logDoTamanhoDoBloco <= 6 ? (1024ull << logDoTamanhoDoBloco) : 0;
    }
    /// blocos x tamanho do bloco, SATURADO em 2^64 - 1: num superbloco forjado
    /// (64bit com s_blocks_count_hi alto) o produto estouraria e daria um
    /// tamanho pequeno, escondendo a incoerencia "maior que a particao".
    [[nodiscard]] std::uint64_t bytesTotais() const {
        const std::uint64_t bloco = tamanhoDoBloco();
        if (bloco != 0 && blocos > ~std::uint64_t{0} / bloco) return ~std::uint64_t{0};
        return blocos * bloco;
    }
    /// Grupos de blocos: o ext divide o volume em grupos, cada um com o seu
    /// bitmap de blocos, bitmap de i-nodes e pedaco da tabela de i-nodes - a
    /// mesma ideia de localidade dos cilindros do FFS.
    [[nodiscard]] std::uint64_t quantidadeDeGrupos() const {
        if (blocosPorGrupo == 0 || blocos <= primeiroBlocoDeDados) return 0;
        return (blocos - primeiroBlocoDeDados + blocosPorGrupo - 1) / blocosPorGrupo;
    }
    [[nodiscard]] VarianteExt variante() const;
    /// UUID no formato 8-4-4-4-12, minusculas, na ORDEM DOS BYTES. Diferente
    /// do GUID da GPT, o UUID do ext nao tem campos little-endian.
    [[nodiscard]] std::string uuidTexto() const;
};

/// Decodifica os 1024 bytes do superbloco (a partir do byte 1024 do volume).
/// Lanca `ErroDeEstrutura` se o buffer for curto ou se s_magic nao for 0xEF53:
/// sem o numero magico nao ha superbloco algum a relatar. Qualquer outra
/// incoerencia vai para `achados`.
///
/// `bytesDoVolume`, se diferente de zero, e o tamanho da particao, para conferir
/// se o superbloco nao declara mais blocos do que cabem nela.
[[nodiscard]] SuperblocoExt4 decodificarSuperblocoExt4(std::span<const std::byte> bytes,
                                                       std::uint64_t bytesDoVolume = 0);

/// Le o superbloco de um volume (LBA 0 = primeiro setor da particao) pela
/// camada 1 e o decodifica. Lanca `ErroDeEstrutura` se nao houver ext ali.
[[nodiscard]] SuperblocoExt4 lerSuperblocoExt4(Dispositivo& volume);

/// A decodificacao campo a campo, para a tela: nome oficial, offset, tamanho,
/// valor e observacao. Mesmo formato do BPB da FAT32.
[[nodiscard]] std::vector<InfoVolume::Campo> descreverSuperblocoExt4(
    const SuperblocoExt4& sb);

/// Nomes das caracteristicas ligadas, na grafia do `dumpe2fs`
/// ("has_journal", "extent", "metadata_csum", ...). Bits desconhecidos saem
/// como "compat_0x...", "incompat_0x...".
[[nodiscard]] std::vector<std::string> nomesDasCaracteristicasExt(const SuperblocoExt4& sb);

/// O caminho inverso: grava os campos de `sb` em 1024 bytes e, se
/// metadata_csum estiver ligado, calcula s_checksum. Usado pela fabrica da
/// imagem do Raspberry Pi. Campos que a struct nao representa ficam em zero.
[[nodiscard]] std::vector<std::byte> codificarSuperblocoExt4(const SuperblocoExt4& sb);

/// CRC-32C (Castagnoli, polinomio refletido 0x82F63B78) SEM a inversao final:
/// e a forma "crua" que o ext4 usa. O nucleo calcula
/// `crc32c(~0, superbloco, 0x3FC)` e grava o resultado sem inverter, de modo
/// que s_checksum e o COMPLEMENTO do CRC-32C padrao (o do iSCSI). Para obter o
/// valor padrao, aplique `~` ao resultado partindo de 0xFFFFFFFF.
[[nodiscard]] std::uint32_t crc32cBruto(std::uint32_t inicial,
                                        std::span<const std::byte> dados);

/// O s_checksum que o superbloco deveria ter: crc32c cru dos bytes 0..0x3FB.
[[nodiscard]] std::uint32_t checksumDoSuperblocoExt4(std::span<const std::byte> bytes);

/// Texto de um instante Unix (UTC), "AAAA-MM-DD hh:mm:ss"; "-" para zero, que
/// no superbloco significa "nunca".
[[nodiscard]] std::string dataHoraUnix(std::uint32_t segundos);

}  // namespace disco
