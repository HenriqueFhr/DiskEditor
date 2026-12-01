// ---------------------------------------------------------------------------
// tests/teste_cripto.cpp  -  SHA-256 e deteccao de volume cifrado (BitLocker)
//
// Pendencia P2 (docs/PENDENCIAS.md).
//
// O SHA-256 e conferido contra os vetores oficiais do NIST (FIPS 180-4,
// exemplos "abc", mensagem vazia, 448 bits e um milhao de 'a'). Uma
// implementacao que confere com eles confere com qualquer outra ferramenta -
// e e isso que importa quando o resumo vira prova de que o disco voltou ao
// original.
//
// A deteccao de BitLocker e conferida sobre um volume FAT32 VALIDO, de
// proposito: o BitLocker To Go mantem um setor de boot de FAT plausivel, e o
// risco real e o programa monta-lo como FAT e mostrar o volume de descoberta
// como se fosse o conteudo do pendrive.
// ---------------------------------------------------------------------------
#include <cstring>
#include <string>
#include <vector>

#include "disco/arquivos/fat32.hpp"
#include "disco/arquivos/sistema_arquivos.hpp"
#include "disco/nucleo/sha256.hpp"
#include "disco/particao/tabela_particoes.hpp"
#include "prova.hpp"

namespace {

std::string sha(const std::string& texto) {
    disco::Sha256 h;
    h.atualizar(texto);
    return disco::Sha256::emHexadecimal(h.finalizar());
}

std::vector<std::byte> volumeFat32() {
    disco::ParametrosDaImagemFat32 p;
    p.comMbr = false;   // volume solto: o setor 0 e o setor de boot
    p.primeiroSetorDaParticao = 0;
    p.tamanhoEmBytes = 40ull * 1024 * 1024;
    return disco::gerarImagemFat32(p);
}

void gravarTexto(std::vector<std::byte>& buf, std::size_t offset, const char* texto) {
    std::memcpy(buf.data() + offset, texto, std::strlen(texto));
}

void gravarGuidDoBitLocker(std::vector<std::byte>& buf, std::size_t offset) {
    const unsigned char guid[16] = {0x3B, 0xD6, 0x67, 0x49, 0x29, 0x2E, 0xD8, 0x4A,
                                    0x83, 0x99, 0xF6, 0xA3, 0x39, 0xE3, 0xD0, 0x01};
    std::memcpy(buf.data() + offset, guid, sizeof guid);
}

disco::PalpiteDeSistemaDeArquivos palpite(std::vector<std::byte> bytes) {
    auto dev = disco::dispositivoDeMemoria(std::move(bytes), "teste", 512, false);
    return disco::palpitarSistemaDeArquivos(*dev, 0);
}

}  // namespace

int main() {
    // ------------------------------------------------------------- SHA-256
    PROVA("SHA-256 da mensagem vazia (vetor do NIST)") {
        CONFERE_IGUAL(sha(""), std::string("E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934C"
                                           "A495991B7852B855"));
    }

    PROVA("SHA-256 de 'abc' (vetor do NIST, um bloco)") {
        CONFERE_IGUAL(sha("abc"), std::string("BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9C"
                                              "B410FF61F20015AD"));
    }

    PROVA("SHA-256 de 448 bits (vetor do NIST: o preenchimento abre um bloco extra)") {
        CONFERE_IGUAL(sha("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
                      std::string("248D6A61D20638B8E5C026930C3E6039A33CE45964FF2167"
                                  "F6ECEDD419DB06C1"));
    }

    PROVA("SHA-256 de um milhao de 'a', entregue em pedacos irregulares") {
        // Pedacos de 1, 63, 64, 65 e 997 bytes: o caminho que completa um bloco
        // pela metade e o que processa blocos inteiros direto da entrada.
        disco::Sha256 h;
        const std::string pedacos[] = {std::string(1, 'a'), std::string(63, 'a'),
                                       std::string(64, 'a'), std::string(65, 'a'),
                                       std::string(997, 'a')};
        std::size_t total = 0;
        std::size_t i = 0;
        while (total < 1000000) {
            const auto& p = pedacos[i++ % 5];
            const std::size_t usar = std::min(p.size(), std::size_t{1000000} - total);
            h.atualizar(p.substr(0, usar));
            total += usar;
        }
        CONFERE_IGUAL(disco::Sha256::emHexadecimal(h.finalizar()),
                      std::string("CDC76E5C9914FB9281A1C7E284D73E67F1809A48A497200E"
                                  "046D39CCC7112CD0"));
    }

    PROVA("depois de finalizar, o objeto recomeca do zero") {
        disco::Sha256 h;
        h.atualizar(std::string("lixo"));
        (void)h.finalizar();
        h.atualizar(std::string("abc"));
        CONFERE_IGUAL(disco::Sha256::emHexadecimal(h.finalizar()), sha("abc"));
    }

    PROVA("um bit diferente muda o resumo inteiro") {
        std::vector<std::byte> a(512, std::byte{0});
        auto b = a;
        b[300] = std::byte{0x01};
        CONFERE(disco::sha256Hex(a) != disco::sha256Hex(b));
        CONFERE_IGUAL(disco::sha256Hex(a), disco::sha256Hex(a));
    }

    // ------------------------------------------------------------- BitLocker
    PROVA("o volume FAT32 da fabrica, sem cifra, e FAT32 e monta") {
        auto bytes = volumeFat32();
        CONFERE(palpite(bytes) == disco::PalpiteDeSistemaDeArquivos::Fat32);
        CONFERE(disco::montar(disco::dispositivoDeMemoria(std::move(bytes), "fat", 512, false)) !=
                nullptr);
    }

    PROVA("OEM '-FVE-FS-' no setor de boot e BitLocker") {
        auto bytes = volumeFat32();
        gravarTexto(bytes, 3, "-FVE-FS-");
        CONFERE(palpite(bytes) == disco::PalpiteDeSistemaDeArquivos::BitLocker);
        CONFERE_IGUAL(std::string(disco::nomeDoPalpite(disco::PalpiteDeSistemaDeArquivos::BitLocker)),
                      std::string("BitLocker (cifrado)"));
    }

    PROVA("BitLocker To Go: BPB de FAT valido + GUID no 424 e BitLocker, e NAO monta") {
        // E o caso que importa: sem a deteccao, a FAT plausivel do volume de
        // descoberta seria montada como se fosse o pendrive.
        auto bytes = volumeFat32();
        gravarGuidDoBitLocker(bytes, 424);
        CONFERE(palpite(bytes) == disco::PalpiteDeSistemaDeArquivos::BitLocker);
        CONFERE(disco::montar(disco::dispositivoDeMemoria(std::move(bytes), "togo", 512, false)) ==
                nullptr);
    }

    PROVA("GUID do BitLocker no deslocamento 160 (Windows 7) tambem e reconhecido") {
        auto bytes = volumeFat32();
        gravarGuidDoBitLocker(bytes, 160);
        CONFERE(palpite(bytes) == disco::PalpiteDeSistemaDeArquivos::BitLocker);
    }

    PROVA("a explicacao diz que o conteudo exige a chave e distingue volume de arquivo") {
        const auto texto = disco::explicacaoDoBitLocker();
        CONFERE(texto.find("chave") != std::string::npos);
        CONFERE(texto.find("VOLUME") != std::string::npos);
        CONFERE(texto.find("EFS") != std::string::npos);
    }

    return prova::resultado();
}
