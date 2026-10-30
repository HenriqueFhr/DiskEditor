#pragma once
// ---------------------------------------------------------------------------
// disco/arquivos/fat32.hpp  -  CAMADA 3: FAT32 / VFAT
//
// A FAT32 e a realizacao literal da ALOCACAO ENCADEADA da unidade de gerencia
// de arquivos: a tabela de alocacao e um vetor em que a entrada do cluster N
// guarda o NUMERO DO PROXIMO cluster do arquivo. Ler um arquivo e percorrer
// essa lista; e por isso que o slide diz que a alocacao encadeada "so permite
// o acesso sequencial desses blocos".
//
// Tres armadilhas da estrutura justificam quase todo o cuidado deste modulo, e
// estao comentadas nos pontos onde aparecem:
//
//  1. a entrada da FAT32 tem 32 bits, mas apenas os 28 BITS BAIXOS sao o
//     numero do cluster - os 4 altos sao reservados e podem vir com lixo;
//  2. apagar um arquivo troca o PRIMEIRO BYTE DO NOME por 0xE5 e libera a
//     cadeia na FAT; o conteudo fica no disco, e o primeiro caractere do nome
//     fica perdido para sempre;
//  3. o nome longo (VFAT) nao esta na entrada do arquivo: vem em entradas
//     extras de atributo 0x0F, em UTF-16, em ORDEM INVERSA, amarradas a
//     entrada curta por uma SOMA DE VERIFICACAO do nome 8.3. Sem conferir essa
//     soma, um nome longo orfao (restos de um arquivo apagado) seria atribuido
//     ao arquivo errado.
//
// E ha uma quarta, que nao e da estrutura e sim da especificacao: o TIPO DE
// FAT (12, 16 ou 32) e determinado pela CONTAGEM DE CLUSTERS DE DADOS, nunca
// pela string `BS_FilSysType`, que e meramente informativa.
// ---------------------------------------------------------------------------

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "disco/arquivos/sistema_arquivos.hpp"
#include "disco/dispositivo/dispositivo.hpp"

