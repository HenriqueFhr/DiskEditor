// ---------------------------------------------------------------------------
// tests/cli/teste_cli.cpp  -  o disco-cli de verdade, de fora
//
// Os demais testes chamam a biblioteca. Este roda o EXECUTAVEL, como o
// roteiro da apresentacao e o script de teste em alvo fisico fazem, e confere
// o que esses scripts usam para decidir se passou: o CODIGO DE SAIDA de cada
// comando, o SHA-256 do alvo e o diario de operacoes.
//
//   0  deu certo          2  erro (excecao), inclusive sem --escrita
//   1  cancelado          3  recusado por faixa protegida
//
// O caminho do disco-cli chega como argumento (o CMake passa o alvo
// compilado). Tudo acontece numa imagem temporaria; o diario vai para um
// arquivo temporario por DISKEDITOR_DIARIO, e nao para o do usuario.
// ---------------------------------------------------------------------------
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "disco/arquivos/fat32.hpp"
#include "disco/nucleo/sha256.hpp"
#include "prova.hpp"

namespace {

namespace fs = std::filesystem;

std::string cli;   // caminho do disco-cli.exe

std::string lerTudo(const fs::path& p) {
    std::ifstream e(p, std::ios::binary);
    std::stringstream s;
    s << e.rdbuf();
    return s.str();
}

std::string shaDoArquivo(const fs::path& p) {
    const auto texto = lerTudo(p);
    disco::Sha256 h;
    h.atualizar(texto);
    return disco::Sha256::emHexadecimal(h.finalizar());
}

struct Execucao {
    int codigo{-1};
    std::string saida;
};

/// Roda o disco-cli com os argumentos dados (ja entre aspas quando preciso)
/// e, se `entrada` nao for vazia, com ela no stdin - a resposta a um [s/N].
Execucao rodar(const std::string& argumentos, const std::string& entrada = {}) {
    const fs::path saida = prova::caminhoTemporario("diskeditor_cli_saida.txt");
    std::string comando = "\"" + cli + "\" " + argumentos;
    if (!entrada.empty()) {
        const fs::path arquivoDeEntrada = prova::caminhoTemporario("diskeditor_cli_entrada.txt");
        std::ofstream(arquivoDeEntrada, std::ios::binary) << entrada;
        comando += " < \"" + arquivoDeEntrada.string() + "\"";
    } else {
        comando += " < NUL";   // nunca fica esperando o teclado
    }
    comando += " > \"" + saida.string() + "\" 2>&1";
    // As aspas externas: o cmd.exe tira a primeira e a ultima de uma linha que
    // comeca com aspas, e sem elas o caminho do executavel perderia as suas.
    Execucao e;
    e.codigo = std::system(("\"" + comando + "\"").c_str());
    e.saida = lerTudo(saida);
    return e;
}

std::string aspas(const fs::path& p) { return "\"" + p.string() + "\""; }

/// O que a fabrica gravou na ultima imagem: caminhos, tamanhos e conteudos.
disco::RelatoDaImagemFat32 relato;

/// Imagem FAT32 com MBR (particao 1 no LBA 2048), gerada pela fabrica.
fs::path fabricarImagem(const char* nome, bool comBitLocker = false) {
    disco::ParametrosDaImagemFat32 p;
    p.tamanhoEmBytes = 64ull * 1024 * 1024;
    relato = {};
    auto bytes = disco::gerarImagemFat32(p, &relato);
    if (comBitLocker) {
        std::memcpy(bytes.data() + 2048 * 512 + 3, "-FVE-FS-", 8);
    }
    const fs::path caminho = prova::caminhoTemporario(nome);
    std::ofstream(caminho, std::ios::binary | std::ios::trunc)
        .write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    std::error_code erro;
    fs::remove(caminho.string() + ".desfazer.txt", erro);
    return caminho;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "uso: teste_cli <caminho do disco-cli.exe>\n");
        return 2;
    }
    cli = fs::absolute(argv[1]).string();

    const fs::path diario = prova::caminhoTemporario("diskeditor_cli_diario.log");
    std::error_code erro;
    fs::remove(diario, erro);
#if defined(_WIN32)
    _putenv_s("DISKEDITOR_DIARIO", diario.string().c_str());
#else
    setenv("DISKEDITOR_DIARIO", diario.string().c_str(), 1);
