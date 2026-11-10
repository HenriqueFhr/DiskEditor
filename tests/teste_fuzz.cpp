// ---------------------------------------------------------------------------
// tests/teste_fuzz.cpp  -  fuzzer de estruturas: "a imagem e maliciosa"
//
// O programa interpreta bytes que vem de fora: uma imagem baixada, um pendrive
// de procedencia desconhecida, um disco com setores corrompidos. Os testes
// unitarios provam que a estrutura CORRETA e lida corretamente; este teste
// prova a outra metade do contrato (regra 4 da arquitetura): diante de bytes
// ERRADOS o programa recusa com mensagem, e nunca
//
//   * cai (acesso fora do buffer, divisao por zero, abort),
//   * trava (laco sem fim, recursao sem limite),
//   * pede memoria absurda porque um campo forjado mandou,
//   * deixa escapar excecao que nao seja recusa (std::length_error,
//     std::out_of_range, std::bad_alloc...).
//
// Como funciona. Quatro imagens-base saem das fabricas do proprio projeto:
//
//   0. disco FAT32 com MBR (fabrica da FAT32);
//   1. volume NTFS sem particionamento (fabrica do NTFS, com $ATTRIBUTE_LIST);
//   2. disco MBR com cadeia estendida de EBR e o volume NTFS na particao 1;
//   3. disco GPT (MBR protetor, cabecalho, vetor e copia) com o NTFS dentro.
//
// Cada caso escolhe uma base e aplica de 1 a 12 mutacoes, CONCENTRADAS nas
// estruturas (setor de boot, FAT, diretorios, registros MFT, blocos INDX,
// MBR/EBR, cabecalho e vetor da GPT) - mutar bytes de conteudo de arquivo nao
// exercita parser algum. Na GPT, metade dos casos recalcula os CRC depois de
// mutar, senao o leitor recusaria tudo na porta e o resto nunca seria testado.
// Depois roda os leitores: tabela de particoes, montagem, informacao, faixas
// vitais, metadados, espaco livre, listagem recursiva com apagados, faixas e
// leitura de cada arquivo, localizar, dono de cluster e percorrer tudo.
//
// Reprodutibilidade. A semente e FIXA e impressa. Cada caso tem a propria
// semente derivada de (semente, numero do caso), de modo que um caso que falha
// e reproduzido sozinho, sem rodar os anteriores:
//
//     DISCO_FUZZ_CASO=1234 teste_fuzz
//
// Variaveis de ambiente:
//     DISCO_FUZZ_SEMENTE    semente (padrao 0x5EC0D15C)
//     DISCO_FUZZ_ITERACOES  quantidade de casos (padrao 3000)
//     DISCO_FUZZ_LONGO=1    modo longo: 60000 casos (sobrepoe o padrao)
//     DISCO_FUZZ_CASO=N     roda so o caso N, com relato de cada etapa
//     DISCO_FUZZ_LIMITE_MS  tempo maximo de um caso (padrao 10000 ms)
//
// Detectores. Um cao de guarda encerra o processo, nomeando o caso, se um caso
// passar do limite de tempo. O operador new deste executavel recusa qualquer
// alocacao acima de 256 MiB: nenhuma leitura legitima de uma imagem de 40 MiB
// precisa disso, e a alocacao gigante pedida por campo forjado vira falha
// nomeada em vez de travar a maquina. Uma excecao estrutural do Windows
// (violacao de acesso, divisao inteira por zero) e capturada pelo filtro de
// excecao nao tratada, que tambem nomeia o caso antes de sair.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <functional>
#include <new>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "disco/arquivos/fat32.hpp"
#include "disco/arquivos/ntfs.hpp"
#include "disco/arquivos/sistema_arquivos.hpp"
#include "disco/dispositivo/dispositivo.hpp"
#include "disco/nucleo/bytes.hpp"
#include "disco/particao/tabela_particoes.hpp"
#include "prova.hpp"

