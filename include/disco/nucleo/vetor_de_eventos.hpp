#pragma once
// ---------------------------------------------------------------------------
// disco/nucleo/vetor_de_eventos.hpp  -  CAMADA 0
//
// O VETOR DE INTERRUPCAO do slide 05, em modo usuario.
//
// No hardware, cada evento que desvia a CPU do programa em execucao tem um
// numero; o numero indexa uma tabela (o vetor de interrupcao) que contem o
// endereco da rotina de tratamento; o processador salva o contexto, desvia
// para a rotina e, no fim, restaura o contexto. Este cabecalho reproduz esse
// percurso para os eventos que o DiskEditor de fato encontra:
//
//   SINCRONOS (excecao / trap) - causados pela propria operacao, no ponto
//   exato em que ela os provoca, e tratados na hora:
//       falha de leitura de setor, falha de escrita, escrita em faixa
//       protegida, CRC32 da GPT invalido, fixup MFT/INDX incorreto,
//       assinatura de setor de boot ausente.
//
//   ASSINCRONOS (interrupcao) - externos a operacao, chegam a qualquer
//   momento e ficam PENDENTES ate a proxima "fronteira de instrucao"
//   (`atenderPendentes`):
//       remocao do dispositivo e Ctrl-Break (NAO mascaraveis),
//       Ctrl-C e temporizador (mascaraveis).
//
// Regras, as mesmas do hardware:
//   * evento sincrono nao se mascara (como no x86, em que a flag IF nao
//     afeta excecoes): ele e consequencia da propria operacao;
//   * evento mascaravel pode ser ADIADO (fica pendente e e contado) ou
//     DESCARTADO (e contado e esquecido) enquanto a mascara estiver ligada;
//   * evento nao mascaravel sempre passa e ABORTA a escrita em curso;
//   * com varios pendentes, atende primeiro o de MAIOR prioridade;
//   * durante a rotina de tratamento, os mascaraveis ficam mascarados (como a
//     porta de interrupcao do x86 zera IF), e a mascara anterior e restaurada
//     no passo 5.
//
// A analogia tem limites, listados no fim deste cabecalho.
// ---------------------------------------------------------------------------

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace disco {

/// O numero do evento. E o INDICE no vetor: a ordem desta enumeracao e a
/// ordem das entradas da tabela, como os numeros de vetor do processador.
enum class TipoDeEvento : std::uint8_t {
    // --- sincronos: excecoes ---
    FalhaDeLeitura = 0,       ///< ERROR_CRC, setor nao encontrado, fim da midia
    FalhaDeEscrita,           ///< a gravacao de um setor falhou no meio
    ViolacaoDeProtecao,       ///< escrita negada (somente leitura, faixa vital)
    CrcDaGptInvalido,         ///< CRC32 do cabecalho ou do vetor da GPT nao confere
    FixupIncorreto,           ///< fim de setor de registro MFT/INDX sem o numero de sequencia
    AssinaturaDeBootAusente,  ///< setor 0 ou setor de boot do volume sem 0x55AA
    // --- assincronos: interrupcoes ---
    RemocaoDoDispositivo,     ///< o meio sumiu durante a operacao (NAO mascaravel)
    InterrupcaoForcada,       ///< Ctrl-Break do console (NAO mascaravel)
    InterrupcaoDoUsuario,     ///< Ctrl-C do console (mascaravel)
    Temporizador,             ///< prazo de uma operacao longa esgotado (mascaravel)
};

/// Quantidade de entradas do vetor.
inline constexpr std::size_t kTamanhoDoVetor = 10;

/// Sincrono = excecao/trap (interno); assincrono = interrupcao (externo).
enum class ClasseDeEvento : std::uint8_t { Sincrono, Assincrono };

/// Estado do bit de mascara de um tipo de evento.
enum class ModoDeMascara : std::uint8_t {
    Habilitado,   ///< o evento e atendido na proxima fronteira
    Adiar,        ///< o evento fica pendente ate o desmascaramento
    Descartar,    ///< o evento e contado e esquecido
};

[[nodiscard]] const char* nomeDoTipo(TipoDeEvento tipo);
[[nodiscard]] const char* nomeDaClasse(ClasseDeEvento classe);
[[nodiscard]] const char* nomeDoModo(ModoDeMascara modo);
/// Inverso de `nomeDoTipo`, aceitando tambem apelidos curtos ("ctrl-c",
/// "remocao", "crc-gpt", "fixup", "assinatura", "leitura", "temporizador").
[[nodiscard]] std::optional<TipoDeEvento> tipoPorNome(const std::string& nome);

/// Um evento sinalizado.
struct Evento {
    TipoDeEvento tipo{TipoDeEvento::FalhaDeLeitura};
    std::string origem;                 ///< quem detectou: "gpt", "console", ...
    std::string detalhe;                ///< a mensagem da operacao que o gerou
    std::optional<std::uint64_t> setor; ///< LBA envolvido, se houver
};

/// O que a rotina de tratamento decidiu.
struct RespostaDoTratador {
    std::string descricao;
    /// Pede que a operacao em curso termine no proximo ponto seguro. E o
    /// "sinal" que o Ctrl-C manda ao programa, e o programa decide onde parar.
    bool encerrarOperacao{false};
};

using Tratador = std::function<RespostaDoTratador(const Evento&)>;

/// Uma entrada do vetor: a "posicao de memoria" que o SO conhece e de onde
/// tira o endereco da rotina.
struct EntradaDoVetor {
    TipoDeEvento tipo{TipoDeEvento::FalhaDeLeitura};
    ClasseDeEvento classe{ClasseDeEvento::Sincrono};
    bool mascaravel{false};
    /// Maior = mais urgente, como o IRQL do Windows. Ordena a fila de
    /// pendentes; um evento sincrono nunca espera na fila.
    int prioridade{0};
    std::string rotina;     ///< nome da rotina instalada, para exibicao
    Tratador tratador;
};

/// Uma linha do registro de eventos.
struct RegistroDeEvento {
    enum class Desfecho : std::uint8_t { Tratado, Adiado, Descartado, Recusado };

    std::uint64_t sequencia{0};       ///< ordem de chegada
    std::uint64_t ordemDeAtendimento{0}; ///< ordem de tratamento (0 se nao tratado)
    Evento evento;
    Desfecho desfecho{Desfecho::Tratado};
    /// Os cinco passos do slide, preenchidos quando o evento e tratado.
    std::vector<std::string> passos;
    std::string resposta;
    bool abortouEscrita{false};
    int profundidade{0};              ///< > 0 quando aninhado em outra rotina
};

[[nodiscard]] const char* nomeDoDesfecho(RegistroDeEvento::Desfecho d);

struct ContadoresDoTipo {
    std::uint64_t sinalizados{0};
    std::uint64_t tratados{0};
    std::uint64_t adiados{0};
    std::uint64_t descartados{0};
};

/// O "registrador de contexto" da operacao interrompida.
struct ContextoDaOperacao {
    std::string operacao;       ///< "" quando nenhuma operacao esta em curso
    bool ehEscrita{false};
    std::uint64_t unidade{0};   ///< o equivalente ao contador de programa
    std::string descricao;
};

/// O despachante: o vetor, a mascara, os pendentes e o registro.
///
/// Seguro para uso concorrente: `sinalizar` de um evento assincrono pode vir
/// de qualquer thread (a rotina de Ctrl-C do Windows roda numa thread criada
/// pelo sistema); o ATENDIMENTO acontece na thread que chama
/// `atenderPendentes`, que e a da operacao - assim como a interrupcao e
/// atendida pela CPU que executa o programa, e nao por quem a gerou.
class DespachanteDeEventos {
public:
    /// Monta o vetor com as rotinas padrao.
    DespachanteDeEventos();

    DespachanteDeEventos(const DespachanteDeEventos&) = delete;
    DespachanteDeEventos& operator=(const DespachanteDeEventos&) = delete;

    /// Copia do vetor inteiro, na ordem dos indices.
    [[nodiscard]] std::vector<EntradaDoVetor> vetor() const;
    [[nodiscard]] EntradaDoVetor entrada(TipoDeEvento tipo) const;

    /// Grava uma rotina nova na posicao do vetor. Classe, mascarabilidade e
    /// prioridade sao do TIPO e nao mudam: so o endereco da rotina muda.
    void instalar(TipoDeEvento tipo, std::string nomeDaRotina, Tratador tratador);

    /// Sinaliza um evento. Sincrono: e despachado agora, nesta thread.
    /// Assincrono: fica pendente (ou e descartado, se a mascara mandar).
    void sinalizar(Evento evento);

    /// Fronteira de instrucao: atende os pendentes habilitados, do mais para o
    /// menos prioritario. Devolve quantos foram atendidos.
    std::size_t atenderPendentes();

    /// Liga a mascara de um tipo. Devolve falso (e registra a recusa) se o
    /// tipo nao for mascaravel.
    bool mascarar(TipoDeEvento tipo, ModoDeMascara modo = ModoDeMascara::Adiar);
    /// Desliga a mascara. NAO atende os pendentes: isso acontece na proxima
    /// fronteira, como depois de um STI.
    void desmascarar(TipoDeEvento tipo);
    [[nodiscard]] ModoDeMascara mascara(TipoDeEvento tipo) const;
    /// O registrador de mascara inteiro, para salvar e restaurar.
    [[nodiscard]] std::array<ModoDeMascara, kTamanhoDoVetor> registradorDeMascara() const;
    void restaurarMascara(const std::array<ModoDeMascara, kTamanhoDoVetor>& mascara);

    // --- a operacao em curso: o "programa" que as interrupcoes interrompem ---
    /// Devolve o contexto anterior, para que uma operacao aninhada (uma
    /// escrita dentro de uma varredura) o restaure ao terminar.
    ContextoDaOperacao iniciarOperacao(std::string nome, bool ehEscrita);
    void avancarOperacao(std::uint64_t unidade, std::string descricao);
    void encerrarOperacao(ContextoDaOperacao anterior = {});
    [[nodiscard]] ContextoDaOperacao contexto() const;

    /// Verdadeiro se um evento nao mascaravel foi atendido durante uma
    /// escrita. A operacao de escrita consulta isto em cada fronteira.
    [[nodiscard]] bool escritaAbortada() const;
    /// Verdadeiro se alguma rotina pediu o encerramento da operacao.
    [[nodiscard]] bool encerramentoPedido() const;
    /// Zera os dois pedidos acima (feito ao iniciar uma operacao nova).
    void limparPedidos();

    [[nodiscard]] std::vector<RegistroDeEvento> registro() const;
    [[nodiscard]] ContadoresDoTipo contadores(TipoDeEvento tipo) const;
    [[nodiscard]] std::size_t pendentes() const;
    /// Esquece registro e contadores (mascara, vetor e pendentes ficam).
    void limparRegistro();

private:
    struct Pendente {
        std::uint64_t sequencia{0};
        Evento evento;
    };

    void despachar(std::uint64_t sequencia, Evento evento);
    void anotar(RegistroDeEvento linha);

    mutable std::mutex mutex_;
    /// Serializa os despachos. Recursivo porque um evento sincrono pode
    /// acontecer DENTRO de uma rotina de tratamento (a rotina le um setor e a
    /// leitura falha) - e um despacho aninhado, que o hardware tambem permite.
    std::recursive_mutex despacho_;

    std::array<EntradaDoVetor, kTamanhoDoVetor> vetor_;
    std::array<ModoDeMascara, kTamanhoDoVetor> mascara_{};
    std::array<ContadoresDoTipo, kTamanhoDoVetor> contadores_{};
    std::vector<Pendente> pendentes_;
    std::vector<RegistroDeEvento> registro_;
    ContextoDaOperacao contexto_;
    std::uint64_t proximaSequencia_{1};
    std::uint64_t proximoAtendimento_{1};
    int profundidade_{0};
    bool escritaAbortada_{false};
    bool encerramentoPedido_{false};
};

/// Delimita uma operacao: registra o contexto ao entrar e o apaga ao sair.
class OperacaoEmCurso {
public:
    OperacaoEmCurso(DespachanteDeEventos& d, std::string nome, bool ehEscrita);
    ~OperacaoEmCurso();
    OperacaoEmCurso(const OperacaoEmCurso&) = delete;
    OperacaoEmCurso& operator=(const OperacaoEmCurso&) = delete;

private:
    DespachanteDeEventos& d_;
    ContextoDaOperacao anterior_;
};

/// Secao critica com interrupcoes mascaradas: o CLI ... STI do x86. Liga a
/// mascara de TODOS os tipos mascaraveis (em modo Adiar) e restaura o
/// registrador anterior ao sair. Os nao mascaraveis continuam passando, e e
/// exatamente esse o ponto.
class SecaoSemInterrupcoes {
public:
    explicit SecaoSemInterrupcoes(DespachanteDeEventos& d);
    ~SecaoSemInterrupcoes();
    SecaoSemInterrupcoes(const SecaoSemInterrupcoes&) = delete;
    SecaoSemInterrupcoes& operator=(const SecaoSemInterrupcoes&) = delete;

private:
    DespachanteDeEventos& d_;
    std::array<ModoDeMascara, kTamanhoDoVetor> anterior_;
};

/// Liga Ctrl-C e Ctrl-Break do console ao despachante, por
/// SetConsoleCtrlHandler. Enquanto o objeto existir, Ctrl-C NAO mata o
/// processo: vira o evento `InterrupcaoDoUsuario`, e Ctrl-Break vira
/// `InterrupcaoForcada`. Uma instancia por vez (a API do Windows e por
/// processo); uma segunda lanca std::logic_error.
class LigacaoDoConsole {
public:
    explicit LigacaoDoConsole(DespachanteDeEventos& d);
    ~LigacaoDoConsole();
    LigacaoDoConsole(const LigacaoDoConsole&) = delete;
    LigacaoDoConsole& operator=(const LigacaoDoConsole&) = delete;

    /// Executa a MESMA rotina que o Windows chama, com o codigo dado
    /// (0 = CTRL_C_EVENT, 1 = CTRL_BREAK_EVENT). Existe para o teste: gerar um
    /// Ctrl-C de verdade atingiria todos os processos do console, inclusive o
    /// ctest. Devolve o que a rotina devolveria ao Windows.
    static bool simularSinal(unsigned long codigo);
};

}  // namespace disco

