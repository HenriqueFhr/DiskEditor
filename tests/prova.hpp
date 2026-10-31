#pragma once
// ---------------------------------------------------------------------------
// tests/prova.hpp  -  asserts para os testes, sem framework externo
//
// Uso:
//
//     #include "prova.hpp"
//     int main() {
//         PROVA("o CRC32 da GPT confere") {
//             CONFERE_IGUAL(disco::crc32(dados), 0x12345678u);
//         }
//         return prova::resultado();
//     }
//
// Cada PROVA e um caso de teste nomeado; uma falha nao interrompe os demais.
// O executavel devolve zero se tudo passou, e e isso que o ctest observa.
// ---------------------------------------------------------------------------

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <exception>
#include <type_traits>
#include <string>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <unistd.h>
#endif

namespace prova {

/// Caminho de um arquivo temporario EXCLUSIVO deste processo.
///
/// O identificador do processo entra no nome de proposito. Sem ele, dois
/// executaveis de teste rodando ao mesmo tempo - `ctest -j`, duas sessoes na
/// mesma maquina, ou uma varredura disparada enquanto outra ainda termina -
/// abrem o MESMO arquivo e um corrompe o alvo do outro. A falha resultante
/// aparece como um teste que passa sozinho e falha em conjunto, que e das mais
/// caras de diagnosticar.
inline std::string caminhoTemporario(const std::string& nome) {
    const auto pid = static_cast<unsigned long>(
#if defined(_WIN32)
        ::GetCurrentProcessId()
#else
        ::getpid()
#endif
    );
    return (std::filesystem::temp_directory_path() /
            (std::to_string(pid) + "-" + nome))
        .string();
}

inline int& contagemDeCasos() { static int n = 0; return n; }
inline int& contagemDeFalhas() { static int n = 0; return n; }
inline const char*& casoAtual() { static const char* s = "(sem nome)"; return s; }

inline void falhar(const char* arquivo, int linha, const std::string& detalhe) {
    ++contagemDeFalhas();
    std::fprintf(stderr, "FALHOU  %s\n        %s:%d\n        %s\n", casoAtual(),
                 arquivo, linha, detalhe.c_str());
}

inline int resultado() {
    const int casos = contagemDeCasos();
    const int falhas = contagemDeFalhas();
    if (falhas == 0) {
        std::printf("OK  %d caso%s\n", casos, casos == 1 ? "" : "s");
        return 0;
    }
    std::fprintf(stderr, "\n%d de %d caso%s falhou/falharam\n", falhas, casos,
                 casos == 1 ? "" : "s");
    return 1;
}

/// Guarda que nomeia o caso e captura excecao escapada.
class Caso {
public:
    explicit Caso(const char* nome) {
        casoAtual() = nome;
        ++contagemDeCasos();
    }
    [[nodiscard]] bool entrar() const { return !entrou_; }
    void marcar() { entrou_ = true; }

private:
    bool entrou_{false};
};

}  // namespace prova

/// Abre um caso de teste nomeado.
#define PROVA(nome)                                                              \
    for (prova::Caso caso_{nome}; caso_.entrar(); caso_.marcar())

#define CONFERE(expressao)                                                       \
    do {                                                                         \
        try {                                                                    \
            if (!(expressao)) {                                                  \
                prova::falhar(__FILE__, __LINE__, "falso: " #expressao);         \
            }                                                                    \
        } catch (const std::exception& e) {                                      \
            prova::falhar(__FILE__, __LINE__,                                    \
                          std::string("excecao em " #expressao ": ") + e.what());\
        }                                                                        \
    } while (false)

#define CONFERE_IGUAL(obtido, esperado)                                          \
    do {                                                                         \
        try {                                                                    \
            const auto obtido_ = (obtido);                                       \
            const auto esperado_ = (esperado);                                   \
            if (!(obtido_ == esperado_)) {                                        \
                prova::falhar(__FILE__, __LINE__,                                \
                              std::string(#obtido " != " #esperado "\n        "  \
                                          "obtido:   ") +                        \
                                  prova::paraTexto(obtido_) +                    \
                                  "\n        esperado: " +                       \
                                  prova::paraTexto(esperado_));                  \
            }                                                                    \
        } catch (const std::exception& e) {                                      \
            prova::falhar(__FILE__, __LINE__,                                    \
                          std::string("excecao: ") + e.what());                  \
        }                                                                        \
    } while (false)

/// Confere que a expressao lanca a excecao esperada.
#define CONFERE_LANCA(expressao, Excecao)                                        \
    do {                                                                         \
        bool lancou_ = false;                                                    \
        try {                                                                    \
            (void)(expressao);                                                   \
        } catch (const Excecao&) {                                               \
            lancou_ = true;                                                      \
        } catch (const std::exception& e) {                                      \
            prova::falhar(__FILE__, __LINE__,                                    \
                          std::string("lancou outra excecao: ") + e.what());     \
            lancou_ = true;                                                      \
        }                                                                        \
        if (!lancou_) {                                                          \
            prova::falhar(__FILE__, __LINE__,                                    \
                          #expressao " nao lancou " #Excecao);                   \
        }                                                                        \
    } while (false)

namespace prova {

/// Texto de um valor, para a mensagem de falha.
template <typename T>
std::string paraTexto(const T& v) {
    if constexpr (std::is_same_v<T, std::string>) {
        return "\"" + v + "\"";
    } else if constexpr (std::is_same_v<T, bool>) {
        return v ? "verdadeiro" : "falso";
    } else if constexpr (std::is_integral_v<T>) {
        char s[64];
        if constexpr (std::is_signed_v<T>) {
            std::snprintf(s, sizeof s, "%lld", static_cast<long long>(v));
        } else {
            std::snprintf(s, sizeof s, "%llu (0x%llX)",
                          static_cast<unsigned long long>(v),
                          static_cast<unsigned long long>(v));
        }
        return s;
    } else if constexpr (std::is_floating_point_v<T>) {
        char s[64];
        std::snprintf(s, sizeof s, "%g", static_cast<double>(v));
        return s;
    } else if constexpr (std::is_convertible_v<T, std::string>) {
        return std::string("\"") + std::string(v) + "\"";
    } else {
        return "(valor nao imprimivel)";
    }
}

}  // namespace prova
