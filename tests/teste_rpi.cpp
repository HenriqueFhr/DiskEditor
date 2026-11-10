// ---------------------------------------------------------------------------
// tests/teste_rpi.cpp  -  cartao SD do Raspberry Pi OS, fabricado e relido
//
// A fabrica (src/arquivos/raspberry/fabrica_rpi.cpp) grava a imagem; quem
// confere sao os LEITORES do projeto, escritos independentemente: o MBR pela
// camada 2 (`lerTabelaDeParticoes`), a bootfs pelo `VolumeFAT32` e o rootfs
// pelo leitor do superbloco ext4. Nenhum caso compara a fabrica com ela mesma.
//
// O que se confere, alem da leitura: o alinhamento das particoes, a coerencia
// do PARTUUID entre a assinatura de disco do MBR e o root= do cmdline.txt, e a
// recusa de um superbloco com o numero magico corrompido.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "disco/arquivos/ext4.hpp"
#include "disco/arquivos/fat32.hpp"
#include "disco/arquivos/raspberry.hpp"
#include "disco/nucleo/bytes.hpp"
#include "disco/particao/tabela_particoes.hpp"
#include "prova.hpp"

using namespace disco;

namespace {

struct CartaoMontado {
    RelatoDaImagemRpi relato;
    DispositivoPtr disco;
    TabelaDeParticoes tabela;
};

CartaoMontado montarCartao(const ParametrosDaImagemRpi& p = {}) {
    CartaoMontado c;
    c.disco = criarImagemRpiDeTeste(p, &c.relato);
    c.tabela = lerTabelaDeParticoes(*c.disco);
    return c;
}

DispositivoPtr volumeDa(const CartaoMontado& c, int numero) {
    const auto p = c.tabela.particaoNumero(numero);
    if (!p) throw ErroDeEstrutura("particao ausente");
    return recortarVolume(c.disco, p->primeiroSetor, p->quantidadeDeSetores,
                          "particao " + std::to_string(numero), false);
}

std::string textoDe(const std::vector<std::byte>& v) {
    std::string s(v.size(), '\0');
    for (std::size_t i = 0; i < v.size(); ++i) {
        s[i] = static_cast<char>(std::to_integer<unsigned char>(v[i]));
    }
    return s;
}

}  // namespace

