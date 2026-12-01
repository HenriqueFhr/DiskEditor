// ---------------------------------------------------------------------------
// src/particao/tabela_particoes.cpp  -  camada 2: o resultado unificado
//
// Reune o que mbr.cpp e gpt.cpp decodificam num unico resultado, decide o
// formato do disco e calcula duas coisas que valem academicamente:
//
//  * as LACUNAS - setores que nao pertencem a nenhuma particao. Sao a
//    FRAGMENTACAO EXTERNA do meio: o disco tem espaco livre, mas espalhado em
//    pedacos nao contiguos. E o mesmo fenomeno que a unidade de gerencia de
//    memoria estuda nas areas livres da memoria principal, aqui medido em
//    setores e visivel a olho nu;
//
//  * o PALPITE de sistema de arquivos, lido do setor de boot do volume. Nunca
//    do byte de tipo do MBR nem do GUID da GPT: a regra 6 do contrato diz que
//    ambos sao declaratorios e sabidamente mentem. O byte 0x07 significa "NTFS
//    ou exFAT ou HPFS", o que nao e identificacao; "NTFS    " no deslocamento 3
//    do setor de boot e.
// ---------------------------------------------------------------------------
#include "disco/particao/tabela_particoes.hpp"
#include "disco/nucleo/diario.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace disco {

namespace detalhe {
void preencherLacunas(TabelaDeParticoes& tabela, std::uint64_t totalDeSetores);
void preencherPalpites(Dispositivo& dispositivo, TabelaDeParticoes& tabela);
}  // namespace detalhe

