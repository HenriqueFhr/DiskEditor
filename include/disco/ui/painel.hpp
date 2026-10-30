#pragma once
// ---------------------------------------------------------------------------
// disco/ui/painel.hpp  -  CAMADA 4
//
// A camada de apresentacao, no modelo do ImHex: a janela e so um espaco de
// ancoragem (dock space), e cada funcao do programa e um PAINEL independente
// que se encaixa nela.
//
// Um painel nao sabe decodificar nada. Ele le a `Sessao` e chama a camada 3.
// Essa separacao e o que permite ao mesmo painel de navegacao funcionar em
// FAT32 e em NTFS sem uma linha de condicional, e e o que permite testar todo
// o programa pela linha de comando, sem abrir janela.
//
// Regra para quem escreve painel: NENHUM trabalho ilimitado dentro de
// `desenhar()`. O desenho acontece a cada quadro, e qualquer custo
// proporcional ao tamanho do disco - varredura da tabela de arquivos, mapa de
// ocupacao, busca por sequencia de bytes - trava a interface. Esse trabalho vai
// para uma tarefa do `GerenciadorDeTarefas`, e o painel desenha o resultado
// quando ele chega. E a razao pela qual o programa precisa de concorrencia - e
// nao um enfeite.
//
// Uma leitura LIMITADA e sob demanda e permitida: o editor hexadecimal le os
// poucos setores da janela visivel quando o setor em foco muda, com
// `Prioridade::Interativa`. O critario e o limite, nao o ato de ler: se o custo
// cresce com o tamanho do disco, e tarefa.
// ---------------------------------------------------------------------------

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "disco/arquivos/sistema_arquivos.hpp"
#include "disco/dispositivo/registro_desfazer.hpp"
#include "disco/nucleo/gerenciador_tarefas.hpp"
#include "disco/nucleo/gerenciador_travas.hpp"
#include "disco/particao/tabela_particoes.hpp"

namespace disco::ui {

/// Estado compartilhado do programa: o alvo aberto, a tabela de particoes, o
/// volume montado e os gerenciadores. E o unico ponto de encontro entre os
/// paineis.
///
/// Acesso concorrente: as TAREFAS tambem leem daqui. Os campos sao protegidos
/// por `mutex`; os paineis tomam um retrato sob trava e desenham fora dela,
/// para que o desenho nunca bloqueie a varredura nem o contrario.
class Sessao {
public:
    Sessao();
    ~Sessao();

    Sessao(const Sessao&)            = delete;
    Sessao& operator=(const Sessao&) = delete;

    // -- abertura e fechamento ---------------------------------------------
    void abrirImagem(const std::string& caminho, bool permitirEscrita);
    void abrirDiscoFisico(const std::string& caminho, bool permitirEscrita);
    void fechar();
    [[nodiscard]] bool abertoAlgumAlvo() const;

    /// Monta o sistema de arquivos da particao de numero `n` (1 a N).
    /// `n` igual a zero monta o dispositivo inteiro como um unico volume, para
    /// o caso de midia sem tabela de particoes.
    void montarParticao(int n);
    void desmontar();

    // -- consulta (tomam a trava internamente) -----------------------------
    [[nodiscard]] std::optional<InfoDispositivo> infoDoAlvo() const;
    [[nodiscard]] std::optional<TabelaDeParticoes> tabelaDeParticoes() const;
    [[nodiscard]] std::optional<InfoVolume> infoDoVolume() const;
    [[nodiscard]] int particaoMontada() const;
    [[nodiscard]] std::vector<DiscoDoSistema> discosDoSistema() const;
    /// Mensagem do ultimo erro, para a barra de estado. Esvazia ao ser lida.
    [[nodiscard]] std::string consumirErro();
    void relatarErro(std::string mensagem);

    // -- acesso direto, para quem precisa chamar a camada 3 ----------------
    //
    // O chamador PRECISA segurar `trava()` enquanto usa os ponteiros, porque
    // uma troca de alvo em outra thread os invalidaria.
    [[nodiscard]] std::unique_lock<std::mutex> trava() const;
    [[nodiscard]] Dispositivo* dispositivo() const;          ///< topo da pilha
    [[nodiscard]] Dispositivo* dispositivoDoVolume() const;  ///< recorte da particao
    [[nodiscard]] SistemaDeArquivos* volume() const;
    [[nodiscard]] CacheDeSetores* cache() const;
    [[nodiscard]] EscalonadorDeIO* escalonador() const;
    [[nodiscard]] RegistroDeDesfazer* desfazer() const;

