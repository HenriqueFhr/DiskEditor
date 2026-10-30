// ---------------------------------------------------------------------------
// src/arquivos/fat32/fabrica.cpp  -  gerador de imagem FAT32 de teste
//
// Gera uma imagem FAT32 valida BYTE A BYTE: MBR, setor de boot, FSInfo, as duas
// copias da FAT, diretorio raiz, subdiretorios e arquivos. Nenhuma ferramenta
// externa: nem mkfs, nem format, nem a API do hospedeiro. Todas as estruturas
// saem da especificacao (Microsoft Extensible Firmware Initiative FAT32 File
// System Specification, fatgen103).
//
// Isso tem duas razoes, e as duas importam para o trabalho:
//
//  * ACADEMICA: quem sabe escrever a estrutura sabe le-la. O leitor e o
//    escritor foram escritos a partir da mesma especificacao, de forma
//    independente, e cada teste que passa e uma conferencia cruzada entre os
//    dois. Se o leitor interpretasse um campo errado, o teste acusaria.
//
//  * PRATICA: e a base de teste de TODO o projeto - particoes, cache,
//    escalonador, editor hexadecimal -, sem depender de privilegio de
//    administrador, de um pendrive espetado ou de uma imagem binaria
//    versionada no repositorio.
//
// O que a imagem contem, por construcao (ver `RelatoDaImagemFat32::descricao`):
//
//   \LEIAME.TXT         arquivo pequeno, cabe num cluster so
//   \RELATORI.TXT       FRAGMENTADO de proposito: a cadeia na FAT salta
//   \BINARIO.DAT        conteudo binario (0x00..0xFF), varios clusters contiguos
//   \Relatorio de Sistemas Operacionais.txt   NOME LONGO, varias entradas LFN
//   \SEGREDO.TXT        APAGADO: entrada marcada 0xE5 e cadeia liberada na FAT
//   \SUBPASTA\          subdiretorio
//   \SUBPASTA\ANINHADO.TXT
//   \SUBPASTA\NIVEL2\   subdiretorio de segundo nivel
//   \SUBPASTA\NIVEL2\FUNDO.TXT
// ---------------------------------------------------------------------------
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "disco/arquivos/fat32.hpp"
#include "disco/nucleo/bytes.hpp"

