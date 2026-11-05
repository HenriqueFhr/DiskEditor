#pragma once
// ---------------------------------------------------------------------------
// disco/nucleo/gerenciador_travas.hpp  -  CAMADA 0 (nucleo de apoio)
//
// Gerenciador de travas, deteccao de deadlock e algoritmo do banqueiro.
//
// O DiskEditor tem recursos compartilhados de verdade, e com mais de um deles
// a possibilidade de impasse e real, nao hipotetica. Ao editar um arquivo o
// programa precisa, ao mesmo tempo:
//
//      o VOLUME (para nao haver duas edicoes simultaneas),
//      a MFT ou a FAT (para resolver a cadeia de clusters),
//      os CLUSTERS de dados (para gravar),
//      o REGISTRO DE DESFAZER (para anotar o antes e o depois).
//
// Duas tarefas que pecam esses recursos em ordens diferentes se bloqueiam
// mutuamente - as quatro condicoes de Coffman satisfeitas sobre recursos que
// existem no programa. Este cabecalho da o aparato dos slides:
//
//   * GRAFO DE ALOCACAO de recursos, com arestas "recurso -> tarefa" (alocado)
//     e "tarefa -> recurso" (requisitado);
//   * DETECCAO por busca de ciclo, com a REDUCAO DE GRAFO dos slides
//     (eliminar sucessivamente os nos cujas setas so saem ou so chegam);
//   * PREVENCAO por ORDEM TOTAL de aquisicao - a quarta via dos slides,
//     "atacar a espera circular" - verificada em tempo de execucao: pedir um
//     recurso de ordem menor do que um ja detido e um erro de programacao e
//     lanca excecao;
//   * ALGORITMO DO BANQUEIRO sobre as quotas de molduras de cache, de buffers
//     e de descritores de arquivo, com a tabela P/T/M e o veredito
//     seguro / nao seguro antes de conceder.
//
// O comando e a tela de travas permitem reproduzir um impasse de proposito e
// depois elimina-lo ligando a ordem total: a demonstracao pedida pelos slides,
// feita no proprio programa.
// ---------------------------------------------------------------------------

#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace disco {

/// Os recursos travaveis do programa, EM ORDEM TOTAL DE AQUISICAO. Pedir um
/// recurso cuja ordem seja menor ou igual a de outro ja detido pela mesma
/// tarefa configura espera circular em potencial e e recusado.
/// A ordem segue as camadas, de cima para baixo.
enum class Recurso : int {
    Volume            = 0,  ///< o volume aberto (montagem, troca de particao)
    TabelaDeArquivos  = 1,  ///< FAT ou MFT
    IndiceDeDiretorio = 2,  ///< entradas de diretorio, indices $I30
    MapaDeOcupacao    = 3,  ///< $Bitmap, FSInfo, bitmap de blocos
    AreaDeDados       = 4,  ///< clusters de conteudo
    RegistroDeDesfazerR = 5,///< o journal de escrita
    CacheDeSetoresR   = 6,  ///< tabela de molduras
};

[[nodiscard]] const char* nomeDoRecurso(Recurso r);
[[nodiscard]] int ordemDoRecurso(Recurso r);

/// Modo de aquisicao: leitura compartilhada ou escrita exclusiva.
enum class ModoDeTrava { Compartilhado, Exclusivo };

/// Lancada quando a ordem total de aquisicao e violada. Nao e um deadlock: e o
/// programa avisando que um deadlock seria possivel.
class OrdemDeTravasViolada : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// Lancada quando a deteccao encontra um ciclo e escolhe esta tarefa como
/// vitima para a correcao do impasse.
class ImpasseDetectado : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// Uma aresta do grafo de alocacao.
struct ArestaDoGrafo {
    std::uint64_t idDaTarefa{0};
    std::string nomeDaTarefa;
    Recurso recurso{};
    ModoDeTrava modo{};
    bool alocado{false};        ///< true: recurso -> tarefa; false: tarefa -> recurso
    double desdeMs{0.0};
};

/// Resultado da deteccao.
struct DiagnosticoDeImpasse {
    bool haImpasse{false};
    /// O ciclo encontrado, alternando tarefa e recurso.
    std::vector<ArestaDoGrafo> ciclo;
    /// Passos da reducao de grafo, para a tela mostrar o metodo do slide.
    std::vector<std::string> passosDaReducao;
    /// Tarefas que sobraram no grafo irredutivel - as envolvidas no impasse.
    std::vector<std::uint64_t> tarefasEmImpasse;
    /// As quatro condicoes de Coffman, conferidas uma a uma no estado atual.
    bool exclusaoMutua{false};
    bool esperaPorRecurso{false};
    bool naoPreempcao{false};
    bool esperaCircular{false};
};

/// Gerenciador de travas nomeadas sobre os recursos do programa.
class GerenciadorDeTravas {
public:
    struct Config {
        /// Prevencao ligada: a ordem total e exigida e o impasse nunca ocorre.
        /// Desligada: o impasse pode ocorrer e a deteccao o encontra. A tela
        /// usa as duas posicoes para demonstrar causa e remedio.
        bool exigirOrdemTotal{true};
        /// Deteccao periodica em segundo plano.
        bool detectarPeriodicamente{true};
        unsigned intervaloDeDeteccaoMs{250};
        /// Tempo apos o qual uma espera e considerada suspeita.
        unsigned limiteDeEsperaMs{5000};
    };

