#pragma once
// ---------------------------------------------------------------------------
// disco/arquivos/ntfs.hpp  -  CAMADA 3: NTFS
//
// No NTFS, TUDO E ARQUIVO - inclusive as estruturas do proprio sistema de
// arquivos. Nao existe "area da FAT" nem "area do diretorio raiz": existe a
// MFT (Master File Table), um vetor de registros de tamanho fixo, e cada
// registro descreve um arquivo como uma LISTA DE ATRIBUTOS de tamanho
// variavel. O nome e um atributo; o conteudo e um atributo; o indice de um
// diretorio e um atributo. Os 16 primeiros registros descrevem a propria
// infraestrutura: $MFT (0), $MFTMirr (1), $LogFile (2, o journaling do
// slide 16), $Volume (3), $AttrDef (4), a raiz (5), $Bitmap (6, o mapa de
// blocos livres), $Boot (7), $BadClus (8), $Secure (9), $UpCase (10),
// $Extend (11).
//
// Tres decisoes do formato surpreendem quem le a especificacao pela primeira
// vez, e cada uma delas tem um comentario proprio no codigo:
//
//  1. FIXUP (update sequence array). Os ultimos 2 bytes de CADA setor de um
//     registro MFT (e de cada bloco de indice INDX) nao contem dado: contem
//     uma copia do numero de sequencia de atualizacao do registro. Os bytes
//     verdadeiros estao guardados num vetor no cabecalho. Isso existe para
//     detectar uma escrita que o disco interrompeu no meio (write torn): se um
//     setor nao foi gravado, o numero de sequencia dele nao bate. E o
//     mecanismo de integridade que da base ao journaling do $LogFile - e e
//     obrigatorio desfazer isso ANTES de interpretar qualquer campo, sob pena
//     de corromper silenciosamente o fim de cada setor.
//
//  2. CODIFICACAO COM SINAL de tamanhos no setor de boot. O tamanho do
//     registro MFT e o do bloco de indice sao um byte COM SINAL: positivo
//     significa "em clusters", NEGATIVO significa 2^|v| bytes. Num volume com
//     cluster de 4 KiB e registro de 1 KiB o campo vale 0xF6 = -10, isto e,
//     2^10 = 1024 bytes. O mesmo truque aparece em setores por cluster.
//
//  3. DATA RUNS com deslocamento RELATIVO E COM SINAL. A lista de extensoes
//     de um atributo nao residente guarda, para cada run, o comprimento (sem
//     sinal) e o deslocamento do LCN em relacao ao run ANTERIOR, com sinal -
//     um arquivo pode "voltar" no disco. Deslocamento ausente (zero bytes de
//     largura) significa BURACO de arquivo esparso, que nao ocupa disco.
//
// Este modulo e tambem o unico do trabalho que precisa fabricar o seu proprio
// meio de teste: o `C:` deste computador e NTFS, mas abrir
// \\.\PhysicalDrive0 exige privilegio de administrador. Por isso
// `fabricarVolumeNtfsDeTeste()` monta, byte a byte, um volume NTFS minimo mas
// valido - o que obriga a entender cada campo de cada estrutura.
// ---------------------------------------------------------------------------

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "disco/arquivos/sistema_arquivos.hpp"
#include "disco/nucleo/bytes.hpp"

namespace disco {

/// Estruturas cruas do NTFS, decodificadas. Ficam em sub-namespace porque sao
/// vocabulario do formato, nao da interface comum da camada 3.
namespace ntfs {

// ---------------------------------------------------------------------------
// Setor de boot ($Boot, registro MFT 7)
// ---------------------------------------------------------------------------

/// O setor de boot do NTFS decodificado campo a campo.
struct SetorDeBoot {
    std::string oem;                        ///< "NTFS    " no deslocamento 3
    std::uint16_t bytesPorSetor{0};
    std::uint8_t setoresPorClusterBruto{0}; ///< como esta no disco
    std::uint32_t setoresPorCluster{0};     ///< ja decodificado (ver observacao)
    std::uint8_t descritorDeMidia{0};
    std::uint64_t totalDeSetores{0};
    std::uint64_t lcnDoMft{0};
    std::uint64_t lcnDoMftMirr{0};
    std::int8_t descritorDoRegistroMft{0};  ///< byte cru, com sinal
    std::uint32_t bytesPorRegistroMft{0};   ///< ja decodificado
    std::int8_t descritorDoIndice{0};
    std::uint32_t bytesPorRegistroDeIndice{0};
    std::uint64_t numeroDeSerie{0};
    bool assinaturaDeBootPresente{false};   ///< 0x55AA no fim do setor