// ---------------------------------------------------------------------------
// ONDE A ANALOGIA VALE E ONDE NAO VALE
//
// Vale:
//   * vetor indexado pelo numero do evento, com o endereco (aqui, um objeto
//     funcao) da rotina; trocar a rotina e gravar na posicao do vetor;
//   * os cinco passos, na ordem do slide, registrados a cada despacho;
//   * sincrono x assincrono pela CAUSA: o sincrono nasce da operacao e e
//     tratado no ponto em que ocorre; o assincrono vem de fora e espera a
//     proxima fronteira;
//   * mascara por tipo, adiamento com contagem, nao mascaraveis que passam
//     sempre, prioridade ordenando os pendentes, mascara ligada durante a
//     rotina e restaurada no fim.
//
// Nao vale:
//   * nada roda em modo nucleo nem toca o vetor de interrupcao real (a IDT);
//     o Ctrl-C chega ao processo por uma thread que o Windows cria para
//     chamar a rotina de SetConsoleCtrlHandler, e nao por desvio da CPU;
//   * a "fronteira de instrucao" e um ponto de atendimento que a operacao
//     chama explicitamente entre unidades de trabalho: uma operacao que nunca
//     o chama nunca e interrompida. No hardware a verificacao e automatica;
//   * "salvar o contexto" e copiar o nome da operacao, a unidade corrente e o
//     registrador de mascara; nao ha registradores de CPU envolvidos;
//   * os eventos sincronos de ESTRUTURA (CRC, fixup, assinatura) sao achados
//     de decodificacao ja recuperados pelo chamador (regra 4 da arquitetura).
//     Sinaliza-los e observar, nao desviar o fluxo: o tratamento existente
//     continua sendo o que decide;
//   * a remocao do dispositivo so e percebida quando uma E/S falha com o
//     codigo correspondente; o modo usuario nao recebe a interrupcao do
//     controlador.
// ---------------------------------------------------------------------------
