// ---------------------------------------------------------------------------
// src/nucleo/diario.cpp  -  camada 0: diario de operacoes em arquivo
//
// Formato de cada linha (texto, uma por evento):
//
//   2026-12-01T14:03:11 cli 15676 INFO  abrir      demo.img aberto para escrita
//   ^ instante local    ^   ^     ^     ^          ^ mensagem, sem quebra de linha
//                       |   |     |     categoria
//                       |   |     nivel
//                       |   processo (PID)
//                       porta
//
// Colunas de largura fixa, para que o arquivo seja legivel a olho e filtravel
// com Select-String / grep pela categoria.
// ---------------------------------------------------------------------------
#include "disco/nucleo/diario.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <unistd.h>
#endif

namespace disco::diario {

namespace {

struct Estado {
    std::mutex mtx;
    bool ligado{false};
    std::string arquivo;
    std::string porta;
    std::uint64_t limite{1024 * 1024};
};

Estado& estado() {
    static Estado e;
    return e;
}

[[nodiscard]] std::string instante() {
    const std::time_t agora =
        std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &agora);
#else
    localtime_r(&agora, &local);
#endif
    char texto[32];
    std::snprintf(texto, sizeof texto, "%04d-%02d-%02dT%02d:%02d:%02d",
                  local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour,
                  local.tm_min, local.tm_sec);
    return texto;
}

[[nodiscard]] unsigned long processo() {
#if defined(_WIN32)
    return static_cast<unsigned long>(::GetCurrentProcessId());
#else
    return static_cast<unsigned long>(::getpid());
#endif
}

[[nodiscard]] const char* nomeDoNivel(Nivel n) {
    switch (n) {
        case Nivel::Info:  return "INFO ";
        case Nivel::Aviso: return "AVISO";
        case Nivel::Erro:  return "ERRO ";
    }
    return "?    ";
}

/// Uma linha so, sem caractere de controle: quebra de linha, tabulacao e
/// afins viram espaco. E o que impede uma mensagem de forjar outra linha.
[[nodiscard]] std::string umaLinha(std::string_view texto) {
    std::string saida;
    saida.reserve(texto.size());
    for (const char c : texto) {
        const auto u = static_cast<unsigned char>(c);
        saida += (u < 0x20 || u == 0x7F) ? ' ' : c;
    }
    return saida;
}

/// Passando do limite, o atual vira ".1". Melhor esforco: com dois processos
/// rodando, um deles pode perder a corrida e simplesmente continuar no
/// arquivo que o outro acabou de comecar.
void girarSeNecessario(const Estado& e) {
    std::error_code erro;
    const auto tamanho = std::filesystem::file_size(e.arquivo, erro);
    if (erro || tamanho < e.limite) return;
    const std::string anterior = e.arquivo + ".1";
    std::filesystem::remove(anterior, erro);
    std::filesystem::rename(e.arquivo, anterior, erro);
}

}  // namespace

void iniciar(std::string caminhoDoArquivo, std::string porta, std::uint64_t limiteEmBytes) {
    Estado& e = estado();
    std::lock_guard<std::mutex> trava(e.mtx);
    e.arquivo = std::move(caminhoDoArquivo);
    e.porta = umaLinha(porta);
    e.limite = limiteEmBytes == 0 ? 1024 * 1024 : limiteEmBytes;
    e.ligado = !e.arquivo.empty();
    if (e.ligado) {
        std::error_code erro;
        const auto pasta = std::filesystem::path(e.arquivo).parent_path();
        if (!pasta.empty()) std::filesystem::create_directories(pasta, erro);
    }
}

void encerrar() {
    Estado& e = estado();
    std::lock_guard<std::mutex> trava(e.mtx);
    e.ligado = false;
    e.arquivo.clear();
}

bool ativo() {
    Estado& e = estado();
    std::lock_guard<std::mutex> trava(e.mtx);
    return e.ligado;
}

std::string caminho() {
    Estado& e = estado();
    std::lock_guard<std::mutex> trava(e.mtx);
    return e.ligado ? e.arquivo : std::string{};
}

void registrar(Nivel nivel, std::string_view categoria, std::string_view mensagem) {
    try {
        Estado& e = estado();
        std::lock_guard<std::mutex> trava(e.mtx);
        if (!e.ligado) return;
        girarSeNecessario(e);

        char cabecalho[96];
        std::snprintf(cabecalho, sizeof cabecalho, "%s %-3s %5lu %s %-10s ",
                      instante().c_str(), e.porta.c_str(), processo(), nomeDoNivel(nivel),
                      umaLinha(categoria).c_str());
        std::ofstream saida(e.arquivo, std::ios::binary | std::ios::app);
        if (!saida) return;
        saida << cabecalho << umaLinha(mensagem) << "\r\n";
    } catch (...) {
        // O diario nunca derruba quem o chama.
    }
}

std::string caminhoPadrao() {
    std::filesystem::path pasta;
    if (const char* local = std::getenv("LOCALAPPDATA"); local != nullptr && *local != '\0') {
        pasta = std::filesystem::path(local) / "DiskEditor";
    }
    return (pasta / "diskeditor.log").string();
}

}  // namespace disco::diario