namespace disco {

// ---------------------------------------------------------------------------
// Constantes da estrutura de disco
// ---------------------------------------------------------------------------

/// Apenas os 28 bits baixos de uma entrada da FAT32 sao o numero do cluster.
/// Os 4 bits altos sao reservados: o slide 16 observa que a FAT32 "usa 28 bits
/// de enderecamento (nao 32)", e e por isso que toda leitura da tabela passa
/// por esta mascara.
inline constexpr std::uint32_t kFatMascara28Bits   = 0x0FFFFFFFu;
inline constexpr std::uint32_t kFatEntradaLivre    = 0x00000000u;
inline constexpr std::uint32_t kFatEntradaReservada = 0x00000001u;
/// Cluster marcado como defeituoso pelo proprio sistema de arquivos.
inline constexpr std::uint32_t kFatClusterDefeituoso = 0x0FFFFFF7u;
/// Qualquer valor >= este marca FIM DE CADEIA (EOC). Nao se compara por
/// igualdade com 0x0FFFFFFF: formatadores diferentes gravam valores diferentes
/// na faixa 0x0FFFFFF8..0x0FFFFFFF, e todos significam o mesmo.
inline constexpr std::uint32_t kFatFimDeCadeia      = 0x0FFFFFF8u;

/// Menor cluster que pertence a area de dados. Os clusters 0 e 1 nao existem
/// fisicamente: as duas primeiras entradas da FAT guardam o descritor de midia
/// e um marcador reservado.
inline constexpr Cluster kPrimeiroClusterDeDados = 2;

inline constexpr std::uint8_t kAtrSomenteLeitura = 0x01;
inline constexpr std::uint8_t kAtrOculto         = 0x02;
inline constexpr std::uint8_t kAtrSistema        = 0x04;
inline constexpr std::uint8_t kAtrRotuloDeVolume = 0x08;
inline constexpr std::uint8_t kAtrDiretorio      = 0x10;
inline constexpr std::uint8_t kAtrArquivo        = 0x20;   ///< flag de backup
/// Atributo das entradas de NOME LONGO (VFAT). O valor nao e um bit novo: e a
/// combinacao R|H|S|V, escolhida justamente porque um sistema antigo que nao
/// conhece o VFAT ignora a entrada (rotulo de volume oculto de sistema).
inline constexpr std::uint8_t kAtrNomeLongo      = 0x0F;
inline constexpr std::uint8_t kMascaraDeAtributos = 0x3F;

/// Primeiro byte do nome quando a entrada foi LIBERADA pela exclusao.
inline constexpr std::uint8_t kMarcaDeApagado   = 0xE5;
/// Primeiro byte zero: fim do diretorio - nao ha mais entradas depois.
inline constexpr std::uint8_t kFimDoDiretorio   = 0x00;
/// 0x05 no primeiro byte representa o caractere 0xE5 de verdade (japones), que
/// nao pode ser gravado porque colidiria com a marca de apagado.
inline constexpr std::uint8_t kNomeComecaCom0xE5 = 0x05;

inline constexpr std::size_t kTamanhoDaEntrada = 32;
/// Bit 0x40 do primeiro byte de uma entrada LFN: ela e a ULTIMA do nome, e por
/// isso a PRIMEIRA a aparecer no disco (as entradas vem em ordem inversa).
inline constexpr std::uint8_t kLfnUltimaEntrada = 0x40;
/// Cada entrada LFN carrega 13 unidades UTF-16 do nome, em tres pedacos.
inline constexpr std::size_t kCaracteresPorEntradaLfn = 13;

/// Contagens de cluster que a especificacao da Microsoft usa para decidir o
/// tipo de FAT. Sao os unicos numeros que valem: a string BS_FilSysType nao.
inline constexpr std::uint64_t kMaxClustersFat12 = 4084;
inline constexpr std::uint64_t kMaxClustersFat16 = 65524;

enum class TipoDeFat { Fat12, Fat16, Fat32 };
[[nodiscard]] const char* nomeDoTipoDeFat(TipoDeFat t);

// ---------------------------------------------------------------------------
// BPB - BIOS Parameter Block (setor de boot do volume)
// ---------------------------------------------------------------------------

/// Os campos do setor de boot, com os nomes oficiais da especificacao em
/// comentario. Nada aqui e lido sobrepondo um struct ao buffer: os campos do
/// BPB nao sao alinhados (`BPB_BytsPerSec` esta no offset 11), e o padding que
/// o compilador inseriria tornaria a leitura errada.
struct Bpb {
    // --- comum a FAT12 / FAT16 / FAT32 -----------------------------------
    std::uint8_t  saltoDeBoot[3]{};          ///<  0  BS_jmpBoot
    std::string   nomeOem;                   ///<  3  BS_OEMName (informativo)
    std::uint16_t bytesPorSetor{0};          ///< 11  BPB_BytsPerSec
    std::uint8_t  setoresPorCluster{0};      ///< 13  BPB_SecPerClus
    std::uint16_t setoresReservados{0};      ///< 14  BPB_RsvdSecCnt
    std::uint8_t  numeroDeFats{0};           ///< 16  BPB_NumFATs
    std::uint16_t entradasDaRaizFat16{0};    ///< 17  BPB_RootEntCnt (0 na FAT32)
    std::uint16_t totalDeSetores16{0};       ///< 19  BPB_TotSec16   (0 na FAT32)
    std::uint8_t  descritorDeMidia{0};       ///< 21  BPB_Media
    std::uint16_t setoresPorFat16{0};        ///< 22  BPB_FATSz16    (0 na FAT32)
    std::uint16_t setoresPorTrilha{0};       ///< 24  BPB_SecPerTrk  (legado CHS)
    std::uint16_t numeroDeCabecas{0};        ///< 26  BPB_NumHeads   (legado CHS)
    std::uint32_t setoresOcultos{0};         ///< 28  BPB_HiddSec
    std::uint32_t totalDeSetores32{0};       ///< 32  BPB_TotSec32

    // --- extensao exclusiva da FAT32 --------------------------------------
    std::uint32_t setoresPorFat32{0};        ///< 36  BPB_FATSz32
    std::uint16_t sinalizadoresDeFat{0};     ///< 40  BPB_ExtFlags
    std::uint16_t versaoDoSistema{0};        ///< 42  BPB_FSVer
    std::uint32_t clusterDaRaiz{0};          ///< 44  BPB_RootClus
    std::uint16_t setorDoFsInfo{0};          ///< 48  BPB_FSInfo
    std::uint16_t setorDeBootDeReserva{0};   ///< 50  BPB_BkBootSec
    std::uint8_t  numeroDaUnidade{0};        ///< 64  BS_DrvNum
    std::uint8_t  assinaturaEstendida{0};    ///< 66  BS_BootSig (0x29)
    std::uint32_t numeroDeSerie{0};          ///< 67  BS_VolID
    std::string   rotulo;                    ///< 71  BS_VolLab  (11 bytes)
    std::string   tipoDeclarado;             ///< 82  BS_FilSysType (NAO e o tipo)
    std::uint16_t assinatura{0};             ///< 510 0xAA55

