// ---------------------------------------------------------------------------
// src/particao/gpt.cpp  -  camada 2: GUID Partition Table
//
// A GPT nao esta nos slides: entra no trabalho como EXTENSAO, porque o disco
// real deste computador e GPT e sem ela a ferramenta nao enxerga nada. O que
// ela acrescenta ao MBR, e que vale academicamente, e a REDUNDANCIA e a
// DETECCAO DE ERRO:
//
//  * LBA de 64 bits: o limite de 2 TiB do MBR desaparece;
//  * CRC32 do cabecalho e CRC32 do vetor de entradas: a estrutura sabe dizer
//    se foi corrompida, o que nenhuma entrada de MBR sabe;
//  * copia de seguranca integral no fim do disco - a mesma ideia do FAT1/FAT2
//    que o slide 16 cita como vantagem da FAT32, aqui aplicada a tabela de
//    particoes.
//
// Mapa do cabecalho (LBA 1), 92 bytes:
//
//   +0   8  assinatura "EFI PART"
//   +8   4  revisao (0x00010000 = 1.0)
//   +12  4  tamanho do cabecalho em bytes (92 na pratica)
//   +16  4  CRC32 DO PROPRIO CABECALHO
//   +20  4  reservado (zero)
//   +24  8  LBA deste cabecalho
//   +32  8  LBA do cabecalho alternativo (a copia)
//   +40  8  primeiro setor usavel
//   +48  8  ultimo setor usavel
//   +56 16  GUID do disco
//   +72  8  LBA do vetor de entradas
//   +80  4  quantidade de entradas reservadas (128 na pratica)
//   +84  4  bytes por entrada (128)
//   +88  4  CRC32 do vetor de entradas
//
// O DETALHE QUE MAIS SE ERRA: o CRC32 do cabecalho e calculado sobre os
// `tamanho` bytes do cabecalho COM O CAMPO DE CRC ZERADO. Nao se pode incluir
// o proprio CRC no calculo, obviamente, mas tambem nao se pode simplesmente
// pular os quatro bytes: eles precisam valer zero. Esquecer disso produz um
// CRC que nunca confere em disco nenhum.
//
// Entrada de particao (128 bytes):
//
//   +0  16  GUID de tipo (DECLARATORIO; nulo = slot vazio)
//   +16 16  GUID unico da particao
//   +32  8  primeiro LBA
//   +40  8  ultimo LBA (inclusive)
//   +48  8  atributos: bit 0 obrigatoria, bit 60 somente leitura, bit 62 oculta
//   +56 72  nome, 36 unidades UTF-16LE
// ---------------------------------------------------------------------------
#include "disco/particao/tabela_particoes.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace disco {

namespace detalhe {
void preencherLacunas(TabelaDeParticoes& tabela, std::uint64_t totalDeSetores);
void preencherPalpites(Dispositivo& dispositivo, TabelaDeParticoes& tabela);
}  // namespace detalhe

