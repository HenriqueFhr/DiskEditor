// ---------------------------------------------------------------------------
// src/cli/comandos_imagem.cpp  -  geracao da imagem de demonstracao
//
// Gera uma imagem FAT32 valida byte a byte, sem invocar `format`, `mkfs`, `dd`
// nem qualquer ferramenta de terceiros: MBR, BPB, FSInfo, duas FAT, diretorio
// raiz, subdiretorios, um arquivo fragmentado de proposito, um com nome longo e
// um apagado.
//
// Isso importa por dois motivos. O primeiro e pratico: da um alvo seguro para
// exercitar a ESCRITA, que e onde um erro custaria o disco do computador. O
// segundo e academico: formatar um volume obriga a entender a estrutura tao bem
// quanto le-la, e os dois caminhos conferem um ao outro - se a leitura
// discordasse da escrita, um dos dois estaria errado.
// ---------------------------------------------------------------------------
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string>

#include "disco/arquivos/fat32.hpp"
#include "disco/cli/comando.hpp"

namespace disco::cli {
namespace {

int comandoCriarImagem(const Argumentos& args) {
    if (args.posicionais.empty()) {
        throw std::invalid_argument(
            "uso: criar-imagem <arquivo de saida> [--tamanho=MiB] "
            "[--cluster=setores] [--rotulo=NOME]");
    }
    const std::string& saida = args.posicionais[0];

    ParametrosDaImagemFat32 parametros;
    const auto mib = args.opcaoNumero("tamanho", 64);
    if (mib <= 0) throw std::invalid_argument("--tamanho precisa ser positivo");
    parametros.tamanhoEmBytes = static_cast<std::uint64_t>(mib) * 1024 * 1024;
    parametros.setoresPorCluster =
        static_cast<std::uint32_t>(args.opcaoNumero("cluster", 1));
    parametros.rotulo = args.opcao("rotulo", "DISKEDITOR");
    parametros.bytesPorSetor =
        static_cast<std::size_t>(args.opcaoNumero("setor", 512));

    RelatoDaImagemFat32 relato;
    const auto bytes = gerarImagemFat32(parametros, &relato);

    // A gravacao do ARQUIVO de saida e feita aqui, e nao pela camada 1, porque
    // o arquivo ainda nao existe: a camada 1 abre alvos existentes. Isto nao
    // burla a regra 1 da arquitetura - nenhum byte de um alvo esta sendo lido
    // por fora. Depois de criado, o arquivo e aberto normalmente pela camada 1.
    std::ofstream arquivo(saida, std::ios::binary | std::ios::trunc);
    if (!arquivo) {
        throw std::runtime_error("nao foi possivel criar '" + saida + "'");
    }
    arquivo.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    if (!arquivo) {
        throw std::runtime_error("falha ao gravar '" + saida + "'");
    }
    arquivo.close();

    std::printf("imagem criada: %s  (%s)\n\n", saida.c_str(),
                tamanhoLegivel(bytes.size()).c_str());

    for (const auto& linha : relato.descricao) {
        std::printf("%s\n", linha.c_str());
    }

    std::printf("\ngeometria decidida pela fabrica\n");
    std::printf("  bytes por setor .......... %zu\n", relato.bytesPorSetor);
    std::printf("  setores por cluster ...... %u (%s por cluster)\n",
                relato.setoresPorCluster,
                tamanhoLegivel(static_cast<std::uint64_t>(relato.setoresPorCluster) *
                               relato.bytesPorSetor).c_str());
    std::printf("  particao comeca em ....... LBA %llu%s\n",
                static_cast<unsigned long long>(relato.primeiroSetorDaParticao),
                relato.primeiroSetorDaParticao % 2048 == 0
                    ? "  (alinhada a 1 MiB)"
                    : "  (NAO alinhada a 1 MiB)");
    std::printf("  setores reservados ....... %u\n", relato.setoresReservados);
    std::printf("  FATs ..................... %u de %u setores cada\n",
                relato.numeroDeFats, relato.setoresPorFat);
    std::printf("  total de clusters ........ %llu\n",
                static_cast<unsigned long long>(relato.totalDeClusters));
    std::printf("  cluster do diretorio raiz  %llu\n",
                static_cast<unsigned long long>(relato.clusterDaRaiz));
    std::printf("  rotulo ................... %s\n", relato.rotulo.c_str());

    // O numero que decide o tipo de FAT, conforme a especificacao - e nao a
    // string BS_FilSysType, que e meramente informativa.
    std::printf(
        "\nO tipo e FAT32 porque a contagem de clusters (%llu) passa de 65524,\n"
        "que e o limite da FAT16. E a contagem que decide, nao a string\n"
        "BS_FilSysType gravada no setor de boot.\n",
        static_cast<unsigned long long>(relato.totalDeClusters));

    std::printf("\nexperimente agora:\n");
    std::printf("  disco-cli particoes %s\n", saida.c_str());
    std::printf("  disco-cli volume %s --particao=1\n", saida.c_str());
    std::printf("  disco-cli ls %s --particao=1 --apagados\n", saida.c_str());
    std::printf("  disco-cli clusters %s \"\\RELATORI.TXT\" --particao=1\n",
                saida.c_str());
    std::printf("  disco-cli livres %s --particao=1\n", saida.c_str());
    std::printf("  disco-cli dono %s %llu --particao=1\n", saida.c_str(),
                static_cast<unsigned long long>(relato.clusterLivreConhecido));
    return 0;
}

const RegistraComando regCriarImagem{{
    "criar-imagem",
    "gera uma imagem FAT32 de demonstracao, byte a byte",
    "criar-imagem <saida.img> [--tamanho=MiB] [--cluster=setores] [--rotulo=NOME]",
    comandoCriarImagem,
}};

}  // namespace
}  // namespace disco::cli
