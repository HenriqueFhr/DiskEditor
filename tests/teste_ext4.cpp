// ---------------------------------------------------------------------------
// tests/teste_ext4.cpp  -  leitor do SUPERBLOCO ext2/ext3/ext4
//
// O caso central confere o leitor contra um superbloco REAL, nao fabricado por
// este projeto: os 1024 bytes que o mke2fs 1.47.0 (e2fsprogs, Ubuntu no WSL)
// gravou com as opcoes do pi-gen, em 05/11/2026:
//
//     truncate -s 16M r.img
//     E2FSPROGS_FAKE_TIME=1793836800 mke2fs -q -t ext4 -b 4096 -L rootfs
//         -O ^64bit,^huge_file -U 3b1d6a52-8c0e-4f7a-9d21-5e6f7a8b9c0d
//         -E hash_seed=11111111-2222-3333-4444-555555555555 r.img
//     (uma linha so; quebrada aqui para caber)
//     dd if=r.img bs=1 skip=1024 count=1024 | xxd -p
//
// Os valores esperados sao os que o `dumpe2fs -h r.img` imprimiu para a mesma
// imagem (citados em cada conferencia). Se o leitor errasse um offset, uma
// largura ou a forma da soma crc32c, este teste acusaria contra uma fonte
// independente do projeto. O layout segue Documentation/filesystems/ext4/
// super.rst do nucleo do Linux.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <string>
#include <vector>

#include "disco/arquivos/ext4.hpp"
#include "disco/arquivos/fat32.hpp"
#include "disco/nucleo/bytes.hpp"
#include "prova.hpp"

using namespace disco;

namespace {

/// Os bytes NAO nulos do superbloco real: 0x000-0x17F, 0x248-0x24B e
/// 0x3FC-0x3FF. Todo o resto e zero (conferido com um script na geracao).
const char* const kSuperblocoRealInicio =
    "0010000000100000cc000000f60a0000f50f0000000000000200000002000000"
    "0080000000800000001000000000000000c7eb6a0000ffff53ef010001000000"
    "00c7eb6a000000000000000001000000000000000b000000000100003c000000"
    "42020000630400003b1d6a528c0e4f7a9d215e6f7a8b9c0d726f6f7466730000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0800000000000000000000001111111122223333444455555555555501010000"
    "0c0000000000000000c7eb6a0af303000400000000000000000000000a000000"
    "080000000a0000000f0000001300000019000000e70300002301000000000000"
    "0000000000000000000000000000400000000000000000000000000020002000"
    "0100000000000000000000000000000000000000040100000d00000000000000";
const char* const kSuperbloco0x248 = "04050000";
const char* const kSuperbloco0x3FC = "40657ba4";

void colarHex(std::vector<std::byte>& destino, std::size_t offset, const char* hex) {
    const std::string s = hex;
    for (std::size_t i = 0; i + 1 < s.size(); i += 2) {
        destino[offset + i / 2] =
            static_cast<std::byte>(std::stoul(s.substr(i, 2), nullptr, 16));
    }
}

std::vector<std::byte> superblocoReal() {
    std::vector<std::byte> v(1024, std::byte{0});
    colarHex(v, 0x000, kSuperblocoRealInicio);
    colarHex(v, 0x248, kSuperbloco0x248);
    colarHex(v, 0x3FC, kSuperbloco0x3FC);
    return v;
}

std::vector<std::byte> bytesDe(const std::string& texto) {
    std::vector<std::byte> v(texto.size());
    for (std::size_t i = 0; i < texto.size(); ++i) {
        v[i] = static_cast<std::byte>(static_cast<unsigned char>(texto[i]));
    }
    return v;
}

bool tem(const std::vector<std::string>& v, const std::string& s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}

bool algumContem(const std::vector<std::string>& v, const std::string& trecho) {
    return std::any_of(v.begin(), v.end(),
                       [&](const std::string& s) { return s.find(trecho) != std::string::npos; });
}

const InfoVolume::Campo* campo(const std::vector<InfoVolume::Campo>& c,
                               const std::string& nome) {
    for (const auto& x : c) {
        if (x.nome == nome) return &x;
    }
    return nullptr;
}

}  // namespace

