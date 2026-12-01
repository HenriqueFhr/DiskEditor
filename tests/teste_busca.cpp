// ---------------------------------------------------------------------------
// tests/teste_busca.cpp  -  busca de bytes nos setores (camada 1)
//
// O caso que mais costuma estar errado numa busca em blocos e a ocorrencia que
// CRUZA a fronteira entre dois blocos: metade no fim de um, metade no comeco
// do seguinte. A busca le 2048 setores por vez, e por isso ha um caso com o
// padrao exatamente em cima dessa fronteira, e outro com ele em cada posicao
// em volta dela.
// ---------------------------------------------------------------------------
#include <cstring>
#include <string>
#include <vector>

#include "disco/arquivos/fat32.hpp"
#include "disco/dispositivo/busca.hpp"
#include "prova.hpp"

namespace {

constexpr std::size_t kBps = 512;
constexpr std::uint64_t kSetoresPorBloco = 2048;   // o bloco de busca.cpp

std::vector<std::byte> bytes(const std::string& s) {
    return std::vector<std::byte>(reinterpret_cast<const std::byte*>(s.data()),
                                  reinterpret_cast<const std::byte*>(s.data()) + s.size());
}

/// Dispositivo em memoria, zerado, com `texto` gravado no offset absoluto dado.
disco::DispositivoPtr discoComTexto(std::uint64_t setores,
                            const std::vector<std::pair<std::uint64_t, std::string>>& textos) {
    std::vector<std::byte> b(setores * kBps, std::byte{0});
    for (const auto& [offset, texto] : textos) {
        std::memcpy(b.data() + offset, texto.data(), texto.size());
    }
    return disco::dispositivoDeMemoria(std::move(b), "busca", kBps, false);
}

}  // namespace