    /// Setores de UMA copia da FAT.
    [[nodiscard]] std::uint32_t setoresDeFat() const {
        return setoresPorFat16 != 0 ? static_cast<std::uint32_t>(setoresPorFat16)
                                    : setoresPorFat32;
    }
    [[nodiscard]] std::uint64_t totalDeSetores() const {
        return totalDeSetores16 != 0 ? static_cast<std::uint64_t>(totalDeSetores16)
                                     : static_cast<std::uint64_t>(totalDeSetores32);
    }
    /// Area reservada + as copias da FAT. Na FAT32 nao ha diretorio raiz de
    /// tamanho fixo: a raiz e um arquivo comum, no cluster `clusterDaRaiz` -
    /// e o "aloca o diretorio raiz em qualquer parte do disco" do slide 16.
    [[nodiscard]] std::uint32_t primeiroSetorDeDados() const {
        return static_cast<std::uint32_t>(setoresReservados) +
               static_cast<std::uint32_t>(numeroDeFats) * setoresDeFat();
    }
    [[nodiscard]] std::uint64_t setoresDeDados() const {
        const std::uint64_t total = totalDeSetores();
        const std::uint64_t antes = primeiroSetorDeDados();
        return total > antes ? total - antes : 0;
    }
    /// A CONTAGEM DE CLUSTERS DE DADOS. E este numero - e so ele - que decide
    /// se o volume e FAT12, FAT16 ou FAT32.
    [[nodiscard]] std::uint64_t contagemDeClusters() const {
        return setoresPorCluster == 0 ? 0 : setoresDeDados() / setoresPorCluster;
    }
    /// Maior cluster valido. Os clusters validos sao [2, ultimoCluster()].
    [[nodiscard]] Cluster ultimoCluster() const {
        return contagemDeClusters() + kPrimeiroClusterDeDados - 1;
    }
    [[nodiscard]] std::uint32_t bytesPorCluster() const {
        return static_cast<std::uint32_t>(bytesPorSetor) * setoresPorCluster;
    }
    [[nodiscard]] TipoDeFat tipo() const {
        const std::uint64_t n = contagemDeClusters();
        if (n <= kMaxClustersFat12) return TipoDeFat::Fat12;
        if (n <= kMaxClustersFat16) return TipoDeFat::Fat16;
        return TipoDeFat::Fat32;
    }
    /// Primeiro setor da copia `indice` da FAT (0 = FAT1, 1 = FAT2).
    [[nodiscard]] Lba primeiroSetorDaFat(std::uint32_t indice) const {
        return static_cast<Lba>(setoresReservados) +
               static_cast<Lba>(indice) * setoresDeFat();
    }
};

/// Decodifica o setor de boot e EXIGE que o volume seja FAT32.
/// Lanca `ErroDeEstrutura` em qualquer outro caso - e disso que `montar()`
/// depende para seguir para o proximo candidato.
[[nodiscard]] Bpb decodificarBpb(std::span<const std::byte> setorDeBoot);

/// A mesma decodificacao, campo a campo, para a tela de informacao: nome
/// oficial, offset, tamanho, valor formatado e observacao.
[[nodiscard]] std::vector<InfoVolume::Campo> descreverBpb(
    const Bpb& bpb, std::span<const std::byte> setorDeBoot);

// ---------------------------------------------------------------------------
// FSInfo - setor 1 do volume
// ---------------------------------------------------------------------------

/// O FSInfo e um CACHE, nao a verdade: a especificacao diz explicitamente que
/// os dois contadores podem estar errados e que a FAT e quem manda. O programa
/// le os dois e relata divergencia - e a mesma ideia de informacao redundante
/// que justifica FAT1 e FAT2.
struct FsInfo {
    bool presente{false};
    bool assinaturasValidas{false};
    std::uint32_t assinaturaInicial{0};      ///< 0   FSI_LeadSig  "RRaA"
    std::uint32_t assinaturaDoMeio{0};       ///< 484 FSI_StrucSig "rrAa"
    std::uint32_t clustersLivres{0};         ///< 488 FSI_Free_Count
    std::uint32_t proximoClusterLivre{0};    ///< 492 FSI_Nxt_Free
    std::uint32_t assinaturaFinal{0};        ///< 508 FSI_TrailSig 0xAA550000
    Lba setor{0};
};

[[nodiscard]] FsInfo decodificarFsInfo(std::span<const std::byte> setor);
[[nodiscard]] std::vector<InfoVolume::Campo> descreverFsInfo(const FsInfo& fsi);

// ---------------------------------------------------------------------------
// Cadeia de clusters
// ---------------------------------------------------------------------------

/// O resultado de percorrer a lista encadeada. Um volume corrompido pode ter
/// cadeia CIRCULAR ou ponteiro para cluster inexistente; nos dois casos o
/// percurso para e RELATA, em vez de travar o programa (regra 4 da
/// arquitetura: estrutura invalida nao lanca, relata).
struct CadeiaDeClusters {
    std::vector<Cluster> clusters;
    bool circular{false};               ///< um cluster se repetiu
    bool foraDeFaixa{false};            ///< ponteiro para cluster inexistente
    bool defeituoso{false};             ///< 0x0FFFFFF7 no meio da cadeia
    bool terminouEmFimDeCadeia{false};  ///< terminou em EOC, como deveria
};

/// Resultado da comparacao entre FAT1 e FAT2 - a "copia de seguranca da
/// propria FAT" do slide 16, verificada em vez de apenas afirmada.
struct ComparacaoDeFats {
    bool comparada{false};
    bool iguais{false};
    std::uint64_t entradasDivergentes{0};
    Cluster primeiraDivergencia{0};
};

// ---------------------------------------------------------------------------
// VolumeFAT32
// ---------------------------------------------------------------------------

class VolumeFAT32 final : public SistemaDeArquivos {
public:
    /// Monta o volume. `volume` deve ter o LBA 0 no setor de boot da particao.
    /// Lanca `ErroDeEstrutura` se o volume nao for FAT32.
    explicit VolumeFAT32(DispositivoPtr volume);