    [[nodiscard]] GerenciadorDeTarefas& tarefas();
    [[nodiscard]] GerenciadorDeTravas& travas();

    // -- navegacao, compartilhada entre os paineis -------------------------
    //
    // Clicar num arquivo no painel de navegacao deve levar o editor
    // hexadecimal ao primeiro setor dele, e o mapa de ocupacao a destacar os
    // clusters: por isso o foco e estado da sessao, nao de um painel.
    void irParaSetor(Lba lba);
    void irParaCluster(Cluster cluster);
    void selecionarEntrada(const EntradaDeDiretorio& entrada);
    void limparSelecao();
    [[nodiscard]] Lba setorEmFoco() const;
    [[nodiscard]] std::optional<EntradaDeDiretorio> entradaSelecionada() const;
    [[nodiscard]] std::string caminhoAtual() const;
    void definirCaminhoAtual(std::string caminho);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

/// Em que grupo de menu o painel aparece. Os grupos seguem as CAMADAS, para
/// que a propria interface ensine a arquitetura.
enum class GrupoDePainel {
    Dispositivo,    ///< camada 1: alvo, geometria, cache, escalonador, desfazer
    Particoes,      ///< camada 2: MBR, GPT
    Arquivos,       ///< camada 3: navegacao, clusters, espaco livre, metadados
    Hexadecimal,    ///< camada 4: editor, busca, inspetor de estruturas
    Concorrencia,   ///< camada 0: tarefas, travas, banqueiro
    Didatico,       ///< o mapeamento com a ementa, lado a lado com as medidas
    Ajuda,
};

[[nodiscard]] const char* nomeDoGrupo(GrupoDePainel g);

/// Um painel da interface.
class Painel {
public:
    virtual ~Painel() = default;

    Painel(const Painel&)            = delete;
    Painel& operator=(const Painel&) = delete;

    /// Titulo da janela. Precisa ser estavel: o ImGui o usa como identidade
    /// para gravar a posicao no arquivo de layout.
    [[nodiscard]] virtual const char* titulo() const = 0;
    [[nodiscard]] virtual GrupoDePainel grupo() const = 0;

    /// Desenha o conteudo. Chamado uma vez por quadro, JA dentro do
    /// Begin/End da janela - o painel nao abre nem fecha a propria janela.
    virtual void desenhar(Sessao& sessao) = 0;

    /// Falso esconde o painel do menu (por exemplo, um painel de NTFS quando o
    /// volume montado e FAT32).
    [[nodiscard]] virtual bool disponivel(const Sessao&) const { return true; }

    /// Visivel ao abrir o programa pela primeira vez.
    [[nodiscard]] virtual bool visivelPorPadrao() const { return false; }

    bool& visivel() { return visivel_; }

protected:
    // Declarar o construtor de copia como `delete` suprime o construtor
    // padrao implicito; sem esta linha, nenhum painel concreto pode ser
    // construido.
    Painel() = default;

private:
    bool visivel_{false};
};

using PainelPtr = std::unique_ptr<Painel>;

/// Registro de paineis. Cada arquivo de painel se registra na inicializacao,
/// de modo que acrescentar um painel novo nao exige alterar o aplicativo -
/// e a ideia de registro de conteudo do ImHex, reduzida ao essencial.
class RegistroDePaineis {
public:
    static RegistroDePaineis& instancia();

    void registrar(PainelPtr painel);
    [[nodiscard]] const std::vector<PainelPtr>& paineis() const;

private:
    RegistroDePaineis() = default;
    std::vector<PainelPtr> paineis_;
};

/// Auxiliar para registrar um painel em escopo de arquivo:
///
///     namespace { disco::ui::RegistraPainel<PainelDeParticoes> reg; }
template <typename T>
struct RegistraPainel {
    RegistraPainel() {
        RegistroDePaineis::instancia().registrar(std::make_unique<T>());
    }
};

/// Executa o aplicativo: cria a janela, o espaco de ancoragem e o laco
/// principal, desenhando todos os paineis registrados. Devolve o codigo de
/// saida do processo.
int executarAplicativo(int argc, char** argv);

}  // namespace disco::ui
