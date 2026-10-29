#pragma once
// ---------------------------------------------------------------------------
// disco/arquivos/sistema_arquivos.hpp  -  CAMADA 3
//
// A interface comum dos sistemas de arquivos. E o contrato central do trabalho.
//
// FAT32 e NTFS nao tem quase nada em comum na estrutura de disco: a FAT e uma
// lista encadeada de clusters num vetor; o NTFS e uma tabela de registros com
// atributos de tamanho variavel e indices em arvore B+. Ainda assim, os dois
// respondem as MESMAS perguntas, porque as perguntas vem do CONCEITO de
// sistema de arquivos, nao da implementacao:
//
//      - que arquivos ha neste diretorio?            -> listar
//      - onde esta o arquivo deste caminho?          -> localizar
//      - que blocos ele ocupa, e em que ordem?       -> faixasDe
//      - qual o conteudo dele?                       -> ler
//      - este bloco esta livre?                      -> clusterLivre
//      - de quem e este bloco?                       -> donoDoCluster
//      - quanto espaco livre ha, e como isso e anotado? -> espacoLivre
//
// Essa separacao e o motivo pelo qual a tela de navegacao, o mapa de ocupacao e
// o editor hexadecimal funcionam identicamente nos dois sistemas: eles so
// conhecem esta interface. E o mesmo papel da camada de sistema de arquivos
// virtual de um nucleo real, e a razao de a unidade 1 falar em maquina de
// camadas.
//
// Cada metodo tambem corresponde a uma SYSTEM CALL da unidade de gerencia de
// arquivos (OPEN, READ, CLOSE, ...), com a diferenca de que aqui a chamada e
// atendida pelo proprio programa, lendo o disco - e esse e o trabalho.
// ---------------------------------------------------------------------------

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "disco/dispositivo/dispositivo.hpp"
#include "disco/dispositivo/registro_desfazer.hpp"
#include "disco/particao/tabela_particoes.hpp"

namespace disco {

/// Numero de cluster dentro do volume. No FAT32 comeca em 2; no NTFS e o LCN,
/// que comeca em 0. Cada implementacao resolve o seu proprio deslocamento.
using Cluster = std::uint64_t;

/// Atributos de um arquivo, unificados. Os dois sistemas tem conjuntos
/// diferentes; aqui ficam os que ambos sabem responder.
struct AtributosDeArquivo {
    bool somenteLeitura{false};
    bool oculto{false};
    bool deSistema{false};
    bool diretorio{false};
    bool arquivado{false};      ///< flag de backup pendente
    bool comprimido{false};     ///< NTFS
    bool esparso{false};        ///< NTFS
    bool criptografado{false};  ///< NTFS
    bool ponteiroDeReanalise{false};  ///< NTFS: junction, symlink
    [[nodiscard]] std::string texto() const;   ///< "DHSRA" no estilo do dir
};

/// Uma entrada de diretorio, ja interpretada.
///
/// `origemLba` e `origemOffset` sao o ponto do trabalho: toda entrada carrega
/// de onde, no disco cru, ela foi lida. E isso que permite ao editor
/// hexadecimal pular direto para os bytes que descrevem o arquivo, e que
/// prova que a navegacao veio do disco e nao da API do Windows.
struct EntradaDeDiretorio {
    std::string nome;               ///< nome longo, em UTF-8
    std::string nomeCurto;          ///< 8.3 do FAT ou nome do espaco DOS do NTFS
    std::string caminho;            ///< caminho completo dentro do volume
    bool ehDiretorio{false};
    std::uint64_t tamanhoEmBytes{0};
    std::uint64_t tamanhoAlocadoEmBytes{0};  ///< multiplo do cluster

    AtributosDeArquivo atributos;
    std::string criacao;            ///< ISO 8601, ou "-"
    std::string ultimaModificacao;
    std::string ultimoAcesso;
    std::string modificacaoDoRegistro;  ///< NTFS: $STANDARD_INFORMATION

    Cluster primeiroCluster{0};
    /// Identificador interno: numero do registro MFT no NTFS; no FAT32, o
    /// cluster do diretorio pai combinado com o indice da entrada.
    std::uint64_t idInterno{0};
    std::uint64_t idDoPai{0};