    /// Campos na ordem do disco, para a tela de decodificacao.
    std::vector<InfoVolume::Campo> campos;
    /// Incoerencias encontradas. Regra 4 da arquitetura: relatar, nao lancar.
    std::vector<std::string> achados;

    [[nodiscard]] std::uint32_t bytesPorCluster() const {
        return static_cast<std::uint32_t>(bytesPorSetor) * setoresPorCluster;
    }
    [[nodiscard]] std::string numeroDeSerieTexto() const;
};

/// Decodifica o setor de boot. Lanca `ErroDeEstrutura` se a assinatura "NTFS"
/// nao estiver no lugar ou se um campo essencial for impossivel - `montar()`
/// depende dessa recusa para identificar o sistema de arquivos pelo conteudo.
[[nodiscard]] SetorDeBoot lerSetorDeBoot(std::span<const std::byte> setor);

/// Decodifica um campo de tamanho na convencao com sinal do NTFS: positivo
/// significa "esta quantidade de clusters"; negativo significa 2^|v| bytes.
[[nodiscard]] std::uint32_t tamanhoComSinal(std::int8_t bruto,
                                            std::uint32_t bytesPorCluster);

// ---------------------------------------------------------------------------
// Registro MFT e fixup
// ---------------------------------------------------------------------------

/// Resultado da aplicacao do fixup (update sequence array) sobre um registro.
struct ResultadoDeFixup {
    bool aplicado{false};
    std::uint16_t numeroDeSequencia{0};
    std::size_t setoresCorrigidos{0};
    /// Setores cujo fim NAO continha o numero de sequencia esperado. Cada um
    /// indica escrita interrompida (torn write) ou registro corrompido.
    std::vector<std::size_t> setoresInconsistentes;
    std::vector<std::string> achados;
};

/// Desfaz o fixup NO LUGAR: para cada setor do registro, confere que os dois
/// ultimos bytes valem o numero de sequencia e os substitui pelo valor
/// verdadeiro guardado no vetor. Precisa ser chamada ANTES de interpretar
/// qualquer campo do registro.
ResultadoDeFixup aplicarFixup(std::span<std::byte> registro,
                              std::size_t bytesPorSetor);

/// O caminho inverso, usado pela escrita e pela fabrica: salva os dois ultimos
/// bytes de cada setor no vetor e grava o numero de sequencia no lugar deles.
/// Sem isto, um registro regravado seria recusado pelo proprio NTFS.
void reaplicarFixup(std::span<std::byte> registro, std::size_t bytesPorSetor,
                    std::uint16_t numeroDeSequencia);

/// Cabecalho de um registro MFT.
struct CabecalhoDeRegistro {
    bool assinaturaValida{false};           ///< "FILE" no deslocamento 0
    std::string assinatura;
    std::uint16_t offsetDoVetorDeFixup{0};
    std::uint16_t palavrasDoVetorDeFixup{0};
    std::uint64_t lsnDoLogFile{0};          ///< ligacao com o $LogFile
    std::uint16_t numeroDeSequencia{0};     ///< reuso do registro
    std::uint16_t contagemDeLinks{0};       ///< hard links: nomes para o MESMO registro
    std::uint16_t offsetDoPrimeiroAtributo{0};
    std::uint16_t flags{0};
    std::uint32_t tamanhoUsado{0};
    std::uint32_t tamanhoAlocado{0};
    /// Referencia ao registro BASE. Diferente de zero significa que este e um
    /// registro de EXTENSAO: os atributos de um arquivo muito fragmentado nao
    /// couberam em um registro so e transbordaram, apontados por
    /// $ATTRIBUTE_LIST do registro base.
    std::uint64_t referenciaDoRegistroBase{0};
    std::uint16_t proximoIdDeAtributo{0};
    std::uint32_t numeroDesteRegistro{0};   ///< presente a partir do NTFS 3.1

