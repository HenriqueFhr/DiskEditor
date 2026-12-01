// ---------------------------------------------------------------------------
// src/cli/main.cpp  -  interpretador de comandos
// ---------------------------------------------------------------------------
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>

#include "disco/cli/comando.hpp"
#include "disco/nucleo/diario.hpp"

// O runtime do MinGW expande curingas do argv ANTES do main, como um shell
// Unix: "\\?\C:\x.img" virava "\\x.img" (o '?' casou com um caractere), e um
// argumento com '*' viraria a lista de arquivos da pasta atual. Num programa
// que recebe caminhos de dispositivo e padroes, o argumento tem de chegar como
// foi digitado. Zero desliga a expansao (lido pelo codigo de partida do CRT).
extern "C" {
int _dowildcard = 0;
}

namespace disco::cli {

// ---------------------------------------------------------------------------
// Argumentos
// ---------------------------------------------------------------------------
bool Argumentos::temOpcao(const std::string& nome) const {
    return opcoes.find(nome) != opcoes.end();
}

std::string Argumentos::opcao(const std::string& nome, const std::string& padrao) const {
    const auto it = opcoes.find(nome);
    return it == opcoes.end() ? padrao : it->second;
}

long long Argumentos::numero(const std::string& texto) {
    if (texto.empty()) throw std::invalid_argument("numero vazio");
    std::size_t consumidos = 0;
    const int base = (texto.size() > 2 && texto[0] == '0' &&
                      (texto[1] == 'x' || texto[1] == 'X'))
                         ? 16
                         : 10;
    const long long v = std::stoll(texto, &consumidos, base);
    if (consumidos != texto.size()) {
        throw std::invalid_argument("'" + texto + "' nao e um numero valido");
    }
    return v;
}

long long Argumentos::opcaoNumero(const std::string& nome, long long padrao) const {
    const auto it = opcoes.find(nome);
    if (it == opcoes.end() || it->second.empty()) return padrao;
    return numero(it->second);
}

// ---------------------------------------------------------------------------
// Registro
// ---------------------------------------------------------------------------
RegistroDeComandos& RegistroDeComandos::instancia() {
    static RegistroDeComandos r;
    return r;
}

void RegistroDeComandos::registrar(Comando comando) {
    comandos_.push_back(std::move(comando));
}

const std::vector<Comando>& RegistroDeComandos::comandos() const { return comandos_; }

const Comando* RegistroDeComandos::encontrar(const std::string& nome) const {
    for (const auto& c : comandos_) {
        if (c.nome == nome) return &c;
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Hexdump
// ---------------------------------------------------------------------------
std::string formatarHexdump(const std::vector<std::byte>& dados,
                            std::uint64_t offsetInicial, std::size_t bytesPorLinha) {
    if (bytesPorLinha == 0) bytesPorLinha = 16;
    std::string saida;
    saida.reserve(dados.size() / bytesPorLinha * 80 + 80);

    char linha[200];
    for (std::size_t i = 0; i < dados.size(); i += bytesPorLinha) {
        std::snprintf(linha, sizeof linha, "%010llX  ",
                      static_cast<unsigned long long>(offsetInicial + i));
        saida += linha;

        // Coluna hexadecimal, com um espaco extra no meio para facilitar a
        // contagem de deslocamentos.
        for (std::size_t j = 0; j < bytesPorLinha; ++j) {
            if (j == bytesPorLinha / 2) saida += ' ';
            if (i + j < dados.size()) {
                std::snprintf(linha, sizeof linha, "%02X ",
                              std::to_integer<unsigned>(dados[i + j]));
                saida += linha;
            } else {
                saida += "   ";
            }
        }

        // Coluna de texto: so os imprimiveis de 7 bits, o resto como ponto.
        saida += " |";
        for (std::size_t j = 0; j < bytesPorLinha && i + j < dados.size(); ++j) {
            const auto v = std::to_integer<unsigned char>(dados[i + j]);
            saida += (v >= 0x20 && v < 0x7F) ? static_cast<char>(v) : '.';
        }
        saida += "|\n";
    }
    return saida;
}

// ---------------------------------------------------------------------------
// Ajuda
// ---------------------------------------------------------------------------
namespace {

void imprimirAjuda() {
    std::printf(
        "DiskEditor - acesso ao disco abaixo do sistema de arquivos\n"
        "Trabalho Final de Sistemas Operacionais (CMP.185.0.1) - FURB\n"
        "\n"
        "uso: disco-cli <comando> [argumentos] [opcoes]\n"
        "\n"
        "comandos:\n");

    const auto& comandos = RegistroDeComandos::instancia().comandos();
    std::size_t largura = 0;
    for (const auto& c : comandos) largura = std::max(largura, c.nome.size());
    for (const auto& c : comandos) {
        std::printf("  %-*s  %s\n", static_cast<int>(largura), c.nome.c_str(),
                    c.resumo.c_str());
    }

    std::printf(
        "\n"
        "opcoes gerais:\n"
        "  --escrita              libera a gravacao (padrao: somente leitura)\n"
        "  --particao=N           opera na particao N do alvo\n"
        "  --cache=N              molduras do cache de setores (0 desliga)\n"
        "  --substituicao=NOME    fifo | lru | nru | lfu | segunda-chance | aleatoria\n"
        "  --escalonador=NOME     fcfs | sjf | circular | prioridade | sstf | scan | c-scan\n"
        "  --quantum=N            setores por quantum\n"
        "  --setor=N              tamanho do setor da imagem (padrao 512)\n"
        "  --didatico             explica o conceito ao lado de cada medida\n"
        "\n"
        "um alvo e um arquivo de imagem (teste.img) ou um disco fisico\n"
        "(\\\\.\\PhysicalDrive0), este ultimo exigindo execucao como administrador.\n");
}

Argumentos separarArgumentos(int argc, char** argv, int primeiro) {
    Argumentos args;
    for (int i = primeiro; i < argc; ++i) {
        std::string a = argv[i];
        if (a.rfind("--", 0) == 0) {
            const auto igual = a.find('=');
            if (igual == std::string::npos) {
                args.opcoes[a.substr(2)] = "1";
                args.semValor.insert(a.substr(2));
            } else {
                args.opcoes[a.substr(2, igual - 2)] = a.substr(igual + 1);
                args.semValor.erase(a.substr(2, igual - 2));
            }
        } else if (a.size() >= 2 && a[0] == '-' && !std::isdigit(static_cast<unsigned char>(a[1]))) {
            // Opcao curta: -n 4 equivale a --n=4
            const std::string nome = a.substr(1);
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                args.opcoes[nome] = argv[++i];
                args.semValor.erase(nome);
            } else {
                args.opcoes[nome] = "1";
                args.semValor.insert(nome);
            }
        } else {
            args.posicionais.push_back(std::move(a));
        }
    }
    return args;
}

/// A linha de comando como vai para o diario: o comando, o alvo e as opcoes,
/// mas SEM os valores que podem ser conteudo. Os demais posicionais (os bytes
/// do `editar`, o padrao do `buscar`, o caminho do `gravar`) viram so uma
/// contagem, e o valor de --texto vira o seu tamanho. Ate 01/12/2026 a linha
/// ia inteira, e os bytes gravados no disco acabavam no diario - contra a
/// regra do proprio diario.
std::string linhaParaODiario(const std::string& nome, const Argumentos& args) {
    std::string linha = nome;
    if (!args.posicionais.empty()) linha += " " + args.posicionais[0];
    if (args.posicionais.size() > 1) {
        linha += " (+" + std::to_string(args.posicionais.size() - 1) + " argumento(s))";
    }
    for (const auto& [chave, valor] : args.opcoes) {
        linha += " --" + chave;
        if (args.opcaoSemValor(chave)) continue;   // --escrita, e nao --escrita=1
        if (chave == "texto") {
            linha += "=<" + std::to_string(valor.size()) + " bytes>";
        } else {
            linha += "=" + valor;
        }
    }
    return linha;
}

}  // namespace
}  // namespace disco::cli

int main(int argc, char** argv) {
    using namespace disco::cli;

    if (argc < 2) {
        imprimirAjuda();
        return 1;
    }

    const std::string nome = argv[1];
    if (nome == "-h" || nome == "--help" || nome == "ajuda" || nome == "help") {
        imprimirAjuda();
        return 0;
    }

    const Comando* comando = RegistroDeComandos::instancia().encontrar(nome);
    if (comando == nullptr) {
        std::fprintf(stderr, "comando desconhecido: '%s'\n", nome.c_str());
        std::fprintf(stderr, "use 'disco-cli ajuda' para ver a lista.\n");
        return 1;
    }

    // Diario de operacoes. DISKEDITOR_DIARIO=0 desliga; outro valor troca o
    // arquivo (os scripts de teste usam isso para guardar o diario da
    // execucao junto do proprio log).
    {
        const char* escolha = std::getenv("DISKEDITOR_DIARIO");
        const std::string valor = escolha != nullptr ? escolha : "";
        if (valor != "0") {
            disco::diario::iniciar(valor.empty() ? disco::diario::caminhoPadrao() : valor, "cli");
        }
        disco::diario::info("comando", linhaParaODiario(nome, separarArgumentos(argc, argv, 2)));
    }

    try {
        const int codigo = comando->executar(separarArgumentos(argc, argv, 2));
        disco::diario::registrar(codigo == 0 ? disco::diario::Nivel::Info
                                             : disco::diario::Nivel::Aviso,
                                 "comando", nome + " terminou com codigo " +
                                                std::to_string(codigo));
        return codigo;
    } catch (const std::exception& e) {
        // Toda excecao do programa chega aqui. Mensagem numa linha, codigo de
        // saida diferente de zero: e o que um script de demonstracao espera.
        std::fprintf(stderr, "erro: %s\n", e.what());
        disco::diario::erro("comando", nome + " terminou com codigo 2: " + e.what());
        return 2;
    }
}
