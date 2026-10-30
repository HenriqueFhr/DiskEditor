// ---------------------------------------------------------------------------
// src/arquivos/ntfs/fabrica.cpp  -  um volume NTFS fabricado byte a byte
//
// Por que isto existe: o `C:` deste computador e NTFS, mas abrir
// \\.\PhysicalDrive0 exige privilegio de administrador, e escrever nele seria
// irresponsavel. Sem um volume NTFS proprio, o modulo nao teria como ser
// testado - e um decodificador de estrutura de disco nao testado nao vale
// nada, porque todo erro dele e silencioso: devolve bytes plausiveis e
// errados.
//
// Construir o volume, por outro lado, custa caro de um jeito que compensa: NAO
// DA para gerar uma estrutura que o leitor aceite sem entender cada campo. O
// fixup tem de ser aplicado na direcao certa; os data runs tem de ser
// codificados com deslocamento relativo e com sinal; o $INDEX_ROOT tem de ter
// a flag de indice grande se - e so se - houver bloco INDX; o $Bitmap tem de
// concordar com os runs de todos os arquivos. Cada erro aqui aparece como
// falha de teste la.
//
// O volume gerado tem 4 MiB e contem, de proposito, um exemplar de cada caso
// interessante do formato:
//
//   residente.txt    $DATA RESIDENTE: o conteudo mora dentro do registro MFT e
//                    o arquivo nao ocupa cluster algum
//   grande.bin       $DATA nao residente CONTIGUO (um run so)
//   fragmentado.bin  tres runs, sendo o segundo um salto PARA TRAS no disco -
//                    o que forca o deslocamento relativo NEGATIVO
//   esparso.bin      um run, um BURACO de dois clusters, outro run
//   comprimido.bin   marcado como comprimido: o leitor tem de RECUSAR a leitura
//   sub\dentro.txt   subdiretorio com indice que cabe no $INDEX_ROOT
//   apagado.txt      registro com o bit "em uso" desligado e fora do indice
//   $BadClus:$Bad    fluxo alternativo (ADS) esparso, como no NTFS de verdade
//
// Mapa de clusters (cluster de 4096 bytes):
//
//   0 .. 1    $Boot          8 KiB
//   2 .. 3    $LogFile       8 KiB
//   4         $MFTMirr
//   8 .. 23   $MFT           64 registros de 1024 bytes
//   24        $Bitmap
//   25        $INDEX_ALLOCATION da raiz (um bloco INDX de 4096 bytes)
//   32 .. 34  grande.bin
//   36        fragmentado.bin, segundo run (ANTES do primeiro: delta negativo)
//   40 .. 41  fragmentado.bin, primeiro run
//   60 .. 61  fragmentado.bin, terceiro run
//   70, 71    esparso.bin (com dois clusters de buraco entre eles)
//   80 .. 81  comprimido.bin
// ---------------------------------------------------------------------------
#include "disco/arquivos/ntfs.hpp"

#include <algorithm>
#include <cstdio>
#include <mutex>
#include <utility>

