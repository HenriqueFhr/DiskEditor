// ---------------------------------------------------------------------------
// src/particao/mbr.cpp  -  camada 2: Master Boot Record
//
// O setor 0 de um disco particionado ao modo antigo. E a estrutura de disco
// mais diretamente ligada aos slides: o firmware carrega estes 512 bytes no
// endereco 0x7C00 da memoria real e salta para o primeiro deles. Os 440 bytes
// iniciais sao, portanto, CODIGO - o unico codigo executavel que este programa
// manipula como dado.
//
// Mapa do setor:
//
//   0x000  440  codigo de inicializacao
//   0x1B8    4  assinatura NT do disco (disk signature)
//   0x1BC    2  reservado (zero)
//   0x1BE   64  quatro entradas de particao, 16 bytes cada
//   0x1FE    2  assinatura 0x55AA (little-endian: le-se 0xAA55)
//
// Cada entrada de 16 bytes:
//
//   +0   1  indicador de inicializacao: 0x80 = ativa, 0x00 = inativa
//   +1   3  CHS do primeiro setor  (heranca historica, hoje saturado)
//   +4   1  byte de tipo (DECLARATORIO - pode mentir)
//   +5   3  CHS do ultimo setor
//   +8   4  LBA do primeiro setor      (little-endian, NAO alinhado)
//   +12  4  quantidade de setores      (little-endian, NAO alinhado)
//
// O desalinhamento e a razao de tudo aqui ser lido com `leLe<T>(buf, off)` e
// nunca sobrepondo um struct: o LBA inicial cai no deslocamento 454, que nao e
// multiplo de 4.
//
// CHS x LBA: o endereco CHS tem 10 bits de cilindro, logo nao passa de 1024
// cilindros; com a geometria classica de 255 cabecas e 63 setores por trilha
// isso da 1024*255*63*512 = 8,4 GB - exatamente a barreira que os slides citam
// ao apresentar o LBA e o truque da FAT32X. Em disco maior que isso os campos
// CHS vem saturados em 0xFEFFFF (cilindro 1023, cabeca 254, setor 63) e nao
// significam nada. Este arquivo confere a coerencia e RELATA, sem corrigir.
// ---------------------------------------------------------------------------
#include "disco/particao/tabela_particoes.hpp"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace disco {

// Auxiliares definidos em tabela_particoes.cpp. Sao internos a camada 2 e nao
// aparecem no cabecalho publico, que e contrato de outros modulos.
namespace detalhe {
void preencherLacunas(TabelaDeParticoes& tabela, std::uint64_t totalDeSetores);
void preencherPalpites(Dispositivo& dispositivo, TabelaDeParticoes& tabela);
}  // namespace detalhe

namespace {

constexpr std::size_t kTamanhoDoCodigoDeInicializacao = 440;
constexpr std::size_t kOffsetAssinaturaDoDisco = 440;
constexpr std::size_t kOffsetPrimeiraEntrada = 446;
constexpr std::size_t kTamanhoDaEntrada = 16;
constexpr std::size_t kQuantidadeDeEntradas = 4;
constexpr std::size_t kOffsetAssinatura = 510;
constexpr std::size_t kTamanhoMinimoDoSetor = 512;

/// 0x55 em 510 e 0xAA em 511; lido como inteiro little-endian de 16 bits da
/// 0xAA55. A troca aparente e so a ordem dos bytes - nao um erro de digitacao.
constexpr std::uint16_t kAssinaturaMbr = 0xAA55;

constexpr std::uint8_t kTipoVazio = 0x00;
constexpr std::uint8_t kTipoProtetorGpt = 0xEE;

/// Numero da primeira particao logica. As quatro primarias ocupam 1 a 4, como
/// em /dev/sda1..sda4; as logicas comecam em 5, convencao do Linux.
constexpr int kPrimeiroNumeroLogico = 5;

/// Teto de elos da cadeia de EBR. Um disco corrompido nao pode travar o
/// programa: o conjunto de visitados ja barra ciclos, e este limite barra
/// tambem uma cadeia absurdamente longa mas sem repeticao.
constexpr int kMaximoDeElosDaCadeia = 256;

/// Geometrias CHS classicas, para conferir a coerencia dos campos herdados.
/// 255x63 e a do BIOS moderno; 16x63 aparece em midia pequena e em disquete.
struct Geometria {
    std::uint32_t cabecas;
    std::uint32_t setoresPorTrilha;
};
constexpr Geometria kGeometriasClassicas[] = {{255, 63}, {16, 63}, {64, 32}};

/// Capacidade maxima enderecavel em CHS com a geometria do BIOS moderno:
/// 1024 cilindros * 255 cabecas * 63 setores. E a barreira dos 8,4 GB.
constexpr std::uint64_t kLimiteDeSetoresEmChs = 1024ULL * 255ULL * 63ULL;

bool ehTipoEstendido(std::uint8_t tipo) {
    // 0x05 estendida CHS, 0x0F estendida LBA, 0x85 estendida do Linux.
    return tipo == 0x05 || tipo == 0x0F || tipo == 0x85;
}

struct Chs {
    std::uint16_t cilindro{0};
    std::uint8_t cabeca{0};
    std::uint8_t setor{0};

