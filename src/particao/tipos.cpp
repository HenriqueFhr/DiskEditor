// ---------------------------------------------------------------------------
// src/particao/tipos.cpp  -  camada 2: os nomes declaratorios
//
// Tres tabelas de traducao, e uma advertencia que vale para todas elas.
//
// O byte de tipo do MBR e o GUID de tipo da GPT sao DECLARATORIOS: ninguem
// confere se batem com o conteudo do volume. Uma particao formatada em NTFS
// pode perfeitamente estar marcada 0x0C (FAT32 LBA) - e isso acontece de
// verdade quando uma ferramenta reparticiona sem reformatar. Por isso estas
// tabelas servem apenas para EXIBICAO; a identificacao do sistema de arquivos
// e feita por `palpitarSistemaDeArquivos`, que le o setor de boot.
//
// Os nomes do MBR partem do dicionario `TIPOS_PARTICAO` do prototipo em
// Python deste trabalho, ampliados com os codigos historicos que aparecem em
// discos reais (hibernacao, discos dinamicos do Windows, BSD, Apple, Solaris).
// ---------------------------------------------------------------------------
#include "disco/particao/tabela_particoes.hpp"

#include <cstdio>
#include <string>

namespace disco {

const char* nomeDoFormato(FormatoDeParticionamento f) {
    switch (f) {
        case FormatoDeParticionamento::Nenhum:            return "sem tabela de particoes";
        case FormatoDeParticionamento::Mbr:               return "MBR";
        case FormatoDeParticionamento::Gpt:               return "GPT";
        case FormatoDeParticionamento::GptComMbrProtetor: return "GPT (com MBR protetor)";
        case FormatoDeParticionamento::MbrHibrido:        return "MBR hibrido (MBR e GPT divergem)";
    }
    return "formato desconhecido";
}

const char* nomeDoPalpite(PalpiteDeSistemaDeArquivos p) {
    switch (p) {
        case PalpiteDeSistemaDeArquivos::Desconhecido:  return "desconhecido";
        case PalpiteDeSistemaDeArquivos::Fat12:         return "FAT12";
        case PalpiteDeSistemaDeArquivos::Fat16:         return "FAT16";
        case PalpiteDeSistemaDeArquivos::Fat32:         return "FAT32";
        case PalpiteDeSistemaDeArquivos::ExFat:         return "exFAT";
        case PalpiteDeSistemaDeArquivos::Ntfs:          return "NTFS";
        case PalpiteDeSistemaDeArquivos::Ext2Ext3Ext4:  return "ext2/ext3/ext4";
        case PalpiteDeSistemaDeArquivos::LinuxSwap:     return "Linux swap";
        case PalpiteDeSistemaDeArquivos::SemFormatacao: return "sem formatacao";
        case PalpiteDeSistemaDeArquivos::BitLocker:     return "BitLocker (cifrado)";
    }
    return "desconhecido";
}

std::string explicacaoDeNaoMontavel(PalpiteDeSistemaDeArquivos p) {
    switch (p) {
        case PalpiteDeSistemaDeArquivos::BitLocker:
            return explicacaoDoBitLocker();
        case PalpiteDeSistemaDeArquivos::ExFat:
            return "o volume e exFAT (o setor de boot se anuncia como 'EXFAT   '). O "
                   "programa reconhece o exFAT, mas nao o interpreta: ele usa um bitmap de "
                   "alocacao e entradas de diretorio de 32 bytes em conjuntos, diferentes "
                   "da FAT32. Os setores podem ser lidos em hexadecimal e com 'buscar'; "
                   "navegar por diretorios, so em FAT32 e NTFS";
        case PalpiteDeSistemaDeArquivos::Fat12:
        case PalpiteDeSistemaDeArquivos::Fat16:
            return std::string("o volume e ") + nomeDoPalpite(p) +
                   " (decidido pela contagem de clusters, como manda a especificacao). O "
                   "programa interpreta so a FAT32: no FAT12/16 a raiz e uma area fixa logo "
                   "depois das FATs, e nao uma cadeia de clusters, e as entradas da FAT tem "
                   "12 ou 16 bits. Os setores podem ser lidos em hexadecimal e com 'buscar'";
        case PalpiteDeSistemaDeArquivos::Ext2Ext3Ext4:
            return "o volume e ext2/ext3/ext4: o programa le SOMENTE o superbloco (use o "
                   "comando 'superbloco')";
        case PalpiteDeSistemaDeArquivos::LinuxSwap:
            return "a area e swap do Linux: memoria virtual paginada, sem sistema de arquivos";
        case PalpiteDeSistemaDeArquivos::SemFormatacao:
            return "o inicio do volume esta zerado: a area nao foi formatada";
        default:
            return {};
    }
}

std::string explicacaoDoBitLocker() {
    return "o volume esta cifrado com BitLocker (o setor de boot se anuncia como "
           "'-FVE-FS-' ou traz o GUID do BitLocker). Os setores existem e podem ser "
           "lidos em hexadecimal, mas o conteudo - FAT, MFT, diretorios, arquivos - "
           "so e legivel depois de decifrado com a chave, que este programa nao tem. "
           "E criptografia em nivel de VOLUME, abaixo do sistema de arquivos; o EFS "
           "do NTFS, que o programa detecta por arquivo, e em nivel de ARQUIVO";
}

namespace {

struct TipoDoMbr {
    std::uint8_t codigo;
    const char* nome;
};

// A busca e linear, sobre poucas dezenas de elementos - irrelevante diante do
// custo de uma leitura de setor, e muito mais legivel que uma tabela indexada.
constexpr TipoDoMbr kTiposDoMbr[] = {
    {0x00, "Vazia"},
    {0x01, "FAT12"},
    {0x02, "XENIX root"},
    {0x03, "XENIX /usr"},
    {0x04, "FAT16 (menor que 32 MiB)"},
    {0x05, "Estendida (CHS)"},
    {0x06, "FAT16B"},
    {0x07, "NTFS / exFAT / HPFS"},
    {0x08, "AIX / FAT12 da OS/2 antiga"},
    {0x09, "AIX inicializavel / Coherent"},
    {0x0A, "OS/2 Boot Manager"},
    {0x0B, "FAT32 (CHS)"},
    {0x0C, "FAT32 (LBA)"},
    {0x0E, "FAT16 (LBA)"},
    {0x0F, "Estendida (LBA)"},
    {0x10, "OPUS"},
    {0x11, "FAT12 oculta"},
    {0x12, "Particao de diagnostico do fabricante"},
    {0x14, "FAT16 oculta (menor que 32 MiB)"},
    {0x16, "FAT16B oculta"},
    {0x17, "NTFS / HPFS oculta"},
    {0x1B, "FAT32 oculta (CHS)"},
    {0x1C, "FAT32 oculta (LBA)"},
    {0x1E, "FAT16 oculta (LBA)"},
    {0x27, "Windows Recovery (WinRE)"},
    {0x39, "Plan 9"},
    {0x3C, "PartitionMagic"},
    {0x41, "PReP boot (PowerPC)"},
    {0x42, "Disco dinamico do Windows (LDM)"},
    {0x44, "GoBack"},
    {0x4D, "QNX4.x"},
    {0x4E, "QNX4.x segunda parte"},
    {0x4F, "QNX4.x terceira parte"},
    {0x50, "OnTrack Disk Manager"},
    {0x51, "OnTrack Disk Manager leitura/escrita"},
    {0x52, "CP/M / Microport System V"},
    {0x63, "UNIX System V / GNU HURD"},
    {0x64, "Novell NetWare 286"},
    {0x65, "Novell NetWare 386"},
    {0x78, "XOSL"},
    {0x80, "Minix antigo"},
    {0x81, "Minix / Linux antigo"},
    {0x82, "Linux swap / Solaris"},
    {0x83, "Linux (qualquer sistema de arquivos)"},
    {0x84, "Hibernacao (APM) / OS/2 oculta"},
    {0x85, "Estendida do Linux"},
    {0x86, "Volume FAT16 espelhado (NT)"},
    {0x87, "Volume NTFS espelhado (NT)"},
    {0x88, "Tabela de particoes do Linux em texto"},
    {0x8E, "Linux LVM"},
    {0xA0, "Hibernacao de notebook"},
    {0xA5, "FreeBSD"},
    {0xA6, "OpenBSD"},
    {0xA7, "NeXTSTEP"},
    {0xA8, "Apple UFS (Mac OS X)"},
    {0xA9, "NetBSD"},
    {0xAB, "Apple boot"},
    {0xAF, "Apple HFS / HFS+"},
    {0xB7, "BSDI"},
    {0xB8, "BSDI swap"},
    {0xBE, "Solaris boot"},
    {0xBF, "Solaris"},
    {0xC1, "DR-DOS FAT12 protegida"},
    {0xDE, "Dell Utility (FAT16)"},
    {0xEB, "BeOS BFS"},
    {0xEE, "GPT protetor"},
    {0xEF, "Particao de sistema EFI (ESP)"},
    {0xFB, "VMware VMFS"},
    {0xFC, "VMware swap"},
    {0xFD, "RAID do Linux com autodeteccao"},
    {0xFE, "LANstep / IBM IML"},
    {0xFF, "Tabela de setores defeituosos do Xenix"},
};

struct TipoDaGpt {
    const char* guid;   ///< no formato canonico de `Guid::texto()`, em maiusculas
    const char* nome;
};

constexpr TipoDaGpt kTiposDaGpt[] = {
    {"00000000-0000-0000-0000-000000000000", "Entrada vazia"},
    // --- genericos e firmware ---
    {"C12A7328-F81F-11D2-BA4B-00A0C93EC93B", "EFI System"},
    {"024DEE41-33E7-11D3-9D69-0008C781F39F", "Esquema MBR dentro da GPT"},
    {"21686148-6449-6E6F-744E-656564454649", "BIOS boot (GRUB)"},
    {"D3BFE2DE-3DAF-11DF-BA40-E3A556D89593", "Intel Fast Flash (iFFS)"},
    {"F4019732-066E-4E12-8273-346C5641494F", "Sony boot"},
    {"BFBFAFE7-A34F-448A-9A5B-6213EB736C22", "Lenovo boot"},
    // --- Windows ---
    {"E3C9E316-0B5C-4DB8-817D-F92DF00215AE", "Microsoft Reserved (MSR)"},
    {"EBD0A0A2-B9E5-4433-87C0-68B6B72699C7", "Microsoft basic data"},
    {"5808C8AA-7E8F-42E0-85D2-E1E90434CFB3", "Metadados de disco dinamico (LDM)"},
    {"AF9B60A0-1431-4F62-BC68-3311714A69AD", "Dados de disco dinamico (LDM)"},
    {"DE94BBA4-06D1-4D40-A16A-BFD50179D6AC", "Windows Recovery Environment"},
    {"37AFFC90-EF7D-4E96-91C3-2D7AE055B174", "IBM GPFS"},
    {"E75CAF8F-F680-4CEE-AFA3-B001E56EFC2D", "Microsoft Storage Spaces"},
    {"558D43C5-A1AC-43C0-AAC8-D1472B2923D1", "Microsoft Storage Replica"},
    // --- Linux ---
    {"0FC63DAF-8483-4772-8E79-3D69D8477DE4", "Linux filesystem"},
    {"0657FD6D-A4AB-43C4-84E5-0933C84B4F4F", "Linux swap"},
    {"E6D6D379-F507-44C2-A23C-238F2A3DF928", "Linux LVM"},
    {"A19D880F-05FC-4D3B-A006-743F0F84911E", "Linux RAID"},
    {"BC13C2FF-59E6-4262-A352-B275FD6F7172", "Linux extended boot (XBOOTLDR)"},
    {"933AC7E1-2EB4-4F13-B844-0E14E2AEF915", "Linux /home"},
    {"3B8F8425-20E0-4F3B-907F-1A25A76F98E8", "Linux /srv"},
    {"4F68BCE3-E8CD-4DB1-96E7-FBCAF984B709", "Linux root (x86-64)"},
    {"44479540-F297-41B2-9AF7-D131D5F0458A", "Linux root (x86)"},
    {"B921B045-1DF0-41C3-AF44-4C6F280D3FAE", "Linux root (ARM64)"},
    {"69DAD710-2CE4-4E3C-B16C-21A1D49ABED3", "Linux root (ARM32)"},
    {"7FFEC5C9-2D00-49B7-8941-3EA10A5586B7", "Linux dm-crypt"},
    {"CA7D7CCB-63ED-4C53-861C-1742536059CC", "Linux LUKS"},
    // --- Apple ---
    {"48465300-0000-11AA-AA11-00306543ECAC", "Apple HFS+"},
    {"7C3457EF-0000-11AA-AA11-00306543ECAC", "Apple APFS"},
    {"55465300-0000-11AA-AA11-00306543ECAC", "Apple UFS"},
    {"52414944-0000-11AA-AA11-00306543ECAC", "Apple RAID"},
    {"426F6F74-0000-11AA-AA11-00306543ECAC", "Apple Boot (Recovery HD)"},
    {"53746F72-6167-11AA-AA11-00306543ECAC", "Apple Core Storage"},
    {"4C616265-6C00-11AA-AA11-00306543ECAC", "Apple label"},
    // --- BSD e Solaris ---
    {"83BD6B9D-7F41-11DC-BE0B-001560B84F0F", "FreeBSD boot"},
    {"516E7CB4-6ECF-11D6-8FF8-00022D09712B", "FreeBSD data"},
    {"516E7CB5-6ECF-11D6-8FF8-00022D09712B", "FreeBSD swap"},
    {"516E7CB6-6ECF-11D6-8FF8-00022D09712B", "FreeBSD UFS"},
    {"516E7CBA-6ECF-11D6-8FF8-00022D09712B", "FreeBSD ZFS"},
    {"824CC7A0-36A8-11E3-890A-952519AD3F61", "OpenBSD data"},
    {"6A82CB45-1DD2-11B2-99A6-080020736631", "Solaris boot"},
    {"6A85CF4D-1DD2-11B2-99A6-080020736631", "Solaris root"},
    {"6A898CC3-1DD2-11B2-99A6-080020736631", "Solaris /usr ou Apple ZFS"},
    // --- virtualizacao e embarcados ---
    {"AA31E02A-400F-11DB-9590-000C2911D1B8", "VMware VMFS"},
    {"9D275380-40AD-11DB-BF97-000C2911D1B8", "VMware vmkDiagnostic"},
    {"CEF5A9AD-73BC-4601-89F3-CDEEEEE321A1", "QNX6 power-safe"},
    {"7412F7D5-A156-4B13-81DC-867174929325", "ONIE boot"},
    {"9E1A2D38-C612-4316-AA26-8B49521E5A8B", "PowerPC PReP boot"},
};

}  // namespace

std::string nomeDoTipoMbr(std::uint8_t tipo) {
    for (const auto& t : kTiposDoMbr) {
        if (t.codigo == tipo) return t.nome;
    }
    char s[48];
    std::snprintf(s, sizeof s, "Desconhecido (0x%02X)", static_cast<unsigned>(tipo));
    return s;
}

std::string nomeDoTipoGpt(const Guid& tipo) {
    const std::string texto = tipo.texto();
    for (const auto& t : kTiposDaGpt) {
        if (texto == t.guid) return t.nome;
    }
    // O GUID desconhecido ainda e informacao util: devolve o proprio GUID, que
    // o usuario pode procurar. Esconde-lo seria descartar a unica pista.
    return "Desconhecido (" + texto + ")";
}

}  // namespace disco
