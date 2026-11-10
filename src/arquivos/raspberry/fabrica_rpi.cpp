// ---------------------------------------------------------------------------
// src/arquivos/raspberry/fabrica_rpi.cpp  -  imagem do cartao SD do Raspberry Pi
//
// Gera, byte a byte, o layout que o pi-gen grava no cartao (fontes e o que e
// ficticio estao no cabecalho disco/arquivos/raspberry.hpp):
//
//   LBA 0             MBR: stub fa f4 eb fd, assinatura de disco, 2 entradas
//   LBA 1 .. A-1      lacuna de alinhamento (A = 8 MiB / 512 = 16384 setores)
//   LBA A             particao 1, tipo 0x0C, FAT32 "bootfs"
//                       config.txt, cmdline.txt, start4.elf, fixup4.dat,
//                       kernel8.img, bcm2711-rpi-4-b.dtb (nome longo)
//   LBA A + boot      particao 2, tipo 0x83, ext4 "rootfs"
//                       so o superbloco, no byte 1024 da particao
//
// Por que a fabrica tem o seu proprio escritor de FAT32, em vez de usar o de
// src/arquivos/fat32/fabrica.cpp: aquele grava um conjunto FIXO de arquivos de
// teste (LEIAME.TXT, o fragmentado, o apagado), e a sua interface publica nao
// aceita outros. Alterar o cabecalho do modulo FAT32 seria mudar o contrato de
// outro modulo (ARQUITETURA.md, secao 4). O escritor daqui e menor - so
// arquivos contiguos na raiz - e a conferencia continua cruzada: quem le a
// bootfs nos testes e o `VolumeFAT32`, escrito independentemente.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "disco/arquivos/fat32.hpp"
#include "disco/arquivos/raspberry.hpp"
#include "disco/nucleo/bytes.hpp"