namespace disco {
namespace {

constexpr std::uint32_t kFatEoc = 0x0FFFFFFFu;

/// Conteudo dos arquivos de teste. Fixo, para que o teste possa conferir byte a
/// byte o que o leitor devolve.
const char* const kLeiame =
    "DISKEDITOR - Trabalho Final de Sistemas Operacionais\n"
    "Universidade Regional de Blumenau - FURB\n"
    "Turma CMP.185.0.1\n"
    "\n"
    "Este arquivo foi gravado diretamente nos clusters da particao FAT32,\n"
    "sem passar pelo sistema de arquivos do hospedeiro.\n";

const char* const kSegredo =
    "ARQUIVO CONFIDENCIAL - SERA APAGADO\n"
    "\n"
    "Apagar um arquivo em FAT32 sao duas operacoes, e nenhuma delas toca no\n"
    "conteudo: o primeiro byte da entrada de diretorio vira 0xE5 e as entradas\n"
    "da FAT voltam a zero. Os dados ficam onde estavam, e e essa lacuna que\n"
    "permite a recuperacao.\n";

const char* const kAninhado =
    "Arquivo em subdiretorio. Chegar aqui exige resolver o caminho um nivel\n"
    "por vez, lendo o diretorio de cada passo do disco.\n";

const char* const kFundo =
    "Segundo nivel de subdiretorio: prova que a resolucao de caminho e\n"
    "recursiva e que o '..' de um subdiretorio da raiz guarda cluster zero.\n";

const char* const kNomeLongo = "Relatorio de Sistemas Operacionais.txt";
const char* const kNomeCurtoDoLongo = "RELATO~1TXT";   // 11 bytes crus

std::vector<std::byte> bytesDe(const std::string& texto) {
    std::vector<std::byte> v(texto.size());
    for (std::size_t i = 0; i < texto.size(); ++i) {
        v[i] = static_cast<std::byte>(static_cast<unsigned char>(texto[i]));
    }
    return v;
}

/// Os 11 bytes crus de um nome 8.3, com enchimento de espacos. O ponto NAO e
/// gravado: ele e implicito entre o oitavo e o nono byte.
std::string nome11(const std::string& nome) {
    // "." e ".." nao tem extensao: o ponto deles NAO e o separador 8.3. Tratar
    // "..", pelo caminho normal, daria base "." e extensao vazia, e a entrada
    // de volta ao pai sairia errada.
    if (nome == "." || nome == "..") {
        std::string s = nome;
        s.resize(11, ' ');
        return s;
    }
    std::string base = nome;
    std::string ext;
    const auto ponto = nome.rfind('.');
    if (ponto != std::string::npos) {
        base = nome.substr(0, ponto);
        ext = nome.substr(ponto + 1);
    }
    base.resize(8, ' ');
    ext.resize(3, ' ');
    std::string s = base.substr(0, 8) + ext.substr(0, 3);
    for (char& c : s) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return s;
}

/// O mesmo nome 8.3 na forma que o leitor devolve: sem os espacos de
/// enchimento, com o ponto reposto, e com '?' no lugar do primeiro caractere
/// quando a entrada foi apagada - ele foi sobrescrito pela marca 0xE5 e nao
/// existe mais em lugar algum.
std::string legivel83(const std::string& nomeDe11, bool apagado) {
    std::string base = nomeDe11.substr(0, 8);
    std::string ext = nomeDe11.substr(8, 3);
    while (!base.empty() && base.back() == ' ') base.pop_back();
    while (!ext.empty() && ext.back() == ' ') ext.pop_back();
    if (apagado && !base.empty()) base[0] = '?';
    return ext.empty() ? base : base + "." + ext;
}

std::uint8_t somaDoNome11(const std::string& nomeDe11Bytes) {
    std::uint8_t soma = 0;
    for (std::size_t i = 0; i < 11; ++i) {
        const auto b = static_cast<std::uint8_t>(nomeDe11Bytes[i]);
        soma = static_cast<std::uint8_t>(((soma & 0x01u) != 0 ? 0x80u : 0x00u) +
                                         static_cast<std::uint8_t>(soma >> 1) + b);
    }
    return soma;
}

// ---------------------------------------------------------------------------
// O construtor da imagem
// ---------------------------------------------------------------------------

class Fabrica {
public:
    explicit Fabrica(const ParametrosDaImagemFat32& p) : p_(p) {
        if (p_.bytesPorSetor < 512 || (p_.bytesPorSetor & (p_.bytesPorSetor - 1)) != 0) {
            throw ErroDeEstrutura("bytesPorSetor deve ser potencia de dois >= 512");
        }
        if (p_.setoresPorCluster == 0 ||
            (p_.setoresPorCluster & (p_.setoresPorCluster - 1)) != 0 ||
            p_.setoresPorCluster > 128) {
            throw ErroDeEstrutura("setoresPorCluster deve ser potencia de dois <= 128");
        }
        if (p_.numeroDeFats == 0 || p_.numeroDeFats > 2) {
            throw ErroDeEstrutura("numeroDeFats deve ser 1 ou 2");
        }

        totalDeSetoresDoDisco_ = p_.tamanhoEmBytes / p_.bytesPorSetor;
        if (totalDeSetoresDoDisco_ <= p_.primeiroSetorDaParticao + p_.setoresReservados) {
            throw ErroDeEstrutura("imagem pequena demais para a particao pedida");
        }
        setoresDaParticao_ = totalDeSetoresDoDisco_ - p_.primeiroSetorDaParticao;

        setoresPorFat_ = calcularSetoresPorFat();
        primeiroSetorDeDados_ =
            static_cast<std::uint32_t>(p_.setoresReservados) +
            static_cast<std::uint32_t>(p_.numeroDeFats) * setoresPorFat_;
        totalDeClusters_ =
            (setoresDaParticao_ - primeiroSetorDeDados_) / p_.setoresPorCluster;

        // A CONTAGEM DE CLUSTERS e o que define o tipo. Uma imagem com 65524
        // clusters ou menos seria FAT16 pela especificacao, por mais que o
        // BS_FilSysType dissesse "FAT32" - e o leitor, corretamente, recusaria.
        if (totalDeClusters_ <= kMaxClustersFat16) {
            throw ErroDeEstrutura(
                "a imagem pedida da apenas " + std::to_string(totalDeClusters_) +
                " clusters, e pela contagem de clusters isso e FAT16 (limite " +
                std::to_string(kMaxClustersFat16) +
                "): aumente o tamanho ou reduza setoresPorCluster");
        }

        disco_.assign(static_cast<std::size_t>(totalDeSetoresDoDisco_ *
                                               p_.bytesPorSetor),
                      std::byte{0});
        fat_.assign(static_cast<std::size_t>(totalDeClusters_ + 2), 0u);
        bytesPorCluster_ =
            static_cast<std::uint32_t>(p_.bytesPorSetor) * p_.setoresPorCluster;
    }

    void construir(RelatoDaImagemFat32* relato);

    /// Entrega os bytes prontos. Movido: a imagem tem o tamanho do disco e
    /// copia-la seria desperdicio puro.
    [[nodiscard]] std::vector<std::byte> entregar() { return std::move(disco_); }

private:
    // -- geometria ---------------------------------------------------------

    /// Quantos setores UMA copia da FAT precisa. E um problema circular - a FAT
    /// mapeia os clusters de dados, mas ela mesma consome espaco que deixa de
    /// ser dado -, resolvido por aproximacao sucessiva, que e exatamente o que
    /// a especificacao sugere.
    [[nodiscard]] std::uint32_t calcularSetoresPorFat() const {
        std::uint32_t setoresFat = 1;
        for (int voltas = 0; voltas < 64; ++voltas) {
            const std::uint64_t antes =
                static_cast<std::uint64_t>(p_.setoresReservados) +
                static_cast<std::uint64_t>(p_.numeroDeFats) * setoresFat;
            if (setoresDaParticao_ <= antes) {
                throw ErroDeEstrutura("particao pequena demais para conter a FAT");
            }
            const std::uint64_t clusters =
                (setoresDaParticao_ - antes) / p_.setoresPorCluster;
            // 4 bytes por entrada, mais as duas entradas reservadas (0 e 1).
            const std::uint64_t necessarios =
                ((clusters + 2) * 4 + p_.bytesPorSetor - 1) / p_.bytesPorSetor;
            if (necessarios <= setoresFat) return setoresFat;
            setoresFat = static_cast<std::uint32_t>(necessarios);
        }
        throw ErroDeEstrutura("o calculo do tamanho da FAT nao convergiu");
    }

    [[nodiscard]] Lba lbaDoCluster(Cluster c) const {
        return p_.primeiroSetorDaParticao + primeiroSetorDeDados_ +
               (c - kPrimeiroClusterDeDados) * p_.setoresPorCluster;
    }