    // -- interface da camada 3 ---------------------------------------------
    [[nodiscard]] const InfoVolume& info() const override { return info_; }

    [[nodiscard]] std::vector<EntradaDeDiretorio> listar(
        const std::string& caminho, bool incluirApagados = false) override;
    [[nodiscard]] std::optional<EntradaDeDiretorio> localizar(
        const std::string& caminho) override;
    [[nodiscard]] std::vector<FaixaDeClusters> faixasDe(
        const EntradaDeDiretorio& entrada) override;
    [[nodiscard]] std::vector<std::byte> ler(const EntradaDeDiretorio& entrada,
                                             std::uint64_t offset = 0,
                                             std::uint64_t tamanho = 0) override;
    void escrever(const EntradaDeDiretorio& entrada, std::uint64_t offset,
                  std::span<const std::byte> dados) override;
    [[nodiscard]] Lba lbaDoCluster(Cluster cluster) const override;
    [[nodiscard]] Cluster clusterDoLba(Lba lba) const override;
    [[nodiscard]] bool clusterLivre(Cluster cluster) override;
    [[nodiscard]] EspacoLivre espacoLivre() override;
    [[nodiscard]] DonoDoCluster donoDoCluster(
        Cluster cluster,
        const std::function<bool(std::uint64_t, std::uint64_t)>& aoProgresso = {})
        override;
    void percorrerTudo(
        const std::function<bool(const EntradaDeDiretorio&)>& visitar) override;
    [[nodiscard]] std::vector<EntradaDeDiretorio> metadados() override;
    [[nodiscard]] std::vector<FaixaProtegida> faixasVitais() const override;

    // -- o que so a FAT32 sabe responder -----------------------------------
    [[nodiscard]] const Bpb& bpb() const { return bpb_; }
    [[nodiscard]] const FsInfo& fsinfo() const { return fsinfo_; }
    [[nodiscard]] const std::vector<InfoVolume::Campo>& camposDoFsInfo() const {
        return camposDoFsInfo_;
    }
    /// Problemas encontrados na montagem e nas leituras (estrutura invalida
    /// relatada, nao lancada).
    [[nodiscard]] const std::vector<std::string>& avisos() const { return avisos_; }

