#pragma once
// ---------------------------------------------------------------------------
// disco/dispositivo/registro_desfazer.hpp  -  CAMADA 1 (decorador)
//
// Registro de desfazer e regras de protecao da escrita.
//
// Duas funcoes, uma de engenharia e uma de ementa:
//
//  * ENGENHARIA: editar o disco cru pode corromper o sistema de arquivos. Todo
//    setor e lido ANTES de ser alterado e guardado, com data, LBA, conteudo
//    velho e conteudo novo. Depois de gravar, o setor e RELIDO e comparado. O
//    registro e persistido em arquivo, para que um desfazer sobreviva ao
//    fechamento do programa.
//
//  * EMENTA: isto e exatamente um JOURNAL - a tecnica de journaling da unidade
//    de gerencia de arquivos, que o NTFS implementa no $LogFile e o ext4 no seu
//    i-node 8. O programa usa a mesma ideia que inspeciona. A matriz de
//    permissao por faixa, logo abaixo, sao os BITS DE PROTECAO R/W da unidade
//    de gerencia de memoria aplicados a faixas de LBA.
// ---------------------------------------------------------------------------

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "disco/dispositivo/cache_setores.hpp"
#include "disco/dispositivo/dispositivo.hpp"
#include "disco/dispositivo/escalonador_io.hpp"

namespace disco {

/// Uma faixa de LBA e o que se pode fazer nela. Estruturas vitais (tabela de
/// particoes, FAT, MFT, $Bitmap, setor de boot) entram aqui como somente
/// leitura, de modo que uma edicao desatenta seja RECUSADA pela camada 1, nao
/// apenas desaconselhada na tela.
struct FaixaProtegida {
    Lba primeiroSetor{0};
    std::uint64_t quantidadeDeSetores{0};
    std::string motivo;            ///< "cabecalho GPT", "MFT", "$Bitmap"
    bool leituraPermitida{true};
    bool escritaPermitida{false};

    [[nodiscard]] bool contem(Lba lba, std::size_t quantidade) const;
};

/// Uma alteracao registrada. Guarda o antes e o depois byte a byte.
struct AnotacaoDeEscrita {
    std::uint64_t id{0};
    std::string instante;          ///< ISO 8601 local
    Lba primeiroSetor{0};
    std::size_t quantidadeDeSetores{0};
    std::string origem;            ///< "editor hex", "escrever arquivo", ...
    std::vector<std::byte> antes;
    std::vector<std::byte> depois;
    bool verificada{false};        ///< releitura confirmou o conteudo gravado
    bool desfeita{false};

    /// Deslocamentos, dentro do bloco, em que `antes` e `depois` diferem.
    [[nodiscard]] std::vector<std::size_t> bytesAlterados() const;
};

/// Resultado da conferencia feita depois de gravar.
struct ResultadoDeVerificacao {
    bool confere{false};
    std::size_t primeiroByteDivergente{0};
    std::string mensagem;
};

/// Decorador que intercepta TODA escrita. Sem ele na pilha, nenhuma escrita
/// deve ser permitida pelo programa - a montagem da pilha de dispositivos e o
/// que garante a regra, nao a disciplina de quem chama.
class RegistroDeDesfazer final : public Dispositivo {
public:
    struct Config {
        std::string arquivoDoRegistro;      ///< vazio: so em memoria
        bool exigirConfirmacao{true};       ///< ver `definirConfirmador`
        bool verificarDepoisDeGravar{true};
        std::size_t limiteDeAnotacoes{10000};
        /// Disco fisico: o arquivo do registro so e lido ou gravado se ele e a
        /// pasta dele tiverem dono e permissoes que so contas confiaveis
        /// alteram (ver pasta_protegida.hpp). Sem isso, um processo sem
        /// privilegio poderia plantar um registro que o programa elevado
        /// aplicaria ao disco no desfazer.
        bool exigirArquivoProtegido{false};
        /// Contas que podem ser donas do registro protegido. Vazio: o padrao,
        /// Administradores e SYSTEM. Os testes, sem elevacao, passam o usuario.
        std::vector<std::string> sidsConfiaveis;
    };

    RegistroDeDesfazer(DispositivoPtr abaixo, Config config);
    ~RegistroDeDesfazer() override;

    [[nodiscard]] const InfoDispositivo& info() const override;

    void lerSetores(Lba inicio, std::size_t quantidade, std::span<std::byte> destino,
                    Prioridade prioridade) override;
    void escreverSetores(Lba inicio, std::size_t quantidade,
                         std::span<const std::byte> origem, Prioridade prioridade) override;
    void sincronizar() override;

    // -- protecao por faixa ------------------------------------------------
    void protegerFaixa(FaixaProtegida faixa);
    void limparProtecoes();
    [[nodiscard]] std::vector<FaixaProtegida> faixasProtegidas() const;
    /// Qual protecao recusaria esta escrita, se houver.
    [[nodiscard]] std::optional<FaixaProtegida> protecaoQueImpede(
        Lba inicio, std::size_t quantidade) const;

    // -- confirmacao -------------------------------------------------------
    /// A interface instala aqui a funcao que mostra o hexdump de antes e depois
    /// e pergunta ao usuario. Devolver `false` cancela a escrita, que entao
    /// lanca `EscritaNegada`. A camada 1 nao sabe se a resposta veio de uma
    /// janela, de um terminal ou de um teste automatizado.
    using Confirmador = std::function<bool(const AnotacaoDeEscrita&)>;
    void definirConfirmador(Confirmador f);

