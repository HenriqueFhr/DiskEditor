// ---------------------------------------------------------------------------
// src/didatico/base.cpp  -  o registro e as consultas da base didatica
//
// Os topicos chegam aqui por inicializacao estatica, de arquivos diferentes e
// em ordem que a linguagem NAO define. Por isso o registro e um vetor sem
// ordem e a ordenacao acontece na primeira consulta: assim a saida do comando
// `didatico` e estavel entre compilacoes, independente da ordem em que o
// linkeditor dispuser as unidades de traducao.
// ---------------------------------------------------------------------------
#include "disco/didatico/didatico.hpp"

#include <algorithm>
#include <cctype>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace disco::didatico {

const char* nomeDaProcedencia(Procedencia p) {
    switch (p) {
        case Procedencia::Slide:    return "slide";
        case Procedencia::Extensao: return "extensao";
    }
    return "?";
}

namespace {

/// O registro cru, na ordem em que os arquivos se registraram.
struct Registro {
    std::mutex mutex;
    std::vector<Topico> topicos;
};

Registro& registro() {
    // Funcao-local estatica, e nao variavel global: garante que o registro
    // exista antes do primeiro `registrarTopicos`, qualquer que seja a ordem
    // de inicializacao dos outros arquivos.
    static Registro r;
    return r;
}

[[nodiscard]] std::string minusculo(const std::string& texto) {
    std::string saida = texto;
    for (char& c : saida) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return saida;
}

}  // namespace

void registrarTopicos(std::vector<Topico> topicos) {
    Registro& r = registro();
    std::lock_guard<std::mutex> trava(r.mutex);
    r.topicos.insert(r.topicos.end(), std::make_move_iterator(topicos.begin()),
                     std::make_move_iterator(topicos.end()));
}

const std::vector<Topico>& todosOsTopicos() {
    // Inicializacao na primeira chamada: os quatro grupos sao pedidos aqui,
    // explicitamente, e so depois o que tiver sido acrescentado em tempo de
    // execucao e juntado.
    static const std::vector<Topico> ordenados = [] {
        registrarTopicos(topicosDeFundamentos());
        registrarTopicos(topicosDeProcessos());
        registrarTopicos(topicosDeMemoria());
        registrarTopicos(topicosDeArquivos());

        Registro& r = registro();
        std::lock_guard<std::mutex> trava(r.mutex);
        std::vector<Topico> copia = r.topicos;
        std::sort(copia.begin(), copia.end(), [](const Topico& a, const Topico& b) {
            if (a.unidade != b.unidade) return a.unidade < b.unidade;
            return a.nome < b.nome;
        });
        return copia;
    }();
    return ordenados;
}

std::vector<const Topico*> topicosDaUnidade(int unidade) {
    std::vector<const Topico*> saida;
    for (const Topico& t : todosOsTopicos()) {
        if (t.unidade == unidade) saida.push_back(&t);
    }
    return saida;
}

const Topico* topicoPorId(const std::string& id) {
    const std::string alvo = minusculo(id);
    for (const Topico& t : todosOsTopicos()) {
        if (t.id == alvo) return &t;
    }
    return nullptr;
}

std::vector<const Topico*> procurarTopicos(const std::string& termo) {
    const std::string alvo = minusculo(termo);
    std::vector<const Topico*> saida;
    if (alvo.empty()) return saida;

    for (const Topico& t : todosOsTopicos()) {
        bool achou = minusculo(t.id).find(alvo) != std::string::npos ||
                     minusculo(t.nome).find(alvo) != std::string::npos ||
                     minusculo(t.ondeNoPrograma).find(alvo) != std::string::npos;
        if (!achou) {
            for (const std::string& e : t.estruturasReais) {
                if (minusculo(e).find(alvo) != std::string::npos) achou = true;
            }
        }
        if (achou) saida.push_back(&t);
    }
    return saida;
}

std::vector<int> unidadesCobertas() {
    std::set<int> vistas;
    for (const Topico& t : todosOsTopicos()) vistas.insert(t.unidade);
    return {vistas.begin(), vistas.end()};
}

ResumoDaBase resumoDaBase() {
    ResumoDaBase r;
    for (const Topico& t : todosOsTopicos()) {
        ++r.total;
        if (t.procedencia == Procedencia::Extensao) {
            ++r.deExtensao;
        } else {
            ++r.deSlide;
        }
    }
    r.unidades = unidadesCobertas().size();
    return r;
}

}  // namespace disco::didatico