    [[nodiscard]] std::span<std::byte> setor(Lba lba) {
        return {disco_.data() + static_cast<std::size_t>(lba * p_.bytesPorSetor),
                p_.bytesPorSetor};
    }

    void escreverEm(std::uint64_t offsetEmBytes, std::span<const std::byte> dados) {
        std::copy(dados.begin(), dados.end(),
                  disco_.begin() + static_cast<std::ptrdiff_t>(offsetEmBytes));
    }

    // -- alocacao ----------------------------------------------------------

    /// Aloca uma cadeia de `quantos` clusters. `pular` deixa buracos LIVRES
    /// entre eles de proposito: e assim que se fabrica um arquivo FRAGMENTADO,
    /// que e o unico jeito de provar que o leitor percorre a lista encadeada em
    /// vez de supor contiguidade.
    std::vector<Cluster> alocarCadeia(std::uint64_t quantos, std::uint64_t pular = 0) {
        std::vector<Cluster> clusters;
        Cluster c = proximoLivre_;
        while (clusters.size() < quantos) {
            if (c >= fat_.size()) {
                throw ErroDeEstrutura("a imagem de teste ficou sem clusters livres");
            }
            if (fat_[static_cast<std::size_t>(c)] == 0) {
                clusters.push_back(c);
                c += 1 + pular;
            } else {
                ++c;
            }
        }
        for (std::size_t i = 0; i + 1 < clusters.size(); ++i) {
            fat_[static_cast<std::size_t>(clusters[i])] =
                static_cast<std::uint32_t>(clusters[i + 1]);
        }
        // O fim da cadeia e um valor >= 0x0FFFFFF8. Grava-se 0x0FFFFFFF, mas o
        // leitor nao pode compara-lo por igualdade: formatadores diferentes
        // gravam valores diferentes nessa faixa, e todos valem.
        fat_[static_cast<std::size_t>(clusters.back())] = kFatEoc;
        proximoLivre_ = std::max(proximoLivre_, clusters.back() + 1);
        return clusters;
    }

    void gravarConteudo(const std::vector<Cluster>& clusters,
                        std::span<const std::byte> conteudo) {
        for (std::size_t i = 0; i < clusters.size(); ++i) {
            const auto de = i * bytesPorCluster_;
            if (de >= conteudo.size()) break;
            const auto quanto = std::min(static_cast<std::size_t>(bytesPorCluster_),
                                         conteudo.size() - de);
            escreverEm(lbaDoCluster(clusters[i]) * p_.bytesPorSetor,
                       conteudo.subspan(de, quanto));
        }
    }

    // -- entradas de diretorio ---------------------------------------------

    /// Uma entrada curta de 32 bytes, com os nomes oficiais dos campos.
    void entradaCurta(std::vector<std::byte>& destino, const std::string& nomeDe11,
                      std::uint8_t atributos, Cluster primeiroCluster,
                      std::uint32_t tamanho, bool apagada) {
        const auto base = destino.size();
        destino.resize(base + kTamanhoDaEntrada, std::byte{0});
        std::span<std::byte> e{destino.data() + base, kTamanhoDaEntrada};
        for (std::size_t i = 0; i < 11; ++i) {
            e[i] = static_cast<std::byte>(static_cast<unsigned char>(nomeDe11[i]));
        }
        // A MARCA DE APAGADO: um unico byte. E so isso que separa um arquivo
        // existente de um arquivo excluido.
        if (apagada) e[0] = static_cast<std::byte>(kMarcaDeApagado);
        e[11] = static_cast<std::byte>(atributos);
        e[12] = std::byte{0};                          // DIR_NTRes
        e[13] = std::byte{0};                          // DIR_CrtTimeTenth
        escreveLe<std::uint16_t>(e, 14, p_.horaFat);   // DIR_CrtTime
        escreveLe<std::uint16_t>(e, 16, p_.dataFat);   // DIR_CrtDate
        escreveLe<std::uint16_t>(e, 18, p_.dataFat);   // DIR_LstAccDate
        // O numero do cluster vai QUEBRADO em duas metades de 16 bits: o campo
        // de baixo e o que a FAT16 ja tinha, e o de cima foi acrescentado no
        // espaco que a FAT16 usava para outra coisa.
        escreveLe<std::uint16_t>(
            e, 20, static_cast<std::uint16_t>((primeiroCluster >> 16) & 0xFFFFu));
        escreveLe<std::uint16_t>(e, 22, p_.horaFat);   // DIR_WrtTime
        escreveLe<std::uint16_t>(e, 24, p_.dataFat);   // DIR_WrtDate
        escreveLe<std::uint16_t>(
            e, 26, static_cast<std::uint16_t>(primeiroCluster & 0xFFFFu));
        escreveLe<std::uint32_t>(e, 28, tamanho);      // DIR_FileSize
    }