    // -- historico e desfazer ----------------------------------------------
    [[nodiscard]] std::vector<AnotacaoDeEscrita> anotacoes() const;
    [[nodiscard]] std::size_t quantidadeDeAnotacoes() const;
    /// Desfaz a ultima escrita ainda nao desfeita. Devolve o que foi desfeito.
    [[nodiscard]] std::optional<AnotacaoDeEscrita> desfazerUltima();
    /// Desfaz uma anotacao especifica pelo id. Devolve false se o id nao existe
    /// ou ja foi desfeito. Antes de restaurar, confere que o disco ainda contem
    /// o "depois" da anotacao; se nao contem, lanca EscritaNegada, salvo com
    /// `forcar`. O disco ter mudado significa que alguem gravou por cima - ou
    /// que o registro e de OUTRO disco que recebeu o mesmo numero
    /// (PhysicalDriveN muda entre conexoes) - e restaurar o "antes" destruiria
    /// dados que o registro nao conhece.
    bool desfazer(std::uint64_t id, bool forcar = false);
    /// Desfaz tudo, da mais recente para a mais antiga. As anotacoes cujo
    /// "depois" nao esta mais no disco sao puladas (ver `desfazer`).
    std::size_t desfazerTudo();

    /// Releitura comparativa de uma anotacao: o disco ainda esta como ficou?
    [[nodiscard]] ResultadoDeVerificacao verificar(std::uint64_t id);

    /// Grava o registro em disco (formato texto, legivel e anexavel ao
    /// relatorio do trabalho).
    void salvarRegistro() const;
    /// Le o registro do arquivo. Se ele nao puder ser usado - malformado,
    /// truncado, ilegivel, ou sem a protecao exigida -, lanca a excecao de
    /// sempre E deixa o registro BLOQUEADO (ver `bloqueio`): quem decidir
    /// seguir assim mesmo, como a GUI, consegue ler o alvo, mas nao escrever.
    void carregarRegistro();
    /// Por que o registro foi recusado ao carregar; vazio se esta em uso
    /// normal. Enquanto houver bloqueio, toda escrita e todo desfazer sao
    /// recusados, e o arquivo NUNCA e regravado: sobrescreve-lo com um
    /// historico vazio apagaria o que ainda desse para recuperar dele, e
    /// escrever sem registro tornaria a escrita irreversivel.
    [[nodiscard]] std::string bloqueio() const;
    /// Onde o registro e gravado. Vazio: so em memoria, e `salvarRegistro` nao
    /// grava nada - quem oferece "salvar" ao usuario tem de conferir isto antes
    /// de anunciar sucesso.
    [[nodiscard]] const std::string& arquivoDoRegistro() const;

private:
    /// O corpo de `carregarRegistro`, sem o tratamento do bloqueio.
    void lerRegistroDoArquivo();

    struct Impl;
    std::unique_ptr<Impl> d;
};

/// Monta a pilha de dispositivos padrao do programa, na ordem certa:
///
///     RegistroDeDesfazer -> CacheDeSetores -> EscalonadorDeIO -> meio fisico
///
/// Devolve tambem os ponteiros intermediarios, porque as telas de metricas
/// precisam consultar o cache e o escalonador.
struct PilhaDeDispositivos {
    DispositivoPtr topo;                        ///< o que as camadas de cima usam
    DispositivoPtr meio;                        ///< o dispositivo fisico ou a imagem
    CacheDeSetores* cache{nullptr};             ///< observador, nao dono
    EscalonadorDeIO* escalonador{nullptr};      ///< observador, nao dono
    RegistroDeDesfazer* desfazer{nullptr};      ///< observador, nao dono

    [[nodiscard]] explicit operator bool() const { return topo != nullptr; }
};

/// Monta a pilha padrao sobre um dispositivo ja aberto.
/// Se `permitirEscrita` for falso, o RegistroDeDesfazer ainda e inserido - ele
/// e quem recusa a escrita com uma mensagem util, em vez de deixar o erro
/// aparecer la embaixo, no CreateFile.
[[nodiscard]] PilhaDeDispositivos montarPilha(
    DispositivoPtr meio,
    CacheDeSetores::Config configDeCache = {},
    EscalonadorDeIO::Config configDeEscalonamento = {},
    RegistroDeDesfazer::Config configDeDesfazer = {});

/// Arquivo padrao do registro de desfazer de um alvo, o mesmo na CLI e na GUI.
/// Imagem: "<imagem>.desfazer.txt", ao lado dela. Disco fisico, em qualquer
/// grafia ("\\.\PhysicalDrive2", "//./PhysicalDrive2", "\\.\C:"):
/// "%ProgramData%\DiskEditor\PhysicalDrive2.desfazer.txt", numa pasta que so
/// administradores gravam (ver `Config::exigirArquivoProtegido`), porque o
/// nome do dispositivo + sufixo nao e um caminho de arquivo valido e porque o
/// registro de um disco fisico e aplicado por um processo elevado. O numero N
/// muda entre conexoes; por isso o desfazer confere o conteudo do disco antes
/// de restaurar. A funcao so calcula o caminho: a pasta e criada, protegida,
/// na primeira gravacao do registro.
[[nodiscard]] std::string caminhoPadraoDoRegistro(const std::string& alvo);

// `alvoEhDispositivo` (a decisao "disco fisico ou imagem", que tambem escolhe
// o caminho do registro e liga `exigirArquivoProtegido`) fica em
// dispositivo.hpp, junto de abrirImagem e abrirDiscoFisico.

}  // namespace disco