namespace disco {
namespace {

constexpr std::size_t kBytesPorSetor = 512;
constexpr std::uint16_t kSetoresReservadosFat = 32;
constexpr std::uint32_t kFatEoc = 0x0FFFFFFFu;
constexpr std::uint32_t kBlocoExt = 4096;

std::vector<std::byte> bytesDe(const std::string& texto) {
    std::vector<std::byte> v(texto.size());
    for (std::size_t i = 0; i < texto.size(); ++i) {
        v[i] = static_cast<std::byte>(static_cast<unsigned char>(texto[i]));
    }
    return v;
}

std::uint64_t arredondarParaCima(std::uint64_t valor, std::uint64_t multiplo) {
    return (valor + multiplo - 1) / multiplo * multiplo;
}

// ---------------------------------------------------------------------------
// Conteudo da bootfs
// ---------------------------------------------------------------------------

std::string textoDoConfig() {
    // Plausivel, no estilo do config.txt do Raspberry Pi OS, e curto. As
    // diretivas sao lidas pelo FIRMWARE DA GPU, nao pelo Linux: e por isso que
    // o arquivo vive na FAT32 e nao no rootfs.
    return "# config.txt - gerado pelo DiskEditor (imagem de demonstracao)\n"
           "# Lido pelo firmware da GPU (start4.elf) ANTES de a CPU ARM executar\n"
           "# qualquer instrucao. Nenhum sistema operacional esta rodando ainda.\n"
           "\n"
           "dtparam=audio=on\n"
           "camera_auto_detect=1\n"
           "display_auto_detect=1\n"
           "auto_initramfs=1\n"
           "dtoverlay=vc4-kms-v3d\n"
           "max_framebuffers=2\n"
           "disable_overscan=1\n"
           "arm_64bit=1\n"
           "arm_boost=1\n"
           "\n"
           "[pi4]\n"
           "kernel=kernel8.img\n"
           "\n"
           "[all]\n";
}

std::string textoDoCmdline(const std::string& partuuidDoRootfs) {
    // Uma unica linha, como exige o firmware. root=PARTUUID= e o elo entre a
    // bootfs e a tabela de particoes: o nucleo encontra o rootfs pela
    // assinatura de disco do MBR, nao por /dev/mmcblk0p2, que depende da ordem
    // em que os dispositivos aparecem.
    return "console=serial0,115200 console=tty1 root=PARTUUID=" + partuuidDoRootfs +
           " rootfstype=ext4 fsck.repair=yes rootwait\n";
}

std::string textoDoStub(const std::string& nome, const std::string& papel,
                        std::size_t linhasDeEnchimento) {
    std::string s =
        "DISKEDITOR - CONTEUDO FICTICIO\n"
        "Este arquivo NAO e o " + nome + " do Raspberry Pi OS. O original e\n"
        "firmware proprietario da Broadcom/Raspberry Pi e nao foi copiado: aqui\n"
        "so o NOME e o LUGAR sao reais.\n"
        "\n"
        "Papel do arquivo real: " + papel + "\n";
    for (std::size_t i = 1; i <= linhasDeEnchimento; ++i) {
        char linha[96];
        std::snprintf(linha, sizeof linha,
                      "%s ficticio - enchimento %04zu, para ocupar varios clusters\n",
                      nome.c_str(), i);
        s += linha;
    }
    return s;
}

// ---------------------------------------------------------------------------
// Nomes na FAT, do jeito que o vfat do Linux grava
// ---------------------------------------------------------------------------

/// Resultado da conversao de um nome para a entrada de diretorio.
struct NomeNaFat {
    std::string onze;        ///< os 11 bytes crus do nome 8.3
    std::uint8_t ntRes{0};   ///< bits de minuscula do DIR_NTRes
    bool precisaLfn{false};
    std::string legivel;     ///< "CONFIG.TXT", "BCM271~1.DTB"
};

bool caractereValido83(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '_' || c == '-' || c == '~';
}

char maiuscula(char c) {
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
}

/// O vfat do Linux (shortname=mixed, o padrao) grava um nome que CABE em 8.3 e
/// e todo minusculo SEM entradas de nome longo: poe o nome em maiusculas na
/// entrada curta e liga os bits 0x08 (base) e 0x10 (extensao) do DIR_NTRes,
/// a extensao do Windows NT que diz "exiba em minusculas". So o nome que nao
/// cabe em 8.3 ganha entradas LFN e um nome curto gerado com "~1".
NomeNaFat converterNome(const std::string& nome) {
    NomeNaFat r;
    const auto ponto = nome.rfind('.');
    std::string base = ponto == std::string::npos ? nome : nome.substr(0, ponto);
    std::string ext = ponto == std::string::npos ? "" : nome.substr(ponto + 1);

    bool cabe = !base.empty() && base.size() <= 8 && ext.size() <= 3 &&
                std::all_of(base.begin(), base.end(), caractereValido83) &&
                std::all_of(ext.begin(), ext.end(), caractereValido83);
    auto todoMinusculo = [](const std::string& s) {
        return std::none_of(s.begin(), s.end(), [](char c) { return c >= 'A' && c <= 'Z'; });
    };
    if (cabe && !(todoMinusculo(base) && todoMinusculo(ext))) {
        // Mistura de maiusculas e minusculas nao se representa com os dois bits:
        // o Linux grava LFN nesse caso. Os nomes da imagem nao caem aqui.
        cabe = false;
    }

    std::string base83;
    if (cabe) {
        base83 = base;
        if (std::any_of(base.begin(), base.end(), [](char c) { return c >= 'a' && c <= 'z'; })) {
            r.ntRes = static_cast<std::uint8_t>(r.ntRes | 0x08u);
        }
        if (std::any_of(ext.begin(), ext.end(), [](char c) { return c >= 'a' && c <= 'z'; })) {
            r.ntRes = static_cast<std::uint8_t>(r.ntRes | 0x10u);
        }
    } else {
        // Nome curto gerado: os 6 primeiros caracteres validos e "~1". Os nomes
        // da imagem nao colidem entre si, entao o sufixo e sempre 1.
        r.precisaLfn = true;
        std::string limpo;
        for (const char c : base) {
            if (caractereValido83(c)) limpo.push_back(c);
        }
        base83 = limpo.substr(0, 6) + "~1";
        ext = ext.substr(0, 3);
    }
    for (char& c : base83) c = maiuscula(c);
    for (char& c : ext) c = maiuscula(c);
    r.legivel = ext.empty() ? base83 : base83 + "." + ext;
    base83.resize(8, ' ');
    ext.resize(3, ' ');
    r.onze = base83 + ext;
    return r;
}

std::uint8_t somaDoNome11(const std::string& onze) {
    std::uint8_t soma = 0;
    for (std::size_t i = 0; i < 11; ++i) {
        soma = static_cast<std::uint8_t>(((soma & 0x01u) != 0 ? 0x80u : 0x00u) +
                                         static_cast<std::uint8_t>(soma >> 1) +
                                         static_cast<std::uint8_t>(onze[i]));
    }
    return soma;
}

// ---------------------------------------------------------------------------
// O construtor da imagem
// ---------------------------------------------------------------------------

class FabricaRpi {
public:
    explicit FabricaRpi(const ParametrosDaImagemRpi& p) : p_(p) {
        if (p_.alinhamentoEmBytes == 0 || p_.alinhamentoEmBytes % kBlocoExt != 0) {
            throw ErroDeEstrutura("o alinhamento precisa ser multiplo de 4096 bytes");
        }
        // Como o pi-gen: inicio da bootfs = ALIGN; cada tamanho arredondado
        // para cima ate um multiplo de ALIGN; o rootfs comeca logo apos a
        // bootfs. Assim TODA fronteira de particao cai num multiplo de ALIGN.
        const std::uint64_t a = p_.alinhamentoEmBytes;
        const std::uint64_t inicioBoot = a;
        const std::uint64_t tamBoot = arredondarParaCima(p_.tamanhoDoBootfs, a);
        const std::uint64_t inicioRoot = inicioBoot + tamBoot;
        const std::uint64_t tamRoot = arredondarParaCima(p_.tamanhoDoRootfs, a);
        const std::uint64_t total = inicioRoot + tamRoot;
        if (total / kBytesPorSetor > 0xFFFFFFFFull) {
            throw ErroDeEstrutura("imagem grande demais para os campos de 32 bits do MBR");
        }

        r_.bytesPorSetor = kBytesPorSetor;
        r_.totalDeSetores = total / kBytesPorSetor;
        r_.setoresPorAlinhamento = a / kBytesPorSetor;
        r_.identificadorDoDisco = p_.identificadorDoDisco;
        r_.inicioDoBootfs = inicioBoot / kBytesPorSetor;
        r_.setoresDoBootfs = tamBoot / kBytesPorSetor;
        r_.inicioDoRootfs = inicioRoot / kBytesPorSetor;
        r_.setoresDoRootfs = tamRoot / kBytesPorSetor;
        r_.partuuidDoBootfs = partuuidMbr(p_.identificadorDoDisco, 1);
        r_.partuuidDoRootfs = partuuidMbr(p_.identificadorDoDisco, 2);

        disco_.assign(static_cast<std::size_t>(total), std::byte{0});
    }