    bool emUso{false};                      ///< flag 0x01
    bool ehDiretorio{false};                 ///< flag 0x02
    [[nodiscard]] bool ehExtensao() const { return referenciaDoRegistroBase != 0; }
};

[[nodiscard]] CabecalhoDeRegistro lerCabecalhoDeRegistro(
    std::span<const std::byte> registro);

/// Uma referencia de arquivo do NTFS: 48 bits de numero de registro e 16 bits
/// de numero de sequencia. A sequencia existe para detectar referencia velha a
/// registro ja reciclado - o equivalente a um ponteiro pendurado.
struct ReferenciaDeArquivo {
    std::uint64_t numeroDoRegistro{0};
    std::uint16_t sequencia{0};
    [[nodiscard]] static ReferenciaDeArquivo de(std::uint64_t bruto);
    [[nodiscard]] std::uint64_t bruto() const;
};

// ---------------------------------------------------------------------------
// Atributos
// ---------------------------------------------------------------------------

enum class TipoDeAtributo : std::uint32_t {
    StandardInformation = 0x10,
    AttributeList       = 0x20,
    FileName            = 0x30,
    ObjectId            = 0x40,
    SecurityDescriptor  = 0x50,
    VolumeName          = 0x60,
    VolumeInformation   = 0x70,
    Data                = 0x80,
    IndexRoot           = 0x90,
    IndexAllocation     = 0xA0,
    Bitmap              = 0xB0,
    ReparsePoint        = 0xC0,
    EaInformation       = 0xD0,
    Ea                  = 0xE0,
    PropertySet         = 0xF0,
    LoggedUtilityStream = 0x100,
    Fim                 = 0xFFFFFFFF,
};

[[nodiscard]] const char* nomeDoAtributo(std::uint32_t tipo);

/// Flags do cabecalho do atributo.
constexpr std::uint16_t kAtributoComprimido   = 0x0001;
constexpr std::uint16_t kAtributoCriptografado = 0x4000;
constexpr std::uint16_t kAtributoEsparso      = 0x8000;

/// Um atributo do registro, com o conteudo ja extraido.
///
/// Guardar o conteudo (residente) ou as faixas (nao residente) DENTRO do
/// atributo evita que o resto do codigo precise carregar o buffer do registro
/// de origem - o que importa muito nos registros de EXTENSAO, cujos atributos
/// vem de outro buffer.
struct Atributo {
    std::uint32_t tipo{0};
    std::uint32_t tamanhoTotal{0};
    bool naoResidente{false};
    std::string nome;                   ///< atributo NOMEADO: fluxo alternativo (ADS)
    std::uint16_t flags{0};
    std::uint16_t id{0};
    std::size_t offsetNoRegistro{0};    ///< para o editor hexadecimal
    std::uint64_t registroDeOrigem{0};  ///< base ou extensao de onde veio

    // --- residente ---
    std::uint32_t tamanhoDoConteudo{0};
    bool indexado{false};
    std::vector<std::byte> conteudo;    ///< copia do conteudo residente

    // --- nao residente ---
    std::uint64_t vcnInicial{0};
    std::uint64_t vcnFinal{0};
    std::uint16_t unidadeDeCompressao{0};
    std::uint64_t tamanhoAlocado{0};
    std::uint64_t tamanhoReal{0};
    std::uint64_t tamanhoInicializado{0};
    std::vector<FaixaDeClusters> faixas;  ///< data runs ja decodificados

