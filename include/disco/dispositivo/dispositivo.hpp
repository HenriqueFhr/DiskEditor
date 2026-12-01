#pragma once
// ---------------------------------------------------------------------------
// disco/dispositivo/dispositivo.hpp  -  CAMADA 1
//
// A fronteira do trabalho. Abaixo desta camada existe hardware; acima dela,
// existe apenas INTERPRETACAO de bytes feita pelo proprio programa.
//
// Regra de ouro, valida para todo o resto do codigo:
//
//      nenhuma camada acima da 1 pode abrir arquivo, chamar API de sistema de
//      arquivos do hospedeiro, nem saber se a origem e uma imagem .img ou um
//      disco NVMe. Ela so pode pedir setores.
//
// Essa e a "independencia de dispositivo" da unidade 1 e o papel do driver de
// dispositivo da unidade 5: a mesma `Dispositivo` serve para um arquivo .img,
// para \\.\PhysicalDrive0 e para /dev/nvme0n1.
//
// A interface e tambem o ponto de DECORACAO. Cache de setores, escalonador de
// requisicoes e registro de desfazer sao todos `Dispositivo` que envolvem
// outro `Dispositivo` - exatamente a "maquina de niveis" da unidade 1, em que
// cada nivel oferece a mesma interface do nivel de baixo, com mais servico:
//
//   cliente -> RegistroDeDesfazer -> CacheDeSetores -> EscalonadorDeIO
//                                                   -> DispositivoFisicoWindows
// ---------------------------------------------------------------------------

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "disco/nucleo/bytes.hpp"

namespace disco {

/// Falha vinda do dispositivo (fim de midia, setor ilegivel, acesso negado).
class ErroDeDispositivo : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// Tentativa de escrita com o dispositivo em modo somente leitura, ou em uma
/// faixa protegida pelas regras de seguranca.
class EscritaNegada : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// Geometria e identificacao do meio de armazenamento.
struct InfoDispositivo {
    std::string descricao;                  ///< "WD SN740 238 GB" ou "teste.img"
    std::string caminho;                    ///< "\\\\.\\PhysicalDrive0"
    std::size_t bytesPorSetorLogico{512};
    std::size_t bytesPorSetorFisico{512};   ///< 4096 nos discos modernos
    std::uint64_t totalDeSetores{0};
    bool removivel{false};
    bool somenteLeitura{true};

    [[nodiscard]] std::uint64_t tamanhoEmBytes() const {
        return totalDeSetores * static_cast<std::uint64_t>(bytesPorSetorLogico);
    }
};

/// Prioridade de uma requisicao. Alimenta o escalonador de E/S por prioridades
/// (unidade de escalonamento). A navegacao do usuario e `Interativa`; uma
/// varredura de fundo e `Lote` e pode esperar.
enum class Prioridade : int {
    Interativa = 0,
    Normal     = 1,
    Lote       = 2,
};

/// CAMADA 1 - a unica porta de entrada aos dados do meio fisico.
class Dispositivo {
public:
    virtual ~Dispositivo() = default;

    Dispositivo(const Dispositivo&)            = delete;
    Dispositivo& operator=(const Dispositivo&) = delete;

    [[nodiscard]] virtual const InfoDispositivo& info() const = 0;

    // -----------------------------------------------------------------------
    // As DUAS unicas primitivas de acesso do programa inteiro.
    //
    // `destino` tem de ter exatamente quantidade * bytesPorSetorLogico bytes.
    // Toda transferencia e de setores INTEIROS e alinhada ao setor: e o que o
    // Windows exige de um handle sobre \\.\PhysicalDriveN, e e o que o
    // controlador do disco faz de verdade.
    // -----------------------------------------------------------------------
    virtual void lerSetores(Lba inicio, std::size_t quantidade,
                            std::span<std::byte> destino,
                            Prioridade prioridade = Prioridade::Normal) = 0;

    virtual void escreverSetores(Lba inicio, std::size_t quantidade,
                                 std::span<const std::byte> origem,
                                 Prioridade prioridade = Prioridade::Normal) = 0;

    /// Garante que o que foi escrito chegou ao meio. E a diferenca entre
    /// write-through e atualizacao periodica do cache (unidade de arquivos).
    virtual void sincronizar() {}

    // -----------------------------------------------------------------------
    // Conveniencias. NAO sao virtuais: sao escritas em termos das duas
    // primitivas acima, de modo que nenhuma subclasse possa burlar a regra.
    // -----------------------------------------------------------------------

    /// Le `quantidade` setores devolvendo um buffer novo.
    [[nodiscard]] std::vector<std::byte> ler(
        Lba inicio, std::size_t quantidade = 1,
        Prioridade prioridade = Prioridade::Normal);

    /// Le uma faixa ARBITRARIA de bytes, mesmo desalinhada: le os setores
    /// inteiros que a contem e recorta em memoria. Este metodo e o UNICO lugar
    /// do programa onde o desalinhamento e resolvido - as camadas de cima
    /// podem pedir "offset 1234, 7 bytes" sem se preocupar com alinhamento.
    [[nodiscard]] std::vector<std::byte> lerFaixa(
        std::uint64_t offsetEmBytes, std::size_t tamanho,
        Prioridade prioridade = Prioridade::Normal);

    /// Escreve uma faixa arbitraria preservando o resto dos setores afetados
    /// (read-modify-write). Toda edicao hexadecimal passa por aqui.
    void escreverFaixa(std::uint64_t offsetEmBytes, std::span<const std::byte> dados,
                       Prioridade prioridade = Prioridade::Normal);

