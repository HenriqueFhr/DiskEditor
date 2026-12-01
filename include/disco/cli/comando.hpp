#pragma once
// ---------------------------------------------------------------------------
// disco/cli/comando.hpp  -  CAMADA 4b
//
// Registro de comandos da linha de comando. Mesma ideia do registro de
// paineis: cada arquivo de comandos se registra sozinho, e acrescentar um
// comando novo nao exige alterar o programa principal.
//
// A CLI nao e um brinde. Ela e:
//   * o jeito de testar a camada 3 sem abrir janela, inclusive em teste
//     automatizado;
//   * a forma de produzir saida copiavel para o relatorio do trabalho;
//   * o "interpretador de comandos" da unidade de revisao de software, aqui do
//     lado de fora do nucleo, como os slides descrevem o shell.
// ---------------------------------------------------------------------------

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "disco/arquivos/sistema_arquivos.hpp"
#include "disco/dispositivo/registro_desfazer.hpp"

namespace disco::cli {

/// Argumentos ja separados: posicionais e opcoes.
struct Argumentos {
    std::vector<std::string> posicionais;
    std::map<std::string, std::string> opcoes;   ///< "--particao" -> "3"
    /// Opcoes dadas SEM valor ("--escrita", "-n" no fim da linha). Em
    /// `opcoes` elas valem "1", como sempre valeram; este conjunto e o que
    /// distingue "--texto" (sem valor) de "--texto=1" (o texto "1").
    std::set<std::string> semValor;
    bool temOpcao(const std::string& nome) const;
    /// A opcao foi dada sem valor.
    [[nodiscard]] bool opcaoSemValor(const std::string& nome) const {
        return semValor.count(nome) != 0;
    }
    std::string opcao(const std::string& nome, const std::string& padrao = {}) const;
    long long opcaoNumero(const std::string& nome, long long padrao) const;
    /// Aceita decimal e hexadecimal com prefixo 0x.
    static long long numero(const std::string& texto);
};

struct Comando {
    std::string nome;
    std::string resumo;         ///< uma linha, para a ajuda
    std::string uso;            ///< "hex <alvo> <lba> [-n N]"
    /// Devolve o codigo de saida do processo.
    std::function<int(const Argumentos&)> executar;
};

class RegistroDeComandos {
public:
    static RegistroDeComandos& instancia();
    void registrar(Comando comando);
    [[nodiscard]] const std::vector<Comando>& comandos() const;
    [[nodiscard]] const Comando* encontrar(const std::string& nome) const;

private:
    RegistroDeComandos() = default;
    std::vector<Comando> comandos_;
};

/// Auxiliar de registro em escopo de arquivo.
struct RegistraComando {
    explicit RegistraComando(Comando c) {
        RegistroDeComandos::instancia().registrar(std::move(c));
    }
};

/// Abre o alvo decidindo pelo formato do caminho: um caminho que comece com
/// "\\.\" e disco fisico; qualquer outro e arquivo de imagem. Monta a pilha
/// padrao de dispositivos (desfazer -> cache -> escalonador -> meio).
///
/// Opcoes reconhecidas, validas em todos os comandos:
///   --escrita              libera a gravacao (sem ela, somente leitura)
///   --cache=N              molduras do cache de setores (0 desliga o cache)
///   --substituicao=NOME    fifo | lru | nru | lfu | segunda-chance | aleatoria
///   --escalonador=NOME     fcfs | sjf | circular | prioridade | sstf | scan ...
///   --quantum=N            setores por quantum das politicas preemptivas
///   --setor=N              tamanho do setor da imagem (padrao 512)
[[nodiscard]] PilhaDeDispositivos abrirAlvo(const Argumentos& args);

/// Monta o sistema de arquivos da particao pedida em `--particao=N`.
/// Sem a opcao, tenta montar o alvo inteiro como um unico volume.
/// Devolve o volume montado e o dispositivo recortado que o sustenta.
struct VolumeAberto {
    DispositivoPtr dispositivo;
    SistemaDeArquivosPtr sistema;
    int numeroDaParticao{0};
};
[[nodiscard]] VolumeAberto montarDaLinhaDeComando(const Argumentos& args,
                                                  const PilhaDeDispositivos& pilha);

/// Registra no registro de desfazer TUDO o que a escrita nao pode tocar: a
/// tabela de particoes, sempre; as estruturas do sistema de arquivos da
/// particao de --particao=N; e, num alvo SEM tabela de particoes
/// (superfloppy), as do volume que ocupa o alvo inteiro. Usada por todo
/// comando que grava (editar, desfazer para avisar, eventos --escrever).
void protegerEstruturasVitais(const Argumentos& args, const PilhaDeDispositivos& pilha);

/// Hexdump no formato classico: deslocamento, 16 bytes, coluna de texto.
[[nodiscard]] std::string formatarHexdump(const std::vector<std::byte>& dados,
                                          std::uint64_t offsetInicial = 0,
                                          std::size_t bytesPorLinha = 16);

}  // namespace disco::cli