int main() {
    PROVA("acha o padrao, com LBA, byte no setor e contexto") {
        auto d = discoComTexto(16, {{3 * kBps + 100, "AGULHA"}});
        const auto r = disco::buscarBytes(*d, bytes("AGULHA"));
        CONFERE_IGUAL(r.ocorrencias.size(), std::size_t{1});
        if (r.ocorrencias.size() == 1) {
            const auto& o = r.ocorrencias[0];
            CONFERE_IGUAL(o.setor, disco::Lba{3});
            CONFERE_IGUAL(o.offsetNoSetor, std::size_t{100});
            CONFERE_IGUAL(o.offsetAbsoluto, std::uint64_t{3 * kBps + 100});
            CONFERE_IGUAL(o.inicioDoContexto, std::uint64_t{3 * kBps + 100 - 16});
            CONFERE_IGUAL(o.contexto.size(), std::size_t{16 + 6 + 16});
        }
        CONFERE_IGUAL(r.setoresExaminados, std::uint64_t{16});
    }

    PROVA("ocorrencia que CRUZA a fronteira entre dois blocos de leitura") {
        // Todas as posicoes de 7 bytes antes ate 1 byte antes da fronteira:
        // o padrao comeca num bloco e termina no seguinte.
        const std::uint64_t fronteira = kSetoresPorBloco * kBps;
        for (std::uint64_t recuo = 1; recuo <= 7; ++recuo) {
            auto d = discoComTexto(kSetoresPorBloco + 8, {{fronteira - recuo, "FRONTEIRA"}});
            const auto r = disco::buscarBytes(*d, bytes("FRONTEIRA"));
            CONFERE_IGUAL(r.ocorrencias.size(), std::size_t{1});
            if (!r.ocorrencias.empty()) {
                CONFERE_IGUAL(r.ocorrencias[0].offsetAbsoluto, fronteira - recuo);
            }
        }
    }

    PROVA("padrao exatamente no fim de um bloco e no comeco do seguinte: dois achados") {
        const std::uint64_t fronteira = kSetoresPorBloco * kBps;
        auto d = discoComTexto(kSetoresPorBloco + 8, {{fronteira - 4, "XYZW"}, {fronteira, "XYZW"}});
        const auto r = disco::buscarBytes(*d, bytes("XYZW"));
        CONFERE_IGUAL(r.ocorrencias.size(), std::size_t{2});
    }

    PROVA("ocorrencias sobrepostas sao todas relatadas") {
        auto d = discoComTexto(4, {{10, "AAAA"}});
        const auto r = disco::buscarBytes(*d, bytes("AAA"));
        CONFERE_IGUAL(r.ocorrencias.size(), std::size_t{2});
    }

    PROVA("ignorar caixa so quando pedido") {
        auto d = discoComTexto(4, {{10, "Linha 001"}});
        CONFERE_IGUAL(disco::buscarBytes(*d, bytes("LINHA")).ocorrencias.size(), std::size_t{0});
        disco::OpcoesDaBusca o;
        o.ignorarCaixa = true;
        CONFERE_IGUAL(disco::buscarBytes(*d, bytes("LINHA"), o).ocorrencias.size(),
                      std::size_t{1});
    }

    PROVA("limite de ocorrencias para a busca e diz que parou") {
        auto d = discoComTexto(8, {{0, "XX"}, {600, "XX"}, {1200, "XX"}, {1800, "XX"}});
        disco::OpcoesDaBusca o;
        o.maximoDeOcorrencias = 2;
        const auto r = disco::buscarBytes(*d, bytes("XX"), o);
        CONFERE_IGUAL(r.ocorrencias.size(), std::size_t{2});
        CONFERE(r.chegouAoLimite);
    }

    PROVA("a faixa e respeitada: fora dela nao acha, e o fim do disco e conferido") {
        auto d = discoComTexto(16, {{2 * kBps, "ALVO"}, {10 * kBps, "ALVO"}});
        disco::OpcoesDaBusca o;
        o.primeiroSetor = 5;
        o.setores = 8;
        const auto r = disco::buscarBytes(*d, bytes("ALVO"), o);
        CONFERE_IGUAL(r.ocorrencias.size(), std::size_t{1});
        if (!r.ocorrencias.empty()) CONFERE_IGUAL(r.ocorrencias[0].setor, disco::Lba{10});
        o.setores = 100;
        CONFERE_LANCA(disco::buscarBytes(*d, bytes("ALVO"), o), disco::ErroDeDispositivo);
        o.primeiroSetor = 16;
        o.setores = 0;
        CONFERE_LANCA(disco::buscarBytes(*d, bytes("ALVO"), o), disco::ErroDeDispositivo);
    }

    PROVA("padrao vazio e recusado") {
        auto d = discoComTexto(2, {});
        CONFERE_LANCA(disco::buscarBytes(*d, std::vector<std::byte>{}), std::invalid_argument);
    }

    PROVA("o progresso pode interromper a busca") {
        auto d = discoComTexto(kSetoresPorBloco * 3, {{kSetoresPorBloco * 2 * kBps + 7, "TARDE"}});
        disco::OpcoesDaBusca o;
        o.progresso = [](std::uint64_t, std::uint64_t) { return false; };
        const auto r = disco::buscarBytes(*d, bytes("TARDE"), o);
        CONFERE(r.interrompida);
        CONFERE_IGUAL(r.setoresExaminados, kSetoresPorBloco);
        CONFERE(r.ocorrencias.empty());
    }

    PROVA("texto em UTF-16LE: ASCII, acentuado e fora do plano basico") {
        CONFERE(disco::textoEmUtf16("Ab") ==
                (std::vector<std::byte>{std::byte{0x41}, std::byte{0}, std::byte{0x62},
                                        std::byte{0}}));
        // 'e' com acento agudo: U+00E9, em UTF-8 C3 A9.
        CONFERE(disco::textoEmUtf16("\xC3\xA9") ==
                (std::vector<std::byte>{std::byte{0xE9}, std::byte{0}}));
        // U+1F600, em UTF-8 F0 9F 98 80: par substituto D83D DE00.
        CONFERE(disco::textoEmUtf16("\xF0\x9F\x98\x80") ==
                (std::vector<std::byte>{std::byte{0x3D}, std::byte{0xD8}, std::byte{0x00},
                                        std::byte{0xDE}}));
        CONFERE_LANCA(disco::textoEmUtf16("\xC3"), std::invalid_argument);
    }

    PROVA("UTF-16 acha o nome longo de FAT (gravado em UTF-16LE na entrada LFN)") {
        disco::ParametrosDaImagemFat32 p;
        p.tamanhoEmBytes = 40ull * 1024 * 1024;
        disco::RelatoDaImagemFat32 relato;
        auto imagem = disco::gerarImagemFat32(p, &relato);
        std::string nomeLongo;
        for (const auto& a : relato.arquivos) {
            if (a.nome.size() > 12 && !a.apagado) {
                nomeLongo = a.nome;
                break;
            }
        }
        CONFERE(!nomeLongo.empty());
        auto d = disco::dispositivoDeMemoria(std::move(imagem), "fat", 512, false);
        // A entrada LFN guarda 13 caracteres por fragmento: os 5 primeiros
        // ficam juntos, e e por eles que se procura.
        const auto r = disco::buscarBytes(*d, disco::textoEmUtf16(nomeLongo.substr(0, 5)));
        CONFERE(!r.ocorrencias.empty());
        // Em ASCII, o nome longo nao esta no disco desse jeito.
        disco::OpcoesDaBusca o;
        CONFERE(disco::buscarBytes(*d, bytes(nomeLongo), o).ocorrencias.empty());
    }

    PROVA("hexadecimal: varias grafias aceitas, erros explicados") {
        const std::vector<std::byte> esperado{std::byte{0x55}, std::byte{0xAA}};
        CONFERE(disco::bytesDoHexadecimal("55 AA") == esperado);
        CONFERE(disco::bytesDoHexadecimal("55aa") == esperado);
        CONFERE(disco::bytesDoHexadecimal("0x55,0xAA") == esperado);
        CONFERE(disco::bytesDoHexadecimal("55:AA") == esperado);
        CONFERE_LANCA(disco::bytesDoHexadecimal("5"), std::invalid_argument);
        CONFERE_LANCA(disco::bytesDoHexadecimal("ZZ"), std::invalid_argument);
        CONFERE_LANCA(disco::bytesDoHexadecimal(" "), std::invalid_argument);
    }

    return prova::resultado();
}
