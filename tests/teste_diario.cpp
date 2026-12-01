// ---------------------------------------------------------------------------
// tests/teste_diario.cpp  -  o diario de operacoes (log da aplicacao)
//
// Pendencia P3 (docs/PENDENCIAS.md). O que se confere:
//
//  * desligado por padrao: a biblioteca registra sem saber se ha diario, e um
//    executavel que nao o liga (como todos os outros testes) nao cria arquivo;
//  * uma linha por evento, com nivel e categoria, e nenhuma quebra de linha
//    vinda da mensagem (uma mensagem nao pode forjar outra linha);
//  * rotacao por tamanho;
//  * a camada 1 registra escrita, recusa e desfazer SEM gravar o conteudo dos
//    setores, que fica so no registro de desfazer.
// ---------------------------------------------------------------------------
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "disco/dispositivo/registro_desfazer.hpp"
#include "disco/nucleo/diario.hpp"
#include "prova.hpp"

namespace {

namespace fs = std::filesystem;

std::string lerTudo(const fs::path& p) {
    std::ifstream e(p, std::ios::binary);
    std::stringstream s;
    s << e.rdbuf();
    return s.str();
}

std::vector<std::string> linhas(const fs::path& p) {
    std::vector<std::string> saida;
    std::ifstream e(p, std::ios::binary);
    std::string l;
    while (std::getline(e, l)) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (!l.empty()) saida.push_back(l);
    }
    return saida;
}

fs::path novoDiario(const char* nome) {
    const fs::path p = prova::caminhoTemporario(nome);
    std::error_code erro;
    fs::remove(p, erro);
    fs::remove(p.string() + ".1", erro);
    return p;
}

std::string fabricarImagem(const char* nome) {
    const std::string caminho = prova::caminhoTemporario(nome);
    std::ofstream saida(caminho, std::ios::binary | std::ios::trunc);
    const std::vector<char> setor(512, 0x11);
    for (int i = 0; i < 16; ++i) saida.write(setor.data(), 512);
    return caminho;
}

void escrever(disco::Dispositivo& dev, disco::Lba lba, unsigned valor) {
    const std::vector<std::byte> setor(512, static_cast<std::byte>(valor));
    dev.escreverSetores(lba, 1, setor);
}

}  // namespace

int main() {
    PROVA("desligado por padrao: registrar nao cria arquivo nenhum") {
        CONFERE(!disco::diario::ativo());
        CONFERE_IGUAL(disco::diario::caminho(), std::string());
        disco::diario::info("teste", "isto nao vai a lugar nenhum");   // nao lanca
    }

    PROVA("uma linha por evento, com porta, nivel e categoria") {
        const auto arquivo = novoDiario("diskeditor_diario_1.log");
        disco::diario::iniciar(arquivo.string(), "tst");
        CONFERE(disco::diario::ativo());
        disco::diario::info("abrir", "demo.img aberta");
        disco::diario::aviso("recusa", "faixa protegida");
        disco::diario::erro("comando", "falhou");
        disco::diario::encerrar();

        const auto l = linhas(arquivo);
        CONFERE_IGUAL(l.size(), std::size_t{3});
        if (l.size() == 3) {
            CONFERE(l[0].find(" tst ") != std::string::npos);
            CONFERE(l[0].find("INFO") != std::string::npos);
            CONFERE(l[0].find("abrir") != std::string::npos);
            CONFERE(l[0].find("demo.img aberta") != std::string::npos);
            CONFERE(l[1].find("AVISO") != std::string::npos);
            CONFERE(l[2].find("ERRO") != std::string::npos);
            // Comeca pelo instante ISO 8601: "2026-12-01T14:03:11".
            CONFERE(l[0].size() > 19 && l[0][4] == '-' && l[0][10] == 'T');
        }
        fs::remove(arquivo);
    }

    PROVA("quebra de linha na mensagem NAO forja uma linha nova") {
        const auto arquivo = novoDiario("diskeditor_diario_2.log");
        disco::diario::iniciar(arquivo.string(), "tst");
        disco::diario::info("teste",
                            "nome\r\n2026-01-01T00:00:00 cli 1 ERRO  comando forjado\ttab");
        disco::diario::encerrar();
        const auto l = linhas(arquivo);
        CONFERE_IGUAL(l.size(), std::size_t{1});
        CONFERE(lerTudo(arquivo).find('\t') == std::string::npos);
        fs::remove(arquivo);
    }

    PROVA("passando do limite, o diario gira para '.1'") {
        const auto arquivo = novoDiario("diskeditor_diario_3.log");
        disco::diario::iniciar(arquivo.string(), "tst", 400);
        for (int i = 0; i < 20; ++i) {
            disco::diario::info("teste", "linha numero " + std::to_string(i));
        }
        disco::diario::encerrar();
        CONFERE(fs::exists(arquivo.string() + ".1"));
        CONFERE(fs::file_size(arquivo) < 400 + 200);
        // A ultima linha esta no arquivo atual.
        CONFERE(lerTudo(arquivo).find("linha numero 19") != std::string::npos);
        fs::remove(arquivo);
        fs::remove(arquivo.string() + ".1");
    }

    PROVA("a camada 1 registra escrita, recusa e desfazer - sem o conteudo dos setores") {
        const auto arquivo = novoDiario("diskeditor_diario_4.log");
        const auto imagem = fabricarImagem("diskeditor_diario_4.img");
        disco::diario::iniciar(arquivo.string(), "tst");
        {
            auto meio = disco::abrirImagem(imagem, true);
            disco::RegistroDeDesfazer::Config cfg;
            disco::RegistroDeDesfazer reg(meio, cfg);
            disco::FaixaProtegida vital;
            vital.primeiroSetor = 0;
            vital.quantidadeDeSetores = 1;
            vital.motivo = "setor de boot de teste";
            reg.protegerFaixa(vital);

            escrever(reg, 4, 0xAB);
            CONFERE_LANCA(escrever(reg, 0, 0xCD), disco::EscritaNegada);
            CONFERE(reg.desfazer(1));
        }
        disco::diario::encerrar();

        const auto texto = lerTudo(arquivo);
        CONFERE(texto.find("abrir") != std::string::npos);
        CONFERE(texto.find("anotacao 1: LBA 4 + 1 setor(es)") != std::string::npos);
        CONFERE(texto.find("releitura confere") != std::string::npos);
        CONFERE(texto.find("setor de boot de teste") != std::string::npos);
        CONFERE(texto.find("anotacao 1 desfeita") != std::string::npos);
        // Nenhum byte de setor: nem o conteudo novo (AB) nem o antigo (11) em
        // forma de hexdump.
        CONFERE(texto.find("AB AB") == std::string::npos);
        CONFERE(texto.find("11 11") == std::string::npos);
        fs::remove(arquivo);
        fs::remove(imagem);
    }

    PROVA("o caminho padrao fica em %LOCALAPPDATA%\\DiskEditor") {
        const fs::path p = disco::diario::caminhoPadrao();
        CONFERE_IGUAL(p.filename().string(), std::string("diskeditor.log"));
        if (std::getenv("LOCALAPPDATA") != nullptr) {
            CONFERE_IGUAL(p.parent_path().filename().string(), std::string("DiskEditor"));
        }
    }

    return prova::resultado();
}
