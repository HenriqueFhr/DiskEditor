#pragma once
// ---------------------------------------------------------------------------
// disco/arquivos/raspberry.hpp  -  fabrica do CARTAO SD do Raspberry Pi OS
//
// Unidade 17 (sistemas embarcados) sem hardware: gera, byte a byte, uma imagem
// com o LAYOUT do cartao SD que o Raspberry Pi OS grava, para que o programa
// a leia com os mesmos leitores que usaria no cartao de verdade.
//
// O QUE E REAL E O QUE E FICTICIO. O layout segue o gerador oficial das
// imagens, o pi-gen (github.com/RPi-Distro/pi-gen), conferido em 05/11/2026:
//
//   * export-image/prerun.sh: tabela MBR ("parted mklabel msdos"); particao 1
//     FAT32 com rotulo "bootfs" ("mkdosfs -n bootfs -F 32 -s 1"); particao 2
//     ext4 com rotulo "rootfs" ("mke2fs -t ext4 -L rootfs -O ^64bit,^huge_file");
//     inicio e tamanho das particoes alinhados a ALIGN, e os primeiros 4 bytes
//     do setor 0 com o stub "cli; hlt; jmp $-1" (fa f4 eb fd);
//   * ALIGN vale 8 MiB desde o commit f621f9e (12/03/2025, "Align partition
//     start boundaries to 8M": cartoes maiores tem bloco de apagamento de
//     8 MiB). ANTES disso valia 4 MiB - a bootfs comecava no LBA 8192, o valor
//     que a documentacao do curso cita. A fabrica usa 8 MiB por padrao e aceita
//     4 MiB para reproduzir as imagens anteriores a 2025;
//   * export-image/04-set-partuuid/00-run.sh: o PARTUUID e a ASSINATURA DE
//     DISCO do MBR (4 bytes no offset 440, lidos como inteiro little-endian)
//     em hexadecimal, seguida de "-01" ou "-02". E esse texto que vai para o
//     root= do cmdline.txt. O nucleo do Linux monta o mesmo texto ao ler o MBR
//     (block/partitions/msdos.c, formato "%08x-%02x").
//
// Ficticio, e declarado no proprio conteudo: start4.elf, fixup4.dat,
// kernel8.img e bcm2711-rpi-4-b.dtb sao STUBS de texto com o nome dos arquivos
// reais. Os originais sao firmware proprietario da Broadcom/Raspberry Pi e nao
// foram copiados. config.txt e cmdline.txt sao plausiveis e coerentes com a
// imagem. Na particao ext4 so existe o SUPERBLOCO: o leitor do projeto so le o
// superbloco, e gravar bitmaps, tabela de i-nodes e journal seria fabricar o
// que nada no programa confere. A imagem, por isso, NAO monta no Linux.
// ---------------------------------------------------------------------------

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "disco/arquivos/ext4.hpp"
#include "disco/dispositivo/dispositivo.hpp"

namespace disco {

inline constexpr std::uint8_t kTipoMbrFat32Lba = 0x0C;
inline constexpr std::uint8_t kTipoMbrLinux = 0x83;

struct ParametrosDaImagemRpi {
    /// Alinhamento de inicio e tamanho das particoes: o ALIGN do pi-gen.
    std::uint64_t alinhamentoEmBytes{8ull * 1024 * 1024};
    /// O pi-gen usa 512 MiB; o padrao aqui e menor para a imagem caber em
    /// memoria nos testes. Precisa ser grande o bastante para mais de 65524
    /// clusters de 512 bytes, senao, pela especificacao, seria FAT16.
    std::uint64_t tamanhoDoBootfs{48ull * 1024 * 1024};
    std::uint64_t tamanhoDoRootfs{16ull * 1024 * 1024};
    /// Assinatura de disco do MBR (offset 440). Na imagem real e aleatoria.
    std::uint32_t identificadorDoDisco{0x5C3A91E4u};
    std::uint32_t numeroDeSerieDoBootfs{0x2E4F7A10u};
    std::array<std::uint8_t, 16> uuidDoRootfs{0x3b, 0x1d, 0x6a, 0x52, 0x8c, 0x0e, 0x4f, 0x7a,
                                              0x9d, 0x21, 0x5e, 0x6f, 0x7a, 0x8b, 0x9c, 0x0d};
    /// Instante de criacao (Unix, UTC) gravado no superbloco. Fixo para que o
    /// teste confira o valor exato: 2026-11-05 00:00:00 UTC.
    std::uint32_t instanteDeCriacao{1793836800u};
};

/// Um arquivo gravado na bootfs, com o que o teste precisa conferir.
struct ArquivoDoBootfs {
    std::string nome;                ///< como o Linux grava: "config.txt"
    std::string nomeCurto;           ///< 8.3 legivel: "CONFIG.TXT", "BCM271~1.DTB"
    bool nomeLongo{false};           ///< precisou de entradas LFN
    bool ficticio{false};            ///< stub no lugar de firmware proprietario
    std::uint32_t primeiroCluster{0};
    std::uint32_t quantidadeDeClusters{0};
    std::vector<std::byte> conteudo;
};

struct RelatoDaImagemRpi {
    std::size_t   bytesPorSetor{512};
    std::uint64_t totalDeSetores{0};
    std::uint64_t setoresPorAlinhamento{0};
    std::uint32_t identificadorDoDisco{0};

    Lba           inicioDoBootfs{0};
    std::uint64_t setoresDoBootfs{0};
    Lba           inicioDoRootfs{0};
    std::uint64_t setoresDoRootfs{0};

    std::string partuuidDoBootfs;    ///< "5c3a91e4-01"
    std::string partuuidDoRootfs;    ///< "5c3a91e4-02"

    // geometria da FAT32 decidida pela fabrica
    std::uint16_t setoresReservados{0};
    std::uint32_t setoresPorFat{0};
    std::uint64_t totalDeClusters{0};

    std::vector<ArquivoDoBootfs> arquivos;
    std::string configTxt;
    std::string cmdlineTxt;

    /// O superbloco exatamente como foi gravado (campos de entrada).
    SuperblocoExt4 superbloco;

    std::vector<std::string> descricao;

    [[nodiscard]] const ArquivoDoBootfs* porNome(const std::string& nome) const;
};

/// O PARTUUID de uma particao MBR, como o nucleo do Linux e o pi-gen o formam:
/// assinatura de disco em 8 digitos hexadecimais minusculos, hifen, numero da
/// particao em 2 digitos. Ex.: (0x5C3A91E4, 2) -> "5c3a91e4-02".
[[nodiscard]] std::string partuuidMbr(std::uint32_t identificadorDoDisco, int particao);

/// Extrai o valor de "root=PARTUUID=" de uma linha de comando do nucleo.
/// Devolve vazio se nao houver.
[[nodiscard]] std::string partuuidDoCmdline(const std::string& cmdline);

/// Gera a imagem inteira em memoria. Nao toca em arquivo algum.
[[nodiscard]] std::vector<std::byte> gerarImagemRpi(const ParametrosDaImagemRpi& parametros,
                                                    RelatoDaImagemRpi* relato = nullptr);

/// Atalho para os testes: a imagem como dispositivo em memoria (disco inteiro,
/// com o MBR no LBA 0).
[[nodiscard]] DispositivoPtr criarImagemRpiDeTeste(const ParametrosDaImagemRpi& parametros = {},
                                                   RelatoDaImagemRpi* relato = nullptr);

}  // namespace disco