namespace {

constexpr std::uint8_t kTipoProtetorGpt = 0xEE;

/// O swap do Linux guarda a assinatura no FIM da primeira pagina de 4 KiB,
/// porque o inicio da pagina e o cabecalho binario (versao, tamanho, UUID).
constexpr std::size_t kTamanhoDaPaginaDeSwap = 4096;
constexpr std::size_t kTamanhoDaAssinaturaDeSwap = 10;

/// O superbloco do ext2/3/4 fica no deslocamento 1024 do volume (os primeiros
/// 1024 bytes sao reservados ao codigo de boot), e a sua magica esta no
/// deslocamento 56 dele.
constexpr std::size_t kOffsetDoSuperblocoExt = 1024;
constexpr std::size_t kOffsetDaMagicaExt = kOffsetDoSuperblocoExt + 56;
constexpr std::uint16_t kMagicaExt = 0xEF53;

/// Fronteiras de contagem de clusters da especificacao da FAT. Sao elas, e nao
/// a string BS_FilSysType, que determinam se a FAT e de 12, 16 ou 28 bits -
/// ponto que os slides levantam ao dizer que aquele campo e informativo.
constexpr std::uint64_t kMaximoDeClustersFat12 = 4085;
constexpr std::uint64_t kMaximoDeClustersFat16 = 65525;

bool comparaTexto(std::span<const std::byte> buf, std::size_t offset, const char* esperado) {
    const std::size_t n = std::strlen(esperado);
    if (buf.size() < offset + n) return false;
    for (std::size_t i = 0; i < n; ++i) {
        if (std::to_integer<char>(buf[offset + i]) != esperado[i]) return false;
    }
    return true;
}

bool potenciaDeDois(std::uint64_t v) { return v != 0 && (v & (v - 1)) == 0; }

bool tudoZero(std::span<const std::byte> buf) {
    for (const auto b : buf) {
        if (b != std::byte{0}) return false;
    }
    return true;
}

/// Decide a familia da FAT pelo BPB. Devolve Desconhecido se o BPB nao for
/// plausivel - e o que acontece num setor que simplesmente nao e FAT.
PalpiteDeSistemaDeArquivos analisaBpbDaFat(std::span<const std::byte> buf) {
    if (buf.size() < 512) return PalpiteDeSistemaDeArquivos::Desconhecido;

    const auto bytesPorSetor = leLe<std::uint16_t>(buf, 11);
    const auto setoresPorCluster = leLe<std::uint8_t>(buf, 13);
    const auto setoresReservados = leLe<std::uint16_t>(buf, 14);
    const auto quantidadeDeFats = leLe<std::uint8_t>(buf, 16);
    const auto entradasDaRaiz = leLe<std::uint16_t>(buf, 17);
    const auto totalDeSetores16 = leLe<std::uint16_t>(buf, 19);
    const auto tamanhoDaFat16 = leLe<std::uint16_t>(buf, 22);
    const auto totalDeSetores32 = leLe<std::uint32_t>(buf, 32);
    const auto tamanhoDaFat32 = leLe<std::uint32_t>(buf, 36);

    const bool plausivel = (bytesPorSetor == 512 || bytesPorSetor == 1024 ||
                            bytesPorSetor == 2048 || bytesPorSetor == 4096) &&
                           potenciaDeDois(setoresPorCluster) &&
                           quantidadeDeFats >= 1 && quantidadeDeFats <= 2 &&
                           setoresReservados != 0;
    if (!plausivel) return PalpiteDeSistemaDeArquivos::Desconhecido;

    // A FAT32 e a unica que zera BPB_FATSz16 e usa BPB_FATSz32.
    if (tamanhoDaFat16 == 0 && tamanhoDaFat32 != 0) {
        return PalpiteDeSistemaDeArquivos::Fat32;
    }
    if (tamanhoDaFat16 == 0) return PalpiteDeSistemaDeArquivos::Desconhecido;

    // FAT12 x FAT16: so a CONTAGEM DE CLUSTERS decide, conforme a
    // especificacao - e e exatamente a conta de capacidade do slide 16.
    const std::uint64_t setoresDaRaiz =
        (static_cast<std::uint64_t>(entradasDaRaiz) * 32 + bytesPorSetor - 1) / bytesPorSetor;
    const std::uint64_t totalDeSetores =
        totalDeSetores16 != 0 ? totalDeSetores16 : totalDeSetores32;
    const std::uint64_t setoresDeMetadados =
        static_cast<std::uint64_t>(setoresReservados) +
        static_cast<std::uint64_t>(quantidadeDeFats) * tamanhoDaFat16 + setoresDaRaiz;
    if (totalDeSetores <= setoresDeMetadados) {
        return PalpiteDeSistemaDeArquivos::Desconhecido;
    }
    const std::uint64_t clusters =
        (totalDeSetores - setoresDeMetadados) / setoresPorCluster;
    if (clusters < kMaximoDeClustersFat12) return PalpiteDeSistemaDeArquivos::Fat12;
    if (clusters < kMaximoDeClustersFat16) return PalpiteDeSistemaDeArquivos::Fat16;
    return PalpiteDeSistemaDeArquivos::Fat32;
}

/// GUID que identifica um volume BitLocker, 4967D63B-2E29-4AD8-8399-
/// F6A339E3D001, como fica gravado em disco (os tres primeiros campos em
/// little-endian).
constexpr unsigned char kGuidDoBitLocker[16] = {0x3B, 0xD6, 0x67, 0x49, 0x29, 0x2E,
                                                0xD8, 0x4A, 0x83, 0x99, 0xF6, 0xA3,
                                                0x39, 0xE3, 0xD0, 0x01};

bool temGuidDoBitLocker(std::span<const std::byte> buf, std::size_t offset) {
    if (buf.size() < offset + sizeof kGuidDoBitLocker) return false;
    return std::memcmp(buf.data() + offset, kGuidDoBitLocker, sizeof kGuidDoBitLocker) == 0;
}

PalpiteDeSistemaDeArquivos analisaSetorDeBoot(std::span<const std::byte> buf) {
    // BitLocker PRIMEIRO. Um volume cifrado troca o OEM do setor de boot por
    // "-FVE-FS-" (Full Volume Encryption). O BitLocker To Go, para pendrives,
    // mantem um setor de boot de FAT ("MSWIN4.1") com um BPB plausivel - o de
    // um pequeno volume de descoberta - e se identifica pelo GUID do
    // BitLocker no deslocamento 424; o do Windows 7 o traz tambem em 160.
    // Testado depois da FAT, o To Go seria montado como FAT e mostraria o
    // volume de descoberta como se fosse o conteudo do pendrive.
    if (comparaTexto(buf, 3, "-FVE-FS-") || temGuidDoBitLocker(buf, 160) ||
        temGuidDoBitLocker(buf, 424)) {
        return PalpiteDeSistemaDeArquivos::BitLocker;
    }

    // NTFS e exFAT se anunciam no campo OEM, no deslocamento 3. Vem antes da
    // FAT na ordem de teste porque ambos tem um BPB plausivel logo depois.
    if (comparaTexto(buf, 3, "NTFS    ")) return PalpiteDeSistemaDeArquivos::Ntfs;
    if (comparaTexto(buf, 3, "EXFAT   ")) return PalpiteDeSistemaDeArquivos::ExFat;

    if (buf.size() >= kOffsetDaMagicaExt + 2 &&
        leLe<std::uint16_t>(buf, kOffsetDaMagicaExt) == kMagicaExt) {
        return PalpiteDeSistemaDeArquivos::Ext2Ext3Ext4;
    }

    if (buf.size() >= kTamanhoDaPaginaDeSwap) {
        const std::size_t off = kTamanhoDaPaginaDeSwap - kTamanhoDaAssinaturaDeSwap;
        if (comparaTexto(buf, off, "SWAPSPACE2") || comparaTexto(buf, off, "SWAP-SPACE")) {
            return PalpiteDeSistemaDeArquivos::LinuxSwap;
        }
    }

    const auto fat = analisaBpbDaFat(buf);
    if (fat != PalpiteDeSistemaDeArquivos::Desconhecido) return fat;

    if (tudoZero(buf)) return PalpiteDeSistemaDeArquivos::SemFormatacao;
    return PalpiteDeSistemaDeArquivos::Desconhecido;
}

bool temParticoesReaisDeMbr(const TabelaDeParticoes& tabela) {
    return std::any_of(tabela.particoes.begin(), tabela.particoes.end(),
                       [](const Particao& p) {
                           return p.tipoMbr != 0 && p.tipoMbr != kTipoProtetorGpt;
                       });
}

}  // namespace