int main() {
    const auto cartao = montarCartao();
    const auto& r = cartao.relato;

    PROVA("MBR: duas particoes, 0x0C FAT32 e 0x83 Linux, lidas pela camada 2") {
        const auto& t = cartao.tabela;
        CONFERE_IGUAL(t.formato, FormatoDeParticionamento::Mbr);
        CONFERE(t.assinaturaMbrValida);
        CONFERE_IGUAL(t.particoes.size(), std::size_t{2});
        const auto p1 = t.particaoNumero(1);
        const auto p2 = t.particaoNumero(2);
        CONFERE(p1.has_value() && p2.has_value());
        if (p1 && p2) {
            CONFERE_IGUAL(p1->tipoMbr, std::uint8_t{0x0C});
            CONFERE_IGUAL(p2->tipoMbr, std::uint8_t{0x83});
            CONFERE(!p1->ativa);
            // O palpite vem do CONTEUDO do primeiro setor de cada volume, nao do
            // byte de tipo: a camada 2 achou o BPB e o 0xEF53 sozinha.
            CONFERE_IGUAL(p1->palpite, PalpiteDeSistemaDeArquivos::Fat32);
            CONFERE_IGUAL(p2->palpite, PalpiteDeSistemaDeArquivos::Ext2Ext3Ext4);
            CONFERE_IGUAL(p1->primeiroSetor, r.inicioDoBootfs);
            CONFERE_IGUAL(p2->primeiroSetor, r.inicioDoRootfs);
            CONFERE_IGUAL(p2->ultimoSetor + 1, r.totalDeSetores);   // sem folga final
        }
        // O stub do pi-gen nos 4 primeiros bytes: cli; hlt; jmp $-1.
        const auto setor0 = cartao.disco->ler(0);
        CONFERE_IGUAL(std::to_integer<unsigned>(setor0[0]), 0xFAu);
        CONFERE_IGUAL(std::to_integer<unsigned>(setor0[3]), 0xFDu);
    }

    PROVA("alinhamento: inicio e tamanho das particoes multiplos de 8 MiB (pi-gen)") {
        CONFERE_IGUAL(r.setoresPorAlinhamento, std::uint64_t{16384});
        CONFERE_IGUAL(r.inicioDoBootfs, Lba{16384});
        for (const auto& p : cartao.tabela.particoes) {
            CONFERE(p.alinhadaEm(16384));
            CONFERE_IGUAL(p.quantidadeDeSetores % 16384, std::uint64_t{0});
        }
        // A unica lacuna e a de alinhamento, antes da bootfs. A camada 2 a
        // conta desde o LBA 0 (o setor do MBR nao pertence a particao alguma):
        // sao os 8 MiB inteiros.
        CONFERE_IGUAL(cartao.tabela.lacunas.size(), std::size_t{1});
        if (!cartao.tabela.lacunas.empty()) {
            CONFERE_IGUAL(cartao.tabela.lacunas[0].primeiroSetor, Lba{0});
            CONFERE_IGUAL(cartao.tabela.lacunas[0].quantidadeDeSetores, std::uint64_t{16384});
        }
    }

    PROVA("alinhamento de 4 MiB reproduz as imagens anteriores a 2025: bootfs no LBA 8192") {
        ParametrosDaImagemRpi p;
        p.alinhamentoEmBytes = 4ull * 1024 * 1024;
        p.tamanhoDoBootfs = 46ull * 1024 * 1024;   // arredonda para 48 MiB
        const auto c = montarCartao(p);
        const auto p1 = c.tabela.particaoNumero(1);
        const auto p2 = c.tabela.particaoNumero(2);
        CONFERE(p1.has_value() && p2.has_value());
        if (p1 && p2) {
            CONFERE_IGUAL(p1->primeiroSetor, Lba{8192});
            CONFERE_IGUAL(p1->quantidadeDeSetores, std::uint64_t{48ull * 2048});
            CONFERE(p2->alinhadaEm(8192));
        }
    }

    PROVA("PARTUUID: assinatura de disco do MBR = root= do cmdline.txt lido pela FAT32") {
        // Os tres lados vem de leitores diferentes: a assinatura pela camada 2,
        // o cmdline.txt pelo VolumeFAT32, e a conta do PARTUUID pela regra do
        // nucleo ("%08x-%02x").
        CONFERE_IGUAL(cartao.tabela.assinaturaDoDisco, 0x5C3A91E4u);
        const std::string esperado = partuuidMbr(cartao.tabela.assinaturaDoDisco, 2);
        CONFERE_IGUAL(esperado, std::string("5c3a91e4-02"));

        VolumeFAT32 boot(volumeDa(cartao, 1));
        const auto entrada = boot.localizar("\\cmdline.txt");
        CONFERE(entrada.has_value());
        if (entrada) {
            const auto cmdline = textoDe(boot.ler(*entrada));
            CONFERE_IGUAL(partuuidDoCmdline(cmdline), esperado);
            // Uma linha so: o firmware le apenas a primeira.
            CONFERE_IGUAL(std::count(cmdline.begin(), cmdline.end(), '\n'), 1);
            CONFERE(cmdline.find("rootfstype=ext4") != std::string::npos);
        }
    }

    PROVA("PARTUUID muda com a assinatura de disco, e o cmdline.txt acompanha") {
        ParametrosDaImagemRpi p;
        p.identificadorDoDisco = 0x0000ABCDu;
        const auto c = montarCartao(p);
        CONFERE_IGUAL(c.relato.partuuidDoRootfs, std::string("0000abcd-02"));
        CONFERE_IGUAL(partuuidDoCmdline(c.relato.cmdlineTxt), std::string("0000abcd-02"));
    }

    PROVA("partuuidDoCmdline exige o parametro inteiro") {
        CONFERE_IGUAL(partuuidDoCmdline("a xroot=PARTUUID=1-02 root=PARTUUID=2-02 b"),
                      std::string("2-02"));
        CONFERE_IGUAL(partuuidDoCmdline("root=/dev/mmcblk0p2"), std::string());
    }

    PROVA("bootfs: FAT32 pela contagem de clusters, rotulo 'bootfs', setor de 512, cluster de 1") {
        VolumeFAT32 boot(volumeDa(cartao, 1));
        const auto& b = boot.bpb();
        CONFERE_IGUAL(b.tipo(), TipoDeFat::Fat32);
        CONFERE_IGUAL(b.setoresPorCluster, std::uint8_t{1});
        CONFERE_IGUAL(b.setoresReservados, std::uint16_t{32});
        CONFERE_IGUAL(b.numeroDeFats, std::uint8_t{2});
        CONFERE_IGUAL(b.setoresOcultos, static_cast<std::uint32_t>(r.inicioDoBootfs));
        CONFERE_IGUAL(b.setoresPorFat32, r.setoresPorFat);
        CONFERE_IGUAL(b.contagemDeClusters(), r.totalDeClusters);
        CONFERE_IGUAL(boot.info().rotulo, std::string("bootfs"));
        CONFERE(boot.avisos().empty());
        CONFERE(boot.compararFats().iguais);
    }

    PROVA("bootfs: os seis arquivos, com nome em minusculas e conteudo byte a byte") {
        VolumeFAT32 boot(volumeDa(cartao, 1));
        const auto lista = boot.listar("\\");
        CONFERE_IGUAL(lista.size(), r.arquivos.size());
        for (const auto& a : r.arquivos) {
            const auto it = std::find_if(lista.begin(), lista.end(),
                                         [&](const EntradaDeDiretorio& e) { return e.nome == a.nome; });
            CONFERE(it != lista.end());
            if (it == lista.end()) continue;
            CONFERE_IGUAL(it->tamanhoEmBytes, static_cast<std::uint64_t>(a.conteudo.size()));
            CONFERE_IGUAL(it->primeiroCluster, static_cast<Cluster>(a.primeiroCluster));
            CONFERE(boot.ler(*it) == a.conteudo);
            CONFERE_IGUAL(boot.cadeiaDe(it->primeiroCluster).clusters.size(),
                          static_cast<std::size_t>(a.quantidadeDeClusters));
        }
        // config.txt cabe em 8.3: so a entrada curta, com os bits de minuscula.
        const auto* config = r.porNome("config.txt");
        CONFERE(config != nullptr && !config->nomeLongo && !config->ficticio);
        // O .dtb nao cabe: nome longo VFAT e nome curto gerado.
        const auto* dtb = r.porNome("bcm2711-rpi-4-b.dtb");
        CONFERE(dtb != nullptr && dtb->nomeLongo && dtb->ficticio);
        if (dtb) CONFERE_IGUAL(dtb->nomeCurto, std::string("BCM271~1.DTB"));
        const auto achado = boot.localizar("\\bcm2711-rpi-4-b.dtb");
        CONFERE(achado.has_value());
        if (achado) CONFERE_IGUAL(achado->nomeCurto, std::string("BCM271~1.DTB"));
    }

    PROVA("os stubs se declaram ficticios no proprio conteudo") {
        VolumeFAT32 boot(volumeDa(cartao, 1));
        for (const char* nome : {"\\start4.elf", "\\fixup4.dat", "\\kernel8.img",
                                 "\\bcm2711-rpi-4-b.dtb"}) {
            const auto achado = boot.localizar(nome);
            CONFERE(achado.has_value());
            if (achado) {
                CONFERE(textoDe(boot.ler(*achado)).rfind("DISKEDITOR - CONTEUDO FICTICIO", 0) == 0);
            }
        }
        // kernel8.img ocupa varios clusters: a cadeia na FAT e de verdade.
        const auto* k = r.porNome("kernel8.img");
        CONFERE(k != nullptr && k->quantidadeDeClusters > 1);
    }

    PROVA("rootfs: superbloco ext4 'rootfs' lido no byte 1024 da particao 2") {
        auto volume = volumeDa(cartao, 2);
        const auto sb = lerSuperblocoExt4(*volume);
        CONFERE_IGUAL(sb.variante(), VarianteExt::Ext4);
        CONFERE_IGUAL(sb.rotulo, std::string("rootfs"));
        CONFERE_IGUAL(sb.uuidTexto(), std::string("3b1d6a52-8c0e-4f7a-9d21-5e6f7a8b9c0d"));
        CONFERE_IGUAL(sb.tamanhoDoBloco(), std::uint64_t{4096});
        CONFERE_IGUAL(sb.bytesTotais(), r.setoresDoRootfs * 512);
        CONFERE(sb.checksumConfere);
        CONFERE(sb.achados.empty());
        CONFERE((sb.incompat & kExtIncompat64Bit) == 0);       // -O ^64bit
        CONFERE((sb.roCompat & kExtRoCompatHugeFile) == 0);    // -O ^huge_file
        CONFERE_IGUAL(sb.criacao, 1793836800u);
    }

    PROVA("rootfs de 16 MiB: mesma geometria que o mke2fs real gravou") {
        // Valores do dumpe2fs do superbloco real usado em teste_ext4.cpp, para a
        // mesma particao de 16 MiB: inodes, reservados e overhead.
        const auto& sb = r.superbloco;
        CONFERE_IGUAL(sb.blocos, std::uint64_t{4096});
        CONFERE_IGUAL(sb.inodes, 4096u);
        CONFERE_IGUAL(sb.blocosReservados, std::uint64_t{204});
        CONFERE_IGUAL(sb.inodesLivres, 4085u);
        CONFERE_IGUAL(sb.clustersDeSobrecarga, 1284u);
    }

    PROVA("superbloco com magic corrompido e recusado pelo leitor") {
        auto bytes = gerarImagemRpi({}, nullptr);
        const std::size_t magia = static_cast<std::size_t>(r.inicioDoRootfs * 512 +
                                                           kOffsetDoSuperblocoExt +
                                                           kOffsetDaMagicaNoSuperbloco);
        CONFERE_IGUAL(leLe<std::uint16_t>(bytes, magia), kMagicaExt);
        escreveLe<std::uint16_t>(bytes, magia, std::uint16_t{0xEF52});
        auto disco = dispositivoDeMemoria(std::move(bytes), "cartao corrompido", 512, false);
        const auto t = lerTabelaDeParticoes(*disco);
        const auto p2 = t.particaoNumero(2);
        CONFERE(p2.has_value());
        if (p2) {
            // A camada 2 continua vendo a particao (o tipo 0x83 esta la), mas o
            // palpite pelo conteudo ja nao e ext - e o leitor recusa.
            CONFERE(p2->palpite != PalpiteDeSistemaDeArquivos::Ext2Ext3Ext4);
            auto volume = recortarVolume(disco, p2->primeiroSetor, p2->quantidadeDeSetores,
                                         "rootfs corrompido", false);
            CONFERE_LANCA(lerSuperblocoExt4(*volume), ErroDeEstrutura);
        }
    }

    PROVA("bootfs pequena demais para FAT32 e recusada pela fabrica") {
        ParametrosDaImagemRpi p;
        p.tamanhoDoBootfs = 24ull * 1024 * 1024;   // < 65525 clusters de 512 bytes
        CONFERE_LANCA(gerarImagemRpi(p, nullptr), ErroDeEstrutura);
    }

    PROVA("montar() reconhece a bootfs e devolve nulo no ext4, sem fingir leitura") {
        // O ext4 nao implementa SistemaDeArquivos: so o superbloco e lido.
        CONFERE(montar(volumeDa(cartao, 1)) != nullptr);
        CONFERE(montar(volumeDa(cartao, 2)) == nullptr);
    }

    return prova::resultado();
}