namespace {

constexpr Lba kLbaDoCabecalhoPrimario = 1;
constexpr std::size_t kTamanhoMinimoDoCabecalho = 92;
constexpr std::size_t kOffsetCrcDoCabecalho = 16;
constexpr std::uint32_t kRevisaoEsperada = 0x00010000;
constexpr std::uint32_t kBytesPorEntradaPadrao = 128;

/// Teto de bytes do vetor de entradas. O padrao reserva 128 entradas de 128
/// bytes (16 KiB); um cabecalho corrompido pode declarar bilhoes de entradas, e
/// sem teto o programa tentaria alocar o disco inteiro na memoria.
constexpr std::uint64_t kMaximoBytesDoVetor = 4ULL * 1024 * 1024;

/// Bits de atributo que o trabalho interpreta.
constexpr int kBitSomenteLeitura = 60;
constexpr int kBitOculta = 62;

const char kAssinaturaGpt[8] = {'E', 'F', 'I', ' ', 'P', 'A', 'R', 'T'};

void anota(TabelaDeParticoes& tabela, AchadoDaTabela::Gravidade gravidade,
           std::string mensagem, Lba setor) {
    tabela.achados.push_back({gravidade, std::move(mensagem), setor});
}

template <typename Primeiro, typename... Resto>
void anotaf(TabelaDeParticoes& tabela, AchadoDaTabela::Gravidade gravidade, Lba setor,
            const char* formato, Primeiro primeiro, Resto... resto) {
    char msg[360];
    std::snprintf(msg, sizeof msg, formato, primeiro, resto...);
    anota(tabela, gravidade, msg, setor);
}

bool temAssinaturaGpt(std::span<const std::byte> setor) {
    if (setor.size() < 8) return false;
    for (std::size_t i = 0; i < 8; ++i) {
        if (std::to_integer<char>(setor[i]) != kAssinaturaGpt[i]) return false;
    }
    return true;
}

/// Tudo o que o cabecalho diz, mais o veredito dos CRC.
struct Cabecalho {
    bool lido{false};               ///< o setor foi lido do dispositivo
    bool assinatura{false};
    std::uint32_t revisao{0};
    std::uint32_t tamanho{0};
    std::uint32_t crcLido{0};
    std::uint32_t crcCalculado{0};
    bool crcConfere{false};
    std::uint32_t reservado{0};
    Lba meuLba{0};
    Lba lbaAlternativo{0};
    Lba primeiroUsavel{0};
    Lba ultimoUsavel{0};
    Guid guidDoDisco{};
    Lba lbaDasEntradas{0};
    std::uint32_t numeroDeEntradas{0};
    std::uint32_t bytesPorEntrada{0};
    std::uint32_t crcDasEntradasLido{0};
};

Cabecalho leCabecalho(std::span<const std::byte> setor) {
    Cabecalho c;
    c.lido = true;
    c.assinatura = temAssinaturaGpt(setor);
    if (setor.size() < kTamanhoMinimoDoCabecalho) return c;

    c.revisao = leLe<std::uint32_t>(setor, 8);
    c.tamanho = leLe<std::uint32_t>(setor, 12);
    c.crcLido = leLe<std::uint32_t>(setor, kOffsetCrcDoCabecalho);
    c.reservado = leLe<std::uint32_t>(setor, 20);
    c.meuLba = leLe<std::uint64_t>(setor, 24);
    c.lbaAlternativo = leLe<std::uint64_t>(setor, 32);
    c.primeiroUsavel = leLe<std::uint64_t>(setor, 40);
    c.ultimoUsavel = leLe<std::uint64_t>(setor, 48);
    c.guidDoDisco = Guid::ler(setor, 56);
    c.lbaDasEntradas = leLe<std::uint64_t>(setor, 72);
    c.numeroDeEntradas = leLe<std::uint32_t>(setor, 80);
    c.bytesPorEntrada = leLe<std::uint32_t>(setor, 84);
    c.crcDasEntradasLido = leLe<std::uint32_t>(setor, 88);

    // O tamanho declarado manda no calculo do CRC. Se for absurdo, usa-se o
    // minimo da especificacao - o CRC nao vai conferir, e e esse o relato.
    std::size_t tamanhoDoCrc = c.tamanho;
    if (tamanhoDoCrc < kTamanhoMinimoDoCabecalho || tamanhoDoCrc > setor.size()) {
        tamanhoDoCrc = kTamanhoMinimoDoCabecalho;
    }

    // Aqui esta o detalhe: copia-se o cabecalho e ZERA-SE o campo de CRC antes
    // de calcular. Foi com esse campo zerado que o gravador calculou o valor.
    std::vector<std::byte> copia(setor.begin(),
                                 setor.begin() + static_cast<std::ptrdiff_t>(tamanhoDoCrc));
    escreveLe<std::uint32_t>(copia, kOffsetCrcDoCabecalho, 0);
    c.crcCalculado = crc32(copia);
    c.crcConfere = c.assinatura && (c.crcCalculado == c.crcLido);
    return c;
}

/// Quantos bytes o vetor de entradas ocupa, zero se o cabecalho for absurdo.
std::uint64_t bytesDoVetor(const Cabecalho& c) {
    if (c.bytesPorEntrada < kBytesPorEntradaPadrao) return 0;
    if (c.numeroDeEntradas == 0) return 0;
    const std::uint64_t bytes = static_cast<std::uint64_t>(c.numeroDeEntradas) *
                                static_cast<std::uint64_t>(c.bytesPorEntrada);
    if (bytes > kMaximoBytesDoVetor) return 0;
    return bytes;
}

/// O vetor de entradas, cru, mais o CRC calculado sobre ele.
struct Vetor {
    bool lido{false};
    std::vector<std::byte> bytes;       ///< exatamente numero * bytesPorEntrada
    std::uint32_t crcCalculado{0};
    bool crcConfere{false};
};

Vetor leVetor(Dispositivo& dispositivo, const Cabecalho& c) {
    Vetor v;
    const std::uint64_t bytes = bytesDoVetor(c);
    if (bytes == 0) return v;

    const std::size_t bps = dispositivo.bytesPorSetor();
    const std::uint64_t setores = (bytes + bps - 1) / bps;
    const std::uint64_t total = dispositivo.totalDeSetores();
    if (c.lbaDasEntradas == 0 || c.lbaDasEntradas >= total ||
        setores > total - c.lbaDasEntradas) {
        return v;   // o vetor nao cabe no disco: nada a ler
    }

    try {
        auto bruto = dispositivo.ler(c.lbaDasEntradas, static_cast<std::size_t>(setores));
        bruto.resize(static_cast<std::size_t>(bytes));   // o CRC cobre so os bytes uteis
        v.bytes = std::move(bruto);
        v.lido = true;
    } catch (const ErroDeDispositivo&) {
        return v;
    }

    v.crcCalculado = crc32(v.bytes);
    v.crcConfere = (v.crcCalculado == c.crcDasEntradasLido);
    return v;
}

/// Traduz o vetor cru em particoes, descartando os slots vazios.
void montaParticoes(TabelaDeParticoes& tabela, const Cabecalho& c, const Vetor& v) {
    const std::size_t passo = c.bytesPorEntrada;
    int vazias = 0;

    for (std::uint32_t i = 0; i < c.numeroDeEntradas; ++i) {
        const std::size_t base = static_cast<std::size_t>(i) * passo;
        if (base + kBytesPorEntradaPadrao > v.bytes.size()) break;

        const Guid tipo = Guid::ler(v.bytes, base + 0);
        // GUID de tipo nulo e SLOT VAZIO, nao particao. O vetor tem tamanho
        // fixo (128 entradas) e a maioria dos slots fica assim: transforma-los
        // em particoes de LBA zero seria inventar particao onde nao ha.
        if (tipo.nulo()) {
            ++vazias;
            continue;
        }

        Particao p;
        p.numero = static_cast<int>(i) + 1;
        p.tipoGuid = tipo;
        p.guidUnico = Guid::ler(v.bytes, base + 16);
        p.primeiroSetor = leLe<std::uint64_t>(v.bytes, base + 32);
        p.ultimoSetor = leLe<std::uint64_t>(v.bytes, base + 40);
        p.atributosGpt = leLe<std::uint64_t>(v.bytes, base + 48);
        p.somenteLeituraPorAtributo =
            (p.atributosGpt >> kBitSomenteLeitura) & 1ULL ? true : false;
        p.ocultaPorAtributo = (p.atributosGpt >> kBitOculta) & 1ULL ? true : false;
        // 36 unidades de 16 bits, nao 36 bytes: o nome tem 72 bytes.
        p.nome = utf16ParaUtf8(v.bytes, base + 56, 36);
        p.tipoLegivel = nomeDoTipoGpt(tipo);
        // Nome gravado em ASCII simples, um byte por caractere, num campo que a
        // especificacao define como UTF-16LE. Lido como manda a especificacao,
        // "Recovery Data" vira 7 caracteres chineses ("Re" = U+6552...). Achado
        // na particao de recuperacao do fabricante, no disco deste PC
        // (01/12/2026). O sinal: os bytes ate o primeiro zero sao todos ASCII
        // imprimivel, e nenhum byte alto de unidade UTF-16 e zero.
        {
            std::string ascii;
            bool soAscii = true;
            for (std::size_t k = 0; k < 72; ++k) {
                const auto b = std::to_integer<unsigned char>(v.bytes[base + 56 + k]);
                if (b == 0) break;
                if (b < 0x20 || b > 0x7E) {
                    soAscii = false;
                    break;
                }
                ascii += static_cast<char>(b);
            }
            const auto segundo = std::to_integer<unsigned char>(v.bytes[base + 56 + 1]);
            if (soAscii && ascii.size() >= 4 && segundo != 0) {
                anotaf(tabela, AchadoDaTabela::Gravidade::Aviso, p.primeiroSetor,
                       "entrada %u da GPT: o nome esta gravado em ASCII (\"%s\"), e nao em "
                       "UTF-16LE como manda a especificacao UEFI - lido como UTF-16, sairia "
                       "como caracteres sem sentido",
                       static_cast<unsigned>(i + 1), ascii.c_str());
                p.nome = ascii + " (ASCII, fora da especificacao)";
            }
        }

        if (p.ultimoSetor < p.primeiroSetor) {
            anotaf(tabela, AchadoDaTabela::Gravidade::Erro, p.primeiroSetor,
                   "entrada %d da GPT tem ultimo LBA %llu menor que o primeiro %llu "
                   "- entrada incoerente",
                   p.numero, static_cast<unsigned long long>(p.ultimoSetor),
                   static_cast<unsigned long long>(p.primeiroSetor));
            p.quantidadeDeSetores = 0;
        } else {
            p.quantidadeDeSetores = p.ultimoSetor - p.primeiroSetor + 1;
        }

        if (c.primeiroUsavel != 0 && p.primeiroSetor < c.primeiroUsavel) {
            anotaf(tabela, AchadoDaTabela::Gravidade::Aviso, p.primeiroSetor,
                   "entrada %d comeca no LBA %llu, antes do primeiro setor usavel "
                   "declarado (%llu): invadiria o proprio vetor de entradas",
                   p.numero, static_cast<unsigned long long>(p.primeiroSetor),
                   static_cast<unsigned long long>(c.primeiroUsavel));
        }
        if (c.ultimoUsavel != 0 && p.ultimoSetor > c.ultimoUsavel) {
            anotaf(tabela, AchadoDaTabela::Gravidade::Aviso, p.primeiroSetor,
                   "entrada %d termina no LBA %llu, depois do ultimo setor usavel "
                   "declarado (%llu): invadiria a copia de seguranca",
                   p.numero, static_cast<unsigned long long>(p.ultimoSetor),
                   static_cast<unsigned long long>(c.ultimoUsavel));
        }

        tabela.particoes.push_back(std::move(p));
    }

    anotaf(tabela, AchadoDaTabela::Gravidade::Informacao, 0,
           "%zu particoes em %u entradas reservadas (%d slots com GUID de tipo nulo, "
           "isto e, vazios)",
           tabela.particoes.size(), c.numeroDeEntradas, vazias);
}

void preencheConferencia(ConferenciaDaGpt& conf, const Cabecalho& primario,
                         const Vetor& vetorPrimario, const Cabecalho& usado) {
    // Os campos de CRC descrevem sempre o cabecalho PRIMARIO (LBA 1): e sobre
    // ele que o usuario quer o veredito "lido x calculado".
    conf.assinaturaValida = primario.assinatura;
    conf.crcDoCabecalhoLido = primario.crcLido;
    conf.crcDoCabecalhoCalculado = primario.crcCalculado;
    conf.crcDoCabecalhoConfere = primario.crcConfere;
    conf.crcDasEntradasLido = primario.crcDasEntradasLido;

    // Os campos descritivos vem do cabecalho EFETIVAMENTE USADO, que e o que
    // explica as particoes listadas.
    conf.revisao = usado.revisao;
    conf.tamanhoDoCabecalho = usado.tamanho;
    conf.entradasReservadas = usado.numeroDeEntradas;
    conf.bytesPorEntrada = usado.bytesPorEntrada;
    conf.primeiroSetorUsavel = usado.primeiroUsavel;
    conf.ultimoSetorUsavel = usado.ultimoUsavel;
    conf.guidDoDisco = usado.guidDoDisco;

    // O veredito do CRC do vetor e o do vetor PRIMARIO, para ficar coerente
    // com o do cabecalho logo acima: dizer "confere" por causa da copia, com o
    // valor lido vindo do cabecalho primario, esconderia justamente a
    // corrupcao que a tela precisa mostrar. O estado da copia e relatado em
    // `copiaDeSeguranca*`.
    conf.crcDasEntradasCalculado = vetorPrimario.crcCalculado;
    conf.crcDasEntradasConfere = vetorPrimario.lido && vetorPrimario.crcConfere;
}

/// Guarda onde cada vetor de entradas esta, segundo o proprio cabecalho. So o
/// que tem assinatura e tamanho plausivel conta: e o que `leVetor` aceitaria.
void registraPosicoesDosVetores(ConferenciaDaGpt& conf, const Cabecalho& primario,
                                const Cabecalho& copia, std::size_t bps) {
    const auto setores = [bps](const Cabecalho& c) -> std::uint64_t {
        const std::uint64_t bytes = bytesDoVetor(c);
        return bps == 0 ? 0 : (bytes + bps - 1) / bps;
    };
    if (primario.assinatura && setores(primario) != 0) {
        conf.lbaDasEntradas = primario.lbaDasEntradas;
        conf.setoresDasEntradas = setores(primario);
    }
    if (copia.assinatura && setores(copia) != 0) {
        conf.lbaDasEntradasDaCopia = copia.lbaDasEntradas;
        conf.setoresDasEntradasDaCopia = setores(copia);
    }
}

}  // namespace