    bool apagada{false};            ///< entrada marcada 0xE5, ou registro MFT livre
    bool residente{false};          ///< NTFS: conteudo dentro do proprio registro

    Lba origemLba{0};               ///< setor de onde a entrada foi lida
    std::uint32_t origemOffset{0};  ///< deslocamento dentro do setor
    std::uint32_t tamanhoDaEntrada{0};

    /// Desperdicio no ultimo cluster: FRAGMENTACAO INTERNA (slack space).
    [[nodiscard]] std::uint64_t slack() const {
        return tamanhoAlocadoEmBytes > tamanhoEmBytes
                   ? tamanhoAlocadoEmBytes - tamanhoEmBytes : 0;
    }
};

/// Uma faixa contigua de clusters. No FAT32, trechos contiguos da cadeia; no
/// NTFS, um `data run`; no ext4, um extent.
///
/// A lista de faixas de um arquivo e a resposta concreta a pergunta dos slides
/// sobre ALOCACAO: uma unica faixa e alocacao contigua; muitas faixas curtas e
/// alocacao encadeada fragmentada; a propria lista, guardada em um bloco
/// separado, e alocacao indexada.
struct FaixaDeClusters {
    Cluster primeiroCluster{0};
    std::uint64_t quantidadeDeClusters{0};
    bool esparsa{false};        ///< buraco de arquivo esparso: nao ocupa disco
    /// Deslocamento, em bytes, desta faixa dentro do arquivo.
    std::uint64_t offsetNoArquivo{0};

    [[nodiscard]] Cluster ultimoCluster() const {
        return primeiroCluster + quantidadeDeClusters - 1;
    }
};

/// Metodo de registro da alocacao, para o relatorio dizer qual dos tres
/// esquemas dos slides o sistema de arquivos usa.
enum class EsquemaDeAlocacao {
    Desconhecido,
    Contigua,
    Encadeada,      ///< FAT: cada entrada aponta o proximo cluster
    Indexada,       ///< i-node, ou lista de data runs do NTFS
    PorExtensoes,   ///< extents: faixa (inicio, contagem)
};

[[nodiscard]] const char* nomeDoEsquema(EsquemaDeAlocacao e);

/// Como o sistema de arquivos anota o espaco livre. Os slides apresentam tres
/// formas; cada sistema real usa uma, e o programa mostra as tres sobre os
/// MESMOS dados, convertendo entre elas.
struct EspacoLivre {
    std::uint64_t totalDeClusters{0};
    std::uint64_t clustersLivres{0};
    std::uint64_t clustersOcupados{0};
    std::uint64_t clustersDefeituosos{0};
    std::uint64_t clustersReservados{0};

    /// Qual das tres representacoes o sistema de arquivos realmente usa.
    enum class Representacao { Bitmap, ListaEncadeada, TabelaDeSegmentos };
    Representacao nativa{Representacao::Bitmap};
    std::string onde;           ///< "$Bitmap (registro MFT 6)", "FAT1 + FSInfo"

    /// A mesma informacao como TABELA DE SEGMENTOS (endereco + contador), que e
    /// a terceira representacao dos slides. Serve tambem para medir a
    /// fragmentacao do espaco livre: muitos segmentos curtos significam que um
    /// arquivo grande novo nascera fragmentado.
    struct Segmento {
        Cluster primeiroCluster{0};
        std::uint64_t quantidadeDeClusters{0};
    };
    std::vector<Segmento> segmentosLivres;

    [[nodiscard]] double fracaoLivre() const {
        return totalDeClusters ? static_cast<double>(clustersLivres)
                                 / static_cast<double>(totalDeClusters)
                               : 0.0;
    }
    /// O maior arquivo contiguo que ainda cabe. Com alocacao contigua, este
    /// numero - e nao o espaco livre total - e o que limita.
    [[nodiscard]] std::uint64_t maiorSegmentoLivre() const;
};

/// Resumo do volume, campo a campo, para a tela de informacao.
struct InfoVolume {
    std::string sistemaDeArquivos;      ///< "FAT32", "NTFS"
    std::string rotulo;
    std::string numeroDeSerie;
    std::size_t bytesPorSetor{512};
    std::uint32_t setoresPorCluster{0};
    std::uint32_t bytesPorCluster{0};
    std::uint64_t totalDeSetores{0};
    std::uint64_t totalDeClusters{0};
    Cluster primeiroClusterDeDados{0};
    Lba primeiroSetorDeDados{0};
    EsquemaDeAlocacao esquema{EsquemaDeAlocacao::Desconhecido};