    /// As entradas de NOME LONGO que precedem a entrada curta. Saem em ORDEM
    /// INVERSA (a ultima parte do nome primeiro, marcada com 0x40), e cada uma
    /// carrega a soma de verificacao do nome 8.3 - o unico vinculo entre elas e
    /// a entrada do arquivo.
    void entradasLfn(std::vector<std::byte>& destino, const std::string& nomeLongo,
                     std::uint8_t soma) {
        // O nome e gravado em UTF-16; os de teste sao ASCII, e a conversao e
        // um byte zero a cada caractere.
        std::vector<std::uint16_t> unidades;
        unidades.reserve(nomeLongo.size());
        for (const char c : nomeLongo) {
            unidades.push_back(static_cast<std::uint16_t>(
                static_cast<unsigned char>(c)));
        }
        const std::size_t partes =
            (unidades.size() + kCaracteresPorEntradaLfn - 1) / kCaracteresPorEntradaLfn;

        for (std::size_t n = partes; n > 0; --n) {
            const auto base = destino.size();
            destino.resize(base + kTamanhoDaEntrada, std::byte{0});
            std::span<std::byte> e{destino.data() + base, kTamanhoDaEntrada};
            auto ordem = static_cast<std::uint8_t>(n);
            if (n == partes) ordem = static_cast<std::uint8_t>(ordem | kLfnUltimaEntrada);
            e[0] = static_cast<std::byte>(ordem);
            e[11] = static_cast<std::byte>(kAtrNomeLongo);
            e[12] = std::byte{0};
            e[13] = static_cast<std::byte>(soma);
            escreveLe<std::uint16_t>(e, 26, std::uint16_t{0});   // sempre zero

            const std::size_t faixas[3][2] = {{1, 5}, {14, 6}, {28, 2}};
            std::size_t indice = (n - 1) * kCaracteresPorEntradaLfn;
            bool terminou = false;
            for (const auto& faixa : faixas) {
                for (std::size_t i = 0; i < faixa[1]; ++i) {
                    std::uint16_t u = 0xFFFFu;   // enchimento depois do fim
                    if (indice < unidades.size()) {
                        u = unidades[indice];
                    } else if (!terminou) {
                        u = 0x0000u;             // terminador, uma unica vez
                        terminou = true;
                    }
                    escreveLe<std::uint16_t>(e, faixa[0] + i * 2, u);
                    ++indice;
                }
            }
        }
    }

    // -- estruturas do volume ----------------------------------------------

    void montarMbr();
    void montarSetorDeBoot();
    void montarFsInfo();
    void montarFats();

    // -- orquestracao -------------------------------------------------------

    void gravarArquivo(std::vector<std::byte>& diretorio,
                                   const std::string& caminho,
                                   const std::string& nomeLongo,
                                   const std::string& nomeDe11,
                                   std::span<const std::byte> conteudo,
                                   bool fragmentar, bool apagado);