// ---------------------------------------------------------------------------
// Auxiliares compartilhados com mbr.cpp e gpt.cpp
// ---------------------------------------------------------------------------
namespace detalhe {

void preencherLacunas(TabelaDeParticoes& tabela, std::uint64_t totalDeSetores) {
    tabela.lacunas.clear();
    if (totalDeSetores == 0) return;

    // As particoes estendidas sao CONTAINERS: o espaco delas ja e descrito
    // pelas logicas que moram dentro. Conta-las aqui criaria sobreposicao e
    // esconderia as lacunas reais (entre as quais os proprios setores de EBR).
    std::vector<std::pair<Lba, Lba>> faixas;   // [inicio, fim) em setores
    faixas.reserve(tabela.particoes.size());
    for (const auto& p : tabela.particoes) {
        if (p.estendida || p.quantidadeDeSetores == 0) continue;
        if (p.primeiroSetor >= totalDeSetores) continue;
        const Lba fim = p.quantidadeDeSetores > totalDeSetores - p.primeiroSetor
                            ? totalDeSetores
                            : p.primeiroSetor + p.quantidadeDeSetores;
        faixas.emplace_back(p.primeiroSetor, fim);
    }

    if (faixas.empty()) {
        tabela.lacunas.push_back({0, totalDeSetores, "disco sem particoes"});
        return;
    }

    std::sort(faixas.begin(), faixas.end());

    Lba cursor = 0;
    bool primeira = true;
    for (const auto& [inicio, fim] : faixas) {
        if (inicio > cursor) {
            tabela.lacunas.push_back(
                {cursor, inicio - cursor,
                 primeira ? "antes da primeira particao" : "entre particoes"});
        }
        primeira = false;
        if (fim > cursor) cursor = fim;
    }
    if (cursor < totalDeSetores) {
        tabela.lacunas.push_back({cursor, totalDeSetores - cursor, "folga final"});
    }
}

void preencherPalpites(Dispositivo& dispositivo, TabelaDeParticoes& tabela) {
    for (auto& p : tabela.particoes) {
        if (p.estendida || p.quantidadeDeSetores == 0) continue;
        if (p.primeiroSetor >= dispositivo.totalDeSetores()) continue;
        try {
            p.palpite = palpitarSistemaDeArquivos(dispositivo, p.primeiroSetor);
        } catch (const ErroDeDispositivo&) {
            // Setor de boot ilegivel: fica Desconhecido. Nao propaga, porque o
            // defeito e da TABELA (que aponta para onde nao se pode ler), e a
            // tabela tem de continuar inspecionavel.
            p.palpite = PalpiteDeSistemaDeArquivos::Desconhecido;
        }
    }
}

}  // namespace detalhe

// ---------------------------------------------------------------------------
// Consultas sobre o resultado
// ---------------------------------------------------------------------------
std::optional<Particao> TabelaDeParticoes::particaoNumero(int n) const {
    for (const auto& p : particoes) {
        if (p.numero == n) return p;
    }
    return std::nullopt;
}