    // Dois construtores, pelo mesmo motivo explicado em
    // gerenciador_tarefas.hpp: `= {}` em agregado aninhado nao compila
    // enquanto a classe externa esta incompleta.
    GerenciadorDeTravas();
    explicit GerenciadorDeTravas(Config config);
    ~GerenciadorDeTravas();

    GerenciadorDeTravas(const GerenciadorDeTravas&)            = delete;
    GerenciadorDeTravas& operator=(const GerenciadorDeTravas&) = delete;

    /// Aquisicao com escopo (RAII). O destrutor libera, de modo que uma
    /// excecao no meio da edicao nao deixa o recurso preso - o equivalente,
    /// em espaco de usuario, do nucleo recuperar os recursos de um processo
    /// que terminou de forma anormal.
    class Guarda {
    public:
        Guarda() = default;
        Guarda(GerenciadorDeTravas& g, std::uint64_t idDaTarefa, Recurso r, ModoDeTrava m);
        ~Guarda();
        Guarda(Guarda&& outro) noexcept;
        Guarda& operator=(Guarda&& outro) noexcept;
        Guarda(const Guarda&)            = delete;
        Guarda& operator=(const Guarda&) = delete;
        void liberar();
        [[nodiscard]] bool detida() const { return gerenciador_ != nullptr; }
    private:
        GerenciadorDeTravas* gerenciador_{nullptr};
        std::uint64_t idDaTarefa_{0};
        Recurso recurso_{};
    };

    /// Pede o recurso e bloqueia ate obte-lo.
    /// Lanca `OrdemDeTravasViolada` se a prevencao estiver ligada e a ordem for
    /// desrespeitada; lanca `ImpasseDetectado` se a deteccao escolher esta
    /// tarefa como vitima.
    [[nodiscard]] Guarda adquirir(std::uint64_t idDaTarefa, Recurso r, ModoDeTrava m);
    /// Sem bloquear. Devolve guarda nao detida se nao conseguir.
    [[nodiscard]] Guarda tentarAdquirir(std::uint64_t idDaTarefa, Recurso r, ModoDeTrava m);

    [[nodiscard]] std::vector<ArestaDoGrafo> grafoDeAlocacao() const;
    [[nodiscard]] DiagnosticoDeImpasse detectar() const;
    /// Correcao: escolhe a vitima de menor custo (menos trabalho feito) e
    /// forca a liberacao dos recursos dela.
    std::optional<std::uint64_t> corrigirImpasse();

    void definirPrevencao(bool exigirOrdemTotal);
    [[nodiscard]] bool prevencaoAtiva() const;

    /// Grafo em formato DOT, para anexar ao relatorio.
    [[nodiscard]] std::string grafoEmDot() const;

private:
    friend class Guarda;
    void liberar(std::uint64_t idDaTarefa, Recurso r);

    struct Impl;
    std::unique_ptr<Impl> d;
};

// ---------------------------------------------------------------------------
// Algoritmo do banqueiro
// ---------------------------------------------------------------------------

/// Tipos de recurso contavel sujeitos a quota.
enum class RecursoContavel : int {
    MolduraDeCache = 0,     ///< molduras do cache de setores
    BufferDeLeitura = 1,    ///< buffers de 1 MiB da varredura
    DescritorAberto = 2,    ///< arquivos/volumes abertos ao mesmo tempo
    Contagem = 3,
};

[[nodiscard]] const char* nomeDoRecursoContavel(RecursoContavel r);

/// A tabela P / T / M dos slides para uma tarefa:
/// P = processo, T = quanto TEM agora (`possui`), M = o MAXIMO declarado
/// (`totalMaximo`). O que ainda pode pedir e M - T (`aindaPodePedir`).
struct LinhaDoBanqueiro {
    std::uint64_t idDaTarefa{0};
    std::string nomeDaTarefa;
    int possui[static_cast<int>(RecursoContavel::Contagem)]{};
    int totalMaximo[static_cast<int>(RecursoContavel::Contagem)]{};
    [[nodiscard]] int aindaPodePedir(RecursoContavel r) const {
        const int i = static_cast<int>(r);
        return totalMaximo[i] - possui[i];
    }
};

/// Veredito de uma requisicao de quota.
struct VereditoDoBanqueiro {
    bool concedido{false};
    bool estadoSeguro{false};
    /// Sequencia segura encontrada, se houver - a prova de que o estado e
    /// seguro, como nos slides.
    std::vector<std::uint64_t> sequenciaSegura;
    std::string explicacao;
};

/// Controla as quotas de recursos contaveis evitando estados nao seguros.
class Banqueiro {
public:
    explicit Banqueiro(const int disponivelInicial[static_cast<int>(RecursoContavel::Contagem)]);
    ~Banqueiro();

    void registrarTarefa(std::uint64_t id, std::string nome,
                         const int totalMaximo[static_cast<int>(RecursoContavel::Contagem)]);
    void removerTarefa(std::uint64_t id);

    /// Pede `quantidade` unidades. Concede somente se o estado resultante for
    /// seguro; caso contrario a tarefa espera.
    [[nodiscard]] VereditoDoBanqueiro pedir(std::uint64_t id, RecursoContavel r, int quantidade);
    void devolver(std::uint64_t id, RecursoContavel r, int quantidade);

    [[nodiscard]] std::vector<LinhaDoBanqueiro> tabela() const;
    [[nodiscard]] std::vector<int> disponivel() const;
    /// Avalia o estado atual sem pedir nada.
    [[nodiscard]] VereditoDoBanqueiro avaliarEstado() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

}  // namespace disco
