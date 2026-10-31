#pragma once
// ---------------------------------------------------------------------------
// disco/didatico/didatico.hpp  -  CAMADA 4c
//
// A base de conhecimento do MODO DIDATICO.
//
// O programa mede muita coisa: taxa de acerto do cache, faltas de pagina,
// deslocamento do cabecote, turnaround, ocupacao do pool, slack space. Um
// numero sozinho, porem, nao vale nota: vale o numero AO LADO DO CONCEITO que
// ele instancia. Este modulo e o elo.
//
// Cada `Topico` liga tres coisas que, no trabalho, tem de ser a mesma:
//
//      CONCEITO DO SLIDE   <->   ESTRUTURA REAL   <->   NUMERO MEDIDO
//      "falta de pagina"         $Bitmap, FAT1          CacheDeSetores::faltas
//
// A base e deliberadamente HONESTA sobre a origem de cada topico. Alguns
// assuntos que o programa trata bem - GPT, escalonamento de disco, seek e
// latencia rotacional, RAID, algoritmo otimo de substituicao - NAO estao nos
// slides da disciplina. Esses vem marcados como `Procedencia::Extensao`, e o
// comando `didatico --ementa` os separa dos demais. Um trabalho que alega
// cobrir ementa inexistente perde credibilidade; um que distingue conteudo de
// aprofundamento ganha.
//
// Os arquivos de `src/didatico/` apenas registram topicos nesta base, cada um
// cuidando de um grupo de unidades. Nenhum deles conhece a interface: quem
// imprime e o comando `didatico`, na camada 4.
// ---------------------------------------------------------------------------

#include <string>
#include <vector>

namespace disco::didatico {

/// De onde vem o topico. A distincao e o que separa "o trabalho cobre a
/// ementa" de "o trabalho inventa ementa".
enum class Procedencia {
    Slide,      ///< esta nos slides da disciplina, no arquivo indicado
    Extensao,   ///< nao esta nos slides; entra como aprofundamento declarado
};

[[nodiscard]] const char* nomeDaProcedencia(Procedencia p);

/// Um topico do plano de ensino, amarrado ao codigo que o realiza.
struct Topico {
    std::string id;                 ///< "substituicao-de-pagina" (chave da consulta)
    std::string nome;               ///< "Substituicao de pagina"
    int unidade{0};                 ///< 12
    std::string slide;              ///< "12-GerenciaMemoriaII"
    Procedencia procedencia{Procedencia::Slide};

    /// O que o slide diz, em 3 a 6 linhas, com as definicoes e as formulas que
    /// a disciplina cobra. Sem acentuacao, como todo o resto da saida.
    std::string conceito;
    /// Onde o conceito esta REALIZADO em codigo: classe, campo, funcao.
    std::string ondeNoPrograma;
    /// A linha de comando que mostra o numero. Copiavel.
    std::string comoObservar;
    /// As estruturas de disco correspondentes: "$Bitmap do NTFS", "FAT1".
    std::vector<std::string> estruturasReais;
};

// ---------------------------------------------------------------------------
// Os grupos da base, um por arquivo de `src/didatico/`.
//
// Sao funcoes chamadas explicitamente por `base.cpp`, e nao objetos que se
// registram sozinhos na inicializacao estatica. O motivo e de ligacao, nao de
// gosto: `libdisco.a` e biblioteca ESTATICA, e o linkeditor so traz para o
// executavel os objetos cujos simbolos alguem referencia. Um arquivo que
// contivesse apenas um registrador global seria descartado em silencio, e a
// base chegaria vazia ao programa.
// ---------------------------------------------------------------------------
[[nodiscard]] std::vector<Topico> topicosDeFundamentos();   ///< unidades 1 a 6
[[nodiscard]] std::vector<Topico> topicosDeProcessos();     ///< unidades 7 a 10
[[nodiscard]] std::vector<Topico> topicosDeMemoria();       ///< unidades 11 a 13
[[nodiscard]] std::vector<Topico> topicosDeArquivos();      ///< unidades 14 a 17

/// Acrescenta topicos a base em tempo de execucao. Nao e necessario para os
/// grupos acima; existe para que outro modulo possa estender a base sem
/// alterar este cabecalho.
void registrarTopicos(std::vector<Topico> topicos);

/// Todos os topicos, ordenados por unidade e, dentro da unidade, por nome.
/// A ordenacao e feita aqui porque a ordem de inicializacao estatica entre
/// unidades de traducao nao e definida pela linguagem.
[[nodiscard]] const std::vector<Topico>& todosOsTopicos();

/// Os topicos de uma unidade (o numero do conjunto de slides).
[[nodiscard]] std::vector<const Topico*> topicosDaUnidade(int unidade);

/// Busca exata por id. Devolve nulo se nao houver.
[[nodiscard]] const Topico* topicoPorId(const std::string& id);

/// Busca por pedaco de texto no id, no nome ou nas estruturas reais.
[[nodiscard]] std::vector<const Topico*> procurarTopicos(const std::string& termo);

/// As unidades que a base cobre, em ordem crescente.
[[nodiscard]] std::vector<int> unidadesCobertas();

/// Quantos topicos, e quantos deles sao extensao.
struct ResumoDaBase {
    std::size_t total{0};
    std::size_t deSlide{0};
    std::size_t deExtensao{0};
    std::size_t unidades{0};
};
[[nodiscard]] ResumoDaBase resumoDaBase();

}  // namespace disco::didatico
