// ---------------------------------------------------------------------------
// src/cli/comandos_hash.cpp  -  hash
//
// SHA-256 de um alvo inteiro, de uma particao ou de uma faixa de LBA, lido
// pelo proprio programa.
//
//      disco-cli hash demo.img
//      disco-cli hash \\.\PhysicalDrive2 --particao=1
//      disco-cli hash demo.img --lba=2048 -n 8
//
// Serve para a prova do ciclo editar -> desfazer: o resumo antes de editar e
// o resumo depois de desfazer tem de ser IDENTICOS. Sobre uma imagem inteira,
// o resultado e o mesmo do Get-FileHash do PowerShell - e o script de teste
// em alvo fisico confere um contra o outro.
//
// A leitura vai direto ao meio fisico, por baixo do cache e do escalonador:
// uma varredura sequencial do disco inteiro so expulsaria do cache o que a
// navegacao usa, e o que se quer resumir e o que esta NO MEIO, nao numa
// moldura.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string>

#include "disco/cli/comando.hpp"
#include "disco/nucleo/diario.hpp"
#include "disco/nucleo/sha256.hpp"
#include "disco/particao/tabela_particoes.hpp"

namespace disco::cli {
namespace {

int comandoHash(const Argumentos& argsOriginais) {
    if (argsOriginais.posicionais.empty()) {
        throw std::invalid_argument(
            "uso: hash <alvo> [--particao=N] [--lba=N] [-n setores]");
    }
    Argumentos args = argsOriginais;
    args.opcoes.erase("escrita");   // resumir nunca grava
    const auto pilha = abrirAlvo(args);
    Dispositivo& meio = *pilha.meio;
    const std::uint64_t total = meio.totalDeSetores();

    // A faixa: o alvo inteiro, uma particao, ou --lba / -n dentro de uma das
    // duas. Os limites sao conferidos aqui, com mensagem, e nao deixados para
    // a camada 1 descobrir no meio da leitura.
    Lba inicio = 0;
    std::uint64_t quantidade = total;
    std::string descricao = "alvo inteiro";
    const auto numero = args.opcaoNumero("particao", args.opcaoNumero("p", 0));
    if (numero != 0) {
        const auto tabela = lerTabelaDeParticoes(*pilha.topo);
        const auto particao = tabela.particaoNumero(static_cast<int>(numero));
        if (!particao) {
            throw ErroDeEstrutura("a particao " + std::to_string(numero) +
                                  " nao existe neste alvo (veja 'particoes')");
        }
        inicio = particao->primeiroSetor;
        quantidade = particao->quantidadeDeSetores;
        descricao = "particao " + std::to_string(numero) + " (" + particao->tipoLegivel + ")";
    }
    if (args.temOpcao("lba")) {
        const auto deslocamento = static_cast<std::uint64_t>(args.opcaoNumero("lba", 0));
        if (deslocamento >= quantidade) {
            throw std::out_of_range("--lba=" + std::to_string(deslocamento) +
                                    " passa do fim da faixa (" + std::to_string(quantidade) +
                                    " setores)");
        }
        // Com --particao, --lba e relativo a particao, como nos demais comandos.
        inicio += deslocamento;
        quantidade -= deslocamento;
        descricao += ", a partir do setor " + std::to_string(deslocamento);
    }
    if (args.temOpcao("n")) {
        const auto pedidos = static_cast<std::uint64_t>(args.opcaoNumero("n", 1));
        if (pedidos == 0 || pedidos > quantidade) {
            throw std::out_of_range("-n " + std::to_string(pedidos) +
                                    " setores nao cabe na faixa (" +
                                    std::to_string(quantidade) + " setores)");
        }
        quantidade = pedidos;
    }
    if (inicio + quantidade > total) {
        throw ErroDeEstrutura("a faixa pedida passa do fim do alvo (" + std::to_string(total) +
                              " setores)");
    }

    const std::size_t bps = meio.bytesPorSetor();
    constexpr std::uint64_t kSetoresPorLeitura = 2048;   // 1 MiB com setor de 512 B
    Sha256 sha;
    const auto comeco = std::chrono::steady_clock::now();
    for (std::uint64_t feito = 0; feito < quantidade;) {
        const auto pedir = std::min(kSetoresPorLeitura, quantidade - feito);
        const auto bloco = meio.ler(inicio + feito, static_cast<std::size_t>(pedir),
                                    Prioridade::Lote);
        sha.atualizar(bloco);
        feito += pedir;
    }
    const auto resumo = Sha256::emHexadecimal(sha.finalizar());
    const double segundos =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - comeco).count();
    const double bytes = static_cast<double>(quantidade) * static_cast<double>(bps);

    std::printf("SHA-256 - %s\n", args.posicionais[0].c_str());
    std::printf("  faixa .................... %s\n", descricao.c_str());
    std::printf("  setores .................. %llu a %llu (%llu)\n",
                static_cast<unsigned long long>(inicio),
                static_cast<unsigned long long>(inicio + quantidade - 1),
                static_cast<unsigned long long>(quantidade));
    std::printf("  bytes resumidos .......... %.0f\n", bytes);
    std::printf("  tempo .................... %.2f s (%.1f MiB/s)\n", segundos,
                segundos > 0 ? bytes / (1024.0 * 1024.0) / segundos : 0.0);
    std::printf("  SHA-256 .................. %s\n", resumo.c_str());
    // O resumo vai para o diario: e ele que, depois, prova "antes" e "depois".
    diario::info("hash", args.posicionais[0] + ", " + descricao + ", setores " +
                             std::to_string(inicio) + "+" + std::to_string(quantidade) +
                             ": SHA-256 " + resumo);
    std::printf(
        "\nO que o numero significa. O SHA-256 e um resumo CRIPTOGRAFICO: mudar um\n"
        "unico bit da faixa muda o resumo inteiro, e achar dois conteudos com o\n"
        "mesmo resumo e inviavel. Por isso o resumo antes de editar e o resumo\n"
        "depois de desfazer sendo iguais provam que o disco voltou a ser, bit a\n"
        "bit, o que era. O CRC32 da GPT detecta erro acidental, mas nao serve\n"
        "para isso: e facil fabricar outro conteudo com o mesmo CRC.\n");
    return 0;
}

const RegistraComando regHash{{
    "hash",
    "SHA-256 do alvo, de uma particao ou de uma faixa de LBA, lido do meio fisico",
    "hash <alvo> [--particao=N] [--lba=N] [-n setores]",
    comandoHash,
}};

}  // namespace
}  // namespace disco::cli