    [[nodiscard]] std::size_t bytesPorSetor() const { return info().bytesPorSetorLogico; }
    [[nodiscard]] std::uint64_t totalDeSetores() const { return info().totalDeSetores; }
    [[nodiscard]] bool somenteLeitura() const { return info().somenteLeitura; }

protected:
    Dispositivo() = default;

    /// Confere se a faixa de setores existe no meio. Lanca ErroDeDispositivo.
    void exigeSetoresValidos(Lba inicio, std::size_t quantidade) const;
    /// Confere se o buffer tem o tamanho exato de `quantidade` setores.
    void exigeBufferDeSetores(std::size_t bytesDoBuffer, std::size_t quantidade) const;
    /// Lanca EscritaNegada se o dispositivo estiver em modo somente leitura.
    void exigePermissaoDeEscrita() const;
};

using DispositivoPtr = std::shared_ptr<Dispositivo>;

// ---------------------------------------------------------------------------
// Implementacoes concretas da camada 1.
// ---------------------------------------------------------------------------

/// O caminho nomeia um DISPOSITIVO do Windows, e nao um arquivo. A regra unica
/// do programa: CLI, GUI, abrirImagem e o caminho do registro de desfazer
/// decidem por ela.
///
/// Dispositivo: um prefixo de namespace (\\.\ ou \\?\, com barras em qualquer
/// sentido) seguido de um nome de dispositivo - PhysicalDrive2, C:,
/// GLOBALROOT\Device\Harddisk2\DR0.
///
/// NAO e dispositivo, embora comece por duas barras:
///   \\servidor\pasta\x.img      compartilhamento de rede (UNC)
///   \\?\C:\imagens\x.img        caminho longo de arquivo
///   \\?\UNC\servidor\pasta\x    caminho longo de rede
[[nodiscard]] bool alvoEhDispositivo(const std::string& caminho);

/// Arquivo de imagem (.img, .dd, VHD cru). Funciona sem privilegio algum e e o
/// alvo padrao de todo teste de ESCRITA. Recusa um caminho de dispositivo
/// (`alvoEhDispositivo`): aberto como "imagem", um disco fisico escaparia da
/// recusa do disco do sistema, que so `abrirDiscoFisico` faz.
[[nodiscard]] DispositivoPtr abrirImagem(const std::string& caminho,
                                         bool permitirEscrita = false,
                                         std::size_t bytesPorSetor = 512);

/// Cria um arquivo de imagem NOVO, do tamanho pedido, e o devolve aberto para
/// leitura e escrita.
///
/// Existe para que a criacao de um alvo tambem passe pela camada 1. Sem ela, a
/// unica forma de criar uma imagem seria abrir um fluxo de arquivo numa camada
/// de cima - a unica excecao que havia a regra de que so a camada 1 toca o
/// hospedeiro. Com ela, a regra nao tem excecao.
///
/// Recusa sobrescrever um arquivo existente a menos que `sobrescrever` seja
/// verdadeiro: apagar a imagem de outra pessoa por um erro de digitacao nao e
/// um risco que valha correr.
[[nodiscard]] DispositivoPtr criarImagem(const std::string& caminho,
                                         std::uint64_t tamanhoEmBytes,
                                         std::size_t bytesPorSetor = 512,
                                         bool sobrescrever = false);

/// Disco fisico do sistema. No Windows, CreateFileW sobre \\.\PhysicalDriveN
/// ou \\.\X:, com a geometria obtida por DeviceIoControl. Exige execucao como
/// administrador: e um caso concreto de instrucao privilegiada e da fronteira
/// modo usuario / modo nucleo da unidade 1.
[[nodiscard]] DispositivoPtr abrirDiscoFisico(const std::string& caminho,
                                              bool permitirEscrita = false);

/// Um disco fisico visto pelo sistema, para a tela de selecao.
struct DiscoDoSistema {
    std::string caminho;                    ///< "\\\\.\\PhysicalDrive0"
    std::string modelo;
    std::string numeroDeSerie;
    std::uint64_t tamanhoEmBytes{0};
    std::size_t bytesPorSetorLogico{512};
    std::size_t bytesPorSetorFisico{512};
    bool removivel{false};
    bool ehDiscoDoSistema{false};   ///< contem o volume de boot: nunca liberar escrita
};

/// Enumera os discos fisicos. Nao exige privilegio (so a LEITURA dos setores
/// exige), para que a tela inicial funcione mesmo sem elevacao.
[[nodiscard]] std::vector<DiscoDoSistema> listarDiscosDoSistema();

/// Verdadeiro se o processo esta em execucao com privilegio de administrador.
[[nodiscard]] bool processoElevado();

/// Uma particao vista como dispositivo independente, com LBA recomecando em
/// zero. E a "particao / volume / minidisk" da unidade de gerencia de arquivos:
/// o sistema de arquivos nao precisa saber onde o volume comeca no disco.
/// Tambem e, literalmente, o registrador de BASE e LIMITE da unidade de
/// gerencia de memoria: endereco_fisico = base + endereco_logico, com o acesso
/// fora de [0, limite) recusado.
[[nodiscard]] DispositivoPtr recortarVolume(DispositivoPtr disco, Lba primeiroSetor,
                                            std::uint64_t quantidadeDeSetores,
                                            std::string descricao,
                                            bool permitirEscrita = false);

}  // namespace disco