    [[nodiscard]] bool comprimido() const { return (flags & kAtributoComprimido) != 0; }
    [[nodiscard]] bool esparso() const { return (flags & kAtributoEsparso) != 0; }
    [[nodiscard]] bool criptografado() const {
        return (flags & kAtributoCriptografado) != 0;
    }
    /// Tamanho do fluxo, residente ou nao.
    [[nodiscard]] std::uint64_t tamanho() const {
        return naoResidente ? tamanhoReal : tamanhoDoConteudo;
    }
};

/// Percorre a lista de atributos de um registro ja com o fixup desfeito.
/// `bytesPorCluster` e necessario para decodificar os data runs na hora.
[[nodiscard]] std::vector<Atributo> lerAtributos(std::span<const std::byte> registro,
                                                 const CabecalhoDeRegistro& cabecalho,
                                                 std::uint32_t bytesPorCluster,
                                                 std::vector<std::string>& achados);

/// $STANDARD_INFORMATION (0x10): as quatro datas MACE e os flags DOS.
struct InformacaoPadrao {
    std::uint64_t criacao{0};
    std::uint64_t modificacao{0};
    std::uint64_t modificacaoDoRegistro{0};
    std::uint64_t ultimoAcesso{0};
    std::uint32_t flagsDos{0};
    std::uint32_t idDeSeguranca{0};
    std::uint64_t cotaDebitada{0};
    std::uint64_t usn{0};
};

[[nodiscard]] InformacaoPadrao lerInformacaoPadrao(std::span<const std::byte> conteudo);

/// Flags DOS do $STANDARD_INFORMATION e do $FILE_NAME.
constexpr std::uint32_t kFlagSomenteLeitura = 0x0001;
constexpr std::uint32_t kFlagOculto         = 0x0002;
constexpr std::uint32_t kFlagSistema        = 0x0004;
constexpr std::uint32_t kFlagArquivado      = 0x0020;
constexpr std::uint32_t kFlagEsparso        = 0x0200;
constexpr std::uint32_t kFlagReanalise      = 0x0400;
constexpr std::uint32_t kFlagComprimido     = 0x0800;
constexpr std::uint32_t kFlagCriptografado  = 0x4000;

[[nodiscard]] AtributosDeArquivo atributosDeFlagsDos(std::uint32_t flags);

/// Espaco de nomes de um `$FILE_NAME`. Um mesmo arquivo tem VARIOS atributos
/// $FILE_NAME: um Win32 com o nome longo e um Dos com o 8.3, ou um unico
/// Win32EDos quando o nome longo ja cabe em 8.3. Escolher o errado faz a
/// navegacao mostrar "PROGRA~1" em vez de "Program Files".
enum class EspacoDeNomes : std::uint8_t {
    Posix     = 0,  ///< sensivel a caixa, qualquer byte menos '/' e NUL
    Win32     = 1,  ///< nome longo
    Dos       = 2,  ///< 8.3
    Win32EDos = 3,  ///< o nome longo ja e 8.3 valido
};

[[nodiscard]] const char* nomeDoEspacoDeNomes(EspacoDeNomes e);

/// $FILE_NAME (0x30).
struct NomeDeArquivo {
    ReferenciaDeArquivo pai;
    std::uint64_t criacao{0};
    std::uint64_t modificacao{0};
    std::uint64_t modificacaoDoRegistro{0};
    std::uint64_t ultimoAcesso{0};
    std::uint64_t tamanhoAlocado{0};
    std::uint64_t tamanhoReal{0};
    std::uint32_t flagsDos{0};
    std::string nome;
    EspacoDeNomes espaco{EspacoDeNomes::Win32};
};

[[nodiscard]] NomeDeArquivo lerNomeDeArquivo(std::span<const std::byte> conteudo);

/// Uma entrada de $ATTRIBUTE_LIST (0x20): diz em QUAL registro esta cada
/// atributo de um arquivo cujos atributos nao couberam em um registro so.
struct EntradaDaListaDeAtributos {
    std::uint32_t tipo{0};
    std::uint16_t tamanho{0};
    std::uint64_t vcnInicial{0};
    ReferenciaDeArquivo registro;
    std::uint16_t id{0};
    std::string nome;
};

[[nodiscard]] std::vector<EntradaDaListaDeAtributos> lerListaDeAtributos(
    std::span<const std::byte> conteudo, std::vector<std::string>& achados);

/// $VOLUME_INFORMATION (0x70): a versao do NTFS e os flags do volume.
struct InformacaoDeVolume {
    std::uint8_t versaoMaior{0};
    std::uint8_t versaoMenor{0};
    std::uint16_t flags{0};
    [[nodiscard]] bool precisaChkdsk() const { return (flags & 0x0001) != 0; }
};

[[nodiscard]] InformacaoDeVolume lerInformacaoDeVolume(std::span<const std::byte> c);

// ---------------------------------------------------------------------------
// Data runs
// ---------------------------------------------------------------------------

/// Decodifica a lista de data runs de um atributo nao residente.
///
/// Cada run comeca por um byte de cabecalho cujos nibbles dao a LARGURA em
/// bytes do comprimento (nibble baixo) e do deslocamento (nibble alto). O
/// comprimento e sem sinal; o deslocamento e COM SINAL e RELATIVO ao LCN do
/// run anterior. Largura de deslocamento igual a zero significa buraco de
/// arquivo esparso. Cabecalho igual a zero termina a lista.
///
/// `vcnInicial` vem do cabecalho do atributo: num arquivo que transbordou para
/// registros de extensao, cada pedaco da lista comeca num VCN diferente de
/// zero, e e esse valor que amarra o pedaco ao offset certo do arquivo.
[[nodiscard]] std::vector<FaixaDeClusters> decodificarDataRuns(
    std::span<const std::byte> lista, std::uint64_t vcnInicial,
    std::uint32_t bytesPorCluster, std::vector<std::string>& achados);

/// Codifica uma lista de faixas no formato de data runs. Usada pela fabrica do
/// volume de teste - e a prova de que a decodificacao foi entendida, porque
/// escrever obriga a acertar o deslocamento relativo com sinal.
[[nodiscard]] std::vector<std::byte> codificarDataRuns(
    const std::vector<FaixaDeClusters>& faixas);

// ---------------------------------------------------------------------------
// Indices de diretorio ($I30: arvore B+)
// ---------------------------------------------------------------------------

/// Cabecalho comum ao $INDEX_ROOT e a cada bloco INDX.
struct CabecalhoDeIndice {
    std::uint32_t offsetDaPrimeiraEntrada{0};  ///< relativo ao proprio cabecalho
    std::uint32_t tamanhoDasEntradas{0};
    std::uint32_t tamanhoAlocado{0};
    std::uint8_t flags{0};
    /// Flag 0x01: o indice e GRANDE e tem nos em $INDEX_ALLOCATION. Sem ela, o
    /// diretorio inteiro cabe no proprio registro MFT.
    [[nodiscard]] bool temFilhos() const { return (flags & 0x01) != 0; }
};

[[nodiscard]] CabecalhoDeIndice lerCabecalhoDeIndice(std::span<const std::byte> buf,
                                                     std::size_t base);

/// Uma entrada de indice. Em um no interno, a entrada aponta um no filho pelo
/// VCN; em uma folha, carrega a chave ($FILE_NAME) e a referencia do arquivo.
struct EntradaDeIndice {
    ReferenciaDeArquivo arquivo;
    std::uint16_t tamanho{0};
    std::uint16_t tamanhoDaChave{0};
    std::uint16_t flags{0};
    bool temFilho{false};
    bool ultima{false};
    std::uint64_t vcnDoFilho{0};
    bool temNome{false};
    NomeDeArquivo nome;
    std::size_t offsetNoBloco{0};
};

/// Decodifica as entradas de um no de indice a partir do cabecalho em `base`.
[[nodiscard]] std::vector<EntradaDeIndice> lerEntradasDeIndice(
    std::span<const std::byte> buf, std::size_t base,
    const CabecalhoDeIndice& cabecalho, std::vector<std::string>& achados);

/// Cabecalho de um bloco de indice (INDX) do $INDEX_ALLOCATION.
struct BlocoDeIndice {
    bool assinaturaValida{false};
    std::uint64_t vcn{0};
    ResultadoDeFixup fixup;
    CabecalhoDeIndice cabecalho;
    std::vector<EntradaDeIndice> entradas;
    std::vector<std::string> achados;
};

/// Interpreta um bloco INDX ja lido do disco. Aplica o fixup NO LUGAR: o bloco
/// de indice tem o mesmo mecanismo do registro MFT, e esquecer isso corrompe o
/// fim de cada setor do no da arvore.
[[nodiscard]] BlocoDeIndice lerBlocoDeIndice(std::span<std::byte> bloco,
                                             std::size_t bytesPorSetor);

// ---------------------------------------------------------------------------
// Registro interpretado
// ---------------------------------------------------------------------------

/// Um registro MFT com tudo o que o programa soube extrair dele.
struct Registro {
    std::uint64_t numero{0};
    std::vector<std::byte> bytes;       ///< o registro JA com o fixup desfeito
    Lba lba{0};                         ///< de onde no disco cru ele veio
    CabecalhoDeRegistro cabecalho;
    ResultadoDeFixup fixup;
    std::vector<Atributo> atributos;
    std::optional<InformacaoPadrao> padrao;
    std::vector<NomeDeArquivo> nomes;
    std::vector<std::string> achados;