    void construir() {
        montarMbr();
        montarBootfs();
        montarRootfs();
        descrever();
    }

    [[nodiscard]] RelatoDaImagemRpi& relato() { return r_; }
    [[nodiscard]] std::vector<std::byte> entregar() { return std::move(disco_); }

private:
    [[nodiscard]] std::span<std::byte> faixa(std::uint64_t offset, std::size_t tamanho) {
        return {disco_.data() + static_cast<std::size_t>(offset), tamanho};
    }
    void escreverEm(std::uint64_t offset, std::span<const std::byte> dados) {
        std::copy(dados.begin(), dados.end(),
                  disco_.begin() + static_cast<std::ptrdiff_t>(offset));
    }

    void montarMbr();
    void entradaDoMbr(std::span<std::byte> s, std::size_t offset, std::uint8_t tipo,
                      Lba inicio, std::uint64_t setores);
    void montarBootfs();
    void montarRootfs();
    void descrever();

    // -- bootfs --
    void gravarNaRaiz(std::vector<std::byte>& raiz, const std::string& nome,
                      const std::string& conteudo, bool ficticio);
    void entradaCurta(std::vector<std::byte>& destino, const std::string& onze,
                      std::uint8_t atributos, std::uint8_t ntRes, std::uint32_t cluster,
                      std::uint32_t tamanho);
    void entradasLfn(std::vector<std::byte>& destino, const std::string& nome,
                     std::uint8_t soma);
    [[nodiscard]] Lba lbaDoCluster(std::uint32_t c) const {
        return r_.inicioDoBootfs + primeiroSetorDeDados_ + (c - 2u);
    }

    ParametrosDaImagemRpi p_;
    RelatoDaImagemRpi r_;
    std::vector<std::byte> disco_;