    ParametrosDaImagemFat32 p_;
    std::vector<std::byte> disco_;
    std::vector<std::uint32_t> fat_;
    std::uint64_t totalDeSetoresDoDisco_{0};
    std::uint64_t setoresDaParticao_{0};
    std::uint32_t setoresPorFat_{0};
    std::uint32_t primeiroSetorDeDados_{0};
    std::uint64_t totalDeClusters_{0};
    std::uint32_t bytesPorCluster_{0};
    Cluster proximoLivre_{kPrimeiroClusterDeDados + 1};   // 2 e a raiz
    std::vector<ArquivoDaImagem> arquivos_;
    Cluster clusterLivreConhecido_{0};
    std::uint32_t clustersLivresNoFsInfo_{0};
};

void Fabrica::montarMbr() {
    // O MBR nao e FAT: e a tabela de particoes. Entra na imagem para que o
    // modulo de particoes tenha o que ler, e para que o teste tenha de passar
    // por `recortarVolume` - ou seja, para que o volume realmente comece num
    // LBA diferente de zero, como num disco de verdade.
    auto s = setor(0);
    s[0] = std::byte{0xEB};
    s[1] = std::byte{0xFE};          // JMP $ : nao e bootavel de proposito
    const char* aviso = "DiskEditor FURB - imagem de teste - nao bootavel";
    for (std::size_t i = 0; aviso[i] != '\0'; ++i) {
        s[4 + i] = static_cast<std::byte>(static_cast<unsigned char>(aviso[i]));
    }
    // Tabela de particoes: 4 entradas de 16 bytes no offset 446. As entradas
    // NAO sao alinhadas em 4 bytes, e por isso os campos de LBA tem de ser
    // lidos byte a byte.
    const std::size_t e = 446;
    s[e + 0] = std::byte{0x80};                        // particao ativa
    s[e + 1] = std::byte{0x20};                        // CHS inicial (legado)
    s[e + 2] = std::byte{0x21};
    s[e + 3] = std::byte{0x00};
    s[e + 4] = std::byte{0x0C};                        // tipo: FAT32 com LBA
    s[e + 5] = std::byte{0xFE};                        // CHS final (saturado)
    s[e + 6] = std::byte{0xFF};
    s[e + 7] = std::byte{0xFF};
    escreveLe<std::uint32_t>(s, e + 8,
                             static_cast<std::uint32_t>(p_.primeiroSetorDaParticao));
    escreveLe<std::uint32_t>(s, e + 12, static_cast<std::uint32_t>(setoresDaParticao_));
    escreveLe<std::uint16_t>(s, 510, std::uint16_t{0xAA55});
}

void Fabrica::montarSetorDeBoot() {
    std::vector<std::byte> bs(p_.bytesPorSetor, std::byte{0});
    std::span<std::byte> s{bs};
    s[0] = std::byte{0xEB};          // BS_jmpBoot: salto curto
    s[1] = std::byte{0x58};
    s[2] = std::byte{0x90};          // NOP
    const char* oem = "MSDOS5.0";    // BS_OEMName: meramente informativo
    for (std::size_t i = 0; i < 8; ++i) {
        s[3 + i] = static_cast<std::byte>(static_cast<unsigned char>(oem[i]));
    }
    escreveLe<std::uint16_t>(s, 11, static_cast<std::uint16_t>(p_.bytesPorSetor));
    s[13] = static_cast<std::byte>(p_.setoresPorCluster);
    escreveLe<std::uint16_t>(s, 14, p_.setoresReservados);
    s[16] = static_cast<std::byte>(p_.numeroDeFats);
    escreveLe<std::uint16_t>(s, 17, std::uint16_t{0});   // BPB_RootEntCnt: 0 na FAT32
    escreveLe<std::uint16_t>(s, 19, std::uint16_t{0});   // BPB_TotSec16:   0 na FAT32
    s[21] = std::byte{0xF8};                             // BPB_Media: disco fixo
    escreveLe<std::uint16_t>(s, 22, std::uint16_t{0});   // BPB_FATSz16:    0 na FAT32
    escreveLe<std::uint16_t>(s, 24, std::uint16_t{63});  // BPB_SecPerTrk (legado)
    escreveLe<std::uint16_t>(s, 26, std::uint16_t{255}); // BPB_NumHeads  (legado)
    escreveLe<std::uint32_t>(s, 28,
                             static_cast<std::uint32_t>(p_.primeiroSetorDaParticao));
    escreveLe<std::uint32_t>(s, 32, static_cast<std::uint32_t>(setoresDaParticao_));

    escreveLe<std::uint32_t>(s, 36, setoresPorFat_);
    escreveLe<std::uint16_t>(s, 40, std::uint16_t{0});   // BPB_ExtFlags: espelhadas
    escreveLe<std::uint16_t>(s, 42, std::uint16_t{0});   // BPB_FSVer
    escreveLe<std::uint32_t>(s, 44,
                             static_cast<std::uint32_t>(kPrimeiroClusterDeDados));
    escreveLe<std::uint16_t>(s, 48, std::uint16_t{1});   // BPB_FSInfo: setor 1
    escreveLe<std::uint16_t>(s, 50, std::uint16_t{6});   // BPB_BkBootSec: setor 6
    s[64] = std::byte{0x80};                             // BS_DrvNum
    s[66] = std::byte{0x29};                             // BS_BootSig estendida
    escreveLe<std::uint32_t>(s, 67, p_.numeroDeSerie);
    std::string rotulo = p_.rotulo;
    rotulo.resize(11, ' ');
    for (std::size_t i = 0; i < 11; ++i) {
        s[71 + i] = static_cast<std::byte>(static_cast<unsigned char>(rotulo[i]));
    }
    // BS_FilSysType. Gravado porque todo formatador grava, e NAO consultado
    // pelo leitor: o tipo vem da contagem de clusters.
    const char* tipo = "FAT32   ";
    for (std::size_t i = 0; i < 8; ++i) {
        s[82 + i] = static_cast<std::byte>(static_cast<unsigned char>(tipo[i]));
    }
    escreveLe<std::uint16_t>(s, 510, std::uint16_t{0xAA55});

    escreverEm(p_.primeiroSetorDaParticao * p_.bytesPorSetor, bs);
    // A COPIA DE SEGURANCA do setor de boot, no setor 6 do volume. E a mesma
    // ideia de redundancia que justifica FAT1 e FAT2: a estrutura que descreve
    // tudo nao pode depender de um unico setor.
    escreverEm((p_.primeiroSetorDaParticao + 6) * p_.bytesPorSetor, bs);
}

void Fabrica::montarFsInfo() {
    std::vector<std::byte> fsi(p_.bytesPorSetor, std::byte{0});
    std::span<std::byte> s{fsi};
    escreveLe<std::uint32_t>(s, 0, 0x41615252u);        // FSI_LeadSig  "RRaA"
    escreveLe<std::uint32_t>(s, 484, 0x61417272u);      // FSI_StrucSig "rrAa"
    std::uint32_t livres = 0;
    for (std::size_t c = kPrimeiroClusterDeDados; c < fat_.size(); ++c) {
        if (fat_[c] == 0) ++livres;
    }
    escreveLe<std::uint32_t>(s, 488, livres);           // FSI_Free_Count
    escreveLe<std::uint32_t>(s, 492,
                             static_cast<std::uint32_t>(proximoLivre_));  // FSI_Nxt_Free
    escreveLe<std::uint32_t>(s, 508, 0xAA550000u);      // FSI_TrailSig
    clustersLivresNoFsInfo_ = livres;

    escreverEm((p_.primeiroSetorDaParticao + 1) * p_.bytesPorSetor, fsi);
    escreverEm((p_.primeiroSetorDaParticao + 7) * p_.bytesPorSetor, fsi);
}

void Fabrica::montarFats() {
    // Entrada 0: o descritor de midia do BPB nos 8 bits baixos, o resto em 1.
    // Entrada 1: marcador reservado. Elas existem porque os clusters 0 e 1 nao
    // enderecam area de dados - e dai vem o "-2" da conversao cluster -> LBA.
    fat_[0] = 0x0FFFFFF8u;
    fat_[1] = kFatEoc;

    std::vector<std::byte> buf(
        static_cast<std::size_t>(setoresPorFat_) * p_.bytesPorSetor, std::byte{0});
    for (std::size_t i = 0; i < fat_.size(); ++i) {
        if (i * 4 + 4 > buf.size()) break;
        // Grava apenas os 28 bits uteis: os 4 bits altos sao reservados.
        escreveLe<std::uint32_t>(buf, i * 4, fat_[i] & kFatMascara28Bits);
    }
    for (std::uint32_t n = 0; n < p_.numeroDeFats; ++n) {
        const Lba lba = p_.primeiroSetorDaParticao + p_.setoresReservados +
                        static_cast<Lba>(n) * setoresPorFat_;
        escreverEm(lba * p_.bytesPorSetor, buf);
    }
}

void Fabrica::gravarArquivo(std::vector<std::byte>& diretorio,
                            const std::string& caminho,
                            const std::string& nomeLongo,
                            const std::string& nomeDe11,
                            std::span<const std::byte> conteudo, bool fragmentar,
                            bool apagado) {
    const std::uint64_t quantos =
        std::max<std::uint64_t>(1, (conteudo.size() + bytesPorCluster_ - 1) /
                                       bytesPorCluster_);
    auto clusters = alocarCadeia(quantos, fragmentar ? 2 : 0);
    gravarConteudo(clusters, conteudo);

    if (!nomeLongo.empty()) {
        entradasLfn(diretorio, nomeLongo, somaDoNome11(nomeDe11));
    }
    entradaCurta(diretorio, nomeDe11, kAtrArquivo, clusters.front(),
                 static_cast<std::uint32_t>(conteudo.size()), apagado);

    ArquivoDaImagem a;
    a.caminho = caminho;
    a.nome = nomeLongo.empty() ? "" : nomeLongo;
    a.nomeCurto = legivel83(nomeDe11, apagado);
    a.atributos = kAtrArquivo;
    a.apagado = apagado;
    a.fragmentado = fragmentar && clusters.size() > 1;
    a.tamanho = conteudo.size();
    a.clusters = clusters;
    a.conteudo.assign(conteudo.begin(), conteudo.end());

    if (apagado) {
        // A exclusao LIBERA a cadeia: as entradas da FAT voltam a zero e os
        // clusters entram de volta no pool de livres. Os DADOS continuam no
        // disco - nada os apaga.
        for (const Cluster c : clusters) fat_[static_cast<std::size_t>(c)] = 0;
    }
    arquivos_.push_back(std::move(a));
}

void Fabrica::construir(RelatoDaImagemFat32* relato) {
    // -- raiz: a entrada de rotulo vem primeiro, como todo formatador grava --
    std::vector<std::byte> raiz;
    std::string rotulo11 = p_.rotulo;
    rotulo11.resize(11, ' ');
    entradaCurta(raiz, rotulo11, kAtrRotuloDeVolume, 0, 0, false);
    fat_[kPrimeiroClusterDeDados] = kFatEoc;    // a raiz ocupa o cluster 2

    // -- arquivos da raiz --------------------------------------------------
    const auto leiame = bytesDe(kLeiame);
    gravarArquivo(raiz, "\\LEIAME.TXT", "", nome11("LEIAME.TXT"), leiame, false, false);

    // Texto longo o bastante para ocupar varios clusters, e alocado com buracos
    // para ficar FRAGMENTADO.
    std::string relatorio;
    for (int i = 1; i <= 120; ++i) {
        char linha[80];
        std::snprintf(linha, sizeof linha,
                      "Linha %03d: cadeia de clusters percorrida pela FAT.\n", i);
        relatorio += linha;
    }
    const auto relatorioBytes = bytesDe(relatorio);
    gravarArquivo(raiz, "\\RELATORI.TXT", "", nome11("RELATORI.TXT"), relatorioBytes,
                  true, false);

    // Conteudo binario, para o editor hexadecimal ter o que mostrar.
    std::vector<std::byte> binario;
    binario.reserve(256 * 8);
    for (int volta = 0; volta < 8; ++volta) {
        for (int i = 0; i < 256; ++i) binario.push_back(static_cast<std::byte>(i));
    }
    gravarArquivo(raiz, "\\BINARIO.DAT", "", nome11("BINARIO.DAT"), binario, false,
                  false);

    // NOME LONGO: 37 caracteres, logo 3 entradas LFN de 13 caracteres cada.
    std::string textoLongo =
        "Arquivo com NOME LONGO (VFAT). O nome nao esta na entrada do arquivo:\n"
        "vem nas entradas de atributo 0x0F que a precedem, em UTF-16 e em ordem\n"
        "inversa, amarradas a ela pela soma de verificacao do nome 8.3.\n";
    const auto longoBytes = bytesDe(textoLongo);
    gravarArquivo(raiz, std::string("\\") + kNomeLongo, kNomeLongo,
                  kNomeCurtoDoLongo, longoBytes, false, false);

    // -- subdiretorios -----------------------------------------------------
    // Os clusters dos diretorios sao alocados antes de montar o conteudo: a
    // entrada do pai precisa do numero do cluster do filho.
    const auto clusterSub = alocarCadeia(1).front();
    const auto clusterNivel2 = alocarCadeia(1).front();

    std::vector<std::byte> nivel2;
    // Todo subdiretorio comeca com "." e "..": o primeiro aponta para ele
    // mesmo, o segundo para o pai. Sao os unicos ponteiros de volta que a FAT
    // tem - nao existe caminho completo gravado em lugar algum.
    entradaCurta(nivel2, nome11("."), kAtrDiretorio, clusterNivel2, 0, false);
    entradaCurta(nivel2, nome11(".."), kAtrDiretorio, clusterSub, 0, false);
    const auto fundo = bytesDe(kFundo);
    gravarArquivo(nivel2, "\\SUBPASTA\\NIVEL2\\FUNDO.TXT", "", nome11("FUNDO.TXT"),
                  fundo, false, false);

    std::vector<std::byte> sub;
    entradaCurta(sub, nome11("."), kAtrDiretorio, clusterSub, 0, false);
    // O ".." de um subdiretorio da RAIZ guarda cluster ZERO, nao o numero do
    // cluster da raiz. E uma excentricidade da especificacao, e quem seguir o
    // campo cru vai parar num cluster que nao existe.
    entradaCurta(sub, nome11(".."), kAtrDiretorio, 0, 0, false);
    const auto aninhado = bytesDe(kAninhado);
    gravarArquivo(sub, "\\SUBPASTA\\ANINHADO.TXT", "", nome11("ANINHADO.TXT"),
                  aninhado, false, false);
    entradaCurta(sub, nome11("NIVEL2"), kAtrDiretorio, clusterNivel2, 0, false);

    gravarConteudo({clusterNivel2}, nivel2);
    gravarConteudo({clusterSub}, sub);
    {
        ArquivoDaImagem d;
        d.caminho = "\\SUBPASTA";
        d.nomeCurto = "SUBPASTA";
        d.atributos = kAtrDiretorio;
        d.ehDiretorio = true;
        d.clusters = {clusterSub};
        arquivos_.push_back(d);
        d.caminho = "\\SUBPASTA\\NIVEL2";
        d.nomeCurto = "NIVEL2";
        d.clusters = {clusterNivel2};
        arquivos_.push_back(d);
    }
    entradaCurta(raiz, nome11("SUBPASTA"), kAtrDiretorio, clusterSub, 0, false);

    // -- o arquivo APAGADO, por ultimo -------------------------------------
    // Fica no fim de proposito: a entrada dele e a ultima da raiz, e por isso
    // nao esconde nenhuma entrada valida atras do 0x00 de fim de diretorio.
    const auto segredo = bytesDe(kSegredo);
    gravarArquivo(raiz, "\\SEGREDO.TXT", "", nome11("SEGREDO.TXT"), segredo, false,
                  true);

    // -- o diretorio raiz, ja montado, vai para os clusters ----------------
    std::vector<Cluster> clustersDaRaiz{kPrimeiroClusterDeDados};
    while (clustersDaRaiz.size() * bytesPorCluster_ < raiz.size()) {
        // A raiz da FAT32 e um arquivo comum e CRESCE como um: ganha um cluster
        // novo, encadeado na FAT. E a diferenca em relacao a FAT16, cuja raiz
        // tinha tamanho fixo decidido na formatacao.
        const auto extra = alocarCadeia(1).front();
        fat_[static_cast<std::size_t>(clustersDaRaiz.back())] =
            static_cast<std::uint32_t>(extra);
        fat_[static_cast<std::size_t>(extra)] = kFatEoc;
        clustersDaRaiz.push_back(extra);
    }
    gravarConteudo(clustersDaRaiz, raiz);

    // Um cluster garantidamente LIVRE, para o teste de `donoDoCluster` e de
    // `clusterLivre`.
    clusterLivreConhecido_ = proximoLivre_ + 1;
    while (clusterLivreConhecido_ + 1 < fat_.size() &&
           fat_[static_cast<std::size_t>(clusterLivreConhecido_)] != 0) {
        ++clusterLivreConhecido_;
    }

    // -- estruturas do volume, por ultimo (dependem da FAT pronta) ---------
    if (p_.comMbr) montarMbr();
    montarSetorDeBoot();
    montarFats();
    montarFsInfo();

    if (relato == nullptr) return;

    RelatoDaImagemFat32& r = *relato;
    r.bytesPorSetor = p_.bytesPorSetor;
    r.setoresPorCluster = p_.setoresPorCluster;
    r.totalDeSetoresDoDisco = totalDeSetoresDoDisco_;
    r.primeiroSetorDaParticao = p_.primeiroSetorDaParticao;
    r.setoresDaParticao = setoresDaParticao_;
    r.setoresReservados = p_.setoresReservados;
    r.numeroDeFats = p_.numeroDeFats;
    r.setoresPorFat = setoresPorFat_;
    r.primeiroSetorDeDadosRelativo = primeiroSetorDeDados_;
    r.totalDeClusters = totalDeClusters_;
    r.clusterDaRaiz = kPrimeiroClusterDeDados;
    r.setorDoFsInfo = 1;
    r.setorDeBootDeReserva = 6;
    r.rotulo = p_.rotulo;
    r.numeroDeSerie = p_.numeroDeSerie;
    r.dataFat = p_.dataFat;
    r.horaFat = p_.horaFat;
    r.dataHoraDasEntradas = dataHoraFat(p_.dataFat, p_.horaFat);
    r.clustersLivresNoFsInfo = clustersLivresNoFsInfo_;
    r.proximoClusterLivreNoFsInfo = static_cast<std::uint32_t>(proximoLivre_);
    r.arquivos = arquivos_;
    r.clusterLivreConhecido = clusterLivreConhecido_;

    auto linha = [&r](const std::string& texto) { r.descricao.push_back(texto); };
    linha("imagem de " + tamanhoLegivel(p_.tamanhoEmBytes) + ", setor de " +
          std::to_string(p_.bytesPorSetor) + " bytes");
    linha("particao FAT32 no LBA " + std::to_string(p_.primeiroSetorDaParticao) +
          ", " + std::to_string(setoresDaParticao_) + " setores" +
          (p_.comMbr ? ", declarada no MBR como tipo 0x0C" : ", sem MBR"));
    linha("cluster de " + tamanhoLegivel(bytesPorCluster_) + " (" +
          std::to_string(p_.setoresPorCluster) + " setor(es)), " +
          std::to_string(totalDeClusters_) +
          " clusters de dados - acima de " + std::to_string(kMaxClustersFat16) +
          ", logo FAT32 pela contagem de clusters");
    linha(std::to_string(p_.numeroDeFats) + " copia(s) da FAT de " +
          std::to_string(setoresPorFat_) + " setores cada; FSInfo no setor 1 e " +
          "copia do setor de boot no setor 6");
    for (const auto& a : arquivos_) {
        std::string texto = a.caminho;
        if (a.ehDiretorio) {
            texto += "  (diretorio, cluster " + std::to_string(a.clusters.front()) + ")";
        } else {
            texto += "  " + std::to_string(a.tamanho) + " bytes, " +
                     std::to_string(a.clusters.size()) + " cluster(s) a partir de " +
                     std::to_string(a.clusters.front());
            if (a.fragmentado) texto += ", FRAGMENTADO de proposito";
            if (a.apagado) texto += ", APAGADO (0xE5 na entrada, cadeia liberada)";
            if (!a.nome.empty()) texto += ", NOME LONGO em entradas 0x0F";
        }
        linha(texto);
    }
    linha("cluster livre conhecido para teste: " +
          std::to_string(clusterLivreConhecido_));
}

// ---------------------------------------------------------------------------
// Dispositivo sobre um vetor de bytes
// ---------------------------------------------------------------------------

class DispositivoDeMemoria final : public Dispositivo {
public:
    DispositivoDeMemoria(std::vector<std::byte> bytes, std::string descricao,
                         std::size_t bytesPorSetor, bool permitirEscrita)
        : bytes_(std::move(bytes)) {
        info_.descricao = std::move(descricao);
        info_.caminho = "(memoria)";
        info_.bytesPorSetorLogico = bytesPorSetor;
        info_.bytesPorSetorFisico = bytesPorSetor;
        info_.totalDeSetores = bytes_.size() / bytesPorSetor;
        info_.removivel = false;
        info_.somenteLeitura = !permitirEscrita;
        if (info_.totalDeSetores == 0) {
            throw ErroDeDispositivo("dispositivo de memoria com menos de um setor");
        }
    }

