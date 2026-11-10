// ---------------------------------------------------------------------------
// tests/teste_seguranca.cpp  -  os defeitos achados na revisao "a imagem e
// maliciosa", cada um reduzido ao menor caso que o reproduz
//
// Cada PROVA daqui FALHAVA antes da correcao correspondente e passa depois.
// Os casos foram achados de dois jeitos: lendo os parsers procurando campo
// forjado sem conferencia, e rodando tests/teste_fuzz.cpp. O comentario de
// cada caso diz qual campo, que conta e qual era a consequencia.
//
// Como no fuzzer, o operador new deste executavel recusa alocacao acima de
// 256 MiB. E isso que transforma "o programa tentaria alocar 4 TiB" num
// std::bad_alloc observavel em vez de uma maquina parada.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <vector>

#include "disco/arquivos/fat32.hpp"
#include "disco/arquivos/ntfs.hpp"
#include "disco/arquivos/sistema_arquivos.hpp"
#include "disco/dispositivo/dispositivo.hpp"
#include "disco/nucleo/bytes.hpp"
#include "disco/particao/tabela_particoes.hpp"
#include "prova.hpp"

namespace {
std::size_t gLimiteDeAlocacao = static_cast<std::size_t>(-1);

void* alocar(std::size_t n) {
    if (n > gLimiteDeAlocacao) throw std::bad_alloc();
    void* p = std::malloc(n == 0 ? 1 : n);
    if (p == nullptr) throw std::bad_alloc();
    return p;
}
}  // namespace