    std::vector<std::uint32_t> fat_;
    std::uint32_t primeiroSetorDeDados_{0};
    std::uint32_t proximoCluster_{3};    // 2 e a raiz
    std::uint16_t data_{codificarDataFat(2026, 11, 5)};
    std::uint16_t hora_{codificarHoraFat(0, 0, 0)};
};

// ---------------------------------------------------------------------------
// MBR
// ---------------------------------------------------------------------------

void FabricaRpi::entradaDoMbr(std::span<std::byte> s, std::size_t e, std::uint8_t tipo,
                              Lba inicio, std::uint64_t setores) {
    // CHS em geometria 255 cabecas x 63 setores, saturado em 1023/254/63 para
    // alem de ~8 GiB. Nenhum leitor moderno usa o CHS - o LBA e que vale -,
    // mas gravar um valor coerente e o que o parted faz.
    auto chs = [&s](std::size_t off, Lba lba) {
        std::uint64_t c = lba / (255 * 63);
        std::uint64_t h = (lba / 63) % 255;
        std::uint64_t setor = lba % 63 + 1;
        if (c > 1023) { c = 1023; h = 254; setor = 63; }
        s[off] = static_cast<std::byte>(h);
        s[off + 1] = static_cast<std::byte>((setor & 0x3F) | ((c >> 2) & 0xC0));
        s[off + 2] = static_cast<std::byte>(c & 0xFF);
    };
    s[e] = std::byte{0x00};   // nao ativa: o firmware do Pi nao olha a flag de boot
    chs(e + 1, inicio);
    s[e + 4] = static_cast<std::byte>(tipo);
    chs(e + 5, inicio + setores - 1);
    escreveLe<std::uint32_t>(s, e + 8, static_cast<std::uint32_t>(inicio));
    escreveLe<std::uint32_t>(s, e + 12, static_cast<std::uint32_t>(setores));
}

void FabricaRpi::montarMbr() {
    auto s = faixa(0, kBytesPorSetor);
    // O stub do pi-gen: cli; hlt; jmp $-1. Um PC que tente dar boot pelo
    // cartao para ali. O motivo de existir e outro: o parted >= 3.7 deixa o
    // codigo de boot zerado, e o parted antigo do redimensionamento no
    // primeiro boot, ao ver o setor zerado, regrava o MBR com OUTRA assinatura
    // de disco - e o PARTUUID do cmdline.txt deixa de existir.
    s[0] = std::byte{0xFA};
    s[1] = std::byte{0xF4};
    s[2] = std::byte{0xEB};
    s[3] = std::byte{0xFD};
    escreveLe<std::uint32_t>(s, 440, p_.identificadorDoDisco);   // assinatura de disco
    entradaDoMbr(s, 446, kTipoMbrFat32Lba, r_.inicioDoBootfs, r_.setoresDoBootfs);
    entradaDoMbr(s, 462, kTipoMbrLinux, r_.inicioDoRootfs, r_.setoresDoRootfs);
    escreveLe<std::uint16_t>(s, 510, std::uint16_t{0xAA55});
}

// ---------------------------------------------------------------------------
// bootfs (FAT32)
// ---------------------------------------------------------------------------

void FabricaRpi::entradaCurta(std::vector<std::byte>& destino, const std::string& onze,
                              std::uint8_t atributos, std::uint8_t ntRes,
                              std::uint32_t cluster, std::uint32_t tamanho) {
    const auto base = destino.size();
    destino.resize(base + kTamanhoDaEntrada, std::byte{0});
    std::span<std::byte> e{destino.data() + base, kTamanhoDaEntrada};
    for (std::size_t i = 0; i < 11; ++i) {
        e[i] = static_cast<std::byte>(static_cast<unsigned char>(onze[i]));
    }
    e[11] = static_cast<std::byte>(atributos);
    e[12] = static_cast<std::byte>(ntRes);
    escreveLe<std::uint16_t>(e, 14, hora_);
    escreveLe<std::uint16_t>(e, 16, data_);
    escreveLe<std::uint16_t>(e, 18, data_);
    escreveLe<std::uint16_t>(e, 20, static_cast<std::uint16_t>(cluster >> 16));
    escreveLe<std::uint16_t>(e, 22, hora_);
    escreveLe<std::uint16_t>(e, 24, data_);
    escreveLe<std::uint16_t>(e, 26, static_cast<std::uint16_t>(cluster & 0xFFFFu));
    escreveLe<std::uint32_t>(e, 28, tamanho);
}

void FabricaRpi::entradasLfn(std::vector<std::byte>& destino, const std::string& nome,
                             std::uint8_t soma) {
    // Mesma estrutura da fabrica FAT32: ordem inversa, 13 unidades UTF-16 por
    // entrada, terminador 0x0000 e enchimento 0xFFFF.
    const std::size_t partes =
        (nome.size() + kCaracteresPorEntradaLfn - 1) / kCaracteresPorEntradaLfn;
    for (std::size_t n = partes; n > 0; --n) {
        const auto base = destino.size();
        destino.resize(base + kTamanhoDaEntrada, std::byte{0});
        std::span<std::byte> e{destino.data() + base, kTamanhoDaEntrada};
        auto ordem = static_cast<std::uint8_t>(n);
        if (n == partes) ordem = static_cast<std::uint8_t>(ordem | kLfnUltimaEntrada);
        e[0] = static_cast<std::byte>(ordem);
        e[11] = static_cast<std::byte>(kAtrNomeLongo);
        e[13] = static_cast<std::byte>(soma);
        const std::size_t trechos[3][2] = {{1, 5}, {14, 6}, {28, 2}};
        std::size_t indice = (n - 1) * kCaracteresPorEntradaLfn;
        bool terminou = false;
        for (const auto& t : trechos) {
            for (std::size_t i = 0; i < t[1]; ++i, ++indice) {
                std::uint16_t u = 0xFFFFu;
                if (indice < nome.size()) {
                    u = static_cast<std::uint16_t>(static_cast<unsigned char>(nome[indice]));
                } else if (!terminou) {
                    u = 0x0000u;
                    terminou = true;
                }
                escreveLe<std::uint16_t>(e, t[0] + i * 2, u);
            }
        }
    }
}

void FabricaRpi::gravarNaRaiz(std::vector<std::byte>& raiz, const std::string& nome,
                              const std::string& texto, bool ficticio) {
    const auto conteudo = bytesDe(texto);
    const auto n = converterNome(nome);
    const auto clusters = static_cast<std::uint32_t>(
        std::max<std::size_t>(1, (conteudo.size() + kBytesPorSetor - 1) / kBytesPorSetor));
    const std::uint32_t primeiro = proximoCluster_;
    if (primeiro + clusters > fat_.size()) {
        throw ErroDeEstrutura("a bootfs ficou sem clusters livres");
    }
    // Alocacao CONTIGUA: e o que acontece num volume recem-formatado em que se
    // copiam os arquivos um apos o outro. A cadeia na FAT existe mesmo assim -
    // cada entrada aponta a seguinte -, porque o formato nao tem outra forma de
    // registrar a alocacao.
    for (std::uint32_t i = 0; i < clusters; ++i) {
        fat_[primeiro + i] = (i + 1 < clusters) ? primeiro + i + 1 : kFatEoc;
    }
    proximoCluster_ += clusters;
    escreverEm(lbaDoCluster(primeiro) * kBytesPorSetor, conteudo);

    if (n.precisaLfn) entradasLfn(raiz, nome, somaDoNome11(n.onze));
    entradaCurta(raiz, n.onze, kAtrArquivo, n.ntRes, primeiro,
                 static_cast<std::uint32_t>(conteudo.size()));

    ArquivoDoBootfs a;
    a.nome = nome;
    a.nomeCurto = n.legivel;
    a.nomeLongo = n.precisaLfn;
    a.ficticio = ficticio;
    a.primeiroCluster = primeiro;
    a.quantidadeDeClusters = clusters;
    a.conteudo = conteudo;
    r_.arquivos.push_back(std::move(a));
}

void FabricaRpi::montarBootfs() {
    // Geometria do "mkdosfs -F 32 -s 1" do pi-gen: setor de 512, cluster de UM
    // setor, 32 setores reservados, duas FAT.
    const std::uint64_t setores = r_.setoresDoBootfs;
    std::uint32_t setoresPorFat = 1;
    for (int volta = 0; volta < 64; ++volta) {
        const std::uint64_t antes = kSetoresReservadosFat + 2ull * setoresPorFat;
        const std::uint64_t clusters = setores - antes;
        const auto necessarios = static_cast<std::uint32_t>(
            ((clusters + 2) * 4 + kBytesPorSetor - 1) / kBytesPorSetor);
        if (necessarios <= setoresPorFat) break;
        setoresPorFat = necessarios;
    }
    primeiroSetorDeDados_ = kSetoresReservadosFat + 2u * setoresPorFat;
    const std::uint64_t totalDeClusters = setores - primeiroSetorDeDados_;
    if (totalDeClusters <= kMaxClustersFat16) {
        throw ErroDeEstrutura("bootfs de " + tamanhoLegivel(setores * kBytesPorSetor) +
                              " da " + std::to_string(totalDeClusters) +
                              " clusters de 512 bytes: pela contagem, seria FAT16. "
                              "Aumente a bootfs");
    }
    r_.setoresReservados = kSetoresReservadosFat;
    r_.setoresPorFat = setoresPorFat;
    r_.totalDeClusters = totalDeClusters;
    fat_.assign(static_cast<std::size_t>(totalDeClusters + 2), 0u);
    fat_[0] = 0x0FFFFFF8u;
    fat_[1] = kFatEoc;
    fat_[2] = kFatEoc;   // raiz, um cluster

    // -- raiz: rotulo e arquivos --------------------------------------------
    std::vector<std::byte> raiz;
    entradaCurta(raiz, "bootfs     ", kAtrRotuloDeVolume, 0, 0, 0);

    r_.configTxt = textoDoConfig();
    r_.cmdlineTxt = textoDoCmdline(r_.partuuidDoRootfs);
    gravarNaRaiz(raiz, "config.txt", r_.configTxt, false);
    gravarNaRaiz(raiz, "cmdline.txt", r_.cmdlineTxt, false);
    gravarNaRaiz(raiz, "start4.elf",
                 textoDoStub("start4.elf",
                             "firmware da GPU VideoCore do BCM2711 (Pi 4). E carregado da\n"
                             "FAT32 pelo carregador da EEPROM, le o config.txt, carrega o\n"
                             "device tree e o kernel8.img na RAM e so entao libera a CPU ARM.",
                             12),
                 true);
    gravarNaRaiz(raiz, "fixup4.dat",
                 textoDoStub("fixup4.dat",
                             "tabela de ajuste que acompanha o start4.elf e reparte a RAM\n"
                             "entre a GPU e a CPU.",
                             0),
                 true);
    gravarNaRaiz(raiz, "kernel8.img",
                 textoDoStub("kernel8.img",
                             "o nucleo do Linux para ARM de 64 bits, que o firmware copia\n"
                             "para a RAM e no qual a CPU comeca a executar.",
                             120),
                 true);
    gravarNaRaiz(raiz, "bcm2711-rpi-4-b.dtb",
                 textoDoStub("bcm2711-rpi-4-b.dtb",
                             "device tree blob: a descricao do hardware da placa\n"
                             "(perifericos, enderecos, interrupcoes). Numa placa ARM nao ha\n"
                             "enumeracao como no PCI do PC, e o nucleo recebe essa lista\n"
                             "pronta do firmware.",
                             6),
                 true);
    if (raiz.size() > kBytesPorSetor) {
        throw ErroDeEstrutura("a raiz da bootfs nao coube num cluster");
    }

    // -- setor de boot, FSInfo, FATs, raiz -----------------------------------
    const std::uint64_t base = r_.inicioDoBootfs * kBytesPorSetor;
    std::vector<std::byte> bs(kBytesPorSetor, std::byte{0});
    std::span<std::byte> s{bs};
    s[0] = std::byte{0xEB};
    s[1] = std::byte{0x58};
    s[2] = std::byte{0x90};
    const char* oem = "mkfs.fat";      // o que o mkdosfs grava; meramente informativo
    for (std::size_t i = 0; i < 8; ++i) s[3 + i] = static_cast<std::byte>(oem[i]);
    escreveLe<std::uint16_t>(s, 11, static_cast<std::uint16_t>(kBytesPorSetor));
    s[13] = std::byte{1};
    escreveLe<std::uint16_t>(s, 14, kSetoresReservadosFat);
    s[16] = std::byte{2};
    s[21] = std::byte{0xF8};
    escreveLe<std::uint16_t>(s, 24, std::uint16_t{63});
    escreveLe<std::uint16_t>(s, 26, std::uint16_t{255});
    // BPB_HiddSec: setores antes do volume. E o unico campo da FAT que sabe
    // onde a particao comeca no disco.
    escreveLe<std::uint32_t>(s, 28, static_cast<std::uint32_t>(r_.inicioDoBootfs));
    escreveLe<std::uint32_t>(s, 32, static_cast<std::uint32_t>(setores));
    escreveLe<std::uint32_t>(s, 36, setoresPorFat);
    escreveLe<std::uint32_t>(s, 44, 2u);                 // BPB_RootClus
    escreveLe<std::uint16_t>(s, 48, std::uint16_t{1});   // BPB_FSInfo
    escreveLe<std::uint16_t>(s, 50, std::uint16_t{6});   // BPB_BkBootSec
    s[64] = std::byte{0x80};
    s[66] = std::byte{0x29};
    escreveLe<std::uint32_t>(s, 67, p_.numeroDeSerieDoBootfs);
    const char* rotulo = "bootfs     ";
    for (std::size_t i = 0; i < 11; ++i) s[71 + i] = static_cast<std::byte>(rotulo[i]);
    const char* tipo = "FAT32   ";
    for (std::size_t i = 0; i < 8; ++i) s[82 + i] = static_cast<std::byte>(tipo[i]);
    escreveLe<std::uint16_t>(s, 510, std::uint16_t{0xAA55});
    escreverEm(base, bs);
    escreverEm(base + 6 * kBytesPorSetor, bs);

    std::vector<std::byte> fsi(kBytesPorSetor, std::byte{0});
    std::span<std::byte> f{fsi};
    escreveLe<std::uint32_t>(f, 0, 0x41615252u);
    escreveLe<std::uint32_t>(f, 484, 0x61417272u);
    escreveLe<std::uint32_t>(f, 488,
                             static_cast<std::uint32_t>(totalDeClusters + 2 - proximoCluster_));
    escreveLe<std::uint32_t>(f, 492, proximoCluster_);
    escreveLe<std::uint32_t>(f, 508, 0xAA550000u);
    escreverEm(base + 1 * kBytesPorSetor, fsi);
    escreverEm(base + 7 * kBytesPorSetor, fsi);

    std::vector<std::byte> tabela(static_cast<std::size_t>(setoresPorFat) * kBytesPorSetor,
                                  std::byte{0});
    for (std::size_t i = 0; i < fat_.size(); ++i) {
        escreveLe<std::uint32_t>(tabela, i * 4, fat_[i] & kFatMascara28Bits);
    }
    for (std::uint32_t copia = 0; copia < 2; ++copia) {
        escreverEm(base + (kSetoresReservadosFat + std::uint64_t{copia} * setoresPorFat) *
                              kBytesPorSetor,
                   tabela);
    }
    escreverEm(lbaDoCluster(2) * kBytesPorSetor, raiz);
}

// ---------------------------------------------------------------------------
// rootfs (so o superbloco ext4)
// ---------------------------------------------------------------------------

/// Com sparse_super, so os grupos 0, 1 e as potencias de 3, 5 e 7 guardam
/// copia do superbloco e da tabela de descritores.
bool grupoTemCopiaDoSuperbloco(std::uint64_t g) {
    if (g <= 1) return true;
    for (const std::uint64_t base : {3ull, 5ull, 7ull}) {
        std::uint64_t p = base;
        while (p < g) p *= base;
        if (p == g) return true;
    }
    return false;
}

void FabricaRpi::montarRootfs() {
    // Os numeros seguem as regras do mke2fs 1.47 (misc/mke2fs.c e
    // lib/ext2fs/mkjournal.c) para o caso do pi-gen: bloco de 4 KiB, i-node de
    // 256 bytes, um i-node a cada 4 KiB em volume menor que 512 MiB (tipo
    // "small" do mke2fs.conf) ou a cada 16 KiB acima, 5% reservado ao root.
    // Conferidos contra um mke2fs real de 16 MiB: mesmos inodes, blocos,
    // reservados e s_overhead_clusters (1284). Os contadores de LIVRES sao uma
    // estimativa: as estruturas que eles resumem nao foram gravadas.
    const std::uint64_t bytes = r_.setoresDoRootfs * kBytesPorSetor;
    const std::uint64_t blocos = bytes / kBlocoExt;
    const std::uint32_t blocosPorGrupo = 8 * kBlocoExt;
    const std::uint64_t grupos = (blocos + blocosPorGrupo - 1) / blocosPorGrupo;
    const std::uint64_t razao = bytes < 512ull * 1024 * 1024 ? 4096 : 16384;
    const std::uint64_t inodesPorBloco = kBlocoExt / 256;
    std::uint64_t inodesPorGrupo = (bytes / razao + grupos - 1) / grupos;
    inodesPorGrupo = arredondarParaCima(inodesPorGrupo, inodesPorBloco);
    inodesPorGrupo = std::min<std::uint64_t>(inodesPorGrupo, 8 * kBlocoExt);
    const std::uint64_t inodes = inodesPorGrupo * grupos;

    std::uint64_t blocosDoJournal = 0;
    if (blocos >= 2048) {
        blocosDoJournal = blocos < 32768 ? 1024 : blocos < 262144 ? 4096
                        : blocos < 524288 ? 8192 : 16384;
    }
    const std::uint64_t blocosDaGdt = (grupos * 32 + kBlocoExt - 1) / kBlocoExt;
    std::uint64_t comCopia = 0;
    for (std::uint64_t g = 0; g < grupos; ++g) {
        if (grupoTemCopiaDoSuperbloco(g)) ++comCopia;
    }
    const std::uint64_t sobrecarga = comCopia * (1 + blocosDaGdt) + grupos * 2 +
                                     inodes * 256 / kBlocoExt + blocosDoJournal;

    SuperblocoExt4 sb;
    sb.inodes = static_cast<std::uint32_t>(inodes);
    sb.blocos = blocos;
    sb.blocosReservados = blocos * 5 / 100;
    sb.blocosLivres = blocos > sobrecarga ? blocos - sobrecarga : 0;
    // Os i-nodes 1 a 10 sao reservados e o 11 e o lost+found.
    sb.inodesLivres = static_cast<std::uint32_t>(inodes - 11);
    sb.primeiroBlocoDeDados = 0;
    sb.logDoTamanhoDoBloco = 2;
    sb.logDoTamanhoDoCluster = 2;
    sb.blocosPorGrupo = blocosPorGrupo;
    sb.clustersPorGrupo = blocosPorGrupo;
    sb.inodesPorGrupo = static_cast<std::uint32_t>(inodesPorGrupo);
    sb.ultimaEscrita = p_.instanteDeCriacao;
    sb.maximoDeMontagens = -1;
    sb.magica = kMagicaExt;
    sb.estado = 1;
    sb.comportamentoEmErro = 1;
    sb.ultimaVerificacao = p_.instanteDeCriacao;
    sb.revisao = 1;
    sb.primeiroInodeLivre = 11;
    sb.tamanhoDoInode = 256;
    // As caracteristicas do mke2fs.conf para ext4, menos 64bit e huge_file,
    // que o pi-gen desliga (-O ^64bit,^huge_file).
    sb.compat = kExtCompatHasJournal | kExtCompatExtAttr | kExtCompatResizeInode |
                kExtCompatDirIndex;
    sb.incompat = kExtIncompatFiletype | kExtIncompatExtents | kExtIncompatFlexBg;
    sb.roCompat = kExtRoCompatSparseSuper | kExtRoCompatLargeFile | kExtRoCompatDirNlink |
                  kExtRoCompatExtraIsize | kExtRoCompatMetadataCsum;
    sb.uuid = p_.uuidDoRootfs;
    sb.rotulo = "rootfs";
    sb.inodeDoJournal = 8;
    // A semente de hash dos diretorios e aleatoria no mke2fs; aqui, derivada do
    // UUID para a imagem ser reprodutivel.
    for (std::size_t i = 0; i < 16; ++i) {
        sb.sementeDeHash[i] = static_cast<std::uint8_t>(p_.uuidDoRootfs[15 - i] ^ 0xA5u);
    }
    sb.versaoDeHashPadrao = 1;
    sb.opcoesPadraoDeMontagem = 0x0C;
    sb.criacao = p_.instanteDeCriacao;
    sb.extraIsizeMinimo = 32;
    sb.extraIsizeDesejado = 32;
    sb.sinalizadores = 1;
    sb.logDeGruposPorFlex = 4;
    sb.tipoDeChecksum = 1;
    sb.clustersDeSobrecarga = static_cast<std::uint32_t>(sobrecarga);

    const auto bytesDoSuperbloco = codificarSuperblocoExt4(sb);
    escreverEm(r_.inicioDoRootfs * kBytesPorSetor + kOffsetDoSuperblocoExt,
               bytesDoSuperbloco);
    sb.checksum = leLe<std::uint32_t>(bytesDoSuperbloco, kOffsetDoChecksumNoSuperbloco);
    r_.superbloco = sb;
}

void FabricaRpi::descrever() {
    auto linha = [this](const std::string& s) { r_.descricao.push_back(s); };
    char b[160];
    std::snprintf(b, sizeof b, "MBR no LBA 0: assinatura de disco 0x%08X, stub fa f4 eb fd",
                  r_.identificadorDoDisco);
    linha(b);
    std::snprintf(b, sizeof b,
                  "LBA 1..%llu: lacuna de alinhamento (%s) - nenhum dado, so alinhamento",
                  static_cast<unsigned long long>(r_.inicioDoBootfs - 1),
                  tamanhoLegivel(r_.inicioDoBootfs * kBytesPorSetor).c_str());
    linha(b);
    std::snprintf(b, sizeof b,
                  "particao 1: LBA %llu, %s, tipo 0x0C, FAT32 'bootfs', PARTUUID %s",
                  static_cast<unsigned long long>(r_.inicioDoBootfs),
                  tamanhoLegivel(r_.setoresDoBootfs * kBytesPorSetor).c_str(),
                  r_.partuuidDoBootfs.c_str());
    linha(b);
    for (const auto& a : r_.arquivos) {
        std::snprintf(b, sizeof b, "    %-20s %6zu bytes  clusters %u..%u%s", a.nome.c_str(),
                      a.conteudo.size(), a.primeiroCluster,
                      a.primeiroCluster + a.quantidadeDeClusters - 1,
                      a.ficticio ? "  (stub ficticio)" : "");
        linha(b);
    }
    std::snprintf(b, sizeof b,
                  "particao 2: LBA %llu, %s, tipo 0x83, ext4 'rootfs', PARTUUID %s",
                  static_cast<unsigned long long>(r_.inicioDoRootfs),
                  tamanhoLegivel(r_.setoresDoRootfs * kBytesPorSetor).c_str(),
                  r_.partuuidDoRootfs.c_str());
    linha(b);
    linha("    so o superbloco (byte 1024 da particao); o resto esta zerado");
}

}  // namespace

// ---------------------------------------------------------------------------
// Interface publica
// ---------------------------------------------------------------------------

const ArquivoDoBootfs* RelatoDaImagemRpi::porNome(const std::string& nome) const {
    for (const auto& a : arquivos) {
        if (a.nome == nome) return &a;
    }
    return nullptr;
}

std::string partuuidMbr(std::uint32_t identificadorDoDisco, int particao) {
    char s[24];
    std::snprintf(s, sizeof s, "%08x-%02x", identificadorDoDisco,
                  static_cast<unsigned>(particao));
    return s;
}

std::string partuuidDoCmdline(const std::string& cmdline) {
    const std::string chave = "root=PARTUUID=";
    std::size_t pos = 0;
    // A chave precisa estar no INICIO de um parametro: "xroot=PARTUUID=" nao
    // vale. O nucleo separa os parametros por espaco.
    while ((pos = cmdline.find(chave, pos)) != std::string::npos) {
        if (pos == 0 || cmdline[pos - 1] == ' ') {
            const auto inicio = pos + chave.size();
            const auto fim = cmdline.find_first_of(" \t\r\n", inicio);
            return cmdline.substr(inicio, fim == std::string::npos ? std::string::npos
                                                                   : fim - inicio);
        }
        pos += chave.size();
    }
    return {};
}

std::vector<std::byte> gerarImagemRpi(const ParametrosDaImagemRpi& parametros,
                                      RelatoDaImagemRpi* relato) {
    FabricaRpi f(parametros);
    f.construir();
    if (relato) *relato = f.relato();
    return f.entregar();
}

DispositivoPtr criarImagemRpiDeTeste(const ParametrosDaImagemRpi& parametros,
                                     RelatoDaImagemRpi* relato) {
    return dispositivoDeMemoria(gerarImagemRpi(parametros, relato),
                                "cartao SD do Raspberry Pi (memoria)", kBytesPorSetor, true);
}

}  // namespace disco