    /// O primeiro atributo do tipo e nome dados, ou nulo.
    [[nodiscard]] const Atributo* atributo(std::uint32_t tipo,
                                           const std::string& nome = {}) const;
    /// Todos os atributos do tipo e nome dados, em ordem de VCN inicial. Um
    /// unico fluxo pode estar partido em varios atributos quando a lista de
    /// data runs nao cabe em um registro.
    [[nodiscard]] std::vector<const Atributo*> todosOsAtributos(
        std::uint32_t tipo, const std::string& nome = {}) const;
    /// Os nomes de fluxo alternativo (ADS): atributos $DATA NOMEADOS.
    [[nodiscard]] std::vector<std::string> fluxosAlternativos() const;
    /// O $FILE_NAME preferido (Win32, ou Win32EDos, ou o primeiro) e o 8.3.
    [[nodiscard]] const NomeDeArquivo* nomeLongo() const;
    [[nodiscard]] const NomeDeArquivo* nomeDos() const;
};

// ---------------------------------------------------------------------------
// Fabrica do volume de teste
// ---------------------------------------------------------------------------

/// Um volume NTFS inteiro em memoria, com o gabarito do que ele contem.
///
/// Existe porque nao ha volume NTFS gravavel disponivel para teste: o `C:` e
/// NTFS, mas abri-lo exige privilegio de administrador. Construir o volume
/// byte a byte - setor de boot, MFT com fixup, indice $I30 em arvore,
/// atributo residente, nao residente, fragmentado, esparso, comprimido e
/// $Bitmap coerente - obriga a entender cada campo, e por isso vale como
/// artefato do trabalho por si so.
struct VolumeDeTeste {
    std::vector<std::byte> imagem;
    std::size_t bytesPorSetor{512};
    std::uint32_t setoresPorCluster{8};
    std::uint32_t bytesPorCluster{4096};
    std::uint64_t totalDeClusters{0};
    std::uint64_t clustersUsados{0};