    [[nodiscard]] const InfoDispositivo& info() const override { return info_; }

    void lerSetores(Lba inicio, std::size_t quantidade, std::span<std::byte> destino,
                    Prioridade) override {
        exigeSetoresValidos(inicio, quantidade);
        exigeBufferDeSetores(destino.size(), quantidade);
        // A trava existe pelo mesmo motivo que no dispositivo de arquivo: o
        // vetor e compartilhado por todas as tarefas.
        std::lock_guard<std::mutex> trava(mutex_);
        const auto de = static_cast<std::size_t>(inicio * info_.bytesPorSetorLogico);
        std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(de), destino.size(),
                    destino.begin());
    }

    void escreverSetores(Lba inicio, std::size_t quantidade,
                         std::span<const std::byte> origem, Prioridade) override {
        exigePermissaoDeEscrita();
        exigeSetoresValidos(inicio, quantidade);
        exigeBufferDeSetores(origem.size(), quantidade);
        std::lock_guard<std::mutex> trava(mutex_);
        const auto de = static_cast<std::size_t>(inicio * info_.bytesPorSetorLogico);
        std::copy(origem.begin(), origem.end(),
                  bytes_.begin() + static_cast<std::ptrdiff_t>(de));
    }

private:
    InfoDispositivo info_{};
    std::vector<std::byte> bytes_;
    std::mutex mutex_;
};

}  // namespace