void* operator new(std::size_t n) { return alocar(n); }
void* operator new[](std::size_t n) { return alocar(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {

using disco::Lba;
constexpr std::size_t kBps = 512;

/// Setor de boot NTFS da fabrica, para mexer num campo so.
std::vector<std::byte> setorDeBootNtfs() {
    const auto v = disco::ntfs::fabricarVolumeNtfsDeTeste();
    return {v.imagem.begin(), v.imagem.begin() + 512};
}

// ---------------------------------------------------------------- GPT de teste
void guid(std::vector<std::byte>& b, std::size_t off, std::uint8_t semente) {
    for (std::size_t i = 0; i < 16; ++i) {
        b[off + i] = static_cast<std::byte>(semente + i);
    }
}

void crcsDaGpt(std::vector<std::byte>& img, Lba lba) {
    const std::size_t h = static_cast<std::size_t>(lba) * kBps;
    const std::span<std::byte> cab{img.data() + h, kBps};
    const auto entradas = disco::leLe<std::uint64_t>(cab, 72);
    const auto bytes = static_cast<std::size_t>(disco::leLe<std::uint32_t>(cab, 80)) *
                       disco::leLe<std::uint32_t>(cab, 84);
    disco::escreveLe<std::uint32_t>(
        cab, 88,
        disco::crc32({img.data() + static_cast<std::size_t>(entradas) * kBps, bytes}));
    disco::escreveLe<std::uint32_t>(cab, 16, 0);
    disco::escreveLe<std::uint32_t>(cab, 16, disco::crc32({img.data() + h, 92}));
}

/// Disco GPT VALIDO e incomum: 256 entradas (o vetor ocupa os LBA 2 a 65, nao
/// 2 a 33), e a copia de seguranca 100 setores antes do fim - o que acontece
/// quando um disco virtual e aumentado e a GPT nao e movida.
std::vector<std::byte> gptIncomum(std::uint64_t total, Lba& lbaDaCopia,
                                  Lba& entradasDaCopia) {
    std::vector<std::byte> img(static_cast<std::size_t>(total) * kBps, std::byte{0});
    // MBR protetor
    img[0x1BE + 4] = std::byte{0xEE};
    disco::escreveLe<std::uint32_t>(img, 0x1BE + 8, 1);
    disco::escreveLe<std::uint32_t>(img, 0x1BE + 12, static_cast<std::uint32_t>(total - 1));
    disco::escreveLe<std::uint16_t>(img, 510, 0xAA55);

    constexpr std::uint32_t kEntradas = 256;
    constexpr std::uint64_t kSetoresDoVetor = kEntradas * 128 / kBps;   // 64
    lbaDaCopia = total - 1 - 100;
    entradasDaCopia = lbaDaCopia - kSetoresDoVetor;

    auto cabecalho = [&](Lba lba, Lba alternativo, Lba entradas) {
        const std::size_t h = static_cast<std::size_t>(lba) * kBps;
        std::memcpy(img.data() + h, "EFI PART", 8);
        disco::escreveLe<std::uint32_t>(img, h + 8, 0x00010000);
        disco::escreveLe<std::uint32_t>(img, h + 12, 92);
        disco::escreveLe<std::uint64_t>(img, h + 24, lba);
        disco::escreveLe<std::uint64_t>(img, h + 32, alternativo);
        disco::escreveLe<std::uint64_t>(img, h + 40, 2 + kSetoresDoVetor);
        disco::escreveLe<std::uint64_t>(img, h + 48, entradasDaCopia - 1);
        guid(img, h + 56, 0x40);
        disco::escreveLe<std::uint64_t>(img, h + 72, entradas);
        disco::escreveLe<std::uint32_t>(img, h + 80, kEntradas);
        disco::escreveLe<std::uint32_t>(img, h + 84, 128);
    };
    auto entrada = [&](Lba vetor) {
        const std::size_t e = static_cast<std::size_t>(vetor) * kBps;
        guid(img, e, 0xA0);
        guid(img, e + 16, 0x30);
        disco::escreveLe<std::uint64_t>(img, e + 32, 2048);
        disco::escreveLe<std::uint64_t>(img, e + 40, 3000);
    };
    entrada(2);
    entrada(entradasDaCopia);
    cabecalho(1, lbaDaCopia, 2);
    cabecalho(lbaDaCopia, 1, entradasDaCopia);
    crcsDaGpt(img, 1);
    crcsDaGpt(img, lbaDaCopia);
    return img;
}

bool protegido(const std::vector<disco::FaixaProtegida>& faixas, Lba lba) {
    return std::any_of(faixas.begin(), faixas.end(),
                       [&](const disco::FaixaProtegida& f) { return f.contem(lba, 1); });
}

}  // namespace

int main() {
    gLimiteDeAlocacao = 256u * 1024u * 1024u;

    // -----------------------------------------------------------------------
    // Camada 1: Dispositivo::ler alocava o buffer ANTES de conferir os limites.
    // Qualquer campo forjado que virasse "quantidade de setores" (tamanho de
    // registro MFT, de bloco de indice...) fazia o programa alocar e zerar
    // gigabytes para so depois descobrir que o pedido nao cabia no meio.
    // Achado pelo fuzzer: caso 4100, registro MFT declarado com 2^30 bytes.
    // -----------------------------------------------------------------------
    PROVA("ler: pedido fora do meio e recusado ANTES de alocar o buffer") {
        auto d = disco::dispositivoDeMemoria(std::vector<std::byte>(1024 * 1024),
                                             "1 MiB", 512, false);
        CONFERE_LANCA(d->ler(0, std::size_t{1} << 23), disco::ErroDeDispositivo);
        CONFERE_LANCA(d->ler(2047, 2), disco::ErroDeDispositivo);
        CONFERE_IGUAL(d->ler(2047, 1).size(), std::size_t{512});
    }

    PROVA("lerFaixa: offset + tamanho que estoura 64 bits e recusado, sem alocar") {
        auto d = disco::dispositivoDeMemoria(std::vector<std::byte>(1024 * 1024),
                                             "1 MiB", 512, false);
        CONFERE_LANCA(d->lerFaixa(~std::uint64_t{0} - 8, 64), disco::ErroDeDispositivo);
        CONFERE_LANCA(d->lerFaixa(1024 * 1024 - 8, 64), disco::ErroDeDispositivo);
    }

    // -----------------------------------------------------------------------
    // NTFS, setor de boot: o descritor do registro MFT aceitava qualquer
    // expoente ate 31 (2 GiB por registro). Todo registro lido alocava isso.
    // -----------------------------------------------------------------------
    PROVA("NTFS: registro MFT de 2^30 bytes e recusado no setor de boot") {
        auto s = setorDeBootNtfs();
        s[0x40] = static_cast<std::byte>(0xE2);   // -30 -> 2^30 bytes
        CONFERE_LANCA(disco::ntfs::lerSetorDeBoot(s), disco::ErroDeEstrutura);
        s[0x40] = static_cast<std::byte>(0xF6);   // -10 -> 1024, o normal
        CONFERE_IGUAL(disco::ntfs::lerSetorDeBoot(s).bytesPorRegistroMft,
                      std::uint32_t{1024});
    }

    // -----------------------------------------------------------------------
    // NTFS: bytes por cluster e um uint32 = bytesPorSetor x setoresPorCluster,
    // com setoresPorCluster ate 2^24. 512 x 2^23 = 2^32 estoura para ZERO, e
    // zero e divisor e multiplicador em toda a traducao LCN -> byte.
    // -----------------------------------------------------------------------
    PROVA("NTFS: cluster cujo tamanho estoura 32 bits e recusado") {
        auto s = setorDeBootNtfs();
        s[0x0D] = static_cast<std::byte>(0xE9);   // expoente 23: 512 x 2^23 = 2^32
        CONFERE_LANCA(disco::ntfs::lerSetorDeBoot(s), disco::ErroDeEstrutura);
        s[0x0D] = static_cast<std::byte>(0xEB);   // expoente 21: cluster de 1 GiB
        CONFERE_LANCA(disco::ntfs::lerSetorDeBoot(s), disco::ErroDeEstrutura);
        s[0x0D] = static_cast<std::byte>(0xF4);   // expoente 12: 2 MiB, o maximo real
        CONFERE_IGUAL(disco::ntfs::lerSetorDeBoot(s).bytesPorCluster(),
                      std::uint32_t{2u * 1024 * 1024});
    }

    // -----------------------------------------------------------------------
    // NTFS, indice: com o tamanho de bloco de indice ZERO (descritor 0x00), a
    // leitura de um no filho pedia `lerDoFluxo(..., tamanho = 0)`, e zero ali
    // quer dizer "ate o fim do fluxo". Um $INDEX_ALLOCATION com um run esparso
    // gigante fazia `listar` alocar terabytes.
    // -----------------------------------------------------------------------
    PROVA("NTFS: bloco de indice de tamanho zero nao le o fluxo inteiro") {
        auto v = disco::ntfs::fabricarVolumeNtfsDeTeste();
        v.imagem[0x44] = std::byte{0x00};   // tamanho de bloco de indice: zero

        // Troca a lista de runs do $INDEX_ALLOCATION da raiz por UM run esparso
        // de 2^30 clusters (4 TiB): cabecalho 0x04 = comprimento de 4 bytes,
        // deslocamento de 0 bytes (buraco).
        const std::size_t base = static_cast<std::size_t>(v.lcnDoMft) * v.bytesPorCluster +
                                 5 * v.bytesPorRegistroMft;
        std::vector<std::byte> reg(v.imagem.begin() + static_cast<std::ptrdiff_t>(base),
                                   v.imagem.begin() +
                                       static_cast<std::ptrdiff_t>(base + v.bytesPorRegistroMft));
        (void)disco::ntfs::aplicarFixup(reg, 512);
        const auto cab = disco::ntfs::lerCabecalhoDeRegistro(reg);
        std::vector<std::string> achados;
        const auto atributos = disco::ntfs::lerAtributos(reg, cab, v.bytesPorCluster, achados);
        std::size_t runs = 0;
        std::size_t espaco = 0;
        for (const auto& a : atributos) {
            if (a.tipo == static_cast<std::uint32_t>(
                              disco::ntfs::TipoDeAtributo::IndexAllocation)) {
                const auto off = disco::leLe<std::uint16_t>(reg, a.offsetNoRegistro + 0x20);
                runs = a.offsetNoRegistro + off;
                espaco = a.tamanhoTotal - off;
            }
        }
        CONFERE(runs != 0);
        CONFERE(espaco >= 6);
        // Os 6 bytes nao podem cair nos dois ultimos de um setor (fixup).
        CONFERE(runs % 512 + 6 <= 510);
        const std::uint8_t novos[6] = {0x04, 0x00, 0x00, 0x00, 0x40, 0x00};
        for (std::size_t i = 0; i < 6; ++i) {
            v.imagem[base + runs + i] = static_cast<std::byte>(novos[i]);
        }

        auto fs = disco::montar(disco::ntfs::dispositivoDeMemoria(v.imagem));
        CONFERE(fs != nullptr);
        if (fs) {
            bool recusouComMensagem = true;
            try {
                (void)fs->listar("\\", false);
            } catch (const disco::ErroDeEstrutura&) {
            } catch (const disco::ErroDeDispositivo&) {
            } catch (const std::bad_alloc&) {
                recusouComMensagem = false;
            }
            CONFERE(recusouComMensagem);
        }
    }

    // -----------------------------------------------------------------------
    // FAT32: primeiroSetorDeDados = reservados + numeroDeFats x FATSz32, em
    // 32 bits. FATSz32 = 0x80000000 + n com duas FAT estoura e da exatamente o
    // mesmo inicio de dados de FATSz32 = n: o volume montava, com FAT1
    // declarada de 2^31 setores e FAT2 fora do volume.
    // -----------------------------------------------------------------------
    PROVA("FAT32: area de dados cuja posicao estoura 32 bits e recusada") {
        disco::ParametrosDaImagemFat32 p;
        p.tamanhoEmBytes = 40ull * 1024 * 1024;
        disco::RelatoDaImagemFat32 r;
        const auto img = disco::gerarImagemFat32(p, &r);
        const std::size_t boot = static_cast<std::size_t>(r.primeiroSetorDaParticao) * kBps;
        std::vector<std::byte> setor(img.begin() + static_cast<std::ptrdiff_t>(boot),
                                     img.begin() + static_cast<std::ptrdiff_t>(boot + 512));
        CONFERE_IGUAL(disco::decodificarBpb(setor).setoresPorFat32, r.setoresPorFat);
        disco::escreveLe<std::uint32_t>(setor, 36, 0x80000000u + r.setoresPorFat);
        CONFERE_LANCA(disco::decodificarBpb(setor), disco::ErroDeEstrutura);
    }

    // -----------------------------------------------------------------------
    // GPT: as faixas protegidas eram FIXAS (LBA 1, LBA 2 a 33 e os 33 ultimos
    // setores). Um disco GPT valido com 256 entradas, ou com a copia de
    // seguranca onde o cabecalho diz e nao no ultimo setor, ficava com parte do
    // vetor e a copia inteira GRAVAVEIS.
    // -----------------------------------------------------------------------
    PROVA("GPT: as faixas protegidas seguem o que o cabecalho declara") {
        Lba copia = 0;
        Lba entradasDaCopia = 0;
        const std::uint64_t total = 4096;
        auto d = disco::dispositivoDeMemoria(gptIncomum(total, copia, entradasDaCopia),
                                             "gpt", 512, false);
        const auto t = disco::lerTabelaDeParticoes(*d);
        CONFERE(t.formato == disco::FormatoDeParticionamento::GptComMbrProtetor);
        CONFERE_IGUAL(t.particoes.size(), std::size_t{1});
        const auto faixas = disco::faixasDoParticionamento(t, total);
        CONFERE(protegido(faixas, 0));
        CONFERE(protegido(faixas, 1));
        CONFERE(protegido(faixas, 40));                  // vetor primario, entrada 129+
        CONFERE(protegido(faixas, 65));                  // ultimo setor do vetor
        CONFERE(protegido(faixas, copia));               // cabecalho da copia
        CONFERE(protegido(faixas, entradasDaCopia));     // vetor da copia
        CONFERE(protegido(faixas, entradasDaCopia + 63));
        CONFERE(!protegido(faixas, 2048));               // a particao continua livre
    }

    // -----------------------------------------------------------------------
    // NTFS, data runs: o LCN corrente e a soma com sinal dos deslocamentos.
    // Dois deslocamentos de +2^63-1 estouravam o int64 - comportamento
    // indefinido em C++; na pratica dava um LCN negativo por acaso.
    // -----------------------------------------------------------------------
    PROVA("NTFS: soma de deslocamentos de data run que estoura e detectada") {
        std::vector<std::byte> lista;
        for (int i = 0; i < 2; ++i) {
            lista.push_back(std::byte{0x81});      // comprimento 1 byte, desloc. 8
            lista.push_back(std::byte{0x01});
            for (int k = 0; k < 7; ++k) lista.push_back(std::byte{0xFF});
            lista.push_back(std::byte{0x7F});      // +0x7FFFFFFFFFFFFFFF
        }
        lista.push_back(std::byte{0x00});
        std::vector<std::string> achados;
        const auto f = disco::ntfs::decodificarDataRuns(lista, 0, 4096, achados);
        CONFERE_IGUAL(f.size(), std::size_t{1});
        bool estouro = false;
        for (const auto& a : achados) {
            if (a.find("estoura") != std::string::npos) estouro = true;
        }
        CONFERE(estouro);
    }

    // -----------------------------------------------------------------------
    // FAT32, listagem: cada entrada de diretorio calculava o tamanho alocado
    // percorrendo a cadeia INTEIRA dela na FAT. Um diretorio de N clusters cujas
    // 16N entradas apontam para a propria cadeia de N clusters custava 16N x N
    // passos: com N = 6000, cerca de 6 x 10^8 consultas, e `listar` travava.
    // -----------------------------------------------------------------------
    PROVA("FAT32: diretorio com entradas cruzadas na mesma cadeia lista em tempo linear") {
        disco::ParametrosDaImagemFat32 p;
        p.tamanhoEmBytes = 40ull * 1024 * 1024;
        disco::RelatoDaImagemFat32 r;
        auto img = disco::gerarImagemFat32(p, &r);
        const std::size_t vol = static_cast<std::size_t>(r.primeiroSetorDaParticao) * kBps;
        const std::size_t fat1 = vol + static_cast<std::size_t>(r.setoresReservados) * kBps;
        const std::size_t dados =
            vol + static_cast<std::size_t>(r.primeiroSetorDeDadosRelativo) * kBps;
        const std::size_t bpc = r.setoresPorCluster * kBps;
        auto cluster = [&](disco::Cluster c) { return dados + static_cast<std::size_t>(c - 2) * bpc; };

        disco::Cluster maior = r.clusterDaRaiz;
        for (const auto& a : r.arquivos) {
            for (auto c : a.clusters) maior = std::max(maior, c);
        }
        const disco::Cluster a = maior + 100;
        constexpr std::uint32_t kN = 6000;
        for (std::uint32_t i = 0; i < kN; ++i) {
            const auto c = static_cast<std::uint32_t>(a + i);
            disco::escreveLe<std::uint32_t>(img, fat1 + c * 4ull,
                                            i + 1 < kN ? c + 1 : 0x0FFFFFFFu);
            for (std::size_t e = 0; e < bpc; e += 32) {
                const std::size_t off = cluster(c) + e;
                std::memcpy(img.data() + off, "X          ", 11);
                img[off + 11] = std::byte{0x20};
                const auto alvo = static_cast<std::uint32_t>(a + (i * 7 + e) % kN);
                disco::escreveLe<std::uint16_t>(img, off + 20,
                                                static_cast<std::uint16_t>(alvo >> 16));
                disco::escreveLe<std::uint16_t>(img, off + 26,
                                                static_cast<std::uint16_t>(alvo & 0xFFFF));
                disco::escreveLe<std::uint32_t>(img, off + 28, 512);
            }
        }
        // Uma entrada livre da raiz vira o diretorio "BOMBA", no cluster a.
        const std::size_t raiz = cluster(r.clusterDaRaiz);
        std::size_t livre = raiz;
        while (livre < raiz + bpc && img[livre] != std::byte{0}) livre += 32;
        CONFERE(livre < raiz + bpc);
        std::memcpy(img.data() + livre, "BOMBA      ", 11);
        img[livre + 11] = std::byte{0x10};
        disco::escreveLe<std::uint16_t>(img, livre + 20, static_cast<std::uint16_t>(a >> 16));
        disco::escreveLe<std::uint16_t>(img, livre + 26, static_cast<std::uint16_t>(a & 0xFFFF));

        auto d = disco::dispositivoDeMemoria(std::move(img), "bomba", 512, false);
        auto v = disco::recortarVolume(d, r.primeiroSetorDaParticao, r.setoresDaParticao, "v");
        auto fs = disco::montar(v);
        CONFERE(fs != nullptr);
        if (fs) {
            const auto t0 = std::chrono::steady_clock::now();
            const auto lista = fs->listar("\\BOMBA", false);
            const double s =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::printf("  listar \\BOMBA: %zu entradas em %.2f s\n", lista.size(), s);
            CONFERE_IGUAL(lista.size(), std::size_t{kN} * (bpc / 32));
            // O tamanho alocado continua certo: o sufixo da cadeia a partir dele.
            if (!lista.empty()) {
                const auto inicio = lista.front().primeiroCluster;
                CONFERE_IGUAL(lista.front().tamanhoAlocadoEmBytes,
                              static_cast<std::uint64_t>(a + kN - inicio) * bpc);
            }
            // Antes da correcao: 203 s; depois: 0,05 s. O teto de 30 s separa os
            // dois com folga mesmo com a maquina carregada (ctest -j, builds de
            // outros agentes), sem virar teste intermitente.
            CONFERE(s < 30.0);
        }
    }

#if defined(_WIN32)
    // -----------------------------------------------------------------------
    // Camada 1, disco do sistema: a recusa da escrita comparava o TEXTO do
    // caminho com o que listarDiscosDoSistema devolve (\\.\PhysicalDriveN).
    // A grafia minuscula, a barra normal (//./) e o volume \\.\C: sao
    // aceitos pelo Windows e passavam. Pela documentacao da Microsoft, o
    // Windows so bloqueia escrita em setor de VOLUME MONTADO; o MBR e a GPT do
    // disco do sistema ficam fora de volume e seriam gravaveis.
    //
    // Este caso nao grava nada. Com a correcao, a recusa vem ANTES de abrir com
    // escrita; sem ela, num processo nao elevado, o Windows nega o acesso
    // (ErroDeDispositivo) - e e essa a diferenca que o caso observa.
    // -----------------------------------------------------------------------
    PROVA("disco do sistema: escrita recusada em qualquer grafia do caminho") {
        int sistema = -1;
        for (const auto& d : disco::listarDiscosDoSistema()) {
            if (d.ehDiscoDoSistema) {
                const auto pos = d.caminho.find("PhysicalDrive");
                sistema = std::atoi(d.caminho.c_str() + pos + 13);
            }
        }
        CONFERE(sistema >= 0);
        if (sistema >= 0) {
            const std::string n = std::to_string(sistema);
            wchar_t pasta[MAX_PATH]{};
            ::GetSystemDirectoryW(pasta, MAX_PATH);
            const std::string letra(1, static_cast<char>(pasta[0]));
            for (const std::string& caminho :
                 {"\\\\.\\PhysicalDrive" + n, "\\\\.\\physicaldrive" + n,
                  "//./PhysicalDrive" + n, "\\\\.\\" + letra + ":"}) {
                CONFERE_LANCA(disco::abrirDiscoFisico(caminho, true), disco::EscritaNegada);
            }
        }
    }
#endif

    return prova::resultado();
}
