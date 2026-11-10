// ---------------------------------------------------------------------------
// src/arquivos/ext4/superbloco.cpp  -  leitor (e escritor) do superbloco ext
//
// Escopo: SO o superbloco. Ver o cabecalho disco/arquivos/ext4.hpp para a
// justificativa e para a fonte do layout (documentacao do nucleo do Linux,
// Documentation/filesystems/ext4/super.rst, e struct ext4_super_block em
// fs/ext4/ext4.h).
//
// O superbloco e para o ext o que o BPB e para a FAT: o lugar onde o sistema
// de arquivos se descreve. A diferenca que vale a pena mostrar e a forma de
// evoluir: a FAT nunca previu extensao (a FAT32 reaproveitou campos da FAT16 e
// quebrou o numero do cluster em duas metades), enquanto o ext reservou desde o
// ext2 tres mascaras de caracteristicas com regras claras para o leitor que nao
// as conhece. E por isso que um superbloco ext4 de hoje ainda abre num programa
// que so entende ext2 - em modo somente leitura, ou nem isso, conforme a mascara.
// ---------------------------------------------------------------------------
#include <cstdio>
#include <string>

#include "disco/arquivos/ext4.hpp"
#include "disco/nucleo/bytes.hpp"

namespace disco {
namespace {

std::string dec(std::uint64_t v) { return std::to_string(v); }

std::string hexa(std::uint64_t v, int digitos) {
    char s[32];
    std::snprintf(s, sizeof s, "0x%0*llX", digitos, static_cast<unsigned long long>(v));
    return s;
}

/// Texto de um campo de largura fixa terminado em zero (s_volume_name,
/// s_last_mounted). Diferente da FAT, o enchimento aqui e com bytes zero, nao
/// com espacos.
std::string textoTerminadoEmZero(std::span<const std::byte> buf, std::size_t offset,
                                 std::size_t tamanho) {
    exigeFaixa(buf, offset, tamanho, "textoTerminadoEmZero");
    std::string s;
    for (std::size_t i = 0; i < tamanho; ++i) {
        const auto c = std::to_integer<std::uint8_t>(buf[offset + i]);
        if (c == 0) break;
        s.push_back(c >= 0x20 && c < 0x7F ? static_cast<char>(c) : '?');
    }
    return s;
}

void gravarTexto(std::span<std::byte> buf, std::size_t offset, std::size_t tamanho,
                 const std::string& texto) {
    for (std::size_t i = 0; i < tamanho && i < texto.size(); ++i) {
        buf[offset + i] = static_cast<std::byte>(static_cast<unsigned char>(texto[i]));
    }
}

std::string uuidDe(const std::array<std::uint8_t, 16>& u) {
    char s[40];
    std::snprintf(s, sizeof s,
                  "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7], u[8], u[9], u[10],
                  u[11], u[12], u[13], u[14], u[15]);
    return s;
}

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

struct NomeDeBit {
    std::uint32_t bit;
    const char* nome;
};

// Grafia do e2fsprogs (lib/e2p/feature.c), para que a saida possa ser
// comparada linha a linha com a do `dumpe2fs -h`.
constexpr NomeDeBit kNomesCompat[] = {
    {kExtCompatDirPrealloc, "dir_prealloc"}, {kExtCompatImagicInodes, "imagic_inodes"},
    {kExtCompatHasJournal, "has_journal"},   {kExtCompatExtAttr, "ext_attr"},
    {kExtCompatResizeInode, "resize_inode"}, {kExtCompatDirIndex, "dir_index"},
    {kExtCompatSparseSuper2, "sparse_super2"}, {kExtCompatFastCommit, "fast_commit"},
    {kExtCompatOrphanFile, "orphan_file"},
};
constexpr NomeDeBit kNomesIncompat[] = {
    {kExtIncompatCompression, "compression"}, {kExtIncompatFiletype, "filetype"},
    {kExtIncompatRecover, "needs_recovery"},  {kExtIncompatJournalDev, "journal_dev"},
    {kExtIncompatMetaBg, "meta_bg"},          {kExtIncompatExtents, "extent"},
    {kExtIncompat64Bit, "64bit"},             {kExtIncompatMmp, "mmp"},
    {kExtIncompatFlexBg, "flex_bg"},          {kExtIncompatEaInode, "ea_inode"},
    {kExtIncompatDirData, "dirdata"},         {kExtIncompatCsumSeed, "metadata_csum_seed"},
    {kExtIncompatLargeDir, "large_dir"},      {kExtIncompatInlineData, "inline_data"},
    {kExtIncompatEncrypt, "encrypt"},         {kExtIncompatCasefold, "casefold"},
};
constexpr NomeDeBit kNomesRoCompat[] = {
    {kExtRoCompatSparseSuper, "sparse_super"},   {kExtRoCompatLargeFile, "large_file"},
    {kExtRoCompatBtreeDir, "btree_dir"},         {kExtRoCompatHugeFile, "huge_file"},
    {kExtRoCompatGdtCsum, "uninit_bg"},          {kExtRoCompatDirNlink, "dir_nlink"},
    {kExtRoCompatExtraIsize, "extra_isize"},     {kExtRoCompatQuota, "quota"},
    {kExtRoCompatBigalloc, "bigalloc"},          {kExtRoCompatMetadataCsum, "metadata_csum"},
    {kExtRoCompatReadonly, "read-only"},         {kExtRoCompatProject, "project"},
    {kExtRoCompatVerity, "verity"},              {kExtRoCompatOrphanPresent, "orphan_present"},
};

template <std::size_t N>
std::uint32_t mascaraConhecida(const NomeDeBit (&tabela)[N]) {
    std::uint32_t m = 0;
    for (const auto& n : tabela) m |= n.bit;
    return m;
}

template <std::size_t N>
void acrescentarNomes(std::vector<std::string>& saida, std::uint32_t mascara,
                      const NomeDeBit (&tabela)[N], const char* prefixo) {
    std::uint32_t restante = mascara;
    for (const auto& n : tabela) {
        if ((mascara & n.bit) != 0) {
            saida.emplace_back(n.nome);
            restante &= ~n.bit;
        }
    }
    for (std::uint32_t bit = 1; bit != 0; bit <<= 1) {
        if ((restante & bit) != 0) saida.push_back(std::string(prefixo) + hexa(bit, 0));
    }
}

/// Grava a parte de 64 bits de um campo dividido em _lo e _hi.
void gravar64(std::span<std::byte> s, std::size_t offsetLo, std::size_t offsetHi,
              std::uint64_t valor) {
    escreveLe<std::uint32_t>(s, offsetLo, static_cast<std::uint32_t>(valor & 0xFFFFFFFFu));
    escreveLe<std::uint32_t>(s, offsetHi, static_cast<std::uint32_t>(valor >> 32));
}

const char* nomeDoEstado(std::uint16_t e) {
    // s_state: bit 0 = desmontado limpo, bit 1 = erros detectados, bit 2 =
    // recuperando i-nodes orfaos.
    if ((e & 0x0002u) != 0) return "com erros";
    if ((e & 0x0001u) != 0) return "limpo";
    return "nao limpo (montado, ou desligado sem desmontar)";
}

const char* nomeDoComportamentoEmErro(std::uint16_t e) {
    switch (e) {
        case 1: return "continuar";
        case 2: return "remontar somente leitura";
        case 3: return "panico do nucleo";
        default: return "desconhecido";
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// CRC-32C
// ---------------------------------------------------------------------------

std::uint32_t crc32cBruto(std::uint32_t inicial, std::span<const std::byte> dados) {
    // Bit a bit, sem tabela: o superbloco tem 1 KiB e e lido uma vez. Clareza
    // vale mais que velocidade aqui, e o polinomio fica visivel no codigo.
    std::uint32_t crc = inicial;
    for (const std::byte b : dados) {
        crc ^= std::to_integer<std::uint32_t>(b);
        for (int i = 0; i < 8; ++i) {
            crc = (crc & 1u) != 0 ? (crc >> 1) ^ 0x82F63B78u : crc >> 1;
        }
    }
    return crc;
}

std::uint32_t checksumDoSuperblocoExt4(std::span<const std::byte> bytes) {
    exigeFaixa(bytes, 0, kOffsetDoChecksumNoSuperbloco, "checksumDoSuperblocoExt4");
    return crc32cBruto(0xFFFFFFFFu, bytes.first(kOffsetDoChecksumNoSuperbloco));
}

// ---------------------------------------------------------------------------
// Datas
// ---------------------------------------------------------------------------

std::string dataHoraUnix(std::uint32_t segundos) {
    if (segundos == 0) return "-";
    // Conversao de dias desde 1970-01-01 para data civil (algoritmo de Howard
    // Hinnant, "chrono-Compatible Low-Level Date Algorithms"). Feita a mao para
    // nao depender de gmtime, que nao e reentrante em todo ambiente.
    const std::int64_t total = segundos;
    const std::int64_t dias = total / 86400;
    const std::int64_t resto = total % 86400;
    const std::int64_t z = dias + 719468;
    const std::int64_t era = z / 146097;
    const std::int64_t doe = z - era * 146097;
    const std::int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const std::int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const std::int64_t mp = (5 * doy + 2) / 153;
    const std::int64_t d = doy - (153 * mp + 2) / 5 + 1;
    const std::int64_t m = mp < 10 ? mp + 3 : mp - 9;
    const std::int64_t a = yoe + era * 400 + (m <= 2 ? 1 : 0);
    char s[40];
    std::snprintf(s, sizeof s, "%04lld-%02lld-%02lld %02lld:%02lld:%02lld UTC",
                  static_cast<long long>(a), static_cast<long long>(m),
                  static_cast<long long>(d), static_cast<long long>(resto / 3600),
                  static_cast<long long>((resto % 3600) / 60),
                  static_cast<long long>(resto % 60));
    return s;
}

// ---------------------------------------------------------------------------
// Variante e nomes
// ---------------------------------------------------------------------------

const char* nomeDaVarianteExt(VarianteExt v) {
    switch (v) {
        case VarianteExt::Ext2: return "ext2";
        case VarianteExt::Ext3: return "ext3";
        case VarianteExt::Ext4: return "ext4";
    }
    return "?";
}

VarianteExt SuperblocoExt4::variante() const {
    // Caracteristicas que o ext3 nao conhece. Qualquer uma delas faz do volume
    // um ext4: um nucleo so com ext3 recusaria monta-lo (incompat) ou so o
    // montaria para leitura (ro_compat).
    constexpr std::uint32_t kIncompatDoExt4 =
        kExtIncompatExtents | kExtIncompat64Bit | kExtIncompatMmp | kExtIncompatFlexBg |
        kExtIncompatEaInode | kExtIncompatCsumSeed | kExtIncompatLargeDir |
        kExtIncompatInlineData | kExtIncompatEncrypt | kExtIncompatCasefold;
    constexpr std::uint32_t kRoCompatDoExt4 =
        kExtRoCompatHugeFile | kExtRoCompatGdtCsum | kExtRoCompatDirNlink |
        kExtRoCompatExtraIsize | kExtRoCompatQuota | kExtRoCompatBigalloc |
        kExtRoCompatMetadataCsum | kExtRoCompatProject | kExtRoCompatVerity;
    if ((incompat & kIncompatDoExt4) != 0 || (roCompat & kRoCompatDoExt4) != 0) {
        return VarianteExt::Ext4;
    }
    if ((compat & kExtCompatHasJournal) != 0) return VarianteExt::Ext3;
    return VarianteExt::Ext2;
}

std::string SuperblocoExt4::uuidTexto() const { return uuidDe(uuid); }

std::vector<std::string> nomesDasCaracteristicasExt(const SuperblocoExt4& sb) {
    std::vector<std::string> nomes;
    acrescentarNomes(nomes, sb.compat, kNomesCompat, "compat_");
    acrescentarNomes(nomes, sb.incompat, kNomesIncompat, "incompat_");
    acrescentarNomes(nomes, sb.roCompat, kNomesRoCompat, "ro_compat_");
    return nomes;
}

// ---------------------------------------------------------------------------
// Decodificacao
// ---------------------------------------------------------------------------

SuperblocoExt4 decodificarSuperblocoExt4(std::span<const std::byte> b,
                                         std::uint64_t bytesDoVolume) {
    if (b.size() < kTamanhoDoSuperblocoExt) {
        throw ErroDeEstrutura("superbloco ext: buffer de " + std::to_string(b.size()) +
                              " bytes, sao necessarios 1024");
    }
    SuperblocoExt4 sb;
    sb.magica = leLe<std::uint16_t>(b, 0x38);
    if (sb.magica != kMagicaExt) {
        // Sem o numero magico, nada mais no buffer tem significado garantido.
        // E o unico caso em que o leitor recusa em vez de relatar.
        throw ErroDeEstrutura("nao ha superbloco ext no byte 1024 do volume: s_magic = " +
                              hexa(sb.magica, 4) + ", esperado 0xEF53");
    }

    sb.inodes = leLe<std::uint32_t>(b, 0x00);
    sb.blocos = leLe<std::uint32_t>(b, 0x04);
    sb.blocosReservados = leLe<std::uint32_t>(b, 0x08);
    sb.blocosLivres = leLe<std::uint32_t>(b, 0x0C);
    sb.inodesLivres = leLe<std::uint32_t>(b, 0x10);
    sb.primeiroBlocoDeDados = leLe<std::uint32_t>(b, 0x14);
    sb.logDoTamanhoDoBloco = leLe<std::uint32_t>(b, 0x18);
    sb.logDoTamanhoDoCluster = leLe<std::uint32_t>(b, 0x1C);
    sb.blocosPorGrupo = leLe<std::uint32_t>(b, 0x20);
    sb.clustersPorGrupo = leLe<std::uint32_t>(b, 0x24);
    sb.inodesPorGrupo = leLe<std::uint32_t>(b, 0x28);
    sb.ultimaMontagem = leLe<std::uint32_t>(b, 0x2C);
    sb.ultimaEscrita = leLe<std::uint32_t>(b, 0x30);
    sb.montagens = leLe<std::uint16_t>(b, 0x34);
    sb.maximoDeMontagens = leLe<std::int16_t>(b, 0x36);
    sb.estado = leLe<std::uint16_t>(b, 0x3A);
    sb.comportamentoEmErro = leLe<std::uint16_t>(b, 0x3C);
    sb.revisaoMenor = leLe<std::uint16_t>(b, 0x3E);
    sb.ultimaVerificacao = leLe<std::uint32_t>(b, 0x40);
    sb.intervaloDeVerificacao = leLe<std::uint32_t>(b, 0x44);
    sb.sistemaCriador = leLe<std::uint32_t>(b, 0x48);
    sb.revisao = leLe<std::uint32_t>(b, 0x4C);
    sb.uidReservado = leLe<std::uint16_t>(b, 0x50);
    sb.gidReservado = leLe<std::uint16_t>(b, 0x52);

    // Revisao 0 (ext2 original) nao tem os campos a partir de 0x54: i-node de
    // 128 bytes e primeiro i-node livre 11 sao fixos. Os bytes podem conter
    // qualquer coisa, por isso nao sao lidos.
    if (sb.revisao >= 1) {
        sb.primeiroInodeLivre = leLe<std::uint32_t>(b, 0x54);
        sb.tamanhoDoInode = leLe<std::uint16_t>(b, 0x58);
        sb.grupoDesteSuperbloco = leLe<std::uint16_t>(b, 0x5A);
        sb.compat = leLe<std::uint32_t>(b, 0x5C);
        sb.incompat = leLe<std::uint32_t>(b, 0x60);
        sb.roCompat = leLe<std::uint32_t>(b, 0x64);
    } else {
        sb.primeiroInodeLivre = 11;
        sb.tamanhoDoInode = 128;
    }
    for (std::size_t i = 0; i < 16; ++i) {
        sb.uuid[i] = std::to_integer<std::uint8_t>(b[0x68 + i]);
        sb.sementeDeHash[i] = std::to_integer<std::uint8_t>(b[0xEC + i]);
    }
    sb.rotulo = textoTerminadoEmZero(b, 0x78, 16);
    sb.ultimoPontoDeMontagem = textoTerminadoEmZero(b, 0x88, 64);
    sb.blocosGdtReservados = leLe<std::uint16_t>(b, 0xCE);
    sb.inodeDoJournal = leLe<std::uint32_t>(b, 0xE0);
    sb.versaoDeHashPadrao = leLe<std::uint8_t>(b, 0xFC);
    sb.tipoDeCopiaDoJournal = leLe<std::uint8_t>(b, 0xFD);
    for (std::size_t i = 0; i < sb.copiaDoJournal.size(); ++i) {
        sb.copiaDoJournal[i] = leLe<std::uint32_t>(b, 0x10C + 4 * i);
    }
    sb.tamanhoDoDescritor = leLe<std::uint16_t>(b, 0xFE);
    sb.opcoesPadraoDeMontagem = leLe<std::uint32_t>(b, 0x100);
    sb.criacao = leLe<std::uint32_t>(b, 0x108);
    sb.extraIsizeMinimo = leLe<std::uint16_t>(b, 0x15C);
    sb.extraIsizeDesejado = leLe<std::uint16_t>(b, 0x15E);
    sb.sinalizadores = leLe<std::uint32_t>(b, 0x160);
    sb.logDeGruposPorFlex = leLe<std::uint8_t>(b, 0x174);
    sb.tipoDeChecksum = leLe<std::uint8_t>(b, 0x175);
    sb.kibEscritos = leLe<std::uint64_t>(b, 0x178);
    sb.clustersDeSobrecarga = leLe<std::uint32_t>(b, 0x248);
    sb.checksum = leLe<std::uint32_t>(b, kOffsetDoChecksumNoSuperbloco);

    // A metade alta dos contadores so vale com 64bit. Sem a caracteristica, os
    // bytes de 0x150 em diante podem ser lixo de uma versao antiga - o nucleo
    // os ignora, e o leitor tambem.
    if ((sb.incompat & kExtIncompat64Bit) != 0) {
        sb.blocos |= static_cast<std::uint64_t>(leLe<std::uint32_t>(b, 0x150)) << 32;
        sb.blocosReservados |= static_cast<std::uint64_t>(leLe<std::uint32_t>(b, 0x154)) << 32;
        sb.blocosLivres |= static_cast<std::uint64_t>(leLe<std::uint32_t>(b, 0x158)) << 32;
    }

    // -- conferencias: relatadas, nao lancadas --------------------------------
    auto anotar = [&sb](std::string s) { sb.achados.push_back(std::move(s)); };

    sb.checksumCalculado = checksumDoSuperblocoExt4(b);
    if (sb.temChecksum()) {
        sb.checksumConfere = sb.checksumCalculado == sb.checksum;
        if (sb.tipoDeChecksum != 1) {
            anotar("s_checksum_type = " + dec(sb.tipoDeChecksum) +
                   ": o unico tipo definido e 1 (crc32c)");
        }
        if (!sb.checksumConfere) {
            anotar("s_checksum gravado " + hexa(sb.checksum, 8) + " difere do calculado " +
                   hexa(sb.checksumCalculado, 8) +
                   ": o superbloco foi alterado depois de gravado, ou esta corrompido");
        }
    }
    if (sb.tamanhoDoBloco() == 0) {
        anotar("s_log_block_size = " + dec(sb.logDoTamanhoDoBloco) +
               " daria bloco maior que 64 KiB, o maximo do formato");
    }
    if (sb.blocosPorGrupo == 0 || sb.inodesPorGrupo == 0) {
        anotar("blocos ou i-nodes por grupo iguais a zero: a geometria e invalida");
    } else if (sb.tamanhoDoBloco() != 0 && sb.blocosPorGrupo > 8 * sb.tamanhoDoBloco()) {
        // O bitmap de blocos de um grupo ocupa exatamente UM bloco, entao um
        // grupo tem no maximo 8 x tamanho_do_bloco blocos (um bit por bloco).
        anotar("s_blocks_per_group = " + dec(sb.blocosPorGrupo) +
               " excede 8 x tamanho do bloco, o que um bitmap de um bloco enderecaria");
    }
    const std::uint64_t grupos = sb.quantidadeDeGrupos();
    if (grupos != 0 && static_cast<std::uint64_t>(sb.inodesPorGrupo) * grupos != sb.inodes) {
        anotar("s_inodes_count (" + dec(sb.inodes) + ") difere de grupos x " +
               "s_inodes_per_group (" + dec(grupos) + " x " + dec(sb.inodesPorGrupo) + ")");
    }
    if (sb.blocosLivres > sb.blocos) {
        anotar("mais blocos livres (" + dec(sb.blocosLivres) + ") que blocos (" +
               dec(sb.blocos) + ")");
    }
    if (sb.inodesLivres > sb.inodes) {
        anotar("mais i-nodes livres (" + dec(sb.inodesLivres) + ") que i-nodes (" +
               dec(sb.inodes) + ")");
    }
    // Com bloco de 1 KiB, o bloco 0 contem o setor de boot e o superbloco esta
    // no bloco 1; com blocos maiores, o superbloco cabe dentro do bloco 0.
    const std::uint32_t primeiroEsperado = sb.tamanhoDoBloco() == 1024 ? 1u : 0u;
    if (sb.tamanhoDoBloco() != 0 && sb.primeiroBlocoDeDados != primeiroEsperado) {
        anotar("s_first_data_block = " + dec(sb.primeiroBlocoDeDados) + ", esperado " +
               dec(primeiroEsperado) + " para bloco de " + dec(sb.tamanhoDoBloco()) +
               " bytes");
    }
    const std::uint32_t incompatDesconhecidas =
        sb.incompat & ~mascaraConhecida(kNomesIncompat);
    if (incompatDesconhecidas != 0) {
        anotar("caracteristicas INCOMPAT desconhecidas " + hexa(incompatDesconhecidas, 0) +
               ": um nucleo que nao as conheca recusa montar o volume");
    }
    if ((sb.incompat & kExtIncompatRecover) != 0) {
        anotar("needs_recovery ligado: ha transacoes no journal a reaplicar "
               "(o volume nao foi desmontado de forma limpa)");
    }
    if (bytesDoVolume != 0 && sb.bytesTotais() > bytesDoVolume) {
        anotar("o superbloco declara " + tamanhoLegivel(sb.bytesTotais()) +
               ", mais que os " + tamanhoLegivel(bytesDoVolume) + " da particao");
    }
    return sb;
}

SuperblocoExt4 lerSuperblocoExt4(Dispositivo& volume) {
    // `lerFaixa` resolve o alinhamento: o superbloco comeca no byte 1024, que
    // num setor de 4096 bytes fica no meio do setor 0.
    const auto bytes = volume.lerFaixa(kOffsetDoSuperblocoExt, kTamanhoDoSuperblocoExt,
                                       Prioridade::Interativa);
    const std::uint64_t bytesDoVolume =
        volume.totalDeSetores() * static_cast<std::uint64_t>(volume.bytesPorSetor());
    return decodificarSuperblocoExt4(bytes, bytesDoVolume);
}

// ---------------------------------------------------------------------------
// Descricao campo a campo
// ---------------------------------------------------------------------------

std::vector<InfoVolume::Campo> descreverSuperblocoExt4(const SuperblocoExt4& sb) {
    std::vector<InfoVolume::Campo> c;
    c.reserve(40);
    c.push_back(campo("s_inodes_count", 0x00, 4, dec(sb.inodes),
                      "total de i-nodes, fixado na formatacao: acabados os i-nodes, nao "
                      "se cria arquivo novo mesmo com blocos livres"));
    c.push_back(campo("s_blocks_count", 0x04, 4, dec(sb.blocos),
                      "total de blocos = " + tamanhoLegivel(sb.bytesTotais()) +
                          ((sb.incompat & kExtIncompat64Bit) != 0
                               ? " (metade alta em 0x150, 64bit ligado)"
                               : " (sem 64bit: so a metade baixa vale)")));
    c.push_back(campo("s_r_blocks_count", 0x08, 4, dec(sb.blocosReservados),
                      "reservados ao superusuario (s_def_resuid): sobra para o root "
                      "consertar um disco cheio"));
    c.push_back(campo("s_free_blocks_count", 0x0C, 4, dec(sb.blocosLivres),
                      "contador de livres; como o FSInfo da FAT, e cache - quem manda "
                      "sao os bitmaps de bloco de cada grupo"));
    c.push_back(campo("s_free_inodes_count", 0x10, 4, dec(sb.inodesLivres),
                      "i-nodes livres; os 10 primeiros sao reservados ao proprio sistema"));
    c.push_back(campo("s_first_data_block", 0x14, 4, dec(sb.primeiroBlocoDeDados),
                      "1 com bloco de 1 KiB (o bloco 0 guarda o setor de boot); 0 "
                      "com blocos maiores"));
    c.push_back(campo("s_log_block_size", 0x18, 4, dec(sb.logDoTamanhoDoBloco),
                      "bloco = 2^(10 + " + dec(sb.logDoTamanhoDoBloco) + ") = " +
                          dec(sb.tamanhoDoBloco()) +
                          " bytes; grava-se o expoente, nao o tamanho"));
    c.push_back(campo("s_log_cluster_size", 0x1C, 4, dec(sb.logDoTamanhoDoCluster),
                      "so difere do bloco com bigalloc"));
    c.push_back(campo("s_blocks_per_group", 0x20, 4, dec(sb.blocosPorGrupo),
                      dec(sb.quantidadeDeGrupos()) +
                          " grupo(s); no maximo 8 x bloco, porque o bitmap de "
                          "blocos de um grupo ocupa um unico bloco"));
    c.push_back(campo("s_clusters_per_group", 0x24, 4, dec(sb.clustersPorGrupo), ""));
    c.push_back(campo("s_inodes_per_group", 0x28, 4, dec(sb.inodesPorGrupo),
                      "cada grupo tem o seu pedaco da tabela de i-nodes"));
    c.push_back(campo("s_mtime", 0x2C, 4, dataHoraUnix(sb.ultimaMontagem),
                      "ultima montagem; \"-\" = nunca montado"));
    c.push_back(campo("s_wtime", 0x30, 4, dataHoraUnix(sb.ultimaEscrita), "ultima escrita"));
    c.push_back(campo("s_mnt_count", 0x34, 2, dec(sb.montagens),
                      "montagens desde a ultima verificacao"));
    c.push_back(campo("s_max_mnt_count", 0x36, 2, std::to_string(sb.maximoDeMontagens),
                      "-1 = o fsck nao e forcado pela contagem"));
    c.push_back(campo("s_magic", 0x38, 2, hexa(sb.magica, 4),
                      "0xEF53 identifica a familia ext; ext2/3/4 tem o mesmo numero"));
    c.push_back(campo("s_state", 0x3A, 2, hexa(sb.estado, 4), nomeDoEstado(sb.estado)));
    c.push_back(campo("s_errors", 0x3C, 2, dec(sb.comportamentoEmErro),
                      nomeDoComportamentoEmErro(sb.comportamentoEmErro)));
    c.push_back(campo("s_creator_os", 0x48, 4, dec(sb.sistemaCriador),
                      sb.sistemaCriador == 0 ? "Linux" : "outro sistema"));
    c.push_back(campo("s_rev_level", 0x4C, 4, dec(sb.revisao),
                      sb.revisao >= 1 ? "dinamica: tamanho de i-node e caracteristicas "
                                        "variaveis"
                                      : "revisao 0, o ext2 original"));
    c.push_back(campo("s_first_ino", 0x54, 4, dec(sb.primeiroInodeLivre),
                      "primeiro i-node para arquivos comuns; abaixo dele, reservados "
                      "(2 = raiz, 8 = journal)"));
    c.push_back(campo("s_inode_size", 0x58, 2, dec(sb.tamanhoDoInode),
                      "bytes por i-node na tabela de i-nodes"));
    c.push_back(campo("s_feature_compat", 0x5C, 4, hexa(sb.compat, 8),
                      "compat: pode ser ignorada por quem nao conhece"));
    c.push_back(campo("s_feature_incompat", 0x60, 4, hexa(sb.incompat, 8),
                      "incompat: quem nao conhece NAO pode montar"));
    c.push_back(campo("s_feature_ro_compat", 0x64, 4, hexa(sb.roCompat, 8),
                      "ro_compat: quem nao conhece so monta para leitura"));
    c.push_back(campo("s_uuid", 0x68, 16, sb.uuidTexto(),
                      "identidade do SISTEMA DE ARQUIVOS (UUID=); nao confundir com "
                      "o PARTUUID, que vem da tabela de particoes"));
    c.push_back(campo("s_volume_name", 0x78, 16,
                      "\"" + sb.rotulo + "\"", "rotulo (LABEL=); termina em zero"));
    c.push_back(campo("s_last_mounted", 0x88, 64,
                      "\"" + sb.ultimoPontoDeMontagem + "\"", "ultimo ponto de montagem"));
    c.push_back(campo("s_reserved_gdt_blocks", 0xCE, 2, dec(sb.blocosGdtReservados),
                      "blocos reservados para a tabela de descritores crescer (resize_inode)"));
    c.push_back(campo("s_journal_inum", 0xE0, 4, dec(sb.inodeDoJournal),
                      sb.inodeDoJournal == 0 ? "sem journal"
                                             : "i-node do JOURNAL (normalmente 8)"));
    c.push_back(campo("s_def_hash_version", 0xFC, 1, dec(sb.versaoDeHashPadrao),
                      "hash dos diretorios indexados (1 = half_md4)"));
    c.push_back(campo("s_jnl_backup_type", 0xFD, 1, dec(sb.tipoDeCopiaDoJournal),
                      sb.tipoDeCopiaDoJournal == 1
                          ? "s_jnl_blocks guarda copia do i_block[] do journal"
                          : "sem copia do mapa do journal"));
    c.push_back(campo("s_desc_size", 0xFE, 2, dec(sb.tamanhoDoDescritor),
                      "tamanho do descritor de grupo; 0 = 32 bytes (sem 64bit)"));
    c.push_back(campo("s_default_mount_opts", 0x100, 4, hexa(sb.opcoesPadraoDeMontagem, 8),
                      "0x0C = user_xattr + acl"));
    c.push_back(campo("s_mkfs_time", 0x108, 4, dataHoraUnix(sb.criacao),
                      "quando o sistema de arquivos foi criado"));
    c.push_back(campo("s_jnl_blocks[0]", 0x10C, 4, hexa(sb.copiaDoJournal[0], 8),
                      (sb.copiaDoJournal[0] & 0xFFFFu) == 0xF30Au
                          ? "0xF30A nos 16 bits baixos: cabecalho de arvore de EXTENTS "
                            "(a alocacao indexada do i-node 8)"
                          : "copia dos ponteiros de bloco do i-node do journal"));
    c.push_back(campo("s_min_extra_isize", 0x15C, 2, dec(sb.extraIsizeMinimo), ""));
    c.push_back(campo("s_want_extra_isize", 0x15E, 2, dec(sb.extraIsizeDesejado), ""));
    c.push_back(campo("s_flags", 0x160, 4, hexa(sb.sinalizadores, 8),
                      "0x1 = hash de diretorio com sinal"));
    c.push_back(campo("s_log_groups_per_flex", 0x174, 1, dec(sb.logDeGruposPorFlex),
                      "flex_bg: " + dec(1ull << (sb.logDeGruposPorFlex & 31)) +
                          " grupos tem os metadados agrupados"));
    c.push_back(campo("s_checksum_type", 0x175, 1, dec(sb.tipoDeChecksum),
                      sb.tipoDeChecksum == 1 ? "crc32c" : "nenhum"));
    c.push_back(campo("s_kbytes_written", 0x178, 8, dec(sb.kibEscritos),
                      "KiB escritos ao longo da vida do sistema de arquivos"));
    c.push_back(campo("s_overhead_clusters", 0x248, 4, dec(sb.clustersDeSobrecarga),
                      "blocos de metadados (bitmaps, tabela de i-nodes, journal)"));
    c.push_back(campo("s_checksum", 0x3FC, 4, hexa(sb.checksum, 8),
                      !sb.temChecksum()
                          ? "sem metadata_csum: campo nao usado"
                          : (sb.checksumConfere
                                 ? "confere: crc32c cru dos bytes 0x000-0x3FB"
                                 : "NAO confere; calculado " +
                                       hexa(sb.checksumCalculado, 8))));
    return c;
}

// ---------------------------------------------------------------------------
// Codificacao (usada pela fabrica)
// ---------------------------------------------------------------------------

std::vector<std::byte> codificarSuperblocoExt4(const SuperblocoExt4& sb) {
    std::vector<std::byte> v(kTamanhoDoSuperblocoExt, std::byte{0});
    std::span<std::byte> s{v};
    escreveLe<std::uint32_t>(s, 0x00, sb.inodes);
    gravar64(s, 0x04, 0x150, sb.blocos);
    gravar64(s, 0x08, 0x154, sb.blocosReservados);
    gravar64(s, 0x0C, 0x158, sb.blocosLivres);
    if ((sb.incompat & kExtIncompat64Bit) == 0) {
        // Sem 64bit, as metades altas nao existem: ficam em zero.
        escreveLe<std::uint32_t>(s, 0x150, 0u);
        escreveLe<std::uint32_t>(s, 0x154, 0u);
        escreveLe<std::uint32_t>(s, 0x158, 0u);
    }
    escreveLe<std::uint32_t>(s, 0x10, sb.inodesLivres);
    escreveLe<std::uint32_t>(s, 0x14, sb.primeiroBlocoDeDados);
    escreveLe<std::uint32_t>(s, 0x18, sb.logDoTamanhoDoBloco);
    escreveLe<std::uint32_t>(s, 0x1C, sb.logDoTamanhoDoCluster);
    escreveLe<std::uint32_t>(s, 0x20, sb.blocosPorGrupo);
    escreveLe<std::uint32_t>(s, 0x24, sb.clustersPorGrupo);
    escreveLe<std::uint32_t>(s, 0x28, sb.inodesPorGrupo);
    escreveLe<std::uint32_t>(s, 0x2C, sb.ultimaMontagem);
    escreveLe<std::uint32_t>(s, 0x30, sb.ultimaEscrita);
    escreveLe<std::uint16_t>(s, 0x34, sb.montagens);
    escreveLe<std::int16_t>(s, 0x36, sb.maximoDeMontagens);
    escreveLe<std::uint16_t>(s, 0x38, sb.magica);
    escreveLe<std::uint16_t>(s, 0x3A, sb.estado);
    escreveLe<std::uint16_t>(s, 0x3C, sb.comportamentoEmErro);
    escreveLe<std::uint16_t>(s, 0x3E, sb.revisaoMenor);
    escreveLe<std::uint32_t>(s, 0x40, sb.ultimaVerificacao);
    escreveLe<std::uint32_t>(s, 0x44, sb.intervaloDeVerificacao);
    escreveLe<std::uint32_t>(s, 0x48, sb.sistemaCriador);
    escreveLe<std::uint32_t>(s, 0x4C, sb.revisao);
    escreveLe<std::uint16_t>(s, 0x50, sb.uidReservado);
    escreveLe<std::uint16_t>(s, 0x52, sb.gidReservado);
    escreveLe<std::uint32_t>(s, 0x54, sb.primeiroInodeLivre);
    escreveLe<std::uint16_t>(s, 0x58, sb.tamanhoDoInode);
    escreveLe<std::uint16_t>(s, 0x5A, sb.grupoDesteSuperbloco);
    escreveLe<std::uint32_t>(s, 0x5C, sb.compat);
    escreveLe<std::uint32_t>(s, 0x60, sb.incompat);
    escreveLe<std::uint32_t>(s, 0x64, sb.roCompat);
    for (std::size_t i = 0; i < 16; ++i) {
        s[0x68 + i] = static_cast<std::byte>(sb.uuid[i]);
        s[0xEC + i] = static_cast<std::byte>(sb.sementeDeHash[i]);
    }
    gravarTexto(s, 0x78, 16, sb.rotulo);
    gravarTexto(s, 0x88, 64, sb.ultimoPontoDeMontagem);
    escreveLe<std::uint16_t>(s, 0xCE, sb.blocosGdtReservados);
    escreveLe<std::uint32_t>(s, 0xE0, sb.inodeDoJournal);
    escreveLe<std::uint8_t>(s, 0xFC, sb.versaoDeHashPadrao);
    escreveLe<std::uint8_t>(s, 0xFD, sb.tipoDeCopiaDoJournal);
    for (std::size_t i = 0; i < sb.copiaDoJournal.size(); ++i) {
        escreveLe<std::uint32_t>(s, 0x10C + 4 * i, sb.copiaDoJournal[i]);
    }
    escreveLe<std::uint16_t>(s, 0xFE, sb.tamanhoDoDescritor);
    escreveLe<std::uint32_t>(s, 0x100, sb.opcoesPadraoDeMontagem);
    escreveLe<std::uint32_t>(s, 0x108, sb.criacao);
    escreveLe<std::uint16_t>(s, 0x15C, sb.extraIsizeMinimo);
    escreveLe<std::uint16_t>(s, 0x15E, sb.extraIsizeDesejado);
    escreveLe<std::uint32_t>(s, 0x160, sb.sinalizadores);
    escreveLe<std::uint8_t>(s, 0x174, sb.logDeGruposPorFlex);
    escreveLe<std::uint8_t>(s, 0x175, sb.tipoDeChecksum);
    escreveLe<std::uint64_t>(s, 0x178, sb.kibEscritos);
    escreveLe<std::uint32_t>(s, 0x248, sb.clustersDeSobrecarga);
    // A soma e calculada por ULTIMO, sobre todos os bytes ja gravados: qualquer
    // campo alterado depois a invalida, que e justamente o proposito dela.
    const std::uint32_t soma =
        sb.temChecksum() ? checksumDoSuperblocoExt4(v) : sb.checksum;
    escreveLe<std::uint32_t>(s, kOffsetDoChecksumNoSuperbloco, soma);
    return v;
}

}  // namespace disco