    /// Onde ficam as estruturas internas, para o mapa e para a protecao de
    /// escrita. Chave: "FAT1", "FAT2", "MFT", "$Bitmap", "diretorio raiz".
    struct Estrutura {
        std::string nome;
        Lba primeiroSetor{0};
        std::uint64_t quantidadeDeSetores{0};
        bool vital{true};           ///< se vital, a escrita e bloqueada por padrao
        std::string descricao;
    };
    std::vector<Estrutura> estruturas;

    /// Campos crus do setor de boot, na ordem em que aparecem no disco, para a
    /// tela de decodificacao campo a campo.
    struct Campo {
        std::string nome;           ///< "BPB_BytsPerSec", "BPB_SecPerClus"
        std::uint32_t offset{0};
        std::uint32_t tamanho{0};
        std::string valor;          ///< ja formatado
        std::string observacao;
    };
    std::vector<Campo> camposDoSetorDeBoot;
};

/// A quem pertence um cluster. E a resposta da pergunta inversa: dado um
/// bloco, que arquivo o usa? Responde-la obriga a varrer a tabela de arquivos
/// inteira, e e o trabalho mais longo do programa - por isso ele roda como
/// tarefa concorrente, alimentando o escalonador de E/S.
struct DonoDoCluster {
    bool livre{false};
    bool reservado{false};          ///< estrutura do proprio sistema de arquivos
    std::string estrutura;          ///< "MFT", "FAT2", "$Bitmap" se reservado
    std::optional<EntradaDeDiretorio> arquivo;
    std::uint64_t offsetNoArquivo{0};   ///< em que ponto do arquivo este cluster esta
};

/// CAMADA 3 - o que todo sistema de arquivos do programa sabe responder.
class SistemaDeArquivos {
public:
    virtual ~SistemaDeArquivos() = default;

    SistemaDeArquivos(const SistemaDeArquivos&)            = delete;
    SistemaDeArquivos& operator=(const SistemaDeArquivos&) = delete;

    [[nodiscard]] virtual const InfoVolume& info() const = 0;

    /// Lista um diretorio. `caminho` usa "\" e comeca na raiz: "\", "\Users".
    /// `incluirApagados` traz tambem as entradas marcadas como apagadas, que e
    /// o que permite ver o que o sistema de arquivos considera lixo.
    [[nodiscard]] virtual std::vector<EntradaDeDiretorio> listar(
        const std::string& caminho, bool incluirApagados = false) = 0;

    /// Resolve um caminho completo percorrendo diretorio por diretorio, lendo
    /// o disco em cada passo. E a traducao nome -> posicao que, nos slides, e a
    /// definicao de diretorio como tabela de simbolos.
    [[nodiscard]] virtual std::optional<EntradaDeDiretorio> localizar(
        const std::string& caminho) = 0;

    /// As faixas de clusters do arquivo, na ordem do conteudo.
    [[nodiscard]] virtual std::vector<FaixaDeClusters> faixasDe(
        const EntradaDeDiretorio& entrada) = 0;

    /// Le `tamanho` bytes a partir de `offset` dentro do arquivo.
    /// `tamanho` igual a zero significa "ate o fim".
    [[nodiscard]] virtual std::vector<std::byte> ler(
        const EntradaDeDiretorio& entrada, std::uint64_t offset = 0,
        std::uint64_t tamanho = 0) = 0;

    /// Grava `dados` no arquivo a partir de `offset`, SEM alterar o tamanho e
    /// sem alocar cluster novo. Essa restricao e deliberada: alocar exigiria
    /// atualizar o mapa de livres, a tabela de arquivos e o journal de forma
    /// consistente, o que esta fora do escopo. Lanca `EscritaNegada` se a
    /// faixa pedida ultrapassar o que ja esta alocado.
    virtual void escrever(const EntradaDeDiretorio& entrada, std::uint64_t offset,
                          std::span<const std::byte> dados) = 0;