std::optional<Particao> TabelaDeParticoes::particaoDoSetor(Lba lba) const {
    const Particao* container = nullptr;
    for (const auto& p : particoes) {
        if (p.quantidadeDeSetores == 0) continue;
        if (lba < p.primeiroSetor) continue;
        if (lba - p.primeiroSetor >= p.quantidadeDeSetores) continue;
        // Um setor dentro de uma logica tambem esta dentro da estendida que a
        // contem. A resposta util e a mais especifica.
        if (p.estendida) {
            container = &p;
            continue;
        }
        return p;
    }
    if (container != nullptr) return *container;
    return std::nullopt;
}

std::uint64_t TabelaDeParticoes::setoresOcupadosPorParticoes() const {
    std::uint64_t soma = 0;
    for (const auto& p : particoes) {
        if (p.estendida) continue;   // o container nao ocupa por si
        soma += p.quantidadeDeSetores;
    }
    return soma;
}

std::uint64_t TabelaDeParticoes::setoresEmLacunas() const {
    std::uint64_t soma = 0;
    for (const auto& l : lacunas) soma += l.quantidadeDeSetores;
    return soma;
}

// ---------------------------------------------------------------------------
// Identificacao do sistema de arquivos pelo CONTEUDO
// ---------------------------------------------------------------------------
PalpiteDeSistemaDeArquivos palpitarSistemaDeArquivos(Dispositivo& dispositivo,
                                                     Lba primeiroSetorDoVolume) {
    const std::uint64_t total = dispositivo.totalDeSetores();
    if (primeiroSetorDoVolume >= total) {
        return PalpiteDeSistemaDeArquivos::Desconhecido;
    }

    // Le a primeira pagina de 4 KiB do volume: e o minimo que cobre o setor de
    // boot (0), o superbloco do ext (1024) e a assinatura do swap (4086).
    const std::size_t bps = dispositivo.bytesPorSetor();
    std::uint64_t setores = (kTamanhoDaPaginaDeSwap + bps - 1) / bps;
    if (setores == 0) setores = 1;
    const std::uint64_t disponiveis = total - primeiroSetorDoVolume;
    if (setores > disponiveis) setores = disponiveis;

    const auto buf =
        dispositivo.ler(primeiroSetorDoVolume, static_cast<std::size_t>(setores));
    return analisaSetorDeBoot(buf);
}

// ---------------------------------------------------------------------------
// A porta de entrada da camada 2
// ---------------------------------------------------------------------------
static TabelaDeParticoes lerTabelaSemDiario(Dispositivo& dispositivo) {
    TabelaDeParticoes mbr = lerMbr(dispositivo);
    const bool mbrTemParticoesReais = temParticoesReaisDeMbr(mbr);

    // A GPT e consultada quando o MBR manda consultar (protetor), quando o
    // setor 0 nao e um MBR, ou quando o MBR nao descreve particao real alguma -
    // esta ultima e a situacao de um disco GPT cujo setor 0 foi zerado.
    const bool valeTentarGpt =
        mbr.temMbrProtetor || !mbr.assinaturaMbrValida || !mbrTemParticoesReais;

    TabelaDeParticoes gpt;
    if (valeTentarGpt) {
        gpt = lerGpt(dispositivo);
    }
    const bool gptValida = gpt.formato == FormatoDeParticionamento::Gpt;

    if (!gptValida) {
        if (mbr.temMbrProtetor) {
            mbr.achados.push_back(
                {AchadoDaTabela::Gravidade::Erro,
                 "ha MBR protetor (tipo 0xEE) no setor 0, mas nenhuma GPT utilizavel: "
                 "o disco afirma ser GPT e a tabela verdadeira esta ilegivel",
                 1});
            // Os achados da tentativa de GPT explicam por que ela falhou.
            mbr.achados.insert(mbr.achados.end(), gpt.achados.begin(), gpt.achados.end());
            mbr.gpt = gpt.gpt;
        }
        return mbr;
    }

    // A GPT venceu: ela e a tabela verdadeira. Os campos do setor 0 continuam
    // sendo informacao util (codigo de inicializacao, assinatura NT) e por isso
    // sao transplantados para o resultado.
    TabelaDeParticoes r = std::move(gpt);
    r.assinaturaMbrValida = mbr.assinaturaMbrValida;
    r.assinaturaDoDisco = mbr.assinaturaDoDisco;
    r.temMbrProtetor = mbr.temMbrProtetor;
    r.codigoDeInicializacao = mbr.codigoDeInicializacao;
    r.achados.insert(r.achados.begin(), mbr.achados.begin(), mbr.achados.end());

    if (mbrTemParticoesReais) {
        // MBR HIBRIDO: alguem gravou entradas de MBR descrevendo as mesmas areas
        // que a GPT, para que um sistema antigo inicialize. E uma configuracao
        // perigosa, porque duas tabelas podem divergir e nada as sincroniza.
        r.formato = FormatoDeParticionamento::MbrHibrido;
        char msg[280];
        std::snprintf(msg, sizeof msg,
                      "MBR HIBRIDO: o setor 0 tem %zu entrada(s) de particao real(is) "
                      "alem da GPT. As duas tabelas podem divergir e nenhuma ferramenta "
                      "as mantem sincronizadas - a GPT foi adotada como verdadeira",
                      mbr.particoes.size());
        r.achados.push_back({AchadoDaTabela::Gravidade::Aviso, msg, 0});
    } else if (mbr.temMbrProtetor) {
        r.formato = FormatoDeParticionamento::GptComMbrProtetor;
    } else {
        r.formato = FormatoDeParticionamento::Gpt;
        r.achados.push_back(
            {AchadoDaTabela::Gravidade::Aviso,
             "ha GPT valida mas o setor 0 nao traz o MBR protetor (tipo 0xEE): uma "
             "ferramenta antiga veria o disco como vazio e poderia reparticiona-lo",
             0});
    }

    return r;
}