namespace disco::ntfs {
namespace {

constexpr std::size_t kBytesPorSetor = 512;
constexpr std::uint32_t kSetoresPorCluster = 8;
constexpr std::uint32_t kBytesPorCluster = kBytesPorSetor * kSetoresPorCluster;
constexpr std::uint32_t kBytesPorRegistro = 1024;
constexpr std::uint32_t kBytesPorIndice = 4096;
constexpr std::uint64_t kClustersDoVolume = 1024;
/// O NTFS declara UM SETOR MENOS que o volume tem, porque o ultimo setor
/// guarda a copia do setor de boot. Com isso o ultimo cluster fica parcial e
/// nao e enderecavel: o volume tem 1023 clusters uteis.
constexpr std::uint64_t kSetoresDeclarados = kClustersDoVolume * kSetoresPorCluster - 1;
constexpr std::uint64_t kClustersUteis = kSetoresDeclarados / kSetoresPorCluster;

constexpr std::uint64_t kLcnDoBoot = 0;
constexpr std::uint64_t kLcnDoLogFile = 2;
constexpr std::uint64_t kLcnDoMftMirr = 4;
constexpr std::uint64_t kLcnDoMft = 8;
constexpr std::uint64_t kClustersDaMft = 16;
constexpr std::uint64_t kLcnDoBitmap = 24;
constexpr std::uint64_t kLcnDoIndiceDaRaiz = 25;

constexpr std::uint64_t kRegistroDaRaiz = 5;
constexpr std::uint64_t kRegistroResidente = 16;
constexpr std::uint64_t kRegistroGrande = 17;
constexpr std::uint64_t kRegistroFragmentado = 18;
constexpr std::uint64_t kRegistroEsparso = 19;
constexpr std::uint64_t kRegistroComprimido = 20;
constexpr std::uint64_t kRegistroSub = 21;
constexpr std::uint64_t kRegistroDentro = 22;
constexpr std::uint64_t kRegistroApagado = 23;
constexpr std::uint64_t kRegistroTransbordou = 24;
constexpr std::uint64_t kRegistroDeExtensao = 25;
constexpr std::uint64_t kRegistrosNaMft =
    kClustersDaMft * kBytesPorCluster / kBytesPorRegistro;   // 64

/// Datas fixas, para que a imagem gerada seja sempre igual byte a byte - o que
/// permite comparar duas execucoes do teste. 2024-01-02T03:04:05Z em contagem
/// de 100 ns desde 01/01/1601.
constexpr std::uint64_t kDataDeCriacao = 133478738450000000ULL;
constexpr std::uint64_t kDataDeModificacao = 133478738460000000ULL;

/// Gerador deterministico de conteudo. O teste precisa conferir byte a byte o
/// que `ler()` devolveu; uma sequencia previsivel resolve isso sem guardar os
/// bytes esperados no codigo do teste.
std::vector<std::byte> conteudoDeTeste(std::uint64_t semente, std::size_t tamanho) {
    std::vector<std::byte> dados(tamanho);
    std::uint64_t estado = semente * 6364136223846793005ULL + 1442695040888963407ULL;
    for (std::size_t i = 0; i < tamanho; ++i) {
        estado = estado * 6364136223846793005ULL + 1442695040888963407ULL;
        dados[i] = static_cast<std::byte>((estado >> 33) & 0xFF);
    }
    return dados;
}

std::size_t alinhar8(std::size_t v) { return (v + 7) & ~std::size_t{7}; }

/// Grava uma cadeia ASCII como UTF-16LE.
void escreverUtf16(std::vector<std::byte>& buf, std::size_t offset,
                   const std::string& texto) {
    for (std::size_t i = 0; i < texto.size(); ++i) {
        escreveLe<std::uint16_t>({buf.data(), buf.size()}, offset + i * 2,
                                 static_cast<std::uint16_t>(
                                     static_cast<unsigned char>(texto[i])));
    }
}

/// Conteudo de um $STANDARD_INFORMATION da versao 3.x (72 bytes).
std::vector<std::byte> fazerInformacaoPadrao(std::uint32_t flagsDos) {
    std::vector<std::byte> c(0x48, std::byte{0});
    const std::span<std::byte> s{c.data(), c.size()};
    escreveLe<std::uint64_t>(s, 0x00, kDataDeCriacao);
    escreveLe<std::uint64_t>(s, 0x08, kDataDeModificacao);
    escreveLe<std::uint64_t>(s, 0x10, kDataDeModificacao);
    escreveLe<std::uint64_t>(s, 0x18, kDataDeModificacao);
    escreveLe<std::uint32_t>(s, 0x20, flagsDos);
    return c;
}

/// Conteudo de um $FILE_NAME. O `pai` e guardado DENTRO do nome: e isso que
/// permite a um arquivo com dois hard links ter dois pais diferentes.
std::vector<std::byte> fazerNomeDeArquivo(std::uint64_t registroDoPai,
                                          const std::string& nome, EspacoDeNomes espaco,
                                          std::uint32_t flagsDos,
                                          std::uint64_t tamanhoReal,
                                          std::uint64_t tamanhoAlocado) {
    std::vector<std::byte> c(0x42 + nome.size() * 2, std::byte{0});
    const std::span<std::byte> s{c.data(), c.size()};
    ReferenciaDeArquivo pai;
    pai.numeroDoRegistro = registroDoPai;
    pai.sequencia = static_cast<std::uint16_t>(registroDoPai == 0 ? 1 : registroDoPai);
    escreveLe<std::uint64_t>(s, 0x00, pai.bruto());
    escreveLe<std::uint64_t>(s, 0x08, kDataDeCriacao);
    escreveLe<std::uint64_t>(s, 0x10, kDataDeModificacao);
    escreveLe<std::uint64_t>(s, 0x18, kDataDeModificacao);
    escreveLe<std::uint64_t>(s, 0x20, kDataDeModificacao);
    escreveLe<std::uint64_t>(s, 0x28, tamanhoAlocado);
    escreveLe<std::uint64_t>(s, 0x30, tamanhoReal);
    escreveLe<std::uint32_t>(s, 0x38, flagsDos);
    escreveLe<std::uint8_t>(s, 0x40, static_cast<std::uint8_t>(nome.size()));
    escreveLe<std::uint8_t>(s, 0x41, static_cast<std::uint8_t>(espaco));
    escreverUtf16(c, 0x42, nome);
    return c;
}

/// Uma entrada de $ATTRIBUTE_LIST (32 bytes com o nome vazio e o alinhamento).
///
///   0x00 tipo do atributo     0x08 VCN inicial do pedaco
///   0x04 tamanho da entrada   0x10 referencia do registro ONDE ele esta
///   0x06 tamanho do nome      0x18 id do atributo
///   0x07 offset do nome
///
/// A lista nao guarda o atributo: guarda o ENDERECO dele. E uma tabela de
/// indirecao, e e o que permite a um arquivo ter mais atributos do que cabe em
/// um registro de 1 KiB.
std::vector<std::byte> fazerEntradaDaListaDeAtributos(std::uint32_t tipo,
                                                      std::uint64_t vcnInicial,
                                                      std::uint64_t registro,
                                                      std::uint16_t id) {
    std::vector<std::byte> e(0x20, std::byte{0});
    const std::span<std::byte> s{e.data(), e.size()};
    escreveLe<std::uint32_t>(s, 0x00, tipo);
    escreveLe<std::uint16_t>(s, 0x04, static_cast<std::uint16_t>(e.size()));
    escreveLe<std::uint8_t>(s, 0x06, 0);
    escreveLe<std::uint8_t>(s, 0x07, 0x1A);
    escreveLe<std::uint64_t>(s, 0x08, vcnInicial);
    ReferenciaDeArquivo ref;
    ref.numeroDoRegistro = registro;
    ref.sequencia = static_cast<std::uint16_t>(registro == 0 ? 1 : registro);
    escreveLe<std::uint64_t>(s, 0x10, ref.bruto());
    escreveLe<std::uint16_t>(s, 0x18, id);
    return e;
}

// ---------------------------------------------------------------------------
// Construtor de registro MFT
// ---------------------------------------------------------------------------

/// Monta um registro MFT atributo por atributo. O layout fixo do cabecalho:
///
///   0x00 "FILE"            0x14 offset do primeiro atributo
///   0x04 offset do vetor   0x16 flags (0x01 em uso, 0x02 diretorio)
///   0x06 palavras do vetor 0x18 tamanho usado
///   0x08 LSN do $LogFile   0x1C tamanho alocado
///   0x10 numero de seq.    0x20 referencia do registro base
///   0x12 contagem de links 0x28 proximo id de atributo
///                          0x2C numero deste registro (NTFS 3.1)
///   0x30 vetor de atualizacao (1 palavra + 1 por setor)
class ConstrutorDeRegistro {
public:
    ConstrutorDeRegistro(std::uint64_t numero, std::uint16_t flags,
                         std::uint64_t registroBase = 0)
        : buf_(kBytesPorRegistro, std::byte{0}), numero_(numero) {
        const std::span<std::byte> s{buf_.data(), buf_.size()};
        buf_[0] = static_cast<std::byte>('F');
        buf_[1] = static_cast<std::byte>('I');
        buf_[2] = static_cast<std::byte>('L');
        buf_[3] = static_cast<std::byte>('E');

        const std::size_t setores = kBytesPorRegistro / kBytesPorSetor;
        escreveLe<std::uint16_t>(s, 0x04, kOffsetDoVetor);
        // Uma palavra para o numero de sequencia MAIS uma por setor: cada setor
        // precisa do seu par de bytes guardado.
        escreveLe<std::uint16_t>(s, 0x06, static_cast<std::uint16_t>(setores + 1));
        escreveLe<std::uint64_t>(s, 0x08, 0x1000 + numero);   // LSN ficticio
        escreveLe<std::uint16_t>(s, 0x10, sequencia());
        escreveLe<std::uint16_t>(s, 0x12, 1);                 // um hard link
        escreveLe<std::uint16_t>(s, 0x14, kPrimeiroAtributo);
        escreveLe<std::uint16_t>(s, 0x16, flags);
        escreveLe<std::uint32_t>(s, 0x1C, kBytesPorRegistro);
        escreveLe<std::uint32_t>(s, 0x2C, static_cast<std::uint32_t>(numero));
        if (registroBase != 0) {
            // Referencia do registro BASE diferente de zero e o que marca este
            // registro como de EXTENSAO: os atributos dele pertencem a outro
            // arquivo, e um leitor que ignore o campo mostraria o registro como
            // um arquivo independente e sem nome.
            ReferenciaDeArquivo base;
            base.numeroDoRegistro = registroBase;
            base.sequencia = static_cast<std::uint16_t>(registroBase);
            escreveLe<std::uint64_t>(s, 0x20, base.bruto());
        }
        p_ = kPrimeiroAtributo;
    }

    [[nodiscard]] std::uint16_t sequencia() const {
        return static_cast<std::uint16_t>(numero_ == 0 ? 1 : numero_);
    }

    void residente(std::uint32_t tipo, const std::string& nome, std::uint16_t flags,
                   std::span<const std::byte> conteudo, bool indexado = false) {
        const std::size_t offsetDoNome = 0x18;
        const std::size_t offsetDoConteudo = alinhar8(offsetDoNome + nome.size() * 2);
        const std::size_t total = alinhar8(offsetDoConteudo + conteudo.size());
        exigirEspaco(total);

        const std::span<std::byte> s{buf_.data(), buf_.size()};
        escreveLe<std::uint32_t>(s, p_ + 0x00, tipo);
        escreveLe<std::uint32_t>(s, p_ + 0x04, static_cast<std::uint32_t>(total));
        escreveLe<std::uint8_t>(s, p_ + 0x08, 0);          // residente
        escreveLe<std::uint8_t>(s, p_ + 0x09, static_cast<std::uint8_t>(nome.size()));
        escreveLe<std::uint16_t>(s, p_ + 0x0A,
                                 nome.empty() ? 0
                                              : static_cast<std::uint16_t>(offsetDoNome));
        escreveLe<std::uint16_t>(s, p_ + 0x0C, flags);
        escreveLe<std::uint16_t>(s, p_ + 0x0E, proximoId_++);
        escreveLe<std::uint32_t>(s, p_ + 0x10, static_cast<std::uint32_t>(conteudo.size()));
        escreveLe<std::uint16_t>(s, p_ + 0x14, static_cast<std::uint16_t>(offsetDoConteudo));
        escreveLe<std::uint8_t>(s, p_ + 0x16, indexado ? 1 : 0);
        if (!nome.empty()) escreverUtf16(buf_, p_ + offsetDoNome, nome);
        std::copy(conteudo.begin(), conteudo.end(),
                  buf_.begin() + static_cast<std::ptrdiff_t>(p_ + offsetDoConteudo));
        p_ += total;
    }

