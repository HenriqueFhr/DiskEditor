// ---------------------------------------------------------------------------
// src/cli/comandos_rpi.cpp  -  cartao SD do Raspberry Pi (unidade 17)
//
//   imagem-rpi  gera a imagem com o layout do Raspberry Pi OS (pi-gen)
//   superbloco  decodifica o superbloco ext2/3/4 de uma particao
//
// A unidade de sistemas embarcados e a mais distante de um editor de disco.
// O cartao SD do Pi e o ponto em que ela encosta no programa: o firmware da
// GPU le uma FAT32 antes de existir sistema operacional, o rootfs e ext4, e o
// cartao e memoria flash com controlador proprio. Estes dois comandos tornam
// isso observavel sem hardware.
// ---------------------------------------------------------------------------
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>

#include "disco/arquivos/ext4.hpp"
#include "disco/arquivos/raspberry.hpp"
#include "disco/cli/comando.hpp"
#include "disco/particao/tabela_particoes.hpp"

namespace disco::cli {
namespace {

std::uint64_t mib(const Argumentos& args, const char* nome, long long padrao) {
    const auto v = args.opcaoNumero(nome, padrao);
    if (v <= 0) throw std::invalid_argument(std::string("--") + nome + " precisa ser positivo");
    return static_cast<std::uint64_t>(v) * 1024 * 1024;
}

// ---------------------------------------------------------------------------
// imagem-rpi
// ---------------------------------------------------------------------------
int comandoImagemRpi(const Argumentos& args) {
    if (args.posicionais.empty()) {
        throw std::invalid_argument(
            "uso: imagem-rpi <saida.img> [--alinhamento=MiB] [--bootfs=MiB] "
            "[--rootfs=MiB] [--sobrescrever]");
    }
    const std::string& saida = args.posicionais[0];
    ParametrosDaImagemRpi p;
    p.alinhamentoEmBytes = mib(args, "alinhamento", 8);
    p.tamanhoDoBootfs = mib(args, "bootfs", 48);
    p.tamanhoDoRootfs = mib(args, "rootfs", 16);

    RelatoDaImagemRpi r;
    const auto bytes = gerarImagemRpi(p, &r);
    // Como o criar-imagem: o arquivo e criado e escrito pela CAMADA 1.
    auto destino = criarImagem(saida, bytes.size(), r.bytesPorSetor,
                               args.temOpcao("sobrescrever"));
    destino->escreverSetores(0, bytes.size() / r.bytesPorSetor, bytes);
    destino->sincronizar();

    std::printf("imagem do cartao SD criada: %s  (%s)\n\n", saida.c_str(),
                tamanhoLegivel(bytes.size()).c_str());
    for (const auto& linha : r.descricao) std::printf("%s\n", linha.c_str());

    std::printf(
        "\nO QUE E REAL E O QUE E FICTICIO\n"
        "  Real (conferido no pi-gen, o gerador oficial das imagens): MBR, bootfs\n"
        "  FAT32 de cluster de 1 setor, rootfs ext4 sem 64bit e sem huge_file,\n"
        "  alinhamento das particoes, PARTUUID = assinatura de disco + numero.\n"
        "  Ficticio: start4.elf, fixup4.dat, kernel8.img e o .dtb sao stubs de\n"
        "  texto que se declaram como tal - os originais sao proprietarios. Do\n"
        "  ext4 so existe o superbloco: a imagem nao monta no Linux.\n");

    std::printf(
        "\nLIGACAO COM O SLIDE 17 (sistemas embarcados)\n"
        "  * Firmware e boot: no Pi 4 quem le o cartao primeiro e a GPU. O\n"
        "    carregador da EEPROM acha a particao FAT32, a GPU executa o\n"
        "    start4.elf, le config.txt, carrega o .dtb e o kernel8.img e so\n"
        "    entao libera a CPU ARM. Por isso a bootfs e FAT32: e o sistema de\n"
        "    arquivos simples o bastante para caber num firmware.\n"
        "  * Alinhamento em flash: as particoes comecam e terminam em multiplos\n"
        "    de %s (LBA %% %llu == 0). A flash apaga em blocos grandes; numa\n"
        "    particao desalinhada, blocos do sistema de arquivos atravessam a\n"
        "    fronteira entre dois blocos de apagamento, e uma escrita neles\n"
        "    obriga o controlador a regravar os dois (write amplification).\n"
        "  * Wear leveling: o LBA que o programa le NAO e a celula fisica. O\n"
        "    controlador do cartao (FTL) remapeia blocos logicos em fisicos para\n"
        "    espalhar o desgaste, e o sistema operacional nao enxerga essa\n"
        "    traducao - e a mesma indirecao endereco logico -> fisico da\n"
        "    memoria virtual, agora dentro do dispositivo.\n",
        tamanhoLegivel(p.alinhamentoEmBytes).c_str(),
        static_cast<unsigned long long>(r.setoresPorAlinhamento));

    std::printf("\nexperimente agora:\n");
    std::printf("  disco-cli particoes %s\n", saida.c_str());
    std::printf("  disco-cli volume %s --particao=1\n", saida.c_str());
    std::printf("  disco-cli ls %s --particao=1\n", saida.c_str());
    std::printf("  disco-cli cat %s \\config.txt --particao=1\n", saida.c_str());
    std::printf("  disco-cli cat %s \\cmdline.txt --particao=1\n", saida.c_str());
    std::printf("  disco-cli clusters %s \\kernel8.img --particao=1\n", saida.c_str());
    std::printf("  disco-cli superbloco %s --particao=2\n", saida.c_str());
    return 0;
}

// ---------------------------------------------------------------------------
// superbloco
// ---------------------------------------------------------------------------
int comandoSuperbloco(const Argumentos& args) {
    if (args.posicionais.empty()) {
        throw std::invalid_argument("uso: superbloco <alvo> [--particao=N]");
    }
    auto pilha = abrirAlvo(args);
    const int numero = static_cast<int>(args.opcaoNumero("particao", args.opcaoNumero("p", 0)));

    DispositivoPtr volume = pilha.topo;
    std::string origem = "o alvo inteiro";
    std::optional<TabelaDeParticoes> tabela;
    if (numero != 0) {
        tabela = lerTabelaDeParticoes(*pilha.topo);
        const auto p = tabela->particaoNumero(numero);
        if (!p) {
            throw ErroDeEstrutura("a particao " + std::to_string(numero) +
                                  " nao existe neste alvo (veja 'particoes')");
        }
        volume = recortarVolume(pilha.topo, p->primeiroSetor, p->quantidadeDeSetores,
                                "particao " + std::to_string(numero), false);
        origem = "particao " + std::to_string(numero) + " (LBA " +
                 std::to_string(p->primeiroSetor) + ", tipo declarado: " +
                 p->tipoLegivel + ")";
    }

    const auto sb = lerSuperblocoExt4(*volume);   // lanca se nao houver 0xEF53

    std::printf("superbloco de %s, byte 1024 do volume\n\n", origem.c_str());
    std::printf("sistema de arquivos ........ %s (pelas caracteristicas; 0xEF53 e comum "
                "a ext2/3/4)\n", nomeDaVarianteExt(sb.variante()));
    std::printf("rotulo ..................... %s\n",
                sb.rotulo.empty() ? "(sem rotulo)" : sb.rotulo.c_str());
    std::printf("UUID ....................... %s\n", sb.uuidTexto().c_str());
    std::printf("tamanho .................... %s em %llu blocos de %llu bytes\n",
                tamanhoLegivel(sb.bytesTotais()).c_str(),
                static_cast<unsigned long long>(sb.blocos),
                static_cast<unsigned long long>(sb.tamanhoDoBloco()));
    std::printf("i-nodes .................... %u (%u livres), %u bytes cada\n", sb.inodes,
                sb.inodesLivres, sb.tamanhoDoInode);
    std::printf("grupos de blocos ........... %llu\n",
                static_cast<unsigned long long>(sb.quantidadeDeGrupos()));
    std::printf("criado em .................. %s\n", dataHoraUnix(sb.criacao).c_str());
    std::printf("soma de verificacao ........ %s\n",
                !sb.temChecksum() ? "ausente (sem metadata_csum)"
                : sb.checksumConfere ? "confere (crc32c)" : "NAO CONFERE");
    std::printf("caracteristicas ............");
    for (const auto& n : nomesDasCaracteristicasExt(sb)) std::printf(" %s", n.c_str());
    std::printf("\n\n");

    std::printf("%-22s %6s %4s  %-38s %s\n", "campo", "offset", "tam", "valor", "observacao");
    for (const auto& c : descreverSuperblocoExt4(sb)) {
        std::printf("%-22s 0x%04X %4u  %-38s %s\n", c.nome.c_str(), c.offset, c.tamanho,
                    c.valor.c_str(), c.observacao.c_str());
    }

    if (!sb.achados.empty()) {
        std::printf("\nachados\n");
        for (const auto& a : sb.achados) std::printf("  ! %s\n", a.c_str());
    }

    std::printf(
        "\nESCOPO: o DiskEditor le SOMENTE o superbloco do ext4. Ele identifica o\n"
        "sistema de arquivos e decodifica os campos acima, mas NAO percorre\n"
        "diretorios, nao le i-nodes e nao segue extents: um leitor completo de\n"
        "ext4 esta fora do escopo do trabalho. Por isso 'ls', 'volume' e 'cat'\n"
        "nao funcionam nesta particao - e dizem isso, em vez de fingir.\n");
    return 0;
}

const RegistraComando regImagemRpi{{
    "imagem-rpi",
    "gera uma imagem com o layout do cartao SD do Raspberry Pi OS",
    "imagem-rpi <saida.img> [--alinhamento=MiB] [--bootfs=MiB] [--rootfs=MiB] [--sobrescrever]",
    comandoImagemRpi,
}};

const RegistraComando regSuperbloco{{
    "superbloco",
    "decodifica o superbloco ext2/ext3/ext4 (so o superbloco)",
    "superbloco <alvo> [--particao=N]",
    comandoSuperbloco,
}};

}  // namespace
}  // namespace disco::cli