    /// Traducao de endereco LOGICO para FISICO: o cluster do volume para o LBA
    /// do disco. E a mesma conta do relocador da MMU nos slides:
    ///     LBA = primeiroSetorDeDados + (cluster - primeiroClusterDeDados) * setoresPorCluster
    [[nodiscard]] virtual Lba lbaDoCluster(Cluster cluster) const = 0;
    /// O caminho inverso.
    [[nodiscard]] virtual Cluster clusterDoLba(Lba lba) const = 0;

    [[nodiscard]] virtual bool clusterLivre(Cluster cluster) = 0;
    [[nodiscard]] virtual EspacoLivre espacoLivre() = 0;

    /// De quem e este cluster. `aoProgresso`, se dado, e chamada durante a
    /// varredura para que a tarefa possa relatar progresso e ser cancelada.
    [[nodiscard]] virtual DonoDoCluster donoDoCluster(
        Cluster cluster,
        const std::function<bool(std::uint64_t feitos, std::uint64_t totais)>& aoProgresso = {}) = 0;

    /// Percorre TODOS os arquivos do volume chamando `visitar` em cada um.
    /// Devolver `false` interrompe. E a base do mapa de ocupacao, da busca e da
    /// pergunta inversa; e o trabalho pesado que justifica a concorrencia.
    virtual void percorrerTudo(
        const std::function<bool(const EntradaDeDiretorio&)>& visitar) = 0;

    /// Os arquivos de metadados do proprio sistema de arquivos ($MFT, $Bitmap,
    /// $LogFile no NTFS; FAT1, FAT2, FSInfo no FAT32). Mostra-los e o que torna
    /// visivel que "tudo e arquivo" no NTFS.
    [[nodiscard]] virtual std::vector<EntradaDeDiretorio> metadados() = 0;

    /// Faixas que NAO devem ser escritas, para o RegistroDeDesfazer proteger.
    [[nodiscard]] virtual std::vector<FaixaProtegida> faixasVitais() const = 0;

    // -- conveniencias nao virtuais ----------------------------------------

    /// Expande as faixas na lista completa de clusters, em ordem.
    [[nodiscard]] std::vector<Cluster> clustersDe(const EntradaDeDiretorio& entrada);
    /// Fragmentado: mais de uma faixa nao contigua.
    [[nodiscard]] bool fragmentado(const EntradaDeDiretorio& entrada);
    /// Quantas faixas descontinuas o arquivo tem.
    [[nodiscard]] std::size_t quantidadeDeFragmentos(const EntradaDeDiretorio& entrada);
    /// Os LBA correspondentes a cada cluster, para a tabela de tres colunas
    /// cluster / LBA / offset em bytes.
    [[nodiscard]] std::vector<Lba> lbasDe(const EntradaDeDiretorio& entrada);

protected:
    SistemaDeArquivos() = default;
};

using SistemaDeArquivosPtr = std::unique_ptr<SistemaDeArquivos>;

// ---------------------------------------------------------------------------
// Montagem
// ---------------------------------------------------------------------------

/// Identifica e monta o sistema de arquivos de um volume. `volume` deve ser um
/// dispositivo cujo LBA 0 seja o primeiro setor do volume - o que
/// `recortarVolume` produz. Devolve nulo se nenhum sistema for reconhecido.
[[nodiscard]] SistemaDeArquivosPtr montar(DispositivoPtr volume);

/// Montagem forcando o tipo, para inspecionar um volume com setor de boot
/// corrompido.
[[nodiscard]] SistemaDeArquivosPtr montarComo(DispositivoPtr volume,
                                              PalpiteDeSistemaDeArquivos tipo);

/// Montadores especificos. Cada um lanca `ErroDeEstrutura` se o setor de boot
/// nao for daquele sistema.
[[nodiscard]] SistemaDeArquivosPtr montarFat32(DispositivoPtr volume);
[[nodiscard]] SistemaDeArquivosPtr montarNtfs(DispositivoPtr volume);

}  // namespace disco
