// ---------------------------------------------------------------------------
// src/cli/comandos_dispositivo.cpp  -  comandos da camada 1
//
// `info` e `hex` sao os dois comandos que dependem apenas da camada 1. Com
// eles o programa ja faz o que nenhuma API de arquivo faz: entrega o conteudo
// de um setor arbitrario do meio, sem passar pelo sistema de arquivos.
// ---------------------------------------------------------------------------
#include <cstdio>
#include <stdexcept>
#include <string>

#include "disco/cli/comando.hpp"
#include "disco/dispositivo/dispositivo.hpp"

namespace disco::cli {
namespace {

/// Um caminho que comece com "\\.\" e um dispositivo do Windows; qualquer
/// outro e um arquivo de imagem.
bool pareceDispositivoDoWindows(const std::string& caminho) {
    return caminho.rfind("\\\\.\\", 0) == 0 || caminho.rfind("//./", 0) == 0;
}

DispositivoPtr abrirSimples(const Argumentos& args) {
    if (args.posicionais.empty()) {
        throw std::invalid_argument(
            "informe o alvo: um arquivo de imagem ou \\\\.\\PhysicalDriveN");
    }
    const std::string& alvo = args.posicionais[0];
    const bool escrita = args.temOpcao("escrita");
    if (pareceDispositivoDoWindows(alvo)) {
        return abrirDiscoFisico(alvo, escrita);
    }
    const auto setor = static_cast<std::size_t>(args.opcaoNumero("setor", 512));
    return abrirImagem(alvo, escrita, setor);
}

int comandoInfo(const Argumentos& args) {
    const auto dispositivo = abrirSimples(args);
    const auto& i = dispositivo->info();

    std::printf("alvo ..................... %s\n", i.caminho.c_str());
    std::printf("descricao ................ %s\n", i.descricao.c_str());
    std::printf("tamanho .................. %s (%llu bytes)\n",
                tamanhoLegivel(i.tamanhoEmBytes()).c_str(),
                static_cast<unsigned long long>(i.tamanhoEmBytes()));
    std::printf("setor logico / fisico .... %zu / %zu bytes\n",
                i.bytesPorSetorLogico, i.bytesPorSetorFisico);
    std::printf("total de setores ......... %llu (LBA 0 a %llu)\n",
                static_cast<unsigned long long>(i.totalDeSetores),
                static_cast<unsigned long long>(i.totalDeSetores - 1));
    std::printf("removivel ................ %s\n", i.removivel ? "sim" : "nao");
    std::printf("modo ..................... %s\n",
                i.somenteLeitura ? "somente leitura" : "LEITURA E ESCRITA");

    if (i.bytesPorSetorFisico > i.bytesPorSetorLogico) {
        const auto fator = i.bytesPorSetorFisico / i.bytesPorSetorLogico;
        std::printf(
            "\n"
            "observacao: o setor fisico e %zux maior que o logico. O disco emula\n"
            "setores de %zu bytes, mas le e grava em blocos de %zu. Uma escrita\n"
            "de um setor logico obriga o controlador a ler o bloco fisico\n"
            "inteiro, alterar %zu bytes e regravar o bloco - e o mesmo\n"
            "fenomeno de leitura-modificacao-escrita que a camada 1 faz em\n"
            "software para atender a um pedido desalinhado.\n",
            fator, i.bytesPorSetorLogico, i.bytesPorSetorFisico,
            i.bytesPorSetorLogico);
    }
    return 0;
}

int comandoHex(const Argumentos& args) {
    if (args.posicionais.size() < 2) {
        throw std::invalid_argument("uso: hex <alvo> <lba> [-n quantidade]");
    }
    const auto dispositivo = abrirSimples(args);
    const auto lba = static_cast<Lba>(Argumentos::numero(args.posicionais[1]));
    auto quantidade = static_cast<std::size_t>(args.opcaoNumero("n", 1));
    if (quantidade == 0) quantidade = 1;

    const auto bps = dispositivo->bytesPorSetor();
    const auto dados = dispositivo->ler(lba, quantidade, Prioridade::Interativa);

    std::printf("setores %llu a %llu  (%zu bytes, offset %llu)\n\n",
                static_cast<unsigned long long>(lba),
                static_cast<unsigned long long>(lba + quantidade - 1),
                dados.size(),
                static_cast<unsigned long long>(lba * static_cast<std::uint64_t>(bps)));
    std::fputs(formatarHexdump(dados, lba * static_cast<std::uint64_t>(bps)).c_str(),
               stdout);
    return 0;
}

const RegistraComando regInfo{{
    "info",
    "geometria e identificacao do alvo",
    "info <alvo>",
    comandoInfo,
}};

const RegistraComando regHex{{
    "hex",
    "despejo hexadecimal de setores",
    "hex <alvo> <lba> [-n quantidade]",
    comandoHex,
}};

}  // namespace
}  // namespace disco::cli