TabelaDeParticoes lerGpt(Dispositivo& dispositivo) {
    TabelaDeParticoes tabela;
    ConferenciaDaGpt conf;

    const std::uint64_t total = dispositivo.totalDeSetores();
    if (total < 3) {
        anotaf(tabela, AchadoDaTabela::Gravidade::Erro, 0,
               "o disco tem %llu setores: nao cabe nem o cabecalho da GPT",
               static_cast<unsigned long long>(total));
        tabela.gpt = conf;
        return tabela;
    }

    // ---------------------------------------------------------------- primaria
    Cabecalho primario;
    try {
        const auto setor = dispositivo.ler(kLbaDoCabecalhoPrimario, 1);
        primario = leCabecalho(setor);
    } catch (const ErroDeDispositivo&) {
        anota(tabela, AchadoDaTabela::Gravidade::Erro,
              "nao foi possivel ler o cabecalho primario da GPT no LBA 1", 1);
    }
    Vetor vetorPrimario;
    if (primario.lido && primario.assinatura) {
        vetorPrimario = leVetor(dispositivo, primario);
    }

    if (!primario.lido || !primario.assinatura) {
        anota(tabela, AchadoDaTabela::Gravidade::Informacao,
              "assinatura \"EFI PART\" ausente no LBA 1: o disco nao tem GPT primaria",
              1);
    } else {
        if (!primario.crcConfere) {
            anotaf(tabela, AchadoDaTabela::Gravidade::Erro, 1,
                   "CRC32 do cabecalho primario da GPT NAO confere: lido 0x%08X, "
                   "calculado 0x%08X (sobre %u bytes, com o proprio campo zerado)",
                   primario.crcLido, primario.crcCalculado, primario.tamanho);
        }
        if (primario.revisao != kRevisaoEsperada) {
            anotaf(tabela, AchadoDaTabela::Gravidade::Aviso, 1,
                   "revisao da GPT e 0x%08X, nao a 0x00010000 (1.0) esperada",
                   primario.revisao);
        }
        if (primario.reservado != 0) {
            anotaf(tabela, AchadoDaTabela::Gravidade::Aviso, 1,
                   "o campo reservado do cabecalho vale 0x%08X, deveria ser zero",
                   primario.reservado);
        }
        if (primario.meuLba != kLbaDoCabecalhoPrimario) {
            anotaf(tabela, AchadoDaTabela::Gravidade::Aviso, 1,
                   "o cabecalho no LBA 1 afirma estar no LBA %llu",
                   static_cast<unsigned long long>(primario.meuLba));
        }
        if (!vetorPrimario.lido) {
            anota(tabela, AchadoDaTabela::Gravidade::Erro,
                  "nao foi possivel ler o vetor de entradas da GPT primaria "
                  "(cabecalho declara posicao ou tamanho impossivel)",
                  primario.lbaDasEntradas);
        } else if (!vetorPrimario.crcConfere) {
            anotaf(tabela, AchadoDaTabela::Gravidade::Erro, primario.lbaDasEntradas,
                   "CRC32 do vetor de entradas da GPT primaria NAO confere: lido "
                   "0x%08X, calculado 0x%08X",
                   primario.crcDasEntradasLido, vetorPrimario.crcCalculado);
        }
    }

    // ------------------------------------------------------------------- copia
    // A copia fica no ULTIMO setor do disco. Quando o cabecalho primario e
    // legivel, acredita-se no LBA alternativo que ele declara; senao usa-se a
    // convencao (total - 1), que e onde ela esta em qualquer disco normal.
    Lba lbaDaCopia = total - 1;
    if (primario.assinatura && primario.lbaAlternativo != 0 &&
        primario.lbaAlternativo < total) {
        lbaDaCopia = primario.lbaAlternativo;
    }
    conf.lbaDaCopia = lbaDaCopia;

    Cabecalho copia;
    try {
        const auto setor = dispositivo.ler(lbaDaCopia, 1);
        copia = leCabecalho(setor);
    } catch (const ErroDeDispositivo&) {
        // Disco truncado: a copia simplesmente nao existe.
    }
    Vetor vetorDaCopia;
    if (copia.lido && copia.assinatura) {
        vetorDaCopia = leVetor(dispositivo, copia);
    }
    conf.copiaDeSegurancaPresente = copia.lido && copia.assinatura;

    if (!conf.copiaDeSegurancaPresente) {
        anotaf(tabela, AchadoDaTabela::Gravidade::Aviso, lbaDaCopia,
               "nao ha copia de seguranca da GPT no LBA %llu: a redundancia que e a "
               "vantagem da GPT sobre o MBR nao esta disponivel neste disco",
               static_cast<unsigned long long>(lbaDaCopia));
    } else if (!copia.crcConfere) {
        anotaf(tabela, AchadoDaTabela::Gravidade::Aviso, lbaDaCopia,
               "CRC32 do cabecalho da copia de seguranca NAO confere: lido 0x%08X, "
               "calculado 0x%08X",
               copia.crcLido, copia.crcCalculado);
    }

    // Comparacao entrada por entrada, que e a unica forma de afirmar que a
    // copia e mesmo copia. CRC igual nao basta: dois vetores diferentes podem
    // ter CRC diferente e ainda assim ambos conferirem com o proprio cabecalho.
    if (vetorPrimario.lido && vetorDaCopia.lido) {
        conf.copiaDeSegurancaConfere =
            vetorPrimario.bytes.size() == vetorDaCopia.bytes.size() &&
            std::equal(vetorPrimario.bytes.begin(), vetorPrimario.bytes.end(),
                       vetorDaCopia.bytes.begin());
        if (!conf.copiaDeSegurancaConfere) {
            anota(tabela, AchadoDaTabela::Gravidade::Aviso,
                  "o vetor de entradas da copia de seguranca DIFERE do da primaria: "
                  "uma das duas esta desatualizada",
                  lbaDaCopia);
        }
    }

    // ------------------------------------------------------------ qual usar
    const bool primariaBoa = primario.assinatura && primario.crcConfere &&
                             vetorPrimario.lido && vetorPrimario.crcConfere;
    const bool copiaBoa = copia.assinatura && copia.crcConfere && vetorDaCopia.lido &&
                          vetorDaCopia.crcConfere;

    const Cabecalho* usado = nullptr;
    const Vetor* vetorUsado = nullptr;
    if (primariaBoa) {
        usado = &primario;
        vetorUsado = &vetorPrimario;
    } else if (copiaBoa) {
        usado = &copia;
        vetorUsado = &vetorDaCopia;
        anotaf(tabela, AchadoDaTabela::Gravidade::Aviso, lbaDaCopia,
               "a GPT primaria esta corrompida e a COPIA DE SEGURANCA no LBA %llu "
               "confere: as particoes abaixo vieram da copia",
               static_cast<unsigned long long>(lbaDaCopia));
    } else if (primario.assinatura && vetorPrimario.lido) {
        // Nenhuma das duas confere, mas a primaria e legivel. Mostra-se o que
        // ela diz, com os achados de erro ja registrados acima: um disco
        // corrompido tambem precisa ser inspecionavel.
        usado = &primario;
        vetorUsado = &vetorPrimario;
        anota(tabela, AchadoDaTabela::Gravidade::Aviso,
              "nem a GPT primaria nem a copia conferem; as particoes abaixo vem da "
              "primaria e podem estar erradas", 1);
    } else if (copia.assinatura && vetorDaCopia.lido) {
        usado = &copia;
        vetorUsado = &vetorDaCopia;
        anota(tabela, AchadoDaTabela::Gravidade::Aviso,
              "a GPT primaria esta ilegivel; as particoes abaixo vem da copia de "
              "seguranca, que tambem nao confere", lbaDaCopia);
    }

    if (usado == nullptr || vetorUsado == nullptr) {
        preencheConferencia(conf, primario, vetorPrimario, primario);
        registraPosicoesDosVetores(conf, primario, copia, dispositivo.bytesPorSetor());
        tabela.gpt = conf;
        return tabela;   // formato permanece Nenhum
    }

    preencheConferencia(conf, primario, vetorPrimario, *usado);
    registraPosicoesDosVetores(conf, primario, copia, dispositivo.bytesPorSetor());
    montaParticoes(tabela, *usado, *vetorUsado);
    tabela.formato = FormatoDeParticionamento::Gpt;
    tabela.gpt = conf;

    detalhe::preencherPalpites(dispositivo, tabela);
    detalhe::preencherLacunas(tabela, total);
    return tabela;
}

}  // namespace disco