    /// Saturacao 0xFEFFFF: o valor que as ferramentas gravam quando o endereco
    /// real nao cabe em CHS. Significa "ignore este campo, use o LBA".
    [[nodiscard]] bool saturado() const {
        return cilindro == 1023 && cabeca == 254 && setor == 63;
    }
    [[nodiscard]] bool nulo() const {
        return cilindro == 0 && cabeca == 0 && setor == 0;
    }
};

Chs leChs(std::span<const std::byte> buf, std::size_t offset) {
    // Os dois bits altos do byte do setor sao os dois bits altos do cilindro:
    // o campo de cilindro tem 10 bits espalhados por dois bytes. Esse remendo
    // e o que limita o CHS a 1024 cilindros.
    const auto b0 = leLe<std::uint8_t>(buf, offset);
    const auto b1 = leLe<std::uint8_t>(buf, offset + 1);
    const auto b2 = leLe<std::uint8_t>(buf, offset + 2);
    Chs c;
    c.cabeca = b0;
    c.setor = static_cast<std::uint8_t>(b1 & 0x3F);
    c.cilindro = static_cast<std::uint16_t>((static_cast<std::uint16_t>(b1 & 0xC0) << 2) | b2);
    return c;
}

/// LBA = (cilindro * cabecas + cabeca) * setores_por_trilha + (setor - 1).
/// E a conversao que o BIOS fazia antes do LBA existir, e e a mesma conta de
/// capacidade do slide 16 vista de outro angulo.
std::uint64_t lbaDeChs(const Chs& c, const Geometria& g) {
    if (c.setor == 0) return 0;   // setor CHS e contado a partir de 1
    return (static_cast<std::uint64_t>(c.cilindro) * g.cabecas + c.cabeca) *
               g.setoresPorTrilha +
           (c.setor - 1u);
}

struct EntradaCrua {
    std::uint8_t indicador{0};
    std::uint8_t tipo{0};
    Chs chsInicio;
    Chs chsFim;
    std::uint32_t primeiroSetor{0};
    std::uint32_t quantidadeDeSetores{0};
};

EntradaCrua leEntrada(std::span<const std::byte> buf, std::size_t offset) {
    EntradaCrua e;
    e.indicador = leLe<std::uint8_t>(buf, offset + 0);
    e.chsInicio = leChs(buf, offset + 1);
    e.tipo = leLe<std::uint8_t>(buf, offset + 4);
    e.chsFim = leChs(buf, offset + 5);
    e.primeiroSetor = leLe<std::uint32_t>(buf, offset + 8);
    e.quantidadeDeSetores = leLe<std::uint32_t>(buf, offset + 12);
    return e;
}

void anota(TabelaDeParticoes& tabela, AchadoDaTabela::Gravidade gravidade,
           std::string mensagem, Lba setor) {
    tabela.achados.push_back({gravidade, std::move(mensagem), setor});
}

/// Formata e anota num passo. Evita dezenas de buffers temporarios no corpo.
/// Exige ao menos um argumento depois do formato: assim o formato nunca chega
/// ao snprintf sozinho, o que o -Wformat-security condenaria.
template <typename Primeiro, typename... Resto>
void anotaf(TabelaDeParticoes& tabela, AchadoDaTabela::Gravidade gravidade, Lba setor,
            const char* formato, Primeiro primeiro, Resto... resto) {
    char msg[360];
    std::snprintf(msg, sizeof msg, formato, primeiro, resto...);
    anota(tabela, gravidade, msg, setor);
}

/// Confere a particao contra o tamanho do disco. Nao corrige: um LBA fora do
/// disco e justamente o sintoma que o usuario precisa ver.
void confereLimites(TabelaDeParticoes& tabela, const Particao& p,
                    std::uint64_t totalDeSetores) {
    if (p.primeiroSetor >= totalDeSetores) {
        anotaf(tabela, AchadoDaTabela::Gravidade::Erro, p.primeiroSetor,
               "particao %d comeca no LBA %llu, fora do disco (que tem %llu setores)",
               p.numero, static_cast<unsigned long long>(p.primeiroSetor),
               static_cast<unsigned long long>(totalDeSetores));
        return;
    }
    // MBR PROTETOR (0xEE) com tamanho 0xFFFFFFFF: a especificacao UEFI manda
    // o tamanho do disco menos um, OU 0xFFFFFFFF; o Windows grava 0xFFFFFFFF
    // mesmo em disco pequeno. Relatar isso como ERRO era falso positivo num
    // disco perfeitamente normal (o disco do sistema, 01/12/2026).
    if (p.tipoMbr == kTipoProtetorGpt && p.quantidadeDeSetores == 0xFFFFFFFFull) {
        anotaf(tabela, AchadoDaTabela::Gravidade::Informacao, p.primeiroSetor,
               "particao %d (MBR protetor) declara 0xFFFFFFFF setores: valor que a "
               "especificacao UEFI permite em vez do tamanho real do disco",
               p.numero);
        return;
    }
    if (p.quantidadeDeSetores > totalDeSetores - p.primeiroSetor) {
        anotaf(tabela, AchadoDaTabela::Gravidade::Erro, p.primeiroSetor,
               "particao %d passa do fim do disco: ultimo setor %llu, disco tem %llu",
               p.numero, static_cast<unsigned long long>(p.ultimoSetor),
               static_cast<unsigned long long>(totalDeSetores));
    }
}

/// Confere os campos CHS contra o LBA. Reporta so quando NENHUMA geometria
/// classica explica o valor lido - caso contrario seria falso positivo em
/// disco formatado por ferramenta antiga.
void confereChs(TabelaDeParticoes& tabela, const EntradaCrua& e, int numero) {
    if (e.chsInicio.saturado()) {
        anotaf(tabela, AchadoDaTabela::Gravidade::Informacao, e.primeiroSetor,
               "particao %d: CHS inicial saturado em 0xFEFFFF (cilindro 1023, "
               "cabeca 254, setor 63) - o endereco real nao cabe em CHS e so o "
               "LBA %llu vale",
               numero, static_cast<unsigned long long>(e.primeiroSetor));
        return;
    }
    if (e.chsInicio.nulo()) {
        anotaf(tabela, AchadoDaTabela::Gravidade::Informacao, e.primeiroSetor,
               "particao %d: CHS inicial zerado - a ferramenta que gravou o MBR "
               "nem tentou preencher a geometria historica",
               numero);
        return;
    }
    for (const auto& g : kGeometriasClassicas) {
        if (lbaDeChs(e.chsInicio, g) == e.primeiroSetor) return;   // coerente
    }
    anotaf(tabela, AchadoDaTabela::Gravidade::Aviso, e.primeiroSetor,
           "particao %d: CHS inicial (cilindro %u, cabeca %u, setor %u) contradiz "
           "o LBA %llu em todas as geometrias classicas - campo herdado invalido",
           numero, static_cast<unsigned>(e.chsInicio.cilindro),
           static_cast<unsigned>(e.chsInicio.cabeca),
           static_cast<unsigned>(e.chsInicio.setor),
           static_cast<unsigned long long>(e.primeiroSetor));
}

Particao montaParticao(const EntradaCrua& e, int numero) {
    Particao p;
    p.numero = numero;
    p.primeiroSetor = e.primeiroSetor;
    p.quantidadeDeSetores = e.quantidadeDeSetores;
    p.ultimoSetor = e.quantidadeDeSetores == 0
                        ? e.primeiroSetor
                        : e.primeiroSetor + e.quantidadeDeSetores - 1;
    p.tipoMbr = e.tipo;
    p.tipoLegivel = nomeDoTipoMbr(e.tipo);
    p.ativa = (e.indicador & 0x80) != 0;
    p.estendida = ehTipoEstendido(e.tipo);
    return p;
}

/// Percorre a cadeia de EBR (Extended Boot Record) de uma particao estendida.
///
/// A particao estendida e um container: dentro dela existe uma LISTA ENCADEADA
/// de setores com o mesmo formato do MBR, cada um descrevendo uma particao
/// logica e apontando para o proximo elo. E a alocacao encadeada da unidade de
/// sistema de arquivos aplicada a propria tabela de particoes.
///
/// Os dois LBA de um EBR tem bases DIFERENTES, e confundi-las e o erro
/// classico: a entrada 0 e relativa ao PROPRIO EBR, a entrada 1 e relativa ao
/// INICIO DA ESTENDIDA.
void percorreCadeiaEstendida(Dispositivo& dispositivo, TabelaDeParticoes& tabela,
                             const Particao& container, int& proximoNumero) {
    const std::uint64_t total = dispositivo.totalDeSetores();
    const Lba baseDaEstendida = container.primeiroSetor;
    Lba ebr = baseDaEstendida;

    std::vector<Lba> visitados;
    visitados.reserve(8);

    for (int elo = 0; elo < kMaximoDeElosDaCadeia; ++elo) {
        if (ebr >= total) {
            anotaf(tabela, AchadoDaTabela::Gravidade::Erro, ebr,
                   "cadeia estendida da particao %d: EBR no LBA %llu esta fora do "
                   "disco (%llu setores) - cadeia interrompida",
                   container.numero, static_cast<unsigned long long>(ebr),
                   static_cast<unsigned long long>(total));
            return;
        }
        if (std::find(visitados.begin(), visitados.end(), ebr) != visitados.end()) {
            anotaf(tabela, AchadoDaTabela::Gravidade::Erro, ebr,
                   "cadeia estendida da particao %d e CIRCULAR: o EBR no LBA %llu "
                   "ja havia sido visitado - cadeia interrompida",
                   container.numero, static_cast<unsigned long long>(ebr));
            return;
        }
        visitados.push_back(ebr);

        std::vector<std::byte> setor;
        try {
            setor = dispositivo.ler(ebr, 1);
        } catch (const ErroDeDispositivo&) {
            // Setor ilegivel no meio da cadeia: relata e para. Nao propaga,
            // porque o resto da tabela ainda e util ao usuario.
            anotaf(tabela, AchadoDaTabela::Gravidade::Erro, ebr,
                   "cadeia estendida da particao %d: nao foi possivel ler o EBR no "
                   "LBA %llu",
                   container.numero, static_cast<unsigned long long>(ebr));
            return;
        }

        if (setor.size() < kTamanhoMinimoDoSetor ||
            leLe<std::uint16_t>(setor, kOffsetAssinatura) != kAssinaturaMbr) {
            anotaf(tabela, AchadoDaTabela::Gravidade::Aviso, ebr,
                   "cadeia estendida da particao %d: o EBR no LBA %llu nao tem a "
                   "assinatura 0x55AA - cadeia interrompida",
                   container.numero, static_cast<unsigned long long>(ebr));
            return;
        }

        // Entrada 0: a particao logica. LBA relativo ao proprio EBR.
        const auto logica = leEntrada(setor, kOffsetPrimeiraEntrada);
        if (logica.tipo != kTipoVazio && logica.quantidadeDeSetores != 0 &&
            !ehTipoEstendido(logica.tipo)) {
            auto p = montaParticao(logica, proximoNumero++);
            p.primeiroSetor = ebr + logica.primeiroSetor;
            p.ultimoSetor = p.primeiroSetor + p.quantidadeDeSetores - 1;
            p.numeroDoPaiEstendido = container.numero;
            confereLimites(tabela, p, total);
            tabela.particoes.push_back(std::move(p));
        } else if (logica.tipo != kTipoVazio && logica.quantidadeDeSetores == 0) {
            anotaf(tabela, AchadoDaTabela::Gravidade::Aviso, ebr,
                   "EBR no LBA %llu: entrada logica com tipo 0x%02X e zero setores "
                   "- ignorada",
                   static_cast<unsigned long long>(ebr),
                   static_cast<unsigned>(logica.tipo));
        }

        // Entrada 1: o proximo elo. LBA relativo ao INICIO DA ESTENDIDA.
        const auto proximo = leEntrada(setor, kOffsetPrimeiraEntrada + kTamanhoDaEntrada);
        if (proximo.tipo == kTipoVazio || proximo.quantidadeDeSetores == 0) {
            return;   // fim normal da cadeia
        }
        if (!ehTipoEstendido(proximo.tipo)) {
            anotaf(tabela, AchadoDaTabela::Gravidade::Aviso, ebr,
                   "EBR no LBA %llu: a segunda entrada tem tipo 0x%02X, que nao e "
                   "de particao estendida - cadeia interrompida",
                   static_cast<unsigned long long>(ebr),
                   static_cast<unsigned>(proximo.tipo));
            return;
        }
        ebr = baseDaEstendida + proximo.primeiroSetor;
    }

    anotaf(tabela, AchadoDaTabela::Gravidade::Erro, baseDaEstendida,
           "cadeia estendida da particao %d excedeu %d elos - interrompida por "
           "seguranca",
           container.numero, kMaximoDeElosDaCadeia);
}

}  // namespace