    /// Le uma entrada da FAT, ja mascarada para 28 bits. Le a tabela em
    /// BLOCOS e guarda em cache: a FAT de um volume de 2 TB tem 512 MiB e nao
    /// caberia confortavelmente de uma vez na memoria.
    [[nodiscard]] std::uint32_t entradaDaFat(Cluster cluster);
    /// LBA do setor que contem a entrada de `cluster` na copia `copia` da FAT.
    /// E o que permite ao editor hexadecimal mostrar o ponteiro encadeado.
    [[nodiscard]] Lba lbaDaEntradaDaFat(Cluster cluster, std::uint32_t copia = 0) const;
    [[nodiscard]] static std::string descricaoDaEntradaDaFat(std::uint32_t valor);
    /// Percorre a lista encadeada a partir de `primeiro`, com protecao contra
    /// ciclo e contra cluster fora de faixa.
    [[nodiscard]] CadeiaDeClusters cadeiaDe(Cluster primeiro);
    /// Compara FAT1 com FAT2 entrada por entrada.
    [[nodiscard]] ComparacaoDeFats compararFats();

private:
    // leitura de diretorio (diretorio.cpp)
    [[nodiscard]] std::vector<EntradaDeDiretorio> lerDiretorio(
        Cluster clusterDoDiretorio, const std::string& caminhoDoDiretorio,
        bool incluirApagados);
    [[nodiscard]] EntradaDeDiretorio entradaDaRaiz() const;
    /// O rotulo gravado na entrada de rotulo do diretorio raiz - que e o valor
    /// autoritativo, e nao o BS_VolLab do setor de boot.
    [[nodiscard]] std::optional<std::string> rotuloDoDiretorioRaiz();
    [[nodiscard]] std::optional<Cluster> clusterDoCaminho(const std::string& caminho);
    [[nodiscard]] std::uint64_t tamanhoAlocadoDe(Cluster primeiro,
                                                 std::uint64_t tamanhoEmBytes);
    void anotar(std::string aviso);

    [[nodiscard]] bool clusterValido(Cluster c) const {
        return c >= kPrimeiroClusterDeDados && c <= bpb_.ultimoCluster();
    }
    /// Clusters do diretorio raiz, para `donoDoCluster` saber reconhece-los.
    [[nodiscard]] bool pertenceAoDiretorioRaiz(Cluster c);

    DispositivoPtr volume_;
    Bpb bpb_{};
    FsInfo fsinfo_{};
    InfoVolume info_{};
    std::vector<InfoVolume::Campo> camposDoFsInfo_;
    std::vector<std::string> avisos_;