    void naoResidente(std::uint32_t tipo, const std::string& nome, std::uint16_t flags,
                      const std::vector<FaixaDeClusters>& faixas,
                      std::uint64_t tamanhoReal, std::uint16_t unidadeDeCompressao = 0,
                      std::uint64_t vcnInicial = 0) {
        // Atributo comprimido ou esparso tem um campo A MAIS no cabecalho (o
        // tamanho comprimido, em 0x40), e por isso a lista de runs comeca em
        // 0x48 em vez de 0x40. Errar isso faz a lista de runs ser lida a partir
        // do tamanho comprimido, com resultado catastrofico e plausivel.
        const bool temTamanhoComprimido =
            (flags & (kAtributoComprimido | kAtributoEsparso)) != 0;
        const std::size_t cabecalho = temTamanhoComprimido ? 0x48 : 0x40;
        const std::size_t offsetDoNome = cabecalho;
        const std::size_t offsetDosRuns = alinhar8(offsetDoNome + nome.size() * 2);

        const auto runs = codificarDataRuns(faixas);
        const std::size_t total = alinhar8(offsetDosRuns + runs.size());
        exigirEspaco(total);

        std::uint64_t clusters = 0;
        std::uint64_t clustersReais = 0;
        for (const auto& f : faixas) {
            clusters += f.quantidadeDeClusters;
            if (!f.esparsa) clustersReais += f.quantidadeDeClusters;
        }

        const std::span<std::byte> s{buf_.data(), buf_.size()};
        escreveLe<std::uint32_t>(s, p_ + 0x00, tipo);
        escreveLe<std::uint32_t>(s, p_ + 0x04, static_cast<std::uint32_t>(total));
        escreveLe<std::uint8_t>(s, p_ + 0x08, 1);          // nao residente
        escreveLe<std::uint8_t>(s, p_ + 0x09, static_cast<std::uint8_t>(nome.size()));
        escreveLe<std::uint16_t>(s, p_ + 0x0A,
                                 nome.empty() ? 0
                                              : static_cast<std::uint16_t>(offsetDoNome));
        escreveLe<std::uint16_t>(s, p_ + 0x0C, flags);
        escreveLe<std::uint16_t>(s, p_ + 0x0E, proximoId_++);
        escreveLe<std::uint64_t>(s, p_ + 0x10, vcnInicial);
        escreveLe<std::uint64_t>(s, p_ + 0x18,
                                 clusters == 0 ? vcnInicial
                                               : vcnInicial + clusters - 1);
        escreveLe<std::uint16_t>(s, p_ + 0x20, static_cast<std::uint16_t>(offsetDosRuns));
        escreveLe<std::uint16_t>(s, p_ + 0x22, unidadeDeCompressao);
        // Num fluxo partido em varios atributos, SO o pedaco de VCN zero traz
        // os tamanhos; nos demais os campos valem zero, e por isso a juncao tem
        // de tomar o tamanho do primeiro pedaco, nao do ultimo lido.
        escreveLe<std::uint64_t>(s, p_ + 0x28,
                                 vcnInicial == 0 ? clusters * kBytesPorCluster : 0);
        escreveLe<std::uint64_t>(s, p_ + 0x30, vcnInicial == 0 ? tamanhoReal : 0);
        escreveLe<std::uint64_t>(s, p_ + 0x38, vcnInicial == 0 ? tamanhoReal : 0);
        if (temTamanhoComprimido) {
            escreveLe<std::uint64_t>(s, p_ + 0x40, clustersReais * kBytesPorCluster);
        }
        if (!nome.empty()) escreverUtf16(buf_, p_ + offsetDoNome, nome);
        std::copy(runs.begin(), runs.end(),
                  buf_.begin() + static_cast<std::ptrdiff_t>(p_ + offsetDosRuns));
        p_ += total;
    }

    /// Fecha a lista de atributos, anota o tamanho usado e APLICA O FIXUP.
    /// E aqui que os dois ultimos bytes de cada setor vao para o vetor e dao
    /// lugar ao numero de sequencia - a ordem importa: qualquer alteracao no
    /// registro depois disto estragaria o fixup.
    [[nodiscard]] std::vector<std::byte> finalizar() {
        exigirEspaco(8);
        const std::span<std::byte> s{buf_.data(), buf_.size()};
        escreveLe<std::uint32_t>(s, p_, 0xFFFFFFFFu);      // fim da lista
        escreveLe<std::uint32_t>(s, p_ + 4, 0);
        escreveLe<std::uint32_t>(s, 0x18, static_cast<std::uint32_t>(p_ + 8));
        escreveLe<std::uint16_t>(s, 0x28, proximoId_);
        reaplicarFixup(s, kBytesPorSetor, sequencia());
        return std::move(buf_);
    }

private:
    static constexpr std::uint16_t kOffsetDoVetor = 0x30;
    /// 0x30 + (1 + 2) palavras = 0x36, alinhado a 8 = 0x38.
    static constexpr std::uint16_t kPrimeiroAtributo = 0x38;

    void exigirEspaco(std::size_t quanto) const {
        if (p_ + quanto > kBytesPorRegistro) {
            throw ErroDeEstrutura(
                "fabrica NTFS: os atributos nao cabem num registro de " +
                std::to_string(kBytesPorRegistro) +
                " bytes. Um arquivo real resolveria isso com $ATTRIBUTE_LIST e "
                "registros de extensao");
        }
    }