    std::uint64_t lcnDoMft{0};
    std::uint64_t registrosNaMft{0};
    std::uint32_t bytesPorRegistroMft{1024};

    /// Numero do registro MFT de cada arquivo fabricado, por nome.
    std::map<std::string, std::uint64_t> registroPorNome;
    /// Conteudo exato gravado em cada arquivo, para o teste de `ler`.
    std::map<std::string, std::vector<std::byte>> conteudoPorNome;
    /// Clusters marcados como ocupados no $Bitmap.
    std::set<std::uint64_t> clustersOcupados;
};

/// Opcoes para fabricar variantes defeituosas de proposito.
struct OpcoesDaFabrica {
    /// Faz o bloco INDX da raiz apontar a si mesmo como no filho. Nenhuma
    /// ferramenta real deveria travar diante disso, e o teste prova que a
    /// travessia detecta o ciclo.
    bool cicloNoIndice{false};
    /// Acrescenta "transbordou.bin", cujo $DATA esta partido entre o registro
    /// base e um registro de EXTENSAO apontado por $ATTRIBUTE_LIST. E o caso
    /// que um arquivo muito fragmentado produz de verdade, e sem ele a juncao
    /// das listas de data runs nunca seria exercitada.
    bool extensaoDeAtributos{false};
};

[[nodiscard]] VolumeDeTeste fabricarVolumeNtfsDeTeste(OpcoesDaFabrica opcoes = {});

/// Dispositivo da camada 1 apoiado num bloco de memoria. Nao toca no sistema
/// hospedeiro: serve para montar o volume fabricado sem criar arquivo algum.
[[nodiscard]] DispositivoPtr dispositivoDeMemoria(std::vector<std::byte> bytes,
                                                  bool permitirEscrita = false,
                                                  std::size_t bytesPorSetor = 512);

}  // namespace ntfs

// ---------------------------------------------------------------------------
// O volume
// ---------------------------------------------------------------------------

/// CAMADA 3 - NTFS.
class VolumeNTFS final : public SistemaDeArquivos {
public:
    /// Lanca `ErroDeEstrutura` se o volume nao for NTFS.
    explicit VolumeNTFS(DispositivoPtr volume);
    ~VolumeNTFS() override = default;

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

    // -- interface didatica, usada pela CLI, pela tela e pelos testes -------