TabelaDeParticoes lerTabelaDeParticoes(Dispositivo& dispositivo) {
    TabelaDeParticoes tabela = lerTabelaSemDiario(dispositivo);
    // So os ERROS vao para o diario: CRC que nao confere, cadeia de EBR
    // circular, entradas que se sobrepoem. Avisos e informacoes ficam na tela;
    // no diario, so o que alguem precisaria achar depois.
    for (const auto& a : tabela.achados) {
        if (a.gravidade != AchadoDaTabela::Gravidade::Erro) continue;
        diario::aviso("estrutura", dispositivo.info().descricao + ", LBA " +
                                       std::to_string(a.setorEnvolvido) + ": " + a.mensagem);
    }
    return tabela;
}

std::vector<FaixaProtegida> faixasDoParticionamento(const TabelaDeParticoes& tabela,
                                                    std::uint64_t totalDeSetores) {
    // Escrita negada, leitura permitida: o editor precisa MOSTRAR estes setores,
    // so nao pode altera-los.
    std::vector<FaixaProtegida> faixas;
    faixas.push_back({0, 1, "MBR / setor de particionamento", true, false});
    if (tabela.gpt) {
        faixas.push_back({1, 1, "cabecalho GPT primario", true, false});
        // O vetor de entradas costuma ocupar 32 setores a partir do LBA 2.
        faixas.push_back({2, 32, "entradas de particao da GPT", true, false});
        if (totalDeSetores > 33) {
            faixas.push_back(
                {totalDeSetores - 33, 33, "copia de seguranca da GPT", true, false});
        }
        // As posicoes convencionais acima nao bastam: a especificacao deixa o
        // cabecalho declarar onde estao o vetor (e quantas entradas ele tem) e a
        // copia. Um disco com 256 entradas, ou um disco virtual aumentado sem
        // mover a copia, ficava com parte da GPT GRAVAVEL. Protege-se tambem o
        // que os cabecalhos declaram, recortado ao disco.
        const auto acrescenta = [&](Lba inicio, std::uint64_t setores, const char* motivo) {
            if (setores == 0 || inicio >= totalDeSetores) return;
            setores = std::min<std::uint64_t>(setores, totalDeSetores - inicio);
            // No disco comum a posicao declarada E a convencional: nao repete.
            const bool jaCoberta = std::any_of(
                faixas.begin(), faixas.end(), [&](const FaixaProtegida& f) {
                    return inicio >= f.primeiroSetor &&
                           inicio - f.primeiroSetor + setores <= f.quantidadeDeSetores;
                });
            if (!jaCoberta) faixas.push_back({inicio, setores, motivo, true, false});
        };
        const auto& g = *tabela.gpt;
        acrescenta(g.lbaDasEntradas, g.setoresDasEntradas,
                   "entradas de particao da GPT (posicao declarada no cabecalho)");
        acrescenta(g.lbaDaCopia, 1, "cabecalho da copia de seguranca da GPT");
        acrescenta(g.lbaDasEntradasDaCopia, g.setoresDasEntradasDaCopia,
                   "entradas da copia de seguranca da GPT");
    }
    return faixas;
}

}  // namespace disco