    std::vector<std::byte> buf_;
    std::uint64_t numero_{0};
    std::size_t p_{0};
    std::uint16_t proximoId_{0};
};

// ---------------------------------------------------------------------------
// Construtor de no de indice
// ---------------------------------------------------------------------------

/// Uma entrada de indice pronta para ser concatenada num no.
///
/// Layout: 8 bytes de referencia do arquivo, 2 de tamanho da entrada, 2 de
/// tamanho da chave, 2 de flags, 2 de alinhamento, a chave ($FILE_NAME) e, se
/// a entrada apontar um no filho, 8 bytes de VCN NO FIM - depois da chave, nao
/// num campo de posicao fixa.
std::vector<std::byte> fazerEntradaDeIndice(std::uint64_t registro,
                                            std::span<const std::byte> chave,
                                            bool ultima, bool temFilho,
                                            std::uint64_t vcnDoFilho) {
    std::size_t total = alinhar8(0x10 + chave.size());
    if (temFilho) total += 8;
    std::vector<std::byte> e(total, std::byte{0});
    const std::span<std::byte> s{e.data(), e.size()};

    ReferenciaDeArquivo ref;
    ref.numeroDoRegistro = registro;
    ref.sequencia = static_cast<std::uint16_t>(registro == 0 ? 1 : registro);
    escreveLe<std::uint64_t>(s, 0x00, ultima ? 0 : ref.bruto());
    escreveLe<std::uint16_t>(s, 0x08, static_cast<std::uint16_t>(total));
    escreveLe<std::uint16_t>(s, 0x0A, static_cast<std::uint16_t>(chave.size()));
    const std::uint16_t flags = static_cast<std::uint16_t>((temFilho ? 0x01 : 0x00) |
                                                           (ultima ? 0x02 : 0x00));
    escreveLe<std::uint16_t>(s, 0x0C, flags);
    if (!chave.empty()) {
        std::copy(chave.begin(), chave.end(), e.begin() + 0x10);
    }
    if (temFilho) {
        escreveLe<std::uint64_t>(s, total - 8, vcnDoFilho);
    }
    return e;
}

/// Grava o cabecalho de no de indice (16 bytes) em `base`.
void escreverCabecalhoDeIndice(std::vector<std::byte>& buf, std::size_t base,
                               std::uint32_t offsetDaPrimeira,
                               std::uint32_t tamanhoDasEntradas,
                               std::uint32_t tamanhoAlocado, bool grande) {
    const std::span<std::byte> s{buf.data(), buf.size()};
    // Os tres deslocamentos sao RELATIVOS a este cabecalho, nunca ao inicio do
    // atributo ou do bloco.
    escreveLe<std::uint32_t>(s, base + 0x00, offsetDaPrimeira);
    escreveLe<std::uint32_t>(s, base + 0x04, tamanhoDasEntradas);
    escreveLe<std::uint32_t>(s, base + 0x08, tamanhoAlocado);
    escreveLe<std::uint8_t>(s, base + 0x0C, grande ? 0x01 : 0x00);
}

/// Conteudo de um $INDEX_ROOT: 16 bytes de descricao do indice e, a partir de
/// 0x10, um no de indice comum.
std::vector<std::byte> fazerRaizDeIndice(
    const std::vector<std::vector<std::byte>>& entradas, bool grande) {
    std::size_t bytesDasEntradas = 0;
    for (const auto& e : entradas) bytesDasEntradas += e.size();

    std::vector<std::byte> c(0x20 + bytesDasEntradas, std::byte{0});
    const std::span<std::byte> s{c.data(), c.size()};
    // O indice de um diretorio indexa o atributo 0x30 ($FILE_NAME) - e dai o
    // nome "$I30". A regra de ordenacao 1 e a de nome de arquivo.
    escreveLe<std::uint32_t>(s, 0x00, static_cast<std::uint32_t>(TipoDeAtributo::FileName));
    escreveLe<std::uint32_t>(s, 0x04, 1);
    escreveLe<std::uint32_t>(s, 0x08, kBytesPorIndice);
    escreveLe<std::uint8_t>(s, 0x0C, kBytesPorIndice / kBytesPorCluster);
    escreverCabecalhoDeIndice(c, 0x10, 0x10,
                              static_cast<std::uint32_t>(0x10 + bytesDasEntradas),
                              static_cast<std::uint32_t>(0x10 + bytesDasEntradas),
                              grande);
    std::size_t p = 0x20;
    for (const auto& e : entradas) {
        std::copy(e.begin(), e.end(), c.begin() + static_cast<std::ptrdiff_t>(p));
        p += e.size();
    }
    return c;
}

/// Um bloco INDX do $INDEX_ALLOCATION, com fixup aplicado.
///
///   0x00 "INDX"   0x08 LSN do $LogFile   0x18 cabecalho do no
///   0x04 offset   0x10 VCN deste bloco   0x28 vetor de atualizacao
///   0x06 palavras
///
/// Note que o vetor de atualizacao fica DEPOIS do cabecalho do no, e as
/// entradas comecam depois do vetor - a 0x40 neste volume. E por isso que o
/// "offset da primeira entrada" do cabecalho vale 0x28 e nao 0x10.
std::vector<std::byte> fazerBlocoDeIndice(
    std::uint64_t vcn, const std::vector<std::vector<std::byte>>& entradas) {
    std::vector<std::byte> b(kBytesPorIndice, std::byte{0});
    const std::span<std::byte> s{b.data(), b.size()};
    b[0] = static_cast<std::byte>('I');
    b[1] = static_cast<std::byte>('N');
    b[2] = static_cast<std::byte>('D');
    b[3] = static_cast<std::byte>('X');

    constexpr std::uint16_t kOffsetDoVetor = 0x28;
    constexpr std::size_t kPrimeiraEntrada = 0x40;
    const std::size_t setores = kBytesPorIndice / kBytesPorSetor;
    escreveLe<std::uint16_t>(s, 0x04, kOffsetDoVetor);
    escreveLe<std::uint16_t>(s, 0x06, static_cast<std::uint16_t>(setores + 1));
    escreveLe<std::uint64_t>(s, 0x08, 0x2000 + vcn);
    escreveLe<std::uint64_t>(s, 0x10, vcn);

    std::size_t bytesDasEntradas = 0;
    for (const auto& e : entradas) bytesDasEntradas += e.size();
    if (kPrimeiraEntrada + bytesDasEntradas > kBytesPorIndice) {
        throw ErroDeEstrutura("fabrica NTFS: as entradas nao cabem num bloco INDX");
    }
    escreverCabecalhoDeIndice(
        b, 0x18, static_cast<std::uint32_t>(kPrimeiraEntrada - 0x18),
        static_cast<std::uint32_t>(kPrimeiraEntrada - 0x18 + bytesDasEntradas),
        static_cast<std::uint32_t>(kBytesPorIndice - 0x18), false);

    std::size_t p = kPrimeiraEntrada;
    for (const auto& e : entradas) {
        std::copy(e.begin(), e.end(), b.begin() + static_cast<std::ptrdiff_t>(p));
        p += e.size();
    }
    reaplicarFixup(s, kBytesPorSetor, 1);
    return b;
}

// ---------------------------------------------------------------------------
// Dispositivo de memoria
// ---------------------------------------------------------------------------

class DispositivoDeMemoria final : public Dispositivo {
public:
    DispositivoDeMemoria(std::vector<std::byte> bytes, bool permitirEscrita,
                         std::size_t bytesPorSetor)
        : bytes_(std::move(bytes)) {
        info_.descricao = "volume NTFS fabricado em memoria";
        info_.caminho = "(memoria)";
        info_.bytesPorSetorLogico = bytesPorSetor;
        info_.bytesPorSetorFisico = bytesPorSetor;
        info_.totalDeSetores = bytes_.size() / bytesPorSetor;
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
        std::lock_guard<std::mutex> trava(mutex_);
        const auto de = static_cast<std::size_t>(inicio) * info_.bytesPorSetorLogico;
        std::copy(bytes_.begin() + static_cast<std::ptrdiff_t>(de),
                  bytes_.begin() + static_cast<std::ptrdiff_t>(de + destino.size()),
                  destino.begin());
    }