    // Cache da FAT, em blocos de `kSetoresPorBlocoDaFat` setores. A regiao e
    // compartilhada por todas as tarefas: por isso a trava.
    static constexpr std::uint32_t kSetoresPorBlocoDaFat = 64;
    static constexpr std::size_t kMaxBlocosEmCache = 64;
    std::unordered_map<std::uint32_t, std::vector<std::byte>> blocosDaFat_;
    std::deque<std::uint32_t> ordemDosBlocos_;   ///< FIFO de substituicao
    std::mutex travaDaFat_;
};

// ---------------------------------------------------------------------------
// Fabrica de imagem de teste (fabrica.cpp)
//
// Gera uma imagem FAT32 valida BYTE A BYTE, sem mkfs, format ou qualquer
// ferramenta externa. E a base de todos os testes do projeto - inclusive dos
// outros modulos -, e tambem uma demonstracao: quem sabe escrever a estrutura
// sabe le-la.
// ---------------------------------------------------------------------------

/// Codifica a data no formato de 16 bits da FAT: ano-1980 (7b) | mes (4b) |
/// dia (5b).
[[nodiscard]] constexpr std::uint16_t codificarDataFat(int ano, int mes, int dia) {
    return static_cast<std::uint16_t>(((ano - 1980) << 9) | (mes << 5) | dia);
}
/// Codifica a hora: hora (5b) | minuto (6b) | segundo/2 (5b). O segundo e
/// dividido por dois porque a FAT so tem resolucao de 2 segundos - economia de
/// bits tipica de 1980.
[[nodiscard]] constexpr std::uint16_t codificarHoraFat(int hora, int minuto,
                                                       int segundo) {
    return static_cast<std::uint16_t>((hora << 11) | (minuto << 5) | (segundo / 2));
}

struct ParametrosDaImagemFat32 {
    std::uint64_t tamanhoEmBytes{64ull * 1024 * 1024};
    std::size_t   bytesPorSetor{512};
    std::uint32_t setoresPorCluster{1};
    /// A particao nao comeca no setor 0 (ali fica o MBR). 2048 setores = 1 MiB,
    /// o alinhamento que evita leitura-e-regravacao extra em memoria flash.
    Lba           primeiroSetorDaParticao{2048};
    std::uint16_t setoresReservados{32};
    std::uint8_t  numeroDeFats{2};
    std::string   rotulo{"DISKEDITOR"};
    std::uint32_t numeroDeSerie{0x1A2B3C4Du};
    bool          comMbr{true};
    /// Data e hora fixas em todas as entradas, para que os testes possam
    /// conferir o valor exato decodificado.
    std::uint16_t dataFat{codificarDataFat(2026, 10, 29)};
    std::uint16_t horaFat{codificarHoraFat(12, 34, 56)};
};

/// Um arquivo que a fabrica gravou, com tudo o que o teste precisa conferir.
struct ArquivoDaImagem {
    std::string caminho;                 ///< "\\SUBPASTA\\ANINHADO.TXT"
    std::string nome;                    ///< nome longo, se houver
    std::string nomeCurto;               ///< 8.3
    std::uint8_t atributos{0};
    bool ehDiretorio{false};
    bool apagado{false};
    bool fragmentado{false};
    std::uint64_t tamanho{0};
    std::vector<Cluster> clusters;       ///< na ordem da cadeia
    std::vector<std::byte> conteudo;     ///< exatamente o que foi gravado
};

/// Tudo o que a fabrica decidiu, para o teste conferir o BPB campo a campo
/// contra os valores realmente gravados.
struct RelatoDaImagemFat32 {
    std::size_t   bytesPorSetor{0};
    std::uint32_t setoresPorCluster{0};
    std::uint64_t totalDeSetoresDoDisco{0};
    Lba           primeiroSetorDaParticao{0};
    std::uint64_t setoresDaParticao{0};
    std::uint16_t setoresReservados{0};
    std::uint8_t  numeroDeFats{0};
    std::uint32_t setoresPorFat{0};
    std::uint32_t primeiroSetorDeDadosRelativo{0};
    std::uint64_t totalDeClusters{0};
    Cluster       clusterDaRaiz{0};
    std::uint16_t setorDoFsInfo{0};
    std::uint16_t setorDeBootDeReserva{0};
    std::string   rotulo;
    std::uint32_t numeroDeSerie{0};
    std::uint16_t dataFat{0};
    std::uint16_t horaFat{0};
    std::string   dataHoraDasEntradas;   ///< "2026-10-29 12:34:56"
    std::uint32_t clustersLivresNoFsInfo{0};
    std::uint32_t proximoClusterLivreNoFsInfo{0};
    std::vector<ArquivoDaImagem> arquivos;
    /// Um cluster que a fabrica garantidamente deixou LIVRE, para o teste de
    /// `donoDoCluster`.
    Cluster clusterLivreConhecido{0};
    /// Descricao, em texto, do que a imagem contem - para o relatorio e para a
    /// saida do comando que a gera.
    std::vector<std::string> descricao;

    [[nodiscard]] const ArquivoDaImagem* porCaminho(const std::string& caminho) const;
};

/// Gera a imagem inteira em memoria. Nao toca em arquivo algum: quem decide
/// onde os bytes vao parar e o chamador.
[[nodiscard]] std::vector<std::byte> gerarImagemFat32(
    const ParametrosDaImagemFat32& parametros, RelatoDaImagemFat32* relato = nullptr);

/// Grava a imagem gerada em um dispositivo da camada 1 ja aberto para escrita
/// (uma imagem .img, um pendrive). O dispositivo precisa ter setores
/// suficientes.
void gravarImagemFat32(Dispositivo& destino, const ParametrosDaImagemFat32& parametros,
                       RelatoDaImagemFat32* relato = nullptr);

/// Um `Dispositivo` sobre um vetor de bytes em memoria. Nao e um atalho para
/// burlar a camada 1: nao existe hospedeiro envolvido - sao bytes de um vetor.
/// Esta aqui para que o teste de QUALQUER modulo tenha um volume FAT32 valido
/// sem criar arquivo em disco.
[[nodiscard]] DispositivoPtr dispositivoDeMemoria(std::vector<std::byte> bytes,
                                                  std::string descricao,
                                                  std::size_t bytesPorSetor = 512,
                                                  bool permitirEscrita = true);

/// Atalho: gera a imagem de teste e devolve o DISCO INTEIRO (com MBR) como
/// dispositivo em memoria. Para chegar ao volume, use `recortarVolume` com
/// `relato.primeiroSetorDaParticao`.
[[nodiscard]] DispositivoPtr criarImagemFat32DeTeste(
    const ParametrosDaImagemFat32& parametros = {},
    RelatoDaImagemFat32* relato = nullptr);

}  // namespace disco