// ---------------------------------------------------------------------------
// Detector de alocacao gigante: substitui o operador new deste executavel.
// ---------------------------------------------------------------------------
namespace {
std::atomic<std::size_t> gLimiteDeAlocacao{static_cast<std::size_t>(-1)};
std::atomic<std::size_t> gMaiorAlocacaoRecusada{0};

void* alocar(std::size_t n) {
    if (n > gLimiteDeAlocacao.load(std::memory_order_relaxed)) {
        std::size_t anterior = gMaiorAlocacaoRecusada.load();
        while (n > anterior && !gMaiorAlocacaoRecusada.compare_exchange_weak(anterior, n)) {
        }
        throw std::bad_alloc();
    }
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
constexpr std::size_t kLimiteDeAlocacao = 256u * 1024u * 1024u;

// ---------------------------------------------------------------------------
// Identificacao do caso corrente, para os detectores que encerram o processo.
// ---------------------------------------------------------------------------
char gCasoCorrente[160] = "(nenhum caso em andamento)";
std::atomic<std::int64_t> gInicioDoCasoMs{-1};
std::atomic<bool> gEncerrar{false};

std::int64_t agoraMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void relatarQueda(const char* motivo) {
    std::fprintf(stderr, "\nFUZZ: %s durante %s\n", motivo, gCasoCorrente);
    std::fflush(stderr);
}

#if defined(_WIN32)
LONG WINAPI filtroDeExcecao(EXCEPTION_POINTERS* info) {
    char motivo[96];
    std::snprintf(motivo, sizeof motivo, "excecao estrutural 0x%08lX",
                  static_cast<unsigned long>(info->ExceptionRecord->ExceptionCode));
    relatarQueda(motivo);
    std::_Exit(4);
}
#endif

void tratarSinal(int sinal) {
    relatarQueda(sinal == SIGSEGV ? "SIGSEGV" : sinal == SIGFPE ? "SIGFPE" : "SIGABRT");
    std::_Exit(4);
}

void instalarDetectores() {
#if defined(_WIN32)
    ::SetUnhandledExceptionFilter(filtroDeExcecao);
#endif
    std::signal(SIGSEGV, tratarSinal);
    std::signal(SIGFPE, tratarSinal);
    std::signal(SIGABRT, tratarSinal);
}

// ---------------------------------------------------------------------------
// Dispositivo sobre um buffer compartilhado: as mutacoes sao feitas e
// desfeitas no proprio buffer, sem copiar 40 MiB a cada caso.
// ---------------------------------------------------------------------------
class DispositivoSobreBuffer final : public disco::Dispositivo {
public:
    DispositivoSobreBuffer(std::vector<std::byte>& bytes, std::string descricao)
        : bytes_(bytes) {
        info_.descricao = std::move(descricao);
        info_.bytesPorSetorLogico = kBps;
        info_.bytesPorSetorFisico = kBps;
        info_.totalDeSetores = bytes.size() / kBps;
        info_.somenteLeitura = true;
    }
    [[nodiscard]] const disco::InfoDispositivo& info() const override { return info_; }

    void lerSetores(Lba inicio, std::size_t quantidade, std::span<std::byte> destino,
                    disco::Prioridade) override {
        exigeSetoresValidos(inicio, quantidade);
        exigeBufferDeSetores(destino.size(), quantidade);
        std::memcpy(destino.data(), bytes_.data() + static_cast<std::size_t>(inicio) * kBps,
                    quantidade * kBps);
    }
    void escreverSetores(Lba, std::size_t, std::span<const std::byte>,
                         disco::Prioridade) override {
        exigePermissaoDeEscrita();
    }

private:
    std::vector<std::byte>& bytes_;
    disco::InfoDispositivo info_;
};

// ---------------------------------------------------------------------------
// Imagens-base
// ---------------------------------------------------------------------------
struct Zona {
    std::size_t inicio{0};
    std::size_t tamanho{0};
};

struct Base {
    std::string nome;
    std::vector<std::byte> bytes;
    std::vector<Zona> zonas;          ///< onde as mutacoes se concentram
    bool temGpt{false};
    bool ehVolumeNu{false};           ///< sem particionamento: monta direto
};

void escreverU8(std::vector<std::byte>& b, std::size_t off, std::uint8_t v) {
    b[off] = static_cast<std::byte>(v);
}

/// Entrada de particao de MBR/EBR.
void entradaMbr(std::vector<std::byte>& b, std::size_t setor, int indice, std::uint8_t tipo,
                std::uint32_t inicio, std::uint32_t quantidade) {
    const std::size_t off = setor * kBps + 0x1BE + static_cast<std::size_t>(indice) * 16;
    escreverU8(b, off + 4, tipo);
    disco::escreveLe<std::uint32_t>(b, off + 8, inicio);
    disco::escreveLe<std::uint32_t>(b, off + 12, quantidade);
}

void assinatura55AA(std::vector<std::byte>& b, std::size_t setor) {
    disco::escreveLe<std::uint16_t>(b, setor * kBps + 510, 0xAA55);
}

/// Zonas quentes de um volume NTFS que comeca no byte `base` da imagem.
void zonasDoNtfs(const disco::ntfs::VolumeDeTeste& v, std::size_t base,
                 const std::vector<std::byte>& imagem, std::vector<Zona>& zonas) {
    zonas.push_back({base, 512});   // setor de boot
    zonas.push_back({base + static_cast<std::size_t>(v.lcnDoMft) * v.bytesPorCluster,
                     static_cast<std::size_t>(v.registrosNaMft) * v.bytesPorRegistroMft});
    // Os blocos INDX nao tem posicao fixa: sao achados pela assinatura.
    for (std::size_t off = 0; off + 4 <= v.imagem.size(); off += v.bytesPorCluster) {
        if (std::memcmp(v.imagem.data() + off, "INDX", 4) == 0) {
            zonas.push_back({base + off, 4096});
        }
    }
    (void)imagem;
}

Base baseFat32() {
    disco::ParametrosDaImagemFat32 p;
    p.tamanhoEmBytes = 40ull * 1024 * 1024;
    disco::RelatoDaImagemFat32 r;
    Base b;
    b.nome = "FAT32+MBR";
    b.bytes = disco::gerarImagemFat32(p, &r);

    const std::size_t inicio = static_cast<std::size_t>(r.primeiroSetorDaParticao) * kBps;
    b.zonas.push_back({0, 512});                          // MBR
    b.zonas.push_back({inicio, 512});                     // setor de boot
    b.zonas.push_back({inicio + r.setorDoFsInfo * kBps, 512});
    // As entradas da FAT que os arquivos da fabrica usam.
    Lba maior = r.clusterDaRaiz;
    for (const auto& a : r.arquivos) {
        for (auto c : a.clusters) maior = std::max<Lba>(maior, c);
    }
    const std::size_t fat1 = inicio + static_cast<std::size_t>(r.setoresReservados) * kBps;
    b.zonas.push_back({fat1, static_cast<std::size_t>(maior + 16) * 4});
    // Os clusters de diretorio (raiz e subdiretorios).
    const std::size_t dados =
        inicio + static_cast<std::size_t>(r.primeiroSetorDeDadosRelativo) * kBps;
    const std::size_t bpc = r.setoresPorCluster * kBps;
    auto zonaDoCluster = [&](disco::Cluster c) {
        b.zonas.push_back({dados + static_cast<std::size_t>(c - 2) * bpc, bpc});
    };
    zonaDoCluster(r.clusterDaRaiz);
    for (const auto& a : r.arquivos) {
        if (!a.ehDiretorio) continue;
        for (auto c : a.clusters) zonaDoCluster(c);
    }
    return b;
}

Base baseNtfs(const disco::ntfs::VolumeDeTeste& v) {
    Base b;
    b.nome = "NTFS";
    b.bytes = v.imagem;
    b.ehVolumeNu = true;
    zonasDoNtfs(v, 0, b.bytes, b.zonas);
    return b;
}

Base baseMbr(const disco::ntfs::VolumeDeTeste& v) {
    const std::size_t setoresNtfs = v.imagem.size() / kBps;
    const std::size_t estendida = 2048 + setoresNtfs;
    const std::size_t total = estendida + 4096;
    Base b;
    b.nome = "MBR+EBR+NTFS";
    b.bytes.assign(total * kBps, std::byte{0});
    std::copy(v.imagem.begin(), v.imagem.end(),
              b.bytes.begin() + static_cast<std::ptrdiff_t>(2048 * kBps));

    entradaMbr(b.bytes, 0, 0, 0x07, 2048, static_cast<std::uint32_t>(setoresNtfs));
    entradaMbr(b.bytes, 0, 1, 0x05, static_cast<std::uint32_t>(estendida), 4096);
    escreverU8(b.bytes, 0x1BE, 0x80);
    assinatura55AA(b.bytes, 0);
    // EBR 1: logica de 1000 setores; proximo elo 1100 setores adiante.
    entradaMbr(b.bytes, estendida, 0, 0x0C, 63, 1000);
    entradaMbr(b.bytes, estendida, 1, 0x05, 1100, 1100);
    assinatura55AA(b.bytes, estendida);
    // EBR 2: logica de 500 setores, fim da cadeia.
    entradaMbr(b.bytes, estendida + 1100, 0, 0x83, 63, 500);
    assinatura55AA(b.bytes, estendida + 1100);

    b.zonas.push_back({0, 512});
    b.zonas.push_back({estendida * kBps, 512});
    b.zonas.push_back({(estendida + 1100) * kBps, 512});
    zonasDoNtfs(v, 2048 * kBps, b.bytes, b.zonas);
    return b;
}

/// Recalcula os dois CRC de um cabecalho GPT no setor `lba`, conforme o que o
/// proprio cabecalho declara (dentro de limites sensatos).
void corrigirCrcsDaGpt(std::vector<std::byte>& img, std::size_t lba,
                       const std::function<void(std::size_t, std::byte)>& gravar) {
    const std::size_t h = lba * kBps;
    if (h + kBps > img.size()) return;
    const std::span<const std::byte> cab{img.data() + h, kBps};
    const auto entradas = disco::leLe<std::uint64_t>(cab, 72);
    const auto quantas = disco::leLe<std::uint32_t>(cab, 80);
    const auto porEntrada = disco::leLe<std::uint32_t>(cab, 84);
    const std::uint64_t bytes = static_cast<std::uint64_t>(quantas) * porEntrada;
    if (bytes != 0 && bytes <= 64 * 1024 && entradas < img.size() / kBps &&
        entradas * kBps + bytes <= img.size()) {
        const std::span<const std::byte> vetor{
            img.data() + static_cast<std::size_t>(entradas) * kBps,
            static_cast<std::size_t>(bytes)};
        const std::uint32_t crc = disco::crc32(vetor);
        for (std::size_t i = 0; i < 4; ++i) {
            gravar(h + 88 + i, static_cast<std::byte>((crc >> (8 * i)) & 0xFF));
        }
    }
    std::uint32_t tamanho = disco::leLe<std::uint32_t>(cab, 12);
    if (tamanho < 92 || tamanho > kBps) tamanho = 92;
    std::vector<std::byte> copia(img.begin() + static_cast<std::ptrdiff_t>(h),
                                 img.begin() + static_cast<std::ptrdiff_t>(h + tamanho));
    disco::escreveLe<std::uint32_t>(copia, 16, 0);
    const std::uint32_t crc = disco::crc32(copia);
    for (std::size_t i = 0; i < 4; ++i) {
        gravar(h + 16 + i, static_cast<std::byte>((crc >> (8 * i)) & 0xFF));
    }
}

Base baseGpt(const disco::ntfs::VolumeDeTeste& v) {
    const std::size_t setoresNtfs = v.imagem.size() / kBps;
    const std::size_t total = 2048 + setoresNtfs + 64;
    Base b;
    b.nome = "GPT+NTFS";
    b.temGpt = true;
    b.bytes.assign(total * kBps, std::byte{0});
    std::copy(v.imagem.begin(), v.imagem.end(),
              b.bytes.begin() + static_cast<std::ptrdiff_t>(2048 * kBps));

    entradaMbr(b.bytes, 0, 0, 0xEE, 1, static_cast<std::uint32_t>(total - 1));
    assinatura55AA(b.bytes, 0);

    const std::size_t copiaDasEntradas = total - 33;
    auto montarCabecalho = [&](std::size_t lba, std::size_t alternativo,
                               std::size_t entradas) {
        const std::size_t h = lba * kBps;
        std::memcpy(b.bytes.data() + h, "EFI PART", 8);
        disco::escreveLe<std::uint32_t>(b.bytes, h + 8, 0x00010000);
        disco::escreveLe<std::uint32_t>(b.bytes, h + 12, 92);
        disco::escreveLe<std::uint64_t>(b.bytes, h + 24, lba);
        disco::escreveLe<std::uint64_t>(b.bytes, h + 32, alternativo);
        disco::escreveLe<std::uint64_t>(b.bytes, h + 40, 34);
        disco::escreveLe<std::uint64_t>(b.bytes, h + 48, copiaDasEntradas - 1);
        for (std::size_t i = 0; i < 16; ++i) escreverU8(b.bytes, h + 56 + i, 0x11);
        disco::escreveLe<std::uint64_t>(b.bytes, h + 72, entradas);
        disco::escreveLe<std::uint32_t>(b.bytes, h + 80, 128);
        disco::escreveLe<std::uint32_t>(b.bytes, h + 84, 128);
    };
    auto montarEntradas = [&](std::size_t lba) {
        const std::size_t e = lba * kBps;
        for (std::size_t i = 0; i < 16; ++i) {
            escreverU8(b.bytes, e + i, static_cast<std::uint8_t>(0xA0 + i));   // tipo
            escreverU8(b.bytes, e + 16 + i, static_cast<std::uint8_t>(0x30 + i));
        }
        disco::escreveLe<std::uint64_t>(b.bytes, e + 32, 2048);
        disco::escreveLe<std::uint64_t>(b.bytes, e + 40, 2048 + setoresNtfs - 1);
        disco::escreveLe<std::uint16_t>(b.bytes, e + 56, 'N');
    };
    montarEntradas(2);
    montarEntradas(copiaDasEntradas);
    montarCabecalho(1, total - 1, 2);
    montarCabecalho(total - 1, 1, copiaDasEntradas);
    auto direto = [&](std::size_t off, std::byte v2) { b.bytes[off] = v2; };
    corrigirCrcsDaGpt(b.bytes, 1, direto);
    corrigirCrcsDaGpt(b.bytes, total - 1, direto);

    b.zonas.push_back({0, 34 * kBps});
    b.zonas.push_back({copiaDasEntradas * kBps, 33 * kBps});
    zonasDoNtfs(v, 2048 * kBps, b.bytes, b.zonas);
    return b;
}

// ---------------------------------------------------------------------------
// Mutacao com registro de desfazer
// ---------------------------------------------------------------------------
class Mutador {
public:
    Mutador(Base& base, std::mt19937_64& rng) : base_(base), rng_(rng) {}
    ~Mutador() {
        for (auto it = desfazer_.rbegin(); it != desfazer_.rend(); ++it) {
            base_.bytes[it->first] = it->second;
        }
    }
    Mutador(const Mutador&) = delete;
    Mutador& operator=(const Mutador&) = delete;

    void gravar(std::size_t off, std::byte v) {
        if (off >= base_.bytes.size()) return;
        desfazer_.emplace_back(off, base_.bytes[off]);
        base_.bytes[off] = v;
    }

    std::size_t sortear(std::size_t n) {
        return n == 0 ? 0 : static_cast<std::size_t>(rng_() % n);
    }

    void mutarUmaVez() {
        // 85% numa zona quente; o resto em qualquer ponto dos primeiros 8 MiB.
        std::size_t off = 0;
        if (!base_.zonas.empty() && sortear(100) < 85) {
            const Zona& z = base_.zonas[sortear(base_.zonas.size())];
            off = z.inicio + sortear(z.tamanho);
        } else {
            off = sortear(std::min<std::size_t>(base_.bytes.size(), 8u * 1024 * 1024));
        }
        static constexpr std::uint64_t kInteressantes[] = {
            0, 1, 2, 7, 8, 0x7F, 0x80, 0xFF, 0x100, 0x7FFF, 0x8000, 0xFFFF,
            0x10000, 0x7FFFFFFF, 0x80000000ull, 0xFFFFFFFFull, 0xFFFFFFFFFFFFFFFFull,
            0x8000000000000000ull, 0x0FFFFFF7, 0x0FFFFFF8};
        switch (sortear(6)) {
            case 0:   // byte aleatorio
                gravar(off, static_cast<std::byte>(rng_() & 0xFF));
                break;
            case 1: {  // um bit trocado
                const auto bit = static_cast<unsigned>(sortear(8));
                if (off < base_.bytes.size()) {
                    gravar(off, base_.bytes[off] ^ static_cast<std::byte>(1u << bit));
                }
                break;
            }
            case 2:
            case 3: {  // inteiro "interessante" de 1, 2, 4 ou 8 bytes
                const std::size_t larguras[] = {1, 2, 4, 8};
                const std::size_t largura = larguras[sortear(4)];
                const std::uint64_t v =
                    kInteressantes[sortear(std::size(kInteressantes))];
                for (std::size_t i = 0; i < largura; ++i) {
                    gravar(off + i, static_cast<std::byte>((v >> (8 * i)) & 0xFF));
                }
                break;
            }
            case 4: {  // soma pequena num campo de 16 ou 32 bits
                if (off + 4 > base_.bytes.size()) break;
                const std::span<const std::byte> s{base_.bytes.data(), base_.bytes.size()};
                const auto atual = disco::leLe<std::uint32_t>(s, off);
                const auto delta = static_cast<std::uint32_t>(sortear(33)) - 16u;
                const std::uint32_t v = atual + delta;
                for (std::size_t i = 0; i < 4; ++i) {
                    gravar(off + i, static_cast<std::byte>((v >> (8 * i)) & 0xFF));
                }
                break;
            }
            default: {  // rajada de bytes aleatorios
                const std::size_t n = 1 + sortear(16);
                for (std::size_t i = 0; i < n; ++i) {
                    gravar(off + i, static_cast<std::byte>(rng_() & 0xFF));
                }
                break;
            }
        }
    }

private:
    Base& base_;
    std::mt19937_64& rng_;
    std::vector<std::pair<std::size_t, std::byte>> desfazer_;
};

// ---------------------------------------------------------------------------
// Execucao dos leitores
// ---------------------------------------------------------------------------
struct Estatistica {
    std::uint64_t casos{0};
    std::uint64_t etapas{0};
    std::uint64_t recusas{0};
    std::uint64_t montagens{0};
    std::uint64_t arquivosLidos{0};
    std::uint64_t particoes{0};
    std::vector<std::string> falhas;
};

struct Contexto {
    Estatistica& est;
    bool verboso{false};
    std::string caso;
};

/// Roda uma etapa. Recusa (ErroDeEstrutura, ErroDeDispositivo, EscritaNegada)
/// e o comportamento esperado diante de bytes errados; qualquer outra excecao
/// e falha do teste.
template <typename F>
void etapa(Contexto& c, const char* nome, F&& corpo) {
    ++c.est.etapas;
    try {
        corpo();
        if (c.verboso) std::printf("  %-28s ok\n", nome);
    } catch (const disco::ErroDeEstrutura& e) {
        ++c.est.recusas;
        if (c.verboso) std::printf("  %-28s recusa (estrutura): %s\n", nome, e.what());
    } catch (const disco::ErroDeDispositivo& e) {
        ++c.est.recusas;
        if (c.verboso) std::printf("  %-28s recusa (dispositivo): %s\n", nome, e.what());
    } catch (const disco::EscritaNegada& e) {
        ++c.est.recusas;
        if (c.verboso) std::printf("  %-28s recusa (escrita): %s\n", nome, e.what());
    } catch (const std::bad_alloc&) {
        char msg[96];
        std::snprintf(msg, sizeof msg, "alocacao gigante recusada (%zu bytes)",
                      gMaiorAlocacaoRecusada.exchange(0));
        c.est.falhas.push_back(c.caso + " / " + nome + ": " + msg);
        if (c.verboso) std::printf("  %-28s FALHA: %s\n", nome, msg);
    } catch (const std::exception& e) {
        c.est.falhas.push_back(c.caso + " / " + nome + ": excecao que nao e recusa: " +
                               e.what());
        if (c.verboso) std::printf("  %-28s FALHA: %s\n", nome, e.what());
    }
}

void exercitarVolume(Contexto& c, const disco::DispositivoPtr& volume, bool pesado) {
    disco::SistemaDeArquivosPtr fs;
    etapa(c, "montar", [&] { fs = disco::montar(volume); });
    if (!fs) return;
    ++c.est.montagens;

    etapa(c, "info", [&] {
        const auto& i = fs->info();
        (void)i.totalDeClusters;
    });
    etapa(c, "faixasVitais", [&] { (void)fs->faixasVitais(); });
    etapa(c, "metadados", [&] { (void)fs->metadados(); });
    etapa(c, "espacoLivre", [&] { (void)fs->espacoLivre(); });

    // Listagem recursiva, com apagados, limitada em quantidade e profundidade.
    std::vector<disco::EntradaDeDiretorio> arquivos;
    std::vector<std::pair<std::string, int>> pendentes{{"\\", 0}};
    std::set<std::string> vistos;
    while (!pendentes.empty() && arquivos.size() < 400) {
        const auto [caminho, nivel] = pendentes.back();
        pendentes.pop_back();
        if (!vistos.insert(caminho).second) continue;
        std::vector<disco::EntradaDeDiretorio> lista;
        etapa(c, "listar", [&] { lista = fs->listar(caminho, true); });
        for (auto& e : lista) {
            if (e.ehDiretorio && nivel < 8) pendentes.emplace_back(e.caminho, nivel + 1);
            arquivos.push_back(std::move(e));
        }
    }

    for (const auto& e : arquivos) {
        etapa(c, "faixasDe", [&] { (void)fs->faixasDe(e); });
        etapa(c, "ler", [&] {
            (void)fs->ler(e, 0, 1024 * 1024);
            ++c.est.arquivosLidos;
        });
        etapa(c, "ler (meio)", [&] { (void)fs->ler(e, e.tamanhoEmBytes / 2, 4096); });
        etapa(c, "localizar", [&] { (void)fs->localizar(e.caminho); });
    }

    etapa(c, "clusterLivre", [&] {
        (void)fs->clusterLivre(0);
        (void)fs->clusterLivre(2);
        (void)fs->clusterLivre(~disco::Cluster{0});
    });
    etapa(c, "lbaDoCluster", [&] { (void)fs->lbaDoCluster(2); });

    if (pesado) {
        etapa(c, "percorrerTudo", [&] {
            std::size_t n = 0;
            fs->percorrerTudo([&](const disco::EntradaDeDiretorio&) { return ++n < 5000; });
        });
        etapa(c, "donoDoCluster", [&] {
            const auto total = fs->info().totalDeClusters;
            (void)fs->donoDoCluster(total > 40 ? 40 : 2);
        });
    }
}

void exercitarDisco(Contexto& c, Base& base, bool pesado) {
    auto disco = std::make_shared<DispositivoSobreBuffer>(base.bytes, base.nome);

    disco::TabelaDeParticoes tabela;
    etapa(c, "lerTabelaDeParticoes", [&] { tabela = disco::lerTabelaDeParticoes(*disco); });
    etapa(c, "faixasDoParticionamento", [&] {
        (void)disco::faixasDoParticionamento(tabela, disco->totalDeSetores());
    });

    if (base.ehVolumeNu) {
        exercitarVolume(c, disco, pesado);
        return;
    }
    std::size_t n = 0;
    for (const auto& p : tabela.particoes) {
        if (p.estendida || p.quantidadeDeSetores == 0) continue;
        if (++n > 6) break;
        ++c.est.particoes;
        disco::DispositivoPtr volume;
        etapa(c, "recortarVolume", [&] {
            volume = disco::recortarVolume(disco, p.primeiroSetor, p.quantidadeDeSetores,
                                           "particao", false);
        });
        if (volume) exercitarVolume(c, volume, pesado);
    }
}

std::uint64_t misturar(std::uint64_t x) {   // splitmix64
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

std::uint64_t variavel(const char* nome, std::uint64_t padrao) {
    const char* v = std::getenv(nome);
    if (v == nullptr || *v == '\0') return padrao;
    return std::strtoull(v, nullptr, 0);
}

void rodarCaso(std::vector<Base>& bases, std::uint64_t semente, std::uint64_t numero,
               Estatistica& est, bool verboso) {
    std::mt19937_64 rng(misturar(semente ^ misturar(numero)));
    // Pesos: FAT32 35%, NTFS 35%, MBR 15%, GPT 15%.
    const auto sorteio = static_cast<unsigned>(rng() % 100);
    const std::size_t indice = sorteio < 35 ? 0 : sorteio < 70 ? 1 : sorteio < 85 ? 2 : 3;
    Base& base = bases[indice];

    std::snprintf(gCasoCorrente, sizeof gCasoCorrente,
                  "caso %llu (semente 0x%llX, base %s) - reproduza com DISCO_FUZZ_CASO=%llu",
                  static_cast<unsigned long long>(numero),
                  static_cast<unsigned long long>(semente), base.nome.c_str(),
                  static_cast<unsigned long long>(numero));
    Contexto c{est, verboso, gCasoCorrente};

    Mutador m(base, rng);
    const std::size_t mutacoes = 1 + static_cast<std::size_t>(rng() % 12);
    for (std::size_t i = 0; i < mutacoes; ++i) m.mutarUmaVez();
    if (base.temGpt && rng() % 2 == 0) {
        auto gravar = [&](std::size_t off, std::byte v) { m.gravar(off, v); };
        corrigirCrcsDaGpt(base.bytes, 1, gravar);
        corrigirCrcsDaGpt(base.bytes, base.bytes.size() / kBps - 1, gravar);
    }
    if (verboso) std::printf("%s: %zu mutacoes\n", gCasoCorrente, mutacoes);

    const bool pesado = numero % 8 == 0;
    gInicioDoCasoMs.store(agoraMs());
    exercitarDisco(c, base, pesado);
    gInicioDoCasoMs.store(-1);
    ++est.casos;
}   // o Mutador desfaz as mutacoes aqui

}  // namespace

int main() {
    instalarDetectores();

    const std::uint64_t semente = variavel("DISCO_FUZZ_SEMENTE", 0x5EC0D15Cull);
    std::uint64_t iteracoes = variavel("DISCO_FUZZ_ITERACOES", 3000);
    if (variavel("DISCO_FUZZ_LONGO", 0) != 0) iteracoes = 60000;
    const std::int64_t limiteMs =
        static_cast<std::int64_t>(variavel("DISCO_FUZZ_LIMITE_MS", 10000));
    const char* casoUnico = std::getenv("DISCO_FUZZ_CASO");

    // As bases saem das fabricas ANTES de ligar o limite de alocacao.
    disco::ntfs::OpcoesDaFabrica opcoes;
    opcoes.extensaoDeAtributos = true;
    const auto ntfs = disco::ntfs::fabricarVolumeNtfsDeTeste(opcoes);
    std::vector<Base> bases;
    bases.push_back(baseFat32());
    bases.push_back(baseNtfs(ntfs));
    bases.push_back(baseMbr(ntfs));
    bases.push_back(baseGpt(ntfs));
    std::vector<std::vector<std::byte>> originais;
    for (const auto& b : bases) originais.push_back(b.bytes);

    gLimiteDeAlocacao.store(kLimiteDeAlocacao);

    // Cao de guarda: um caso que passa do limite e laco sem fim (ou quase).
    std::thread guarda([limiteMs] {
        while (!gEncerrar.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            const auto inicio = gInicioDoCasoMs.load();
            if (inicio >= 0 && agoraMs() - inicio > limiteMs) {
                char motivo[96];
                std::snprintf(motivo, sizeof motivo, "TEMPO ESGOTADO (%lld ms)",
                              static_cast<long long>(limiteMs));
                relatarQueda(motivo);
                std::_Exit(5);
            }
        }
    });

    Estatistica est;
    const auto t0 = std::chrono::steady_clock::now();

    PROVA("as imagens-base sem mutacao montam e listam sem falha alguma") {
        Estatistica limpa;
        for (auto& b : bases) {
            Contexto c{limpa, false, "imagem-base " + b.nome};
            exercitarDisco(c, b, true);
        }
        CONFERE(limpa.falhas.empty());
        // Cada base tem de chegar ao sistema de arquivos; senao o fuzzer estaria
        // mutando uma imagem que ja nem montava, e nao provaria nada.
        CONFERE(limpa.montagens >= 4);
        CONFERE(limpa.arquivosLidos > 20);
        for (const auto& f : limpa.falhas) std::fprintf(stderr, "  %s\n", f.c_str());
    }

    if (casoUnico != nullptr && *casoUnico != '\0') {
        const std::uint64_t n = std::strtoull(casoUnico, nullptr, 0);
        rodarCaso(bases, semente, n, est, true);
    } else {
        PROVA("bytes mutados nas estruturas: so recusa, nunca queda, trava ou excecao "
              "estranha") {
            for (std::uint64_t i = 0; i < iteracoes; ++i) {
                rodarCaso(bases, semente, i, est, false);
            }
            for (std::size_t i = 0; i < est.falhas.size() && i < 25; ++i) {
                std::fprintf(stderr, "  %s\n", est.falhas[i].c_str());
            }
            CONFERE_IGUAL(est.falhas.size(), std::size_t{0});
        }
    }

    PROVA("as mutacoes foram todas desfeitas: as bases voltaram ao original") {
        for (std::size_t i = 0; i < bases.size(); ++i) {
            CONFERE(bases[i].bytes == originais[i]);
        }
    }

    gEncerrar.store(true);
    guarda.join();

    const double segundos =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf(
        "fuzz: %llu casos, semente 0x%llX, %.1f s; %llu etapas, %llu recusas, "
        "%llu montagens, %llu particoes, %llu leituras de arquivo, %zu falhas\n",
        static_cast<unsigned long long>(est.casos),
        static_cast<unsigned long long>(semente), segundos,
        static_cast<unsigned long long>(est.etapas),
        static_cast<unsigned long long>(est.recusas),
        static_cast<unsigned long long>(est.montagens),
        static_cast<unsigned long long>(est.particoes),
        static_cast<unsigned long long>(est.arquivosLidos), est.falhas.size());
    return prova::resultado();
}