#endif

    const auto imagem = fabricarImagem("diskeditor_cli.img");
    const std::string original = shaDoArquivo(imagem);
    const std::string livre = "130000";   // area de dados livre da particao 1

    PROVA("hash: o SHA-256 do programa e o mesmo do arquivo") {
        const auto r = rodar("hash " + aspas(imagem));
        CONFERE_IGUAL(r.codigo, 0);
        CONFERE(r.saida.find(original) != std::string::npos);
    }

    PROVA("hash aceita caminho longo de arquivo (\\\\?\\C:\\...), que nao e dispositivo") {
        const auto r = rodar("hash \"\\\\?\\" + fs::absolute(imagem).string() + "\"");
        CONFERE_IGUAL(r.codigo, 0);
        CONFERE(r.saida.find(original) != std::string::npos);
    }

    PROVA("editar sem --escrita: codigo 2 e nada muda") {
        const auto r = rodar("editar " + aspas(imagem) + " " + livre + " 0 DEADBEEF --sim");
        CONFERE_IGUAL(r.codigo, 2);
        CONFERE(r.saida.find("--escrita") != std::string::npos);
        CONFERE_IGUAL(shaDoArquivo(imagem), original);
    }

    PROVA("editar no MBR: codigo 3, recusado pela faixa protegida") {
        const auto r = rodar("editar " + aspas(imagem) + " 0 446 00 --escrita --sim");
        CONFERE_IGUAL(r.codigo, 3);
        CONFERE(r.saida.find("RECUSADO") != std::string::npos);
        CONFERE_IGUAL(shaDoArquivo(imagem), original);
    }

    PROVA("editar cancelado na confirmacao: codigo 1 e nada muda") {
        const auto r = rodar("editar " + aspas(imagem) + " " + livre + " 0 DEADBEEF --escrita",
                             "n\n");
        CONFERE_IGUAL(r.codigo, 1);
        CONFERE_IGUAL(shaDoArquivo(imagem), original);
    }

    std::string editado;
    PROVA("editar em area livre: codigo 0, o arquivo muda e o registro e criado") {
        const auto r =
            rodar("editar " + aspas(imagem) + " " + livre + " 0 DEADBEEF --escrita --sim");
        CONFERE_IGUAL(r.codigo, 0);
        editado = shaDoArquivo(imagem);
        CONFERE(editado != original);
        CONFERE(fs::exists(imagem.string() + ".desfazer.txt"));
    }

    PROVA("desfazer respondendo 'n': codigo 1 e o disco fica como estava") {
        const auto r = rodar("desfazer " + aspas(imagem) + " --escrita", "n\n");
        CONFERE_IGUAL(r.codigo, 1);
        CONFERE(r.saida.find("confirma a restauracao") != std::string::npos);
        CONFERE(r.saida.find("cancelado") != std::string::npos);
        CONFERE_IGUAL(shaDoArquivo(imagem), editado);
    }

    PROVA("desfazer sem stdin e sem --sim nao grava (EOF e 'nao')") {
        const auto r = rodar("desfazer " + aspas(imagem) + " --escrita");
        CONFERE_IGUAL(r.codigo, 1);
        CONFERE_IGUAL(shaDoArquivo(imagem), editado);
    }

    PROVA("desfazer respondendo 's': codigo 0 e o SHA-256 volta ao original") {
        const auto r = rodar("desfazer " + aspas(imagem) + " --escrita", "s\n");
        CONFERE_IGUAL(r.codigo, 0);
        CONFERE_IGUAL(shaDoArquivo(imagem), original);
    }

    PROVA("editar de novo e desfazer com --sim: o caminho dos scripts") {
        CONFERE_IGUAL(
            rodar("editar " + aspas(imagem) + " " + livre + " 0 CAFE --escrita --sim").codigo, 0);
        CONFERE(shaDoArquivo(imagem) != original);
        CONFERE_IGUAL(rodar("desfazer " + aspas(imagem) + " --escrita --sim").codigo, 0);
        CONFERE_IGUAL(shaDoArquivo(imagem), original);
        // Nada mais a desfazer: codigo 0, sem gravar.
        CONFERE_IGUAL(rodar("desfazer " + aspas(imagem) + " --escrita --sim").codigo, 0);
    }

    // Um arquivo da fabrica com conteudo de texto e espaco no ultimo cluster.
    const disco::ArquivoDaImagem* alvoDeGravacao = nullptr;
    for (const auto& a : relato.arquivos) {
        if (!a.ehDiretorio && !a.apagado && a.tamanho >= 64 && a.tamanho % 512 != 0 &&
            !a.clusters.empty()) {
            alvoDeGravacao = &a;
            break;
        }
    }
    PROVA("a fabrica tem um arquivo para os testes de gravar e buscar") {
        CONFERE(alvoDeGravacao != nullptr);
    }

    if (alvoDeGravacao != nullptr) {
        const std::string caminho = "\"" + alvoDeGravacao->caminho + "\"";

        PROVA("buscar acha o conteudo de um arquivo e diz de quem e o setor") {
            // Os primeiros 12 bytes do arquivo, em hexadecimal.
            std::string hex;
            char par[4];
            for (std::size_t i = 0; i < 12; ++i) {
                std::snprintf(par, sizeof par, "%02X ",
                              std::to_integer<unsigned>(alvoDeGravacao->conteudo[i]));
                hex += par;
            }
            const auto r = rodar("buscar " + aspas(imagem) + " " + hex + "--particao=1");
            CONFERE_IGUAL(r.codigo, 0);
            CONFERE(r.saida.find(alvoDeGravacao->caminho + ", byte 0 do arquivo") !=
                    std::string::npos);
        }

        PROVA("--texto=1 procura o texto '1'; --texto sem valor e erro") {
            // Antes, "--texto" sem valor e "--texto=1" chegavam iguais ("1"):
            // o buscar recusava os dois, e o gravar gravava o caractere '1'.
            const auto um = rodar("buscar " + aspas(imagem) + " --texto=1 --max=1");
            CONFERE_IGUAL(um.codigo, 0);
            CONFERE(um.saida.find("texto \"1\"") != std::string::npos);
            const auto semValor = rodar("buscar " + aspas(imagem) + " --texto");
            CONFERE_IGUAL(semValor.codigo, 2);
            CONFERE(semValor.saida.find("precisa de um valor") != std::string::npos);
            const auto gravarSemValor = rodar("gravar " + aspas(imagem) + " " + caminho +
                                              " --texto --particao=1 --escrita --sim");
            CONFERE_IGUAL(gravarSemValor.codigo, 2);
            CONFERE_IGUAL(shaDoArquivo(imagem), original);
        }

        PROVA("buscar sem achado: codigo 1, como o grep") {
            const auto r = rodar("buscar " + aspas(imagem) + " --texto=NAO-EXISTE-NO-DISCO-7f3a");
            CONFERE_IGUAL(r.codigo, 1);
            CONFERE(r.saida.find("0 ocorrencia(s)") != std::string::npos);
        }

        PROVA("gravar pelo caminho: o arquivo muda, a busca acha, o desfazer devolve o SHA") {
            const auto r = rodar("gravar " + aspas(imagem) + " " + caminho +
                                 " --texto=GRAVADO-PELO-TESTE --particao=1 --escrita --sim");
            CONFERE_IGUAL(r.codigo, 0);
            CONFERE(r.saida.find("relido pelo arquivo ...... 18 byte(s), 0 divergente(s)") !=
                    std::string::npos);
            CONFERE(shaDoArquivo(imagem) != original);
            const auto b = rodar("buscar " + aspas(imagem) +
                                 " --texto=GRAVADO-PELO-TESTE --particao=1");
            CONFERE(b.saida.find(alvoDeGravacao->caminho + ", byte 0 do arquivo") !=
                    std::string::npos);
            CONFERE_IGUAL(rodar("desfazer " + aspas(imagem) + " --escrita --sim --tudo").codigo, 0);
            CONFERE_IGUAL(shaDoArquivo(imagem), original);
        }

        PROVA("gravar alem do tamanho, dentro do cluster: vai para o SLACK") {
            const auto offset = std::to_string(alvoDeGravacao->tamanho - 2);
            const auto r = rodar("gravar " + aspas(imagem) + " " + caminho +
                                 " --texto=SLACK-OCULTO --offset=" + offset +
                                 " --particao=1 --escrita --sim");
            CONFERE_IGUAL(r.codigo, 0);
            CONFERE(r.saida.find("SLACK") != std::string::npos);
            const auto b = rodar("buscar " + aspas(imagem) + " --texto=OCULTO --particao=1");
            CONFERE(b.saida.find("ALEM do tamanho") != std::string::npos);
            CONFERE_IGUAL(rodar("desfazer " + aspas(imagem) + " --escrita --sim --tudo").codigo, 0);
            CONFERE_IGUAL(shaDoArquivo(imagem), original);
        }

        PROVA("gravar alem do espaco alocado: codigo 2, antes de perguntar, nada muda") {
            const std::uint64_t alocado = alvoDeGravacao->clusters.size() * 512ull;
            const auto r = rodar("gravar " + aspas(imagem) + " " + caminho +
                                 " --texto=XXXXXXXX --offset=" + std::to_string(alocado - 4) +
                                 " --particao=1 --escrita --sim");
            CONFERE_IGUAL(r.codigo, 2);
            CONFERE(r.saida.find("espaco alocado") != std::string::npos);
            CONFERE(r.saida.find("confirma") == std::string::npos);
            CONFERE_IGUAL(shaDoArquivo(imagem), original);
        }

        PROVA("gravar com --offset negativo: codigo 2, e nao 'gravado' sem gravar") {
            const auto r = rodar("gravar " + aspas(imagem) + " " + caminho +
                                 " --texto=ABCDEFGH --offset=-2 --particao=1 --escrita --sim");
            CONFERE_IGUAL(r.codigo, 2);
            CONFERE(r.saida.find("negativo") != std::string::npos);
            CONFERE(r.saida.find("gravado.") == std::string::npos);
            CONFERE_IGUAL(shaDoArquivo(imagem), original);
        }

        PROVA("gravar sugere desfazer por --id, e nao --tudo") {
            // Uma escrita antiga, sem relacao, antes da gravacao.
            CONFERE_IGUAL(
                rodar("editar " + aspas(imagem) + " " + livre + " 0 CAFE --escrita --sim").codigo, 0);
            const auto r = rodar("gravar " + aspas(imagem) + " " + caminho +
                                 " --texto=XYZ --particao=1 --escrita --sim");
            CONFERE_IGUAL(r.codigo, 0);
            CONFERE(r.saida.find("--id=") != std::string::npos);
            CONFERE(r.saida.find("--tudo") == std::string::npos);
            CONFERE_IGUAL(rodar("desfazer " + aspas(imagem) + " --escrita --sim --tudo").codigo, 0);
            CONFERE_IGUAL(shaDoArquivo(imagem), original);
        }

        PROVA("gravar cancelado: codigo 1; gravar sem --escrita: codigo 2") {
            CONFERE_IGUAL(rodar("gravar " + aspas(imagem) + " " + caminho +
                                " --texto=NAO --particao=1 --escrita", "n\n").codigo,
                          1);
            CONFERE_IGUAL(rodar("gravar " + aspas(imagem) + " " + caminho +
                                " --texto=NAO --particao=1").codigo,
                          2);
            CONFERE_IGUAL(shaDoArquivo(imagem), original);
        }
    }

    PROVA("comando desconhecido: codigo 1") {
        CONFERE_IGUAL(rodar("comando-que-nao-existe").codigo, 1);
    }

    PROVA("particao BitLocker: nao monta, codigo 2, e a mensagem diz por que") {
        const auto cifrada = fabricarImagem("diskeditor_cli_bitlocker.img", true);
        const auto r = rodar("ls " + aspas(cifrada) + " --particao=1");
        CONFERE_IGUAL(r.codigo, 2);
        CONFERE(r.saida.find("BitLocker") != std::string::npos);
        const auto p = rodar("particoes " + aspas(cifrada));
        CONFERE_IGUAL(p.codigo, 0);
        CONFERE(p.saida.find("BitLocker (cifrado)") != std::string::npos);
        fs::remove(cifrada);
    }

    PROVA("o diario registrou comandos, escritas e desfazer - sem bytes de setor") {
        const auto texto = lerTudo(diario);
        CONFERE(texto.find(" cli ") != std::string::npos);
        CONFERE(texto.find("comando    editar") != std::string::npos);
        CONFERE(texto.find("terminou com codigo 3") != std::string::npos);
        CONFERE(texto.find("anotacao 1: LBA " + livre) != std::string::npos);
        CONFERE(texto.find("cancelada na confirmacao") != std::string::npos);
        CONFERE(texto.find("desfeita: LBA " + livre) != std::string::npos);
        CONFERE(texto.find("SHA-256 " + original) != std::string::npos);
        CONFERE(texto.find("DE AD BE EF") == std::string::npos);
        // Nem pela linha de comando: os bytes do `editar` e o texto do
        // `gravar` entravam no diario, copiados do argv, ate 01/12.
        CONFERE(texto.find("DEADBEEF") == std::string::npos);
        CONFERE(texto.find("CAFE") == std::string::npos);
        CONFERE(texto.find("GRAVADO-PELO-TESTE") == std::string::npos);
        CONFERE(texto.find("--texto=<") != std::string::npos);
        CONFERE(texto.find("argumento(s)") != std::string::npos);
        // Opcao sem valor aparece sem "=1"; com valor, com o valor.
        CONFERE(texto.find("--escrita=1") == std::string::npos);
        CONFERE(texto.find("--particao=1") != std::string::npos);
    }

    PROVA("superfloppy (sem tabela de particoes): FAT1 e FAT2 recusadas sem --particao") {
        // O formato de muitos pendrives: o volume FAT32 ocupa o disco
        // inteiro, sem MBR. Ate 01/12/2026, sem particao a indicar, as
        // estruturas do sistema de arquivos nao entravam na protecao e a FAT
        // era gravada sem recusa.
        disco::ParametrosDaImagemFat32 p;
        p.tamanhoEmBytes = 40ull * 1024 * 1024;
        p.comMbr = false;
        p.primeiroSetorDaParticao = 0;
        disco::RelatoDaImagemFat32 r;
        auto bytes = disco::gerarImagemFat32(p, &r);
        // Como o Windows grava: texto de boot nos bytes 446-509, que um leitor
        // de MBR desatento toma por entradas de particao (pendrive real,
        // 01/12/2026).
        const char texto[] = "\r\nRemove disks or other media.\xFF\r\nDisk error\xFF\r\n";
        for (std::size_t i = 0; i < 64; ++i) {
            bytes[446 + i] =
                static_cast<std::byte>(static_cast<unsigned char>(texto[i % (sizeof texto - 1)]));
        }
        const fs::path sf = prova::caminhoTemporario("diskeditor_cli_superfloppy.img");
        std::ofstream(sf, std::ios::binary | std::ios::trunc)
            .write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        std::error_code erroDeRemocao;
        fs::remove(sf.string() + ".desfazer.txt", erroDeRemocao);
        const auto antes = shaDoArquivo(sf);

        const auto fat1 = std::to_string(r.setoresReservados);
        const auto fat2 = std::to_string(r.setoresReservados + r.setoresPorFat);
        const auto a = rodar("editar " + aspas(sf) + " " + fat1 + " 0 00 --escrita --sim");
        CONFERE_IGUAL(a.codigo, 3);
        CONFERE(a.saida.find("FAT1") != std::string::npos);
        CONFERE_IGUAL(rodar("editar " + aspas(sf) + " " + fat2 + " 0 00 --escrita --sim").codigo, 3);
        CONFERE_IGUAL(rodar("editar " + aspas(sf) + " 0 3 00 --escrita --sim").codigo, 3);
        CONFERE_IGUAL(shaDoArquivo(sf), antes);
        fs::remove(sf);
        fs::remove(sf.string() + ".desfazer.txt", erroDeRemocao);
    }

    PROVA("exFAT reconhecido: nao monta, e a mensagem diz que e exFAT") {
        // Antes: "o setor de boot nao corresponde a FAT32 nem a NTFS", embora
        // o programa ja soubesse que era exFAT (pendrive real, 01/12/2026).
        disco::ParametrosDaImagemFat32 p;
        p.tamanhoEmBytes = 40ull * 1024 * 1024;
        p.comMbr = false;
        p.primeiroSetorDaParticao = 0;
        auto bytes = disco::gerarImagemFat32(p);
        std::memcpy(bytes.data() + 3, "EXFAT   ", 8);
        const fs::path ex = prova::caminhoTemporario("diskeditor_cli_exfat.img");
        std::ofstream(ex, std::ios::binary | std::ios::trunc)
            .write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        const auto r = rodar("ls " + aspas(ex));
        CONFERE_IGUAL(r.codigo, 2);
        CONFERE(r.saida.find("exFAT") != std::string::npos);
        CONFERE(r.saida.find("nao pode ser montado") != std::string::npos);
        fs::remove(ex);
    }

    PROVA("registro corrompido: editar e recusado e o arquivo nao e sobrescrito") {
        const auto outra = fabricarImagem("diskeditor_cli_corrompido.img");
        const fs::path registro = outra.string() + ".desfazer.txt";
        std::ofstream(registro, std::ios::binary | std::ios::trunc) << "ANOTACAO x\n";
        const auto r =
            rodar("editar " + aspas(outra) + " " + livre + " 0 DEADBEEF --escrita --sim");
        CONFERE_IGUAL(r.codigo, 2);
        CONFERE(lerTudo(registro) == "ANOTACAO x\n");
        // Ler o alvo continua possivel.
        CONFERE_IGUAL(rodar("hash " + aspas(outra)).codigo, 0);
        fs::remove(registro);
        fs::remove(outra);
    }

    fs::remove(imagem);
    fs::remove(imagem.string() + ".desfazer.txt", erro);
    fs::remove(diario, erro);
    return prova::resultado();
}