    [[nodiscard]] const ntfs::SetorDeBoot& setorDeBoot() const { return boot_; }
    /// Quantos registros a MFT tem, pelo tamanho do atributo $DATA do $MFT.
    [[nodiscard]] std::uint64_t quantidadeDeRegistros() const { return totalDeRegistros_; }
    /// Le e interpreta um registro MFT, com o fixup JA desfeito e relatado.
    [[nodiscard]] ntfs::Registro registro(std::uint64_t numero);
    /// Os bytes crus do registro, exatamente como estao no disco (fixup ainda
    /// aplicado), para o hexdump do antes e depois.
    [[nodiscard]] std::vector<std::byte> registroCru(std::uint64_t numero);
    /// Tudo o que o modulo achou de estranho no volume.
    [[nodiscard]] const std::vector<std::string>& achados() const { return achados_; }
    /// A entrada de diretorio correspondente a um registro MFT.
    [[nodiscard]] std::optional<EntradaDeDiretorio> entradaDoRegistro(
        std::uint64_t numero, bool incluirLivres = false);

    static constexpr std::uint64_t kRegistroDaRaiz = 5;

private:
    // -- leitura de baixo nivel --------------------------------------------
    /// Le `tamanho` bytes do fluxo descrito por `faixas`, a partir de `offset`.
    /// Buracos esparsos devolvem zeros - que e o conteudo CORRETO de um buraco.
    [[nodiscard]] std::vector<std::byte> lerDoFluxo(
        const std::vector<FaixaDeClusters>& faixas, std::uint64_t offset,
        std::uint64_t tamanho, Prioridade p);
    /// Deslocamento, em bytes do volume, do registro MFT `numero`.
    [[nodiscard]] std::uint64_t offsetDoRegistro(std::uint64_t numero) const;
    void gravarRegistro(std::uint64_t numero, std::span<const std::byte> bytes);

    // -- atributos ----------------------------------------------------------
    /// Junta os atributos do registro base com os dos registros de EXTENSAO
    /// apontados pelo $ATTRIBUTE_LIST.
    void colherExtensoes(ntfs::Registro& reg);
    /// As faixas do fluxo pedido, juntando atributos partidos por VCN.
    [[nodiscard]] std::vector<FaixaDeClusters> faixasDoFluxo(
        const ntfs::Registro& reg, std::uint32_t tipo, const std::string& nome = {});

    // -- indices ------------------------------------------------------------
    /// Percorre o indice $I30 do diretorio, chamando `visitar` em cada entrada
    /// de folha. Protegido contra ciclo e VCN fora de faixa.
    void percorrerIndice(const ntfs::Registro& diretorio,
                         const std::function<bool(const ntfs::EntradaDeIndice&)>& visitar);

    [[nodiscard]] std::optional<EntradaDeDiretorio> localizarEm(
        std::uint64_t registroDoDiretorio, const std::string& nome,
        const std::string& caminhoAcumulado);

    void montarInfo();
    void carregarBitmap();
    [[nodiscard]] std::string caminhoDoRegistro(std::uint64_t numero);
    /// Guarda um achado, sem repetir e com limite: `donoDoCluster` percorre a
    /// MFT inteira, e sem isso o mesmo aviso entraria uma vez por registro.
    void anotar(std::string aviso);

    DispositivoPtr volume_;
    ntfs::SetorDeBoot boot_;
    InfoVolume info_;
    std::vector<std::string> achados_;

    std::size_t bytesPorSetor_{512};
    std::uint32_t setoresPorCluster_{0};
    std::uint32_t bytesPorCluster_{0};
    std::uint32_t bytesPorRegistro_{0};
    std::uint32_t bytesPorRegistroDeIndice_{0};
    std::uint64_t totalDeClusters_{0};
    std::uint64_t totalDeRegistros_{0};

    /// As faixas do proprio $MFT. Sem elas nao se le registro algum: e o
    /// problema do ovo e da galinha do NTFS, resolvido lendo o registro 0
    /// diretamente do LCN que o setor de boot informa.
    std::vector<FaixaDeClusters> faixasDaMft_;
    /// As faixas dos outros metadados vitais, lidas uma vez na montagem porque
    /// `faixasVitais()` e const e porque descobri-las exige percorrer a MFT.
    std::vector<FaixaDeClusters> faixasDoMftMirr_;
    std::vector<FaixaDeClusters> faixasDoLogFile_;
    std::vector<FaixaDeClusters> faixasDoBitmap_;
    std::vector<std::byte> bitmap_;
    bool bitmapCarregado_{false};
};

}  // namespace disco