const ArquivoDaImagem* RelatoDaImagemFat32::porCaminho(
    const std::string& caminho) const {
    for (const auto& a : arquivos) {
        if (a.caminho == caminho) return &a;
    }
    return nullptr;
}

std::vector<std::byte> gerarImagemFat32(const ParametrosDaImagemFat32& parametros,
                                        RelatoDaImagemFat32* relato) {
    Fabrica fabrica(parametros);
    fabrica.construir(relato);
    return fabrica.entregar();
}

void gravarImagemFat32(Dispositivo& destino, const ParametrosDaImagemFat32& parametros,
                       RelatoDaImagemFat32* relato) {
    const auto bytes = gerarImagemFat32(parametros, relato);
    const auto bps = destino.bytesPorSetor();
    if (bytes.size() % bps != 0) {
        throw ErroDeEstrutura("a imagem gerada nao e multiplo do setor do destino");
    }
    const std::uint64_t setores = bytes.size() / bps;
    if (setores > destino.totalDeSetores()) {
        throw ErroDeDispositivo("o destino tem " +
                                std::to_string(destino.totalDeSetores()) +
                                " setores, e a imagem precisa de " +
                                std::to_string(setores));
    }
    // Gravacao em lotes: um unico `escreverSetores` de 64 MiB nao e o que um
    // dispositivo de verdade aceita, e o lote de 128 setores e o mesmo tamanho
    // que o escalonador de E/S considera uma requisicao grande.
    constexpr std::size_t kLote = 128;
    for (std::uint64_t s = 0; s < setores; s += kLote) {
        const auto quantos = static_cast<std::size_t>(std::min<std::uint64_t>(
            kLote, setores - s));
        destino.escreverSetores(s, quantos,
                                std::span<const std::byte>(bytes).subspan(
                                    static_cast<std::size_t>(s) * bps, quantos * bps),
                                Prioridade::Lote);
    }
    destino.sincronizar();
}

DispositivoPtr dispositivoDeMemoria(std::vector<std::byte> bytes,
                                    std::string descricao, std::size_t bytesPorSetor,
                                    bool permitirEscrita) {
    return std::make_shared<DispositivoDeMemoria>(std::move(bytes),
                                                  std::move(descricao), bytesPorSetor,
                                                  permitirEscrita);
}

DispositivoPtr criarImagemFat32DeTeste(const ParametrosDaImagemFat32& parametros,
                                       RelatoDaImagemFat32* relato) {
    auto bytes = gerarImagemFat32(parametros, relato);
    return dispositivoDeMemoria(std::move(bytes), "imagem FAT32 de teste (memoria)",
                                parametros.bytesPorSetor, true);
}

}  // namespace disco