int main() {
    PROVA("crc32c: vetor de referencia '123456789' = 0xE3069283 (RFC 3720)") {
        // O valor PADRAO do CRC-32C inverte a saida; o ext4 grava a forma crua.
        const auto dados = bytesDe("123456789");
        CONFERE_IGUAL(~crc32cBruto(0xFFFFFFFFu, dados), 0xE3069283u);
    }

    PROVA("superbloco real do mke2fs: geometria igual a do dumpe2fs") {
        const auto sb = decodificarSuperblocoExt4(superblocoReal());
        CONFERE_IGUAL(sb.magica, std::uint16_t{0xEF53});   // Filesystem magic number
        CONFERE_IGUAL(sb.inodes, 4096u);                    // Inode count
        CONFERE_IGUAL(sb.blocos, std::uint64_t{4096});      // Block count
        CONFERE_IGUAL(sb.blocosReservados, std::uint64_t{204});  // Reserved block count
        CONFERE_IGUAL(sb.blocosLivres, std::uint64_t{2806});     // Free blocks
        CONFERE_IGUAL(sb.inodesLivres, 4085u);              // Free inodes
        CONFERE_IGUAL(sb.primeiroBlocoDeDados, 0u);         // First block
        CONFERE_IGUAL(sb.tamanhoDoBloco(), std::uint64_t{4096});  // Block size
        CONFERE_IGUAL(sb.blocosPorGrupo, 32768u);           // Blocks per group
        CONFERE_IGUAL(sb.inodesPorGrupo, 4096u);            // Inodes per group
        CONFERE_IGUAL(sb.quantidadeDeGrupos(), std::uint64_t{1});
        CONFERE_IGUAL(sb.primeiroInodeLivre, 11u);          // First inode
        CONFERE_IGUAL(sb.tamanhoDoInode, std::uint16_t{256});  // Inode size
        CONFERE_IGUAL(sb.inodeDoJournal, 8u);               // Journal inode
        CONFERE_IGUAL(sb.revisao, 1u);                      // revision 1 (dynamic)
        CONFERE_IGUAL(sb.maximoDeMontagens, std::int16_t{-1});  // Maximum mount count
        CONFERE_IGUAL(sb.estado, std::uint16_t{1});         // clean
        CONFERE_IGUAL(sb.comportamentoEmErro, std::uint16_t{1});  // Continue
        CONFERE_IGUAL(sb.clustersDeSobrecarga, 1284u);      // Overhead clusters
        CONFERE_IGUAL(sb.logDeGruposPorFlex, std::uint8_t{4});  // Flex block group size 16
        CONFERE_IGUAL(sb.kibEscritos, std::uint64_t{13});   // Lifetime writes: 13 kB
        CONFERE_IGUAL(sb.extraIsizeMinimo, std::uint16_t{32});
        CONFERE_IGUAL(sb.opcoesPadraoDeMontagem, 0x0Cu);    // user_xattr acl
        CONFERE(sb.achados.empty());
    }

    PROVA("superbloco real: rotulo, UUID, datas e caracteristicas") {
        const auto sb = decodificarSuperblocoExt4(superblocoReal());
        CONFERE_IGUAL(sb.rotulo, std::string("rootfs"));
        CONFERE_IGUAL(sb.uuidTexto(), std::string("3b1d6a52-8c0e-4f7a-9d21-5e6f7a8b9c0d"));
        // "Filesystem created: Wed Nov  4 21:00:00 2026" no fuso -03 = 00:00 UTC.
        CONFERE_IGUAL(sb.criacao, 1793836800u);
        CONFERE_IGUAL(dataHoraUnix(sb.criacao), std::string("2026-11-05 00:00:00 UTC"));
        CONFERE_IGUAL(dataHoraUnix(sb.ultimaMontagem), std::string("-"));  // n/a
        CONFERE_IGUAL(sb.variante(), VarianteExt::Ext4);

        // "Filesystem features: has_journal ext_attr resize_inode dir_index
        //  filetype extent flex_bg sparse_super large_file dir_nlink
        //  extra_isize metadata_csum" - mesma lista, mesma ordem.
        const std::vector<std::string> esperado = {
            "has_journal", "ext_attr", "resize_inode", "dir_index", "filetype",
            "extent", "flex_bg", "sparse_super", "large_file", "dir_nlink",
            "extra_isize", "metadata_csum"};
        CONFERE(nomesDasCaracteristicasExt(sb) == esperado);
        // O pi-gen desliga 64bit e huge_file: os bits NAO podem estar ligados.
        CONFERE((sb.incompat & kExtIncompat64Bit) == 0);
        CONFERE((sb.roCompat & kExtRoCompatHugeFile) == 0);
    }

    PROVA("superbloco real: s_checksum = crc32c cru de 0x000-0x3FB (dumpe2fs: 0xa47b6540)") {
        const auto sb = decodificarSuperblocoExt4(superblocoReal());
        CONFERE(sb.temChecksum());
        CONFERE_IGUAL(sb.checksum, 0xA47B6540u);
        CONFERE_IGUAL(sb.checksumCalculado, 0xA47B6540u);
        CONFERE(sb.checksumConfere);
    }

    PROVA("s_jnl_blocks: copia do i_block[] do journal, cabecalho de extents 0xF30A") {
        const auto sb = decodificarSuperblocoExt4(superblocoReal());
        CONFERE_IGUAL(sb.tipoDeCopiaDoJournal, std::uint8_t{1});   // "inode blocks"
        CONFERE_IGUAL(sb.copiaDoJournal[0] & 0xFFFFu, 0xF30Au);    // eh_magic
        // s_jnl_blocks[16] = i_size baixo: 4 MiB ("Total journal size: 4096k").
        CONFERE_IGUAL(sb.copiaDoJournal[16], 4u * 1024 * 1024);
    }

    PROVA("magic errado: o superbloco e RECUSADO com ErroDeEstrutura") {
        auto v = superblocoReal();
        v[0x38] = std::byte{0x54};   // 0xEF54
        CONFERE_LANCA(decodificarSuperblocoExt4(v), ErroDeEstrutura);
        // E um volume sem nada no byte 1024 tambem nao e ext.
        std::vector<std::byte> zeros(1024, std::byte{0});
        CONFERE_LANCA(decodificarSuperblocoExt4(zeros), ErroDeEstrutura);
        // Buffer curto demais nao e lido: recusa em vez de ler fora da faixa.
        std::vector<std::byte> curto(512, std::byte{0});
        CONFERE_LANCA(decodificarSuperblocoExt4(curto), ErroDeEstrutura);
    }

    PROVA("um byte alterado: a soma nao confere, e isso e RELATADO, nao lancado") {
        auto v = superblocoReal();
        v[0x0C] = std::byte{0xF7};   // s_free_blocks_count 2806 -> 2807
        const auto sb = decodificarSuperblocoExt4(v);
        CONFERE_IGUAL(sb.blocosLivres, std::uint64_t{2807});
        CONFERE(!sb.checksumConfere);
        CONFERE(algumContem(sb.achados, "s_checksum"));
    }

    PROVA("codificar(decodificar(real)) reproduz a soma do mke2fs") {
        // Todo byte nao nulo que o mke2fs gravou neste superbloco esta num
        // campo que a struct representa (inclusive s_jnl_backup_type e
        // s_jnl_blocks, que a primeira versao do codificador omitia e que este
        // caso pegou). Logo, o superbloco regravado tem de sair IGUAL ao real,
        // byte a byte - e com isso a soma calculada pelo codificador tambem.
        const auto real = superblocoReal();
        const auto sb = decodificarSuperblocoExt4(real);
        const auto regravado = codificarSuperblocoExt4(sb);
        CONFERE(regravado == real);
    }

    PROVA("conferencias: livres > total, grupo grande demais e particao pequena") {
        auto sb = decodificarSuperblocoExt4(superblocoReal());
        sb.blocosLivres = sb.blocos + 1;
        sb.blocosPorGrupo = 8 * 4096 + 1;
        sb.clustersPorGrupo = sb.blocosPorGrupo;
        const auto bytes = codificarSuperblocoExt4(sb);   // recalcula a soma
        const auto lido = decodificarSuperblocoExt4(bytes, 8ull * 1024 * 1024);
        CONFERE(lido.checksumConfere);
        CONFERE(algumContem(lido.achados, "mais blocos livres"));
        CONFERE(algumContem(lido.achados, "s_blocks_per_group"));
        // 4096 blocos de 4 KiB = 16 MiB declarados numa particao de 8 MiB.
        CONFERE(algumContem(lido.achados, "da particao"));
    }

    PROVA("caracteristica incompat desconhecida e relatada pelo nome cru") {
        auto sb = decodificarSuperblocoExt4(superblocoReal());
        sb.incompat |= 0x80000000u;
        const auto lido = decodificarSuperblocoExt4(codificarSuperblocoExt4(sb));
        CONFERE(algumContem(lido.achados, "INCOMPAT desconhecidas"));
        CONFERE(tem(nomesDasCaracteristicasExt(lido), "incompat_0x80000000"));
    }

    PROVA("variante: ext2 sem journal, ext3 com journal, ext4 com extents") {
        SuperblocoExt4 sb;
        sb.magica = kMagicaExt;
        sb.revisao = 1;
        sb.compat = kExtCompatExtAttr;
        CONFERE_IGUAL(sb.variante(), VarianteExt::Ext2);
        sb.compat |= kExtCompatHasJournal;
        CONFERE_IGUAL(sb.variante(), VarianteExt::Ext3);
        sb.incompat |= kExtIncompatExtents;
        CONFERE_IGUAL(sb.variante(), VarianteExt::Ext4);
    }

    PROVA("64bit: a metade alta dos contadores so vale com a caracteristica") {
        auto sb = decodificarSuperblocoExt4(superblocoReal());
        auto bytes = codificarSuperblocoExt4(sb);
        escreveLe<std::uint32_t>(bytes, 0x150, 1u);   // lixo na metade alta
        CONFERE_IGUAL(decodificarSuperblocoExt4(bytes).blocos, std::uint64_t{4096});

        sb.incompat |= kExtIncompat64Bit;
        sb.blocos = (std::uint64_t{1} << 32) + 7;
        const auto lido = decodificarSuperblocoExt4(codificarSuperblocoExt4(sb));
        CONFERE_IGUAL(lido.blocos, (std::uint64_t{1} << 32) + 7);
    }

    PROVA("lerSuperblocoExt4 le pelo dispositivo, no byte 1024 do volume") {
        // Setor de 4096 bytes: o superbloco cai no MEIO do setor 0, e quem
        // resolve o desalinhamento e `lerFaixa`, na camada 1.
        std::vector<std::byte> volume(16ull * 1024 * 1024, std::byte{0});
        const auto real = superblocoReal();
        std::copy(real.begin(), real.end(), volume.begin() + 1024);
        auto disp = dispositivoDeMemoria(std::move(volume), "ext4 em memoria", 4096, false);
        const auto sb = lerSuperblocoExt4(*disp);
        CONFERE_IGUAL(sb.rotulo, std::string("rootfs"));
        CONFERE(sb.checksumConfere);
        CONFERE(sb.achados.empty());
    }

    PROVA("descricao campo a campo: nomes oficiais e offsets do layout") {
        const auto c = descreverSuperblocoExt4(decodificarSuperblocoExt4(superblocoReal()));
        const auto* magia = campo(c, "s_magic");
        CONFERE(magia != nullptr);
        if (magia) {
            CONFERE_IGUAL(magia->offset, 0x38u);
            CONFERE_IGUAL(magia->valor, std::string("0xEF53"));
        }
        const auto* rotulo = campo(c, "s_volume_name");
        CONFERE(rotulo != nullptr);
        if (rotulo) CONFERE_IGUAL(rotulo->offset, 0x78u);
        const auto* soma = campo(c, "s_checksum");
        CONFERE(soma != nullptr);
        if (soma) CONFERE(soma->observacao.find("confere") != std::string::npos);
    }

    PROVA("superbloco forjado: o tamanho total satura em vez de estourar 64 bits") {
        // 64bit com s_blocks_count_hi = 0x10000 e bloco de 64 KiB: 2^48 blocos
        // x 2^16 bytes = 2^64, que estouraria para ZERO e esconderia o achado
        // "declara mais que a particao".
        SuperblocoExt4 sb;
        sb.blocos = std::uint64_t{1} << 48;
        sb.logDoTamanhoDoBloco = 6;
        CONFERE_IGUAL(sb.tamanhoDoBloco(), std::uint64_t{65536});
        CONFERE_IGUAL(sb.bytesTotais(), ~std::uint64_t{0});
        sb.blocos = 4096;
        sb.logDoTamanhoDoBloco = 2;
        CONFERE_IGUAL(sb.bytesTotais(), std::uint64_t{16} * 1024 * 1024);
    }

    return prova::resultado();
}