TabelaDeParticoes lerMbr(Dispositivo& dispositivo) {
    TabelaDeParticoes tabela;
    const std::uint64_t total = dispositivo.totalDeSetores();

    // Falha do dispositivo e a unica coisa que propaga: ver regra 4 do contrato.
    const auto setor = dispositivo.ler(0, 1);

    if (setor.size() < kTamanhoMinimoDoSetor) {
        anotaf(tabela, AchadoDaTabela::Gravidade::Erro, 0,
               "o setor tem %zu bytes, menos que os 512 exigidos por um MBR",
               setor.size());
        return tabela;
    }

    tabela.codigoDeInicializacao.assign(
        setor.begin(), setor.begin() + static_cast<std::ptrdiff_t>(
                                           kTamanhoDoCodigoDeInicializacao));
    tabela.assinaturaDoDisco = leLe<std::uint32_t>(setor, kOffsetAssinaturaDoDisco);

    const auto assinatura = leLe<std::uint16_t>(setor, kOffsetAssinatura);
    tabela.assinaturaMbrValida = (assinatura == kAssinaturaMbr);
    if (!tabela.assinaturaMbrValida) {
        // Sem a assinatura, os 64 bytes de entradas podem ser qualquer coisa -
        // um superfloppy (FAT sem particoes) tem o BPB exatamente ali. Decodificar
        // adiante produziria particoes inventadas, o que e pior que nao decodificar.
        anotaf(tabela, AchadoDaTabela::Gravidade::Erro, 0,
               "assinatura 0x55AA ausente no deslocamento 510 (lido 0x%04X): o setor "
               "0 nao e um MBR - pode ser midia sem particoes (superfloppy)",
               static_cast<unsigned>(assinatura));
        return tabela;
    }

    // SETOR DE BOOT DE VOLUME, e nao MBR. Um pendrive formatado sem tabela de
    // particoes (superfloppy) tem no setor 0 o setor de boot do proprio
    // volume - que TAMBEM termina em 0x55AA. O codigo de boot dele ocupa os
    // bytes 446 a 509, justamente onde um MBR guarda as quatro entradas; no
    // FAT32 do Windows ha ali o texto "Remove disks or other media". Lido
    // como tabela, isso virava uma "particao" de 913 GiB no LBA 1634493285
    // (achado no primeiro teste em pendrive real, 01/12/2026), e o disco era
    // tratado como particionado - o que deixava a FAT fora da protecao.
    //
    // A decisao usa as DUAS evidencias: ha um BPB de sistema de arquivos no
    // setor 0, E as entradas sao impossiveis como tabela (byte de status que
    // nao e 0x00 nem 0x80, particao comecando no LBA 0 ou passando do disco).
    // Um MBR de verdade, com entradas coerentes, continua sendo lido como MBR.
    {
        const auto palpite = palpitarSistemaDeArquivos(dispositivo, 0);
        const bool temBpb = palpite == PalpiteDeSistemaDeArquivos::Fat12 ||
                            palpite == PalpiteDeSistemaDeArquivos::Fat16 ||
                            palpite == PalpiteDeSistemaDeArquivos::Fat32 ||
                            palpite == PalpiteDeSistemaDeArquivos::Ntfs ||
                            palpite == PalpiteDeSistemaDeArquivos::ExFat ||
                            palpite == PalpiteDeSistemaDeArquivos::BitLocker;
        bool entradasImpossiveis = false;
        for (std::size_t i = 0; i < kQuantidadeDeEntradas && temBpb; ++i) {
            const auto e = leEntrada(setor, kOffsetPrimeiraEntrada + i * kTamanhoDaEntrada);
            const bool vazia = e.tipo == kTipoVazio && e.primeiroSetor == 0 &&
                               e.quantidadeDeSetores == 0 && e.indicador == 0;
            if (vazia) continue;
            if (e.indicador != 0x00 && e.indicador != 0x80) entradasImpossiveis = true;
            if (e.quantidadeDeSetores != 0 &&
                (e.primeiroSetor == 0 || e.primeiroSetor >= total ||
                 e.quantidadeDeSetores > total - e.primeiroSetor)) {
                entradasImpossiveis = true;
            }
        }
        if (temBpb && entradasImpossiveis) {
            anotaf(tabela, AchadoDaTabela::Gravidade::Informacao, 0,
                   "o setor 0 e o SETOR DE BOOT de um volume %s, e nao um MBR: a midia nao "
                   "tem tabela de particoes (superfloppy) e o volume ocupa o disco a partir "
                   "do LBA 0. Os bytes 446 a 509, que num MBR seriam as quatro entradas, "
                   "aqui sao codigo e texto de inicializacao do volume",
                   nomeDoPalpite(palpite));
            detalhe::preencherLacunas(tabela, total);
            return tabela;   // formato Nenhum: sem particoes
        }
    }

    // O limite dos 1024 cilindros do slide 16, medido neste disco.
    if (total > kLimiteDeSetoresEmChs) {
        anotaf(tabela, AchadoDaTabela::Gravidade::Informacao, 0,
               "o disco tem %llu setores e excede o limite do enderecamento CHS "
               "(1024 cilindros x 255 cabecas x 63 setores = %llu setores, cerca de "
               "8,4 GB): dai o LBA e o deslocamento da tabela de alocacao feito pela "
               "FAT32X",
               static_cast<unsigned long long>(total),
               static_cast<unsigned long long>(kLimiteDeSetoresEmChs));
    }

    std::vector<Particao> estendidas;
    for (std::size_t i = 0; i < kQuantidadeDeEntradas; ++i) {
        const std::size_t offset = kOffsetPrimeiraEntrada + i * kTamanhoDaEntrada;
        const auto e = leEntrada(setor, offset);
        const int numero = static_cast<int>(i) + 1;

        if (e.tipo == kTipoVazio) {
            if (e.primeiroSetor != 0 || e.quantidadeDeSetores != 0) {
                anotaf(tabela, AchadoDaTabela::Gravidade::Aviso, 0,
                       "entrada %d tem tipo 0x00 (vazia) mas LBA %llu e %llu setores "
                       "- restos de um particionamento anterior",
                       numero, static_cast<unsigned long long>(e.primeiroSetor),
                       static_cast<unsigned long long>(e.quantidadeDeSetores));
            }
            continue;
        }

        if (e.tipo == kTipoProtetorGpt) {
            tabela.temMbrProtetor = true;
            anotaf(tabela, AchadoDaTabela::Gravidade::Informacao, 0,
                   "entrada %d e o MBR PROTETOR (tipo 0xEE), que cobre %llu setores a "
                   "partir do LBA %llu: a tabela verdadeira esta na GPT, e este MBR "
                   "existe apenas para que ferramenta antiga veja o disco como ocupado",
                   numero, static_cast<unsigned long long>(e.quantidadeDeSetores),
                   static_cast<unsigned long long>(e.primeiroSetor));
        }

        if (e.quantidadeDeSetores == 0) {
            anotaf(tabela, AchadoDaTabela::Gravidade::Aviso, 0,
                   "entrada %d tem tipo 0x%02X mas zero setores - ignorada", numero,
                   static_cast<unsigned>(e.tipo));
            continue;
        }

        auto p = montaParticao(e, numero);
        confereChs(tabela, e, numero);
        confereLimites(tabela, p, total);
        if (p.estendida) {
            estendidas.push_back(p);
        }
        tabela.particoes.push_back(std::move(p));
    }

    if (estendidas.size() > 1) {
        anotaf(tabela, AchadoDaTabela::Gravidade::Aviso, 0,
               "o MBR tem %zu particoes estendidas; o esquema admite uma so, e o "
               "DOS ignorava as demais",
               estendidas.size());
    }

    // As cadeias sao percorridas depois das primarias para que a numeracao das
    // logicas (5, 6, ...) venha sempre apos as quatro primarias.
    int proximoNumero = kPrimeiroNumeroLogico;
    for (const auto& container : estendidas) {
        percorreCadeiaEstendida(dispositivo, tabela, container, proximoNumero);
    }

    if (!tabela.particoes.empty()) {
        tabela.formato = FormatoDeParticionamento::Mbr;
    }

    detalhe::preencherPalpites(dispositivo, tabela);
    detalhe::preencherLacunas(tabela, total);
    return tabela;
}

}  // namespace disco
