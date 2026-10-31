// ---------------------------------------------------------------------------
// src/cli/comandos_didatico.cpp  -  o comando `didatico`
//
// A base de `src/didatico/` nao imprime nada por si: ela guarda a amarracao
// conceito do slide <-> estrutura real <-> numero medido. Este arquivo e a
// unica coisa que a le e mostra.
//
// Tres formas de uso, pensadas para tres momentos diferentes:
//
//      didatico                 o indice, para achar o topico
//      didatico <id>            a ficha completa de um topico
//      didatico --ementa        a tabela topico x onde aparece, que e o que se
//                               confere lado a lado com o plano de ensino
// ---------------------------------------------------------------------------
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "disco/cli/comando.hpp"
#include "disco/didatico/didatico.hpp"

namespace disco::cli {
namespace {

using didatico::Procedencia;
using didatico::Topico;

/// Imprime um texto de varias linhas com recuo fixo. O `conceito` dos topicos
/// vem com as quebras ja escolhidas (3 a 6 linhas); aqui so se acrescenta a
/// margem, para que a ficha fique legivel ao lado dos numeros.
void imprimirComRecuo(const std::string& texto, const char* recuo) {
    std::string linha;
    for (const char c : texto) {
        if (c == '\n') {
            std::printf("%s%s\n", recuo, linha.c_str());
            linha.clear();
        } else {
            linha += c;
        }
    }
    if (!linha.empty()) std::printf("%s%s\n", recuo, linha.c_str());
}

/// Quebra um paragrafo de uma linha so em linhas de no maximo `largura`
/// colunas, sem cortar palavra. Usado em `ondeNoPrograma`, que e escrito como
/// texto corrido.
void imprimirEmbrulhado(const std::string& texto, const char* recuo,
                        std::size_t largura) {
    std::string linha;
    std::string palavra;
    const auto despejar = [&] {
        if (!linha.empty()) {
            std::printf("%s%s\n", recuo, linha.c_str());
            linha.clear();
        }
    };
    const auto acrescentar = [&] {
        if (palavra.empty()) return;
        if (!linha.empty() && linha.size() + 1 + palavra.size() > largura) despejar();
        if (!linha.empty()) linha += ' ';
        linha += palavra;
        palavra.clear();
    };

    for (const char c : texto) {
        if (c == ' ' || c == '\n') {
            acrescentar();
        } else {
            palavra += c;
        }
    }
    acrescentar();
    despejar();
}

void imprimirFicha(const Topico& t) {
    std::printf("%s\n", t.nome.c_str());
    std::printf("%s\n\n", std::string(t.nome.size(), '=').c_str());
    std::printf("id ......................... %s\n", t.id.c_str());
    std::printf("unidade .................... %d\n", t.unidade);
    std::printf("slide ...................... %s\n", t.slide.c_str());
    std::printf("procedencia ................ %s%s\n",
                didatico::nomeDaProcedencia(t.procedencia),
                t.procedencia == Procedencia::Extensao
                    ? "  (NAO esta nos slides: entra como aprofundamento)"
                    : "  (consta do plano de ensino)");

    std::printf("\nO QUE O SLIDE DIZ\n");
    imprimirComRecuo(t.conceito, "  ");

    std::printf("\nONDE ESTA NO PROGRAMA\n");
    imprimirEmbrulhado(t.ondeNoPrograma, "  ", 74);

    if (!t.estruturasReais.empty()) {
        std::printf("\nESTRUTURAS REAIS CORRESPONDENTES\n");
        for (const auto& e : t.estruturasReais) {
            std::printf("  - %s\n", e.c_str());
        }
    }

    std::printf("\nCOMO OBSERVAR\n  %s\n", t.comoObservar.c_str());
    return;
}

void imprimirIndice(const std::vector<const Topico*>& topicos) {
    std::size_t larguraId = 0;
    for (const Topico* t : topicos) larguraId = std::max(larguraId, t->id.size());

    int unidadeAtual = -1;
    for (const Topico* t : topicos) {
        if (t->unidade != unidadeAtual) {
            unidadeAtual = t->unidade;
            std::printf("\nunidade %02d - %s\n", unidadeAtual, t->slide.c_str());
        }
        std::printf("  %-*s  %s%s\n", static_cast<int>(larguraId), t->id.c_str(),
                    t->nome.c_str(),
                    t->procedencia == Procedencia::Extensao ? "  [extensao]" : "");
    }
}

int comandoDidatico(const Argumentos& args) {
    const auto& todos = didatico::todosOsTopicos();
    const auto resumo = didatico::resumoDaBase();

    // -- didatico --ementa: a tabela de conferencia com o plano de ensino --
    if (args.temOpcao("ementa")) {
        std::printf(
            "CONFERENCIA COM O PLANO DE ENSINO\n"
            "Sistemas Operacionais (CMP.185.0.1) - FURB\n"
            "\n"
            "Cada linha e um topico da disciplina e o lugar do programa que o\n"
            "realiza em codigo executavel. A coluna 'proc.' separa o que consta\n"
            "dos slides ('slide') do que entra como aprofundamento declarado\n"
            "('ext.'): um trabalho que alega cobrir ementa inexistente perde\n"
            "credibilidade.\n\n");

        std::printf("%-3s %-8s %-34s %-10s %s\n", "un.", "proc.", "topico", "id",
                    "onde observar");
        std::printf("%s\n", std::string(118, '-').c_str());
        for (const Topico& t : todos) {
            std::printf("%-3d %-8s %-34.34s %-10.10s %s\n", t.unidade,
                        t.procedencia == Procedencia::Extensao ? "ext." : "slide",
                        t.nome.c_str(), t.id.c_str(), t.comoObservar.c_str());
        }
        std::printf("%s\n", std::string(118, '-').c_str());
        std::printf(
            "\n%zu topicos em %zu unidades: %zu dos slides e %zu de extensao.\n",
            resumo.total, resumo.unidades, resumo.deSlide, resumo.deExtensao);
        std::printf(
            "\nPara a ficha completa de um topico, com o texto do conceito e as\n"
            "estruturas de disco correspondentes: disco-cli didatico <id>\n");
        return 0;
    }

    // -- didatico --unidade=N ----------------------------------------------
    if (args.temOpcao("unidade")) {
        const auto unidade = static_cast<int>(args.opcaoNumero("unidade", 0));
        const auto daUnidade = didatico::topicosDaUnidade(unidade);
        if (daUnidade.empty()) {
            std::printf("nenhum topico registrado para a unidade %d.\n", unidade);
            std::printf("unidades cobertas:");
            for (const int u : didatico::unidadesCobertas()) std::printf(" %d", u);
            std::printf("\n");
            return 1;
        }
        std::printf("unidade %d - %zu topico%s\n", unidade, daUnidade.size(),
                    daUnidade.size() == 1 ? "" : "s");
        imprimirIndice(daUnidade);
        std::printf("\nficha completa: disco-cli didatico <id>\n");
        return 0;
    }

    // -- didatico <id> ou didatico <termo de busca> ------------------------
    if (!args.posicionais.empty()) {
        const std::string pedido = args.posicionais[0];
        if (const Topico* t = didatico::topicoPorId(pedido)) {
            imprimirFicha(*t);
            return 0;
        }
        const auto achados = didatico::procurarTopicos(pedido);
        if (achados.empty()) {
            std::printf("nenhum topico com id ou texto '%s'.\n", pedido.c_str());
            std::printf("use 'disco-cli didatico' para ver o indice.\n");
            return 1;
        }
        if (achados.size() == 1) {
            imprimirFicha(*achados.front());
            return 0;
        }
        std::printf("'%s' aparece em %zu topicos:\n", pedido.c_str(), achados.size());
        imprimirIndice(achados);
        std::printf("\nficha completa: disco-cli didatico <id>\n");
        return 0;
    }

    // -- didatico: o indice --------------------------------------------------
    std::printf(
        "MODO DIDATICO - conceito do slide, estrutura real e numero medido\n"
        "\n"
        "%zu topicos em %zu unidades (%zu dos slides, %zu de extensao declarada).\n"
        "Cada topico diz o que a aula cobra, onde isso esta realizado no codigo,\n"
        "quais estruturas de disco correspondem e qual comando mostra o numero.\n",
        resumo.total, resumo.unidades, resumo.deSlide, resumo.deExtensao);

    std::vector<const Topico*> ponteiros;
    ponteiros.reserve(todos.size());
    for (const Topico& t : todos) ponteiros.push_back(&t);
    imprimirIndice(ponteiros);

    std::printf(
        "\nuso:\n"
        "  disco-cli didatico <id>          ficha completa de um topico\n"
        "  disco-cli didatico --unidade=12  so os topicos de uma unidade\n"
        "  disco-cli didatico --ementa      tabela topico x onde aparece\n"
        "  disco-cli didatico <texto>       busca por nome ou estrutura real\n");
    return 0;
}

const RegistraComando regDidatico{{
    "didatico",
    "liga cada conceito dos slides ao codigo e ao numero que o mede",
    "didatico [id | texto] [--unidade=N] [--ementa]",
    comandoDidatico,
}};

}  // namespace
}  // namespace disco::cli