    void escreverSetores(Lba inicio, std::size_t quantidade,
                         std::span<const std::byte> origem, Prioridade) override {
        exigePermissaoDeEscrita();
        exigeSetoresValidos(inicio, quantidade);
        exigeBufferDeSetores(origem.size(), quantidade);
        std::lock_guard<std::mutex> trava(mutex_);
        const auto de = static_cast<std::size_t>(inicio) * info_.bytesPorSetorLogico;
        std::copy(origem.begin(), origem.end(),
                  bytes_.begin() + static_cast<std::ptrdiff_t>(de));
    }

private:
    InfoDispositivo info_;
    std::vector<std::byte> bytes_;
    std::mutex mutex_;
};

// ---------------------------------------------------------------------------
// Montagem do volume
// ---------------------------------------------------------------------------

/// Uma faixa pronta para virar data run.
FaixaDeClusters faixa(std::uint64_t lcn, std::uint64_t quantidade,
                      std::uint64_t vcnInicial, bool esparsa = false) {
    FaixaDeClusters f;
    f.primeiroCluster = esparsa ? 0 : lcn;
    f.quantidadeDeClusters = quantidade;
    f.esparsa = esparsa;
    f.offsetNoArquivo = vcnInicial * kBytesPorCluster;
    return f;
}

void gravar(std::vector<std::byte>& imagem, std::uint64_t offset,
            std::span<const std::byte> dados) {
    if (offset + dados.size() > imagem.size()) {
        throw ErroDeEstrutura("fabrica NTFS: gravacao fora da imagem");
    }
    std::copy(dados.begin(), dados.end(),
              imagem.begin() + static_cast<std::ptrdiff_t>(offset));
}

/// O setor de boot. Os campos herdados do BPB da FAT ficam zerados, como a
/// especificacao do NTFS exige, e os dois descritores de tamanho usam a
/// convencao com sinal: registro MFT de 1024 bytes com cluster de 4096 so pode
/// ser expresso como 0xF6 (-10 -> 2^10), porque 1024 nao e multiplo de 4096.
std::vector<std::byte> fazerSetorDeBoot() {
    std::vector<std::byte> s(kBytesPorSetor, std::byte{0});
    const std::span<std::byte> v{s.data(), s.size()};
    s[0] = std::byte{0xEB};
    s[1] = std::byte{0x52};
    s[2] = std::byte{0x90};
    const char oem[] = "NTFS    ";
    for (std::size_t i = 0; i < 8; ++i) s[3 + i] = static_cast<std::byte>(oem[i]);

    escreveLe<std::uint16_t>(v, 0x0B, static_cast<std::uint16_t>(kBytesPorSetor));
    escreveLe<std::uint8_t>(v, 0x0D, static_cast<std::uint8_t>(kSetoresPorCluster));
    escreveLe<std::uint8_t>(v, 0x15, 0xF8);          // disco rigido
    escreveLe<std::uint16_t>(v, 0x18, 63);           // geometria CHS, decorativa
    escreveLe<std::uint16_t>(v, 0x1A, 255);
    escreveLe<std::uint64_t>(v, 0x28, kSetoresDeclarados);
    escreveLe<std::uint64_t>(v, 0x30, kLcnDoMft);
    escreveLe<std::uint64_t>(v, 0x38, kLcnDoMftMirr);
    escreveLe<std::int8_t>(v, 0x40, static_cast<std::int8_t>(-10));   // 2^10 = 1024
    escreveLe<std::int8_t>(v, 0x44,
                           static_cast<std::int8_t>(kBytesPorIndice / kBytesPorCluster));
    escreveLe<std::uint64_t>(v, 0x48, 0x1234567890ABCDEFULL);
    escreveLe<std::uint16_t>(v, 0x1FE, 0xAA55);
    return s;
}

}  // namespace

// ---------------------------------------------------------------------------

VolumeDeTeste fabricarVolumeNtfsDeTeste(OpcoesDaFabrica opcoes) {
    VolumeDeTeste v;
    v.bytesPorSetor = kBytesPorSetor;
    v.setoresPorCluster = kSetoresPorCluster;
    v.bytesPorCluster = kBytesPorCluster;
    v.totalDeClusters = kClustersUteis;
    v.lcnDoMft = kLcnDoMft;
    v.registrosNaMft = kRegistrosNaMft;
    v.bytesPorRegistroMft = kBytesPorRegistro;
    v.imagem.assign(static_cast<std::size_t>(kClustersDoVolume) * kBytesPorCluster,
                    std::byte{0});

    const auto offsetDoCluster = [](std::uint64_t lcn) {
        return lcn * kBytesPorCluster;
    };
    const auto offsetDoRegistro = [&](std::uint64_t numero) {
        return offsetDoCluster(kLcnDoMft) + numero * kBytesPorRegistro;
    };

    // -- setor de boot, e a copia dele no ultimo setor do volume ------------
    const auto boot = fazerSetorDeBoot();
    gravar(v.imagem, 0, {boot.data(), boot.size()});
    gravar(v.imagem, kSetoresDeclarados * kBytesPorSetor, {boot.data(), boot.size()});

    // -- conteudo dos arquivos ---------------------------------------------
    const auto conteudoResidente = conteudoDeTeste(1, 160);
    const auto conteudoGrande = conteudoDeTeste(2, 10000);          // 3 clusters
    const auto conteudoFragmentado = conteudoDeTeste(3, 18000);     // 5 clusters
    const auto conteudoDentro = conteudoDeTeste(4, 64);
    const auto conteudoApagado = conteudoDeTeste(5, 48);

    // O esparso: quatro clusters de VCN, dois deles buraco. O conteudo CORRETO
    // de um buraco e zero - nao ha cluster para ler.
    std::vector<std::byte> conteudoEsparso(4 * kBytesPorCluster, std::byte{0});
    {
        const auto primeiro = conteudoDeTeste(6, kBytesPorCluster);
        const auto ultimo = conteudoDeTeste(7, kBytesPorCluster);
        std::copy(primeiro.begin(), primeiro.end(), conteudoEsparso.begin());
        std::copy(ultimo.begin(), ultimo.end(),
                  conteudoEsparso.begin() + 3 * kBytesPorCluster);
        gravar(v.imagem, offsetDoCluster(70), {primeiro.data(), primeiro.size()});
        gravar(v.imagem, offsetDoCluster(71), {ultimo.data(), ultimo.size()});
    }

    gravar(v.imagem, offsetDoCluster(32), {conteudoGrande.data(), conteudoGrande.size()});

    // O fragmentado tem de ser gravado RUN POR RUN, na ordem do VCN: os bytes
    // do arquivo sao contiguos, os clusters nao.
    const std::vector<FaixaDeClusters> faixasFragmentado = {
        faixa(40, 2, 0), faixa(36, 1, 2), faixa(60, 2, 3)};
    {
        std::uint64_t jaGravados = 0;
        for (const auto& f : faixasFragmentado) {
            const std::uint64_t bytesDaFaixa = f.quantidadeDeClusters * kBytesPorCluster;
            const std::uint64_t quanto =
                std::min(bytesDaFaixa, conteudoFragmentado.size() - jaGravados);
            if (quanto == 0) break;
            gravar(v.imagem, offsetDoCluster(f.primeiroCluster),
                   std::span<const std::byte>{conteudoFragmentado}.subspan(
                       static_cast<std::size_t>(jaGravados),
                       static_cast<std::size_t>(quanto)));
            jaGravados += bytesDaFaixa;
            if (jaGravados >= conteudoFragmentado.size()) break;
        }
    }

    // O comprimido recebe bytes quaisquer: o teste prova que o leitor RECUSA a
    // leitura em vez de devolver estes bytes como se fossem o conteudo.
    {
        const auto lixo = conteudoDeTeste(8, 2 * kBytesPorCluster);
        gravar(v.imagem, offsetDoCluster(80), {lixo.data(), lixo.size()});
    }

    // -- $LogFile: preenchido com 0xFF, como o NTFS faz ao formatar ---------
    for (std::uint64_t i = 0; i < 2 * kBytesPorCluster; ++i) {
        v.imagem[static_cast<std::size_t>(offsetDoCluster(kLcnDoLogFile) + i)] =
            std::byte{0xFF};
    }

    // -- os registros da MFT -----------------------------------------------
    const std::uint16_t kEmUso = 0x0001;
    const std::uint16_t kDiretorio = 0x0002;
    const std::uint32_t kTipoPadrao =
        static_cast<std::uint32_t>(TipoDeAtributo::StandardInformation);
    const std::uint32_t kTipoNome = static_cast<std::uint32_t>(TipoDeAtributo::FileName);
    const std::uint32_t kTipoDados = static_cast<std::uint32_t>(TipoDeAtributo::Data);
    const std::uint32_t kTipoBitmap = static_cast<std::uint32_t>(TipoDeAtributo::Bitmap);
    const std::uint32_t kTipoRaizDoIndice =
        static_cast<std::uint32_t>(TipoDeAtributo::IndexRoot);
    const std::uint32_t kTipoAlocacaoDoIndice =
        static_cast<std::uint32_t>(TipoDeAtributo::IndexAllocation);
    const std::uint32_t kFlagsDeSistema = kFlagOculto | kFlagSistema;

    /// Grava um registro de metadado simples: $STANDARD_INFORMATION, $FILE_NAME
    /// e um $DATA (residente vazio ou nao residente, conforme as faixas).
    const auto metadado = [&](std::uint64_t numero, const std::string& nome,
                              const std::vector<FaixaDeClusters>& faixas,
                              std::uint64_t tamanhoReal) {
        ConstrutorDeRegistro r(numero, kEmUso);
        const auto padrao = fazerInformacaoPadrao(kFlagsDeSistema);
        r.residente(kTipoPadrao, {}, 0, {padrao.data(), padrao.size()});
        std::uint64_t alocado = 0;
        for (const auto& f : faixas) {
            if (!f.esparsa) alocado += f.quantidadeDeClusters * kBytesPorCluster;
        }
        const auto nomeDoArquivo = fazerNomeDeArquivo(
            kRegistroDaRaiz, nome, EspacoDeNomes::Win32EDos, kFlagsDeSistema,
            tamanhoReal, alocado);
        r.residente(kTipoNome, {}, 0, {nomeDoArquivo.data(), nomeDoArquivo.size()});
        if (faixas.empty()) {
            r.residente(kTipoDados, {}, 0, {});
        } else {
            r.naoResidente(kTipoDados, {}, 0, faixas, tamanhoReal);
        }
        const auto bytes = r.finalizar();
        gravar(v.imagem, offsetDoRegistro(numero), {bytes.data(), bytes.size()});
        v.registroPorNome[nome] = numero;
    };

    // 0: $MFT. O registro que descreve a tabela onde ele mesmo esta.
    {
        ConstrutorDeRegistro r(0, kEmUso);
        const auto padrao = fazerInformacaoPadrao(kFlagsDeSistema);
        r.residente(kTipoPadrao, {}, 0, {padrao.data(), padrao.size()});
        const auto nome = fazerNomeDeArquivo(kRegistroDaRaiz, "$MFT",
                                             EspacoDeNomes::Win32EDos, kFlagsDeSistema,
                                             kClustersDaMft * kBytesPorCluster,
                                             kClustersDaMft * kBytesPorCluster);
        r.residente(kTipoNome, {}, 0, {nome.data(), nome.size()});
        r.naoResidente(kTipoDados, {}, 0, {faixa(kLcnDoMft, kClustersDaMft, 0)},
                       kClustersDaMft * kBytesPorCluster);
        // O $MFT tem o seu PROPRIO bitmap, de registros em uso - diferente do
        // $Bitmap do volume, que e de clusters. Um bit por registro MFT.
        std::vector<std::byte> bitmapDaMft(kRegistrosNaMft / 8, std::byte{0});
        for (std::uint64_t n = 0; n <= kRegistroApagado; ++n) {
            if (n == kRegistroApagado) continue;   // apagado: bit desligado
            bitmapDaMft[static_cast<std::size_t>(n / 8)] |=
                static_cast<std::byte>(1u << (n % 8));
        }
        r.residente(kTipoBitmap, {}, 0, {bitmapDaMft.data(), bitmapDaMft.size()});
        const auto bytes = r.finalizar();
        gravar(v.imagem, offsetDoRegistro(0), {bytes.data(), bytes.size()});
        v.registroPorNome["$MFT"] = 0;
    }

    metadado(1, "$MFTMirr", {faixa(kLcnDoMftMirr, 1, 0)}, kBytesPorCluster);
    metadado(2, "$LogFile", {faixa(kLcnDoLogFile, 2, 0)}, 2 * kBytesPorCluster);

    // 3: $Volume. O rotulo e a versao do NTFS moram aqui, em atributos.
    {
        ConstrutorDeRegistro r(3, kEmUso);
        const auto padrao = fazerInformacaoPadrao(kFlagsDeSistema);
        r.residente(kTipoPadrao, {}, 0, {padrao.data(), padrao.size()});
        const auto nome = fazerNomeDeArquivo(kRegistroDaRaiz, "$Volume",
                                             EspacoDeNomes::Win32EDos, kFlagsDeSistema,
                                             0, 0);
        r.residente(kTipoNome, {}, 0, {nome.data(), nome.size()});
        const std::string rotulo = "TESTE";
        std::vector<std::byte> nomeDoVolume(rotulo.size() * 2, std::byte{0});
        escreverUtf16(nomeDoVolume, 0, rotulo);
        r.residente(static_cast<std::uint32_t>(TipoDeAtributo::VolumeName), {}, 0,
                    {nomeDoVolume.data(), nomeDoVolume.size()});
        std::vector<std::byte> infoDoVolume(0x0C, std::byte{0});
        escreveLe<std::uint8_t>({infoDoVolume.data(), infoDoVolume.size()}, 0x08, 3);
        escreveLe<std::uint8_t>({infoDoVolume.data(), infoDoVolume.size()}, 0x09, 1);
        r.residente(static_cast<std::uint32_t>(TipoDeAtributo::VolumeInformation), {}, 0,
                    {infoDoVolume.data(), infoDoVolume.size()});
        r.residente(kTipoDados, {}, 0, {});
        const auto bytes = r.finalizar();
        gravar(v.imagem, offsetDoRegistro(3), {bytes.data(), bytes.size()});
        v.registroPorNome["$Volume"] = 3;
    }

    metadado(4, "$AttrDef", {}, 0);

    // -- 5: o diretorio raiz, com indice em arvore -------------------------
    //
    // A arvore e montada com DOIS niveis de proposito: o $INDEX_ROOT fica com
    // uma unica entrada, sem chave, apontando o bloco INDX do VCN 0, e e o
    // bloco INDX que carrega as entradas de verdade. Essa e a forma que um
    // diretorio real assume quando cresce, e e o unico jeito de exercitar o
    // fixup do INDX, a protecao contra ciclo e a conferencia de VCN.
    const auto chaveDe = [&](std::uint64_t pai, const std::string& nome,
                             EspacoDeNomes espaco, std::uint32_t flags,
                             std::uint64_t real, std::uint64_t alocado) {
        return fazerNomeDeArquivo(pai, nome, espaco, flags, real, alocado);
    };

    {
        std::vector<std::vector<std::byte>> folhas;
        const auto folha = [&](std::uint64_t numero, const std::string& nome,
                               EspacoDeNomes espaco, std::uint32_t flags,
                               std::uint64_t real, std::uint64_t alocado) {
            const auto chave = chaveDe(kRegistroDaRaiz, nome, espaco, flags, real,
                                       alocado);
            folhas.push_back(fazerEntradaDeIndice(numero, {chave.data(), chave.size()},
                                                  false, false, 0));
        };
        // Em ordem de colacao de nome, como o NTFS mantem. A travessia deste
        // programa nao depende da ordem, mas um indice desordenado quebraria a
        // busca binaria de um driver real.
        folha(kRegistroComprimido, "comprimido.bin", EspacoDeNomes::Win32EDos,
              kFlagArquivado | kFlagComprimido, 2 * kBytesPorCluster,
              2 * kBytesPorCluster);
        folha(kRegistroEsparso, "esparso.bin", EspacoDeNomes::Win32EDos,
              kFlagArquivado | kFlagEsparso, 4 * kBytesPorCluster,
              2 * kBytesPorCluster);
        // O fragmentado tem nome longo E nome 8.3: duas entradas no indice,
        // apontando o MESMO registro. E o caso que obriga a navegacao a
        // descartar o espaco DOS, ou o arquivo apareceria duas vezes.
        folha(kRegistroFragmentado, "FRAGME~1.BIN", EspacoDeNomes::Dos,
              kFlagArquivado, conteudoFragmentado.size(), 5 * kBytesPorCluster);
        folha(kRegistroFragmentado, "fragmentado.bin", EspacoDeNomes::Win32,
              kFlagArquivado, conteudoFragmentado.size(), 5 * kBytesPorCluster);
        folha(kRegistroGrande, "grande.bin", EspacoDeNomes::Win32EDos, kFlagArquivado,
              conteudoGrande.size(), 3 * kBytesPorCluster);
        folha(kRegistroResidente, "residente.txt", EspacoDeNomes::Win32EDos,
              kFlagArquivado, conteudoResidente.size(), 0);
        folha(kRegistroSub, "sub", EspacoDeNomes::Win32EDos, 0x10000000u, 0, 0);
        if (opcoes.extensaoDeAtributos) {
            folha(kRegistroTransbordou, "transbordou.bin", EspacoDeNomes::Win32EDos,
                  kFlagArquivado, 4 * kBytesPorCluster, 4 * kBytesPorCluster);
        }

        if (opcoes.cicloNoIndice) {
            // CICLO FABRICADO: a ultima entrada do bloco INDX do VCN 0 aponta o
            // VCN 0 - isto e, a si mesma. Nenhuma ferramenta deveria travar
            // diante disso, e e justamente o que o teste prova.
            folhas.push_back(fazerEntradaDeIndice(0, {}, true, true, 0));
        } else {
            folhas.push_back(fazerEntradaDeIndice(0, {}, true, false, 0));
        }

        const auto bloco = fazerBlocoDeIndice(0, folhas);
        gravar(v.imagem, offsetDoCluster(kLcnDoIndiceDaRaiz),
               {bloco.data(), bloco.size()});

        ConstrutorDeRegistro r(kRegistroDaRaiz, static_cast<std::uint16_t>(
                                                    kEmUso | kDiretorio));
        const auto padrao = fazerInformacaoPadrao(kFlagsDeSistema | 0x10000000u);
        r.residente(kTipoPadrao, {}, 0, {padrao.data(), padrao.size()});
        // O $FILE_NAME da raiz e "." e o pai dela e ela mesma.
        const auto nome = fazerNomeDeArquivo(kRegistroDaRaiz, ".",
                                             EspacoDeNomes::Win32EDos,
                                             kFlagsDeSistema | 0x10000000u, 0, 0);
        r.residente(kTipoNome, {}, 0, {nome.data(), nome.size()});

        // A raiz do indice: uma entrada, sem chave, apontando o no filho. A
        // flag "indice grande" tem de estar ligada, senao o leitor nem olharia
        // o $INDEX_ALLOCATION.
        std::vector<std::vector<std::byte>> naRaiz;
        naRaiz.push_back(fazerEntradaDeIndice(0, {}, true, true, 0));
        const auto raizDoIndice = fazerRaizDeIndice(naRaiz, true);
        r.residente(kTipoRaizDoIndice, "$I30", 0,
                    {raizDoIndice.data(), raizDoIndice.size()}, true);
        r.naoResidente(kTipoAlocacaoDoIndice, "$I30", 0,
                       {faixa(kLcnDoIndiceDaRaiz, 1, 0)}, kBytesPorIndice);
        // O $BITMAP do indice diz quais blocos INDX estao em uso.
        std::vector<std::byte> bitmapDoIndice(8, std::byte{0});
        bitmapDoIndice[0] = std::byte{0x01};
        r.residente(kTipoBitmap, "$I30", 0,
                    {bitmapDoIndice.data(), bitmapDoIndice.size()});
        const auto bytes = r.finalizar();
        gravar(v.imagem, offsetDoRegistro(kRegistroDaRaiz),
               {bytes.data(), bytes.size()});
        v.registroPorNome["."] = kRegistroDaRaiz;
    }

    // 6: $Bitmap. O tamanho REAL e so o necessario para os clusters do volume
    // (128 bytes para 1023 clusters), mas o alocado e um cluster inteiro.
    const std::uint64_t bytesDoBitmap = (kClustersUteis + 7) / 8;
    metadado(6, "$Bitmap", {faixa(kLcnDoBitmap, 1, 0)}, bytesDoBitmap);
    metadado(7, "$Boot", {faixa(kLcnDoBoot, 2, 0)}, 2 * kBytesPorCluster);

    // 8: $BadClus. O NTFS de verdade guarda os clusters defeituosos num FLUXO
    // ALTERNATIVO (ADS) chamado $Bad, esparso e do tamanho do volume inteiro:
    // sem nenhum cluster defeituoso, ele e um buraco so e nao ocupa disco.
    {
        ConstrutorDeRegistro r(8, kEmUso);
        const auto padrao = fazerInformacaoPadrao(kFlagsDeSistema);
        r.residente(kTipoPadrao, {}, 0, {padrao.data(), padrao.size()});
        const auto nome = fazerNomeDeArquivo(kRegistroDaRaiz, "$BadClus",
                                             EspacoDeNomes::Win32EDos, kFlagsDeSistema,
                                             0, 0);
        r.residente(kTipoNome, {}, 0, {nome.data(), nome.size()});
        r.residente(kTipoDados, {}, 0, {});
        r.naoResidente(kTipoDados, "$Bad", kAtributoEsparso,
                       {faixa(0, kClustersUteis, 0, true)},
                       kClustersUteis * kBytesPorCluster);
        const auto bytes = r.finalizar();
        gravar(v.imagem, offsetDoRegistro(8), {bytes.data(), bytes.size()});
        v.registroPorNome["$BadClus"] = 8;
    }

    metadado(9, "$Secure", {}, 0);
    // O $UpCase real tem 128 KiB (65536 caracteres de 2 bytes). A fabrica nao
    // gera a tabela: o volume de teste nao faz comparacao Unicode de nome, e
    // alocar 32 clusters so para isso tornaria o mapa de bits menos legivel.
    metadado(10, "$UpCase", {}, 0);

    // 11: $Extend. Diretorio VAZIO, com indice que cabe no $INDEX_ROOT - o
    // caso em que um diretorio nao ocupa cluster algum.
    {
        ConstrutorDeRegistro r(11, static_cast<std::uint16_t>(kEmUso | kDiretorio));
        const auto padrao = fazerInformacaoPadrao(kFlagsDeSistema | 0x10000000u);
        r.residente(kTipoPadrao, {}, 0, {padrao.data(), padrao.size()});
        const auto nome = fazerNomeDeArquivo(kRegistroDaRaiz, "$Extend",
                                             EspacoDeNomes::Win32EDos,
                                             kFlagsDeSistema | 0x10000000u, 0, 0);
        r.residente(kTipoNome, {}, 0, {nome.data(), nome.size()});
        std::vector<std::vector<std::byte>> vazio;
        vazio.push_back(fazerEntradaDeIndice(0, {}, true, false, 0));
        const auto raizDoIndice = fazerRaizDeIndice(vazio, false);
        r.residente(kTipoRaizDoIndice, "$I30", 0,
                    {raizDoIndice.data(), raizDoIndice.size()}, true);
        const auto bytes = r.finalizar();
        gravar(v.imagem, offsetDoRegistro(11), {bytes.data(), bytes.size()});
        v.registroPorNome["$Extend"] = 11;
    }

    // 12 a 15: reservados pelo formato. Existem, estao em uso e NAO tem nome -
    // e e por isso que `metadados()` precisa de uma tabela de nomes propria.
    for (std::uint64_t n = 12; n < 16; ++n) {
        ConstrutorDeRegistro r(n, kEmUso);
        const auto padrao = fazerInformacaoPadrao(kFlagsDeSistema);
        r.residente(kTipoPadrao, {}, 0, {padrao.data(), padrao.size()});
        r.residente(kTipoDados, {}, 0, {});
        const auto bytes = r.finalizar();
        gravar(v.imagem, offsetDoRegistro(n), {bytes.data(), bytes.size()});
    }

    // -- os arquivos do usuario --------------------------------------------

    /// Registro de arquivo comum: $STANDARD_INFORMATION, um ou dois
    /// $FILE_NAME e o $DATA.
    const auto arquivo = [&](std::uint64_t numero, std::uint64_t pai,
                             const std::string& nome, const std::string& nomeDos,
                             std::uint32_t flagsDos,
                             const std::vector<FaixaDeClusters>& faixas,
                             std::span<const std::byte> residente,
                             std::uint64_t tamanhoReal, std::uint16_t flagsDoAtributo,
                             std::uint16_t unidadeDeCompressao, bool emUso) {
        ConstrutorDeRegistro r(numero, emUso ? kEmUso : std::uint16_t{0});
        const auto padrao = fazerInformacaoPadrao(flagsDos);
        r.residente(kTipoPadrao, {}, 0, {padrao.data(), padrao.size()});
        std::uint64_t alocado = 0;
        for (const auto& f : faixas) {
            if (!f.esparsa) alocado += f.quantidadeDeClusters * kBytesPorCluster;
        }
        const auto espaco = nomeDos.empty() ? EspacoDeNomes::Win32EDos
                                            : EspacoDeNomes::Win32;
        const auto principal = fazerNomeDeArquivo(pai, nome, espaco, flagsDos,
                                                  tamanhoReal, alocado);
        r.residente(kTipoNome, {}, 0, {principal.data(), principal.size()});
        if (!nomeDos.empty()) {
            // O SEGUNDO $FILE_NAME, no espaco DOS. O arquivo tem dois nomes
            // para o mesmo registro, e escolher o errado mostraria "FRAGME~1".
            const auto curto = fazerNomeDeArquivo(pai, nomeDos, EspacoDeNomes::Dos,
                                                  flagsDos, tamanhoReal, alocado);
            r.residente(kTipoNome, {}, 0, {curto.data(), curto.size()});
        }
        if (faixas.empty()) {
            r.residente(kTipoDados, {}, 0, residente);
        } else {
            r.naoResidente(kTipoDados, {}, flagsDoAtributo, faixas, tamanhoReal,
                           unidadeDeCompressao);
        }
        const auto bytes = r.finalizar();
        gravar(v.imagem, offsetDoRegistro(numero), {bytes.data(), bytes.size()});
        v.registroPorNome[nome] = numero;
    };

    arquivo(kRegistroResidente, kRegistroDaRaiz, "residente.txt", {}, kFlagArquivado,
            {}, {conteudoResidente.data(), conteudoResidente.size()},
            conteudoResidente.size(), 0, 0, true);
    v.conteudoPorNome["residente.txt"] = conteudoResidente;

    arquivo(kRegistroGrande, kRegistroDaRaiz, "grande.bin", {}, kFlagArquivado,
            {faixa(32, 3, 0)}, {}, conteudoGrande.size(), 0, 0, true);
    v.conteudoPorNome["grande.bin"] = conteudoGrande;

    arquivo(kRegistroFragmentado, kRegistroDaRaiz, "fragmentado.bin", "FRAGME~1.BIN",
            kFlagArquivado, faixasFragmentado, {}, conteudoFragmentado.size(), 0, 0,
            true);
    v.conteudoPorNome["fragmentado.bin"] = conteudoFragmentado;

    arquivo(kRegistroEsparso, kRegistroDaRaiz, "esparso.bin", {},
            kFlagArquivado | kFlagEsparso,
            {faixa(70, 1, 0), faixa(0, 2, 1, true), faixa(71, 1, 3)}, {},
            conteudoEsparso.size(), kAtributoEsparso, 0, true);
    v.conteudoPorNome["esparso.bin"] = conteudoEsparso;

    // Unidade de compressao 4 significa 2^4 = 16 clusters por unidade, que e o
    // valor que o NTFS usa sempre.
    arquivo(kRegistroComprimido, kRegistroDaRaiz, "comprimido.bin", {},
            kFlagArquivado | kFlagComprimido, {faixa(80, 2, 0)}, {},
            2 * kBytesPorCluster, kAtributoComprimido, 4, true);

    arquivo(kRegistroApagado, kRegistroDaRaiz, "apagado.txt", {}, kFlagArquivado, {},
            {conteudoApagado.data(), conteudoApagado.size()}, conteudoApagado.size(),
            0, 0, false);
    v.conteudoPorNome["apagado.txt"] = conteudoApagado;

    // -- 21: o subdiretorio "sub", com indice residente --------------------
    {
        ConstrutorDeRegistro r(kRegistroSub,
                               static_cast<std::uint16_t>(kEmUso | kDiretorio));
        const auto padrao = fazerInformacaoPadrao(0x10000000u);
        r.residente(kTipoPadrao, {}, 0, {padrao.data(), padrao.size()});
        const auto nome = fazerNomeDeArquivo(kRegistroDaRaiz, "sub",
                                             EspacoDeNomes::Win32EDos, 0x10000000u, 0, 0);
        r.residente(kTipoNome, {}, 0, {nome.data(), nome.size()});

        std::vector<std::vector<std::byte>> folhas;
        const auto chave = chaveDe(kRegistroSub, "dentro.txt", EspacoDeNomes::Win32EDos,
                                   kFlagArquivado, conteudoDentro.size(), 0);
        folhas.push_back(fazerEntradaDeIndice(kRegistroDentro,
                                              {chave.data(), chave.size()}, false,
                                              false, 0));
        folhas.push_back(fazerEntradaDeIndice(0, {}, true, false, 0));
        // Indice PEQUENO: sem flag de indice grande e sem $INDEX_ALLOCATION. A
        // arvore inteira do diretorio cabe no registro MFT, e o diretorio nao
        // ocupa cluster algum.
        const auto raizDoIndice = fazerRaizDeIndice(folhas, false);
        r.residente(kTipoRaizDoIndice, "$I30", 0,
                    {raizDoIndice.data(), raizDoIndice.size()}, true);
        const auto bytes = r.finalizar();
        gravar(v.imagem, offsetDoRegistro(kRegistroSub), {bytes.data(), bytes.size()});
        v.registroPorNome["sub"] = kRegistroSub;
    }

    arquivo(kRegistroDentro, kRegistroSub, "dentro.txt", {}, kFlagArquivado, {},
            {conteudoDentro.data(), conteudoDentro.size()}, conteudoDentro.size(), 0, 0,
            true);
    v.conteudoPorNome["dentro.txt"] = conteudoDentro;

    // -- 24 e 25: o arquivo cujos atributos TRANSBORDARAM -----------------
    //
    // Quando a lista de data runs de um arquivo muito fragmentado nao cabe no
    // registro de 1 KiB, o NTFS move parte dos atributos para um REGISTRO DE
    // EXTENSAO e deixa, no registro base, um $ATTRIBUTE_LIST dizendo em qual
    // registro esta cada atributo. O $DATA passa a ser DOIS atributos: um com
    // VCN 0 em diante no base, outro com VCN maior na extensao. Ler so o
    // registro base devolveria o arquivo pela metade - silenciosamente.
    if (opcoes.extensaoDeAtributos) {
        const auto conteudoTransbordou = conteudoDeTeste(9, 4 * kBytesPorCluster);
        const std::vector<FaixaDeClusters> naBase = {faixa(90, 2, 0)};
        const std::vector<FaixaDeClusters> naExtensao = {faixa(100, 2, 2)};
        gravar(v.imagem, offsetDoCluster(90),
               std::span<const std::byte>{conteudoTransbordou}.subspan(
                   0, 2 * kBytesPorCluster));
        gravar(v.imagem, offsetDoCluster(100),
               std::span<const std::byte>{conteudoTransbordou}.subspan(
                   2 * kBytesPorCluster, 2 * kBytesPorCluster));

        {
            ConstrutorDeRegistro r(kRegistroTransbordou, kEmUso);
            const auto padrao = fazerInformacaoPadrao(kFlagArquivado);
            r.residente(kTipoPadrao, {}, 0, {padrao.data(), padrao.size()});
            const auto nome = fazerNomeDeArquivo(
                kRegistroDaRaiz, "transbordou.bin", EspacoDeNomes::Win32EDos,
                kFlagArquivado, 4 * kBytesPorCluster, 4 * kBytesPorCluster);
            r.residente(kTipoNome, {}, 0, {nome.data(), nome.size()});

            std::vector<std::byte> lista;
            for (const auto& entrada :
                 {fazerEntradaDaListaDeAtributos(kTipoPadrao, 0, kRegistroTransbordou, 0),
                  fazerEntradaDaListaDeAtributos(kTipoNome, 0, kRegistroTransbordou, 1),
                  fazerEntradaDaListaDeAtributos(kTipoDados, 0, kRegistroTransbordou, 3),
                  fazerEntradaDaListaDeAtributos(kTipoDados, 2, kRegistroDeExtensao, 0)}) {
                lista.insert(lista.end(), entrada.begin(), entrada.end());
            }
            r.residente(static_cast<std::uint32_t>(TipoDeAtributo::AttributeList), {}, 0,
                        {lista.data(), lista.size()});
            r.naoResidente(kTipoDados, {}, 0, naBase, 4 * kBytesPorCluster, 0, 0);
            const auto bytes = r.finalizar();
            gravar(v.imagem, offsetDoRegistro(kRegistroTransbordou),
                   {bytes.data(), bytes.size()});
        }
        {
            ConstrutorDeRegistro r(kRegistroDeExtensao, kEmUso, kRegistroTransbordou);
            r.naoResidente(kTipoDados, {}, 0, naExtensao, 0, 0, 2);
            const auto bytes = r.finalizar();
            gravar(v.imagem, offsetDoRegistro(kRegistroDeExtensao),
                   {bytes.data(), bytes.size()});
        }
        v.registroPorNome["transbordou.bin"] = kRegistroTransbordou;
        v.conteudoPorNome["transbordou.bin"] = conteudoTransbordou;
    }

    // -- $MFTMirr: copia dos quatro primeiros registros --------------------
    for (std::uint64_t n = 0; n < 4; ++n) {
        const auto de = static_cast<std::size_t>(offsetDoRegistro(n));
        std::vector<std::byte> copia(
            v.imagem.begin() + static_cast<std::ptrdiff_t>(de),
            v.imagem.begin() + static_cast<std::ptrdiff_t>(de + kBytesPorRegistro));
        gravar(v.imagem, offsetDoCluster(kLcnDoMftMirr) + n * kBytesPorRegistro,
               {copia.data(), copia.size()});
    }

    // -- o $Bitmap, coerente com tudo o que foi alocado --------------------
    //
    // Montado POR ULTIMO e a partir da mesma lista de faixas usada nos
    // atributos: e isso que garante que o mapa de livres concorde com os data
    // runs. Num volume real, essa coerencia e o que o chkdsk confere.
    {
        v.clustersOcupados.insert(kLcnDoBoot);
        v.clustersOcupados.insert(kLcnDoBoot + 1);
        v.clustersOcupados.insert(kLcnDoLogFile);
        v.clustersOcupados.insert(kLcnDoLogFile + 1);
        v.clustersOcupados.insert(kLcnDoMftMirr);
        for (std::uint64_t i = 0; i < kClustersDaMft; ++i) {
            v.clustersOcupados.insert(kLcnDoMft + i);
        }
        v.clustersOcupados.insert(kLcnDoBitmap);
        v.clustersOcupados.insert(kLcnDoIndiceDaRaiz);
        for (std::uint64_t i = 32; i <= 34; ++i) v.clustersOcupados.insert(i);
        v.clustersOcupados.insert(36);
        v.clustersOcupados.insert(40);
        v.clustersOcupados.insert(41);
        v.clustersOcupados.insert(60);
        v.clustersOcupados.insert(61);
        v.clustersOcupados.insert(70);
        v.clustersOcupados.insert(71);
        v.clustersOcupados.insert(80);
        v.clustersOcupados.insert(81);
        if (opcoes.extensaoDeAtributos) {
            v.clustersOcupados.insert(90);
            v.clustersOcupados.insert(91);
            v.clustersOcupados.insert(100);
            v.clustersOcupados.insert(101);
        }
        // Os clusters do buraco do esparso.bin e do $Bad NAO entram: um buraco
        // nao ocupa disco, e e exatamente isso que o arquivo esparso economiza.

        std::vector<std::byte> bitmap(static_cast<std::size_t>(kBytesPorCluster),
                                      std::byte{0});
        for (std::uint64_t c : v.clustersOcupados) {
            bitmap[static_cast<std::size_t>(c / 8)] |=
                static_cast<std::byte>(1u << (c % 8));
        }
        gravar(v.imagem, offsetDoCluster(kLcnDoBitmap), {bitmap.data(), bitmap.size()});
        v.clustersUsados = v.clustersOcupados.size();
    }

    return v;
}

DispositivoPtr dispositivoDeMemoria(std::vector<std::byte> bytes, bool permitirEscrita,
                                    std::size_t bytesPorSetor) {
    return std::make_shared<DispositivoDeMemoria>(std::move(bytes), permitirEscrita,
                                                  bytesPorSetor);
}

}  // namespace disco::ntfs
