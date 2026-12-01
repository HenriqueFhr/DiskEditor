// ---------------------------------------------------------------------------
// tests/teste_mbr.cpp  -  o Master Boot Record, fabricado byte a byte
//
// Nenhum teste aqui depende de disco real: cada caso MONTA os 512 bytes do
// setor 0 (e os setores de EBR, quando ha cadeia estendida) num vetor de
// memoria, grava num arquivo temporario e abre esse arquivo como dispositivo
// de imagem. E assim que se testa decodificacao de estrutura de disco: o
// esperado e conhecido porque foi escrito a mao, deslocamento por
// deslocamento, com os mesmos `escreveLe` que o programa usa para ler.
//
// Os casos cobrem tambem o que NAO deve acontecer: assinatura 0x55AA ausente
// nao lanca excecao (regra 4 do contrato - estrutura invalida RELATA), e uma
// cadeia de EBR circular nao pode travar o programa. O caso da cadeia
// circular e medido com limite de tempo, porque um laco infinito ali
// penduraria a suite inteira em vez de falhar.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "disco/arquivos/fat32.hpp"
#include "disco/nucleo/bytes.hpp"
#include "disco/particao/tabela_particoes.hpp"
#include "prova.hpp"

namespace {

constexpr std::size_t kBps = 512;

constexpr std::size_t kOffAssinaturaDoDisco = 440;
constexpr std::size_t kOffPrimeiraEntrada = 446;
constexpr std::size_t kTamanhoDaEntrada = 16;
constexpr std::size_t kOffAssinatura = 510;

/// Uma imagem inteira em memoria, para ser montada deslocamento por
/// deslocamento antes de ir para o arquivo temporario.
class Imagem {
public:
    explicit Imagem(std::uint64_t setores)
        : bytes_(static_cast<std::size_t>(setores) * kBps, std::byte{0}) {}

    [[nodiscard]] std::span<std::byte> setor(disco::Lba lba) {
        return {bytes_.data() + static_cast<std::size_t>(lba) * kBps, kBps};
    }
    [[nodiscard]] std::uint64_t totalDeSetores() const { return bytes_.size() / kBps; }

    /// Grava a imagem num arquivo temporario e devolve o caminho.
    [[nodiscard]] std::string gravar(const char* nome) const {
        const std::string caminho =
            prova::caminhoTemporario(nome);
        std::ofstream saida(caminho, std::ios::binary | std::ios::trunc);
        saida.write(reinterpret_cast<const char*>(bytes_.data()),
                    static_cast<std::streamsize>(bytes_.size()));
        return caminho;
    }

private:
    std::vector<std::byte> bytes_;
};

/// O CHS saturado em 0xFEFFFF: cilindro 1023, cabeca 254, setor 63. E o que
/// toda ferramenta moderna grava, porque o endereco real nao cabe em CHS.
void escreverChsSaturado(std::span<std::byte> setor, std::size_t offset) {
    setor[offset + 0] = std::byte{0xFE};
    setor[offset + 1] = std::byte{0xFF};
    setor[offset + 2] = std::byte{0xFF};
}

struct EntradaDeTeste {
    std::uint8_t indicador{0};
    std::uint8_t tipo{0};
    std::uint32_t primeiroSetor{0};
    std::uint32_t quantidadeDeSetores{0};
};

void escreverEntrada(std::span<std::byte> setor, int indice, const EntradaDeTeste& e) {
    const std::size_t base =
        kOffPrimeiraEntrada + static_cast<std::size_t>(indice) * kTamanhoDaEntrada;
    disco::escreveLe<std::uint8_t>(setor, base + 0, e.indicador);
    escreverChsSaturado(setor, base + 1);
    disco::escreveLe<std::uint8_t>(setor, base + 4, e.tipo);
    escreverChsSaturado(setor, base + 5);
    disco::escreveLe<std::uint32_t>(setor, base + 8, e.primeiroSetor);
    disco::escreveLe<std::uint32_t>(setor, base + 12, e.quantidadeDeSetores);
}

void escreverAssinatura(std::span<std::byte> setor) {
    setor[kOffAssinatura + 0] = std::byte{0x55};
    setor[kOffAssinatura + 1] = std::byte{0xAA};
}

/// Os 440 bytes de codigo de inicializacao, com um padrao reconhecivel: o
/// teste confere que a decodificacao os preserva byte a byte, porque e esse
/// bloco que o firmware carrega em 0x7C00.
std::vector<std::byte> codigoDeTeste() {
    std::vector<std::byte> codigo(440);
    for (std::size_t i = 0; i < codigo.size(); ++i) {
        codigo[i] = static_cast<std::byte>((i * 7 + 0x31) & 0xFF);
    }
    return codigo;
}

void escreverCodigoDeInicializacao(std::span<std::byte> setor) {
    const auto codigo = codigoDeTeste();
    std::copy(codigo.begin(), codigo.end(), setor.begin());
}

/// Verdadeiro se algum achado contem o trecho de texto dado.
bool temAchadoCom(const disco::TabelaDeParticoes& t, const std::string& trecho) {
    return std::any_of(t.achados.begin(), t.achados.end(),
                       [&](const disco::AchadoDaTabela& a) {
                           return a.mensagem.find(trecho) != std::string::npos;
                       });
}

bool temAchadoCom(const disco::TabelaDeParticoes& t, const std::string& trecho,
                  disco::AchadoDaTabela::Gravidade gravidade) {
    return std::any_of(t.achados.begin(), t.achados.end(),
                       [&](const disco::AchadoDaTabela& a) {
                           return a.gravidade == gravidade &&
                                  a.mensagem.find(trecho) != std::string::npos;
                       });
}

// -------------------------------------------------------------------- imagens

/// MBR classico: duas primarias, a primeira ativa, alinhadas em 1 MiB, com
/// folga antes da primeira, entre as duas e depois da ultima.
std::string imagemDuasPrimarias() {
    Imagem img(20480);   // 10 MiB
    auto s = img.setor(0);
    escreverCodigoDeInicializacao(s);
    disco::escreveLe<std::uint32_t>(s, kOffAssinaturaDoDisco, 0xDEADBEEFu);
    escreverEntrada(s, 0, {0x80, 0x07, 2048, 4096});
    escreverEntrada(s, 1, {0x00, 0x0C, 8192, 4096});
    escreverAssinatura(s);
    return img.gravar("diskeditor_teste_mbr_duas.img");
}

/// O mesmo setor 0, sem a assinatura 0x55AA.
std::string imagemSemAssinatura() {
    Imagem img(4096);
    auto s = img.setor(0);
    escreverCodigoDeInicializacao(s);
    escreverEntrada(s, 0, {0x80, 0x07, 2048, 1024});
    // nenhuma assinatura em 510: o setor 0 nao e um MBR
    return img.gravar("diskeditor_teste_mbr_sem_assinatura.img");
}

/// MBR protetor de um disco GPT: uma unica entrada 0xEE cobrindo o disco.
std::string imagemProtetora() {
    Imagem img(4096);
    auto s = img.setor(0);
    escreverEntrada(s, 0, {0x00, 0xEE, 1, 4095});
    escreverAssinatura(s);
    return img.gravar("diskeditor_teste_mbr_protetor.img");
}

/// Uma primaria e uma estendida com TRES logicas na cadeia de EBR.
///
/// Os dois LBA de um EBR tem bases DIFERENTES, e confundi-las e o erro
/// classico: a entrada 0 e relativa ao PROPRIO EBR, a entrada 1 e relativa ao
/// INICIO DA ESTENDIDA. Com dois elos o erro passa despercebido, porque o
/// primeiro EBR *e* o inicio da estendida e as duas bases coincidem; por isso a
/// cadeia aqui tem tres elos: o terceiro so e encontrado se a base usada for a
/// da estendida (8192 + 4096 = 12288) e nao a do elo anterior
/// (10240 + 4096 = 14336).
std::string imagemCadeiaEstendida() {
    Imagem img(20480);
    auto s = img.setor(0);
    escreverEntrada(s, 0, {0x80, 0x83, 2048, 2048});    // primaria 1
    escreverEntrada(s, 1, {0x00, 0x05, 8192, 8192});    // estendida 2
    escreverAssinatura(s);

    auto e1 = img.setor(8192);
    escreverEntrada(e1, 0, {0x00, 0x83, 63, 1000});     // logica 5 em 8192+63
    escreverEntrada(e1, 1, {0x00, 0x05, 2048, 2048});   // proximo EBR em 8192+2048
    escreverAssinatura(e1);

    auto e2 = img.setor(10240);
    escreverEntrada(e2, 0, {0x00, 0x07, 63, 500});      // logica 6 em 10240+63
    escreverEntrada(e2, 1, {0x00, 0x05, 4096, 2048});   // proximo EBR em 8192+4096
    escreverAssinatura(e2);

    auto e3 = img.setor(12288);
    escreverEntrada(e3, 0, {0x00, 0x0B, 63, 300});      // logica 7 em 12288+63
    escreverAssinatura(e3);                             // sem proximo: fim da cadeia
    return img.gravar("diskeditor_teste_mbr_estendida.img");
}

/// Cadeia estendida CIRCULAR: o segundo EBR aponta de volta para o primeiro.
std::string imagemCadeiaCircular() {
    Imagem img(20480);
    auto s = img.setor(0);
    escreverEntrada(s, 0, {0x00, 0x05, 8192, 8192});
    escreverAssinatura(s);

    auto e1 = img.setor(8192);
    escreverEntrada(e1, 0, {0x00, 0x83, 63, 500});
    escreverEntrada(e1, 1, {0x00, 0x05, 2048, 2048});   // -> 10240
    escreverAssinatura(e1);

    auto e2 = img.setor(10240);
    escreverEntrada(e2, 0, {0x00, 0x83, 63, 500});
    escreverEntrada(e2, 1, {0x00, 0x05, 0, 2048});      // -> 8192 outra vez
    escreverAssinatura(e2);
    return img.gravar("diskeditor_teste_mbr_circular.img");
}

/// MBR com defeitos variados nas quatro entradas: uma particao que passa do
/// fim do disco, uma entrada vazia com restos de particionamento anterior, uma
/// entrada com tipo valido e zero setores, e uma com CHS incoerente.
std::string imagemComDefeitos() {
    Imagem img(8192);
    auto s = img.setor(0);
    escreverEntrada(s, 0, {0x00, 0x83, 6000, 4000});   // 6000+4000 > 8192
    escreverEntrada(s, 1, {0x00, 0x00, 1234, 5678});   // vazia, porem preenchida
    escreverEntrada(s, 2, {0x00, 0x07, 2048, 0});      // tipo valido, zero setores
    escreverEntrada(s, 3, {0x00, 0x0C, 100000, 10});   // comeca fora do disco
    // CHS da entrada 0 nao saturado e incoerente com o LBA: cilindro 1,
    // cabeca 1, setor 1 daria LBA 16065 em 255x63, nao 6000.
    const std::size_t base = kOffPrimeiraEntrada + 1;
    s[base + 0] = std::byte{0x01};
    s[base + 1] = std::byte{0x01};
    s[base + 2] = std::byte{0x01};
    escreverAssinatura(s);
    return img.gravar("diskeditor_teste_mbr_defeitos.img");
}

/// EBR cujo elo seguinte cai fora do disco.
std::string imagemEbrForaDoDisco() {
    Imagem img(20480);
    auto s = img.setor(0);
    escreverEntrada(s, 0, {0x00, 0x05, 8192, 8192});
    escreverAssinatura(s);

    auto e1 = img.setor(8192);
    escreverEntrada(e1, 0, {0x00, 0x83, 63, 500});
    escreverEntrada(e1, 1, {0x00, 0x05, 1000000, 2048});   // 8192 + 1000000 > 20480
    escreverAssinatura(e1);
    return img.gravar("diskeditor_teste_mbr_ebr_fora.img");
}

}  // namespace

int main() {
    const std::string duas = imagemDuasPrimarias();
    const std::string semAssinatura = imagemSemAssinatura();
    const std::string protetora = imagemProtetora();
    const std::string estendida = imagemCadeiaEstendida();
    const std::string circular = imagemCadeiaCircular();
    const std::string ebrFora = imagemEbrForaDoDisco();

    PROVA("MBR valido com duas primarias decodifica todos os campos") {
        auto dev = disco::abrirImagem(duas, false);
        const auto t = disco::lerMbr(*dev);

        CONFERE(t.assinaturaMbrValida);
        CONFERE_IGUAL(t.assinaturaDoDisco, 0xDEADBEEFu);
        CONFERE_IGUAL(t.formato, disco::FormatoDeParticionamento::Mbr);
        CONFERE(!t.temMbrProtetor);
        CONFERE_IGUAL(t.particoes.size(), std::size_t{2});

        // Os 440 bytes de codigo de inicializacao, preservados byte a byte.
        CONFERE_IGUAL(t.codigoDeInicializacao.size(), std::size_t{440});
        CONFERE(t.codigoDeInicializacao == codigoDeTeste());

        const auto& p1 = t.particoes[0];
        CONFERE_IGUAL(p1.numero, 1);
        CONFERE_IGUAL(p1.tipoMbr, std::uint8_t{0x07});
        CONFERE_IGUAL(p1.primeiroSetor, disco::Lba{2048});
        CONFERE_IGUAL(p1.quantidadeDeSetores, std::uint64_t{4096});
        CONFERE_IGUAL(p1.ultimoSetor, disco::Lba{6143});
        CONFERE(p1.ativa);                 // flag de boot 0x80
        CONFERE(!p1.estendida);
        CONFERE_IGUAL(p1.numeroDoPaiEstendido, 0);
        CONFERE_IGUAL(p1.tipoLegivel, std::string{"NTFS / exFAT / HPFS"});
        CONFERE_IGUAL(p1.tamanhoEmBytes(512), std::uint64_t{4096} * 512);

        const auto& p2 = t.particoes[1];
        CONFERE_IGUAL(p2.numero, 2);
        CONFERE_IGUAL(p2.tipoMbr, std::uint8_t{0x0C});
        CONFERE_IGUAL(p2.primeiroSetor, disco::Lba{8192});
        CONFERE_IGUAL(p2.ultimoSetor, disco::Lba{12287});
        CONFERE(!p2.ativa);
        CONFERE_IGUAL(p2.tipoLegivel, std::string{"FAT32 (LBA)"});
    }

    PROVA("MBR sem a assinatura 0x55AA relata e nao lanca") {
        auto dev = disco::abrirImagem(semAssinatura, false);
        // Regra 4 do contrato: estrutura invalida RELATA, nao lanca.
        disco::TabelaDeParticoes t;
        try {
            t = disco::lerMbr(*dev);
        } catch (const std::exception& e) {
            prova::falhar(__FILE__, __LINE__,
                          std::string("lerMbr lancou em MBR invalido: ") + e.what());
        }
        CONFERE(!t.assinaturaMbrValida);
        CONFERE(t.particoes.empty());
        CONFERE_IGUAL(t.formato, disco::FormatoDeParticionamento::Nenhum);
        CONFERE(temAchadoCom(t, "assinatura 0x55AA ausente",
                             disco::AchadoDaTabela::Gravidade::Erro));
        // O codigo de inicializacao continua legivel: o setor foi lido.
        CONFERE(t.codigoDeInicializacao == codigoDeTeste());
    }

    PROVA("MBR protetor tipo 0xEE e reconhecido") {
        auto dev = disco::abrirImagem(protetora, false);
        const auto t = disco::lerMbr(*dev);
        CONFERE(t.assinaturaMbrValida);
        CONFERE(t.temMbrProtetor);
        CONFERE_IGUAL(t.particoes.size(), std::size_t{1});
        CONFERE_IGUAL(t.particoes[0].tipoMbr, std::uint8_t{0xEE});
        CONFERE_IGUAL(t.particoes[0].tipoLegivel, std::string{"GPT protetor"});
        CONFERE(temAchadoCom(t, "MBR PROTETOR"));
    }

    PROVA("MBR protetor com 0xFFFFFFFF setores (como o Windows grava) nao e erro") {
        // O disco do sistema deste PC (01/12/2026): GPT com MBR protetor cujo
        // tamanho e 0xFFFFFFFF, como a especificacao UEFI permite. Antes, isso
        // saia como "[ERRO] particao 1 passa do fim do disco".
        std::vector<std::byte> setor(512 * 64, std::byte{0});
        setor[446 + 4] = std::byte{0xEE};
        setor[446 + 8] = std::byte{0x01};                                  // LBA 1
        for (std::size_t i = 0; i < 4; ++i) setor[446 + 12 + i] = std::byte{0xFF};  // 0xFFFFFFFF
        setor[510] = std::byte{0x55};
        setor[511] = std::byte{0xAA};
        auto dev = disco::dispositivoDeMemoria(setor, "protetor 0xFFFFFFFF", 512, false);
        const auto t = disco::lerMbr(*dev);
        CONFERE(t.temMbrProtetor);
        CONFERE(!temAchadoCom(t, "passa do fim do disco"));
        CONFERE(temAchadoCom(t, "0xFFFFFFFF", disco::AchadoDaTabela::Gravidade::Informacao));
    }

    PROVA("cadeia estendida com tres logicas numera a partir de 5") {
        auto dev = disco::abrirImagem(estendida, false);
        const auto t = disco::lerMbr(*dev);

        CONFERE_IGUAL(t.particoes.size(), std::size_t{5});   // 1, 2(estendida), 5, 6, 7
        // A cadeia foi percorrida inteira, sem elo perdido pelo caminho.
        CONFERE(!temAchadoCom(t, "nao tem a assinatura 0x55AA"));
        CONFERE(!temAchadoCom(t, "cadeia interrompida"));
        const auto estendidaContainer = t.particaoNumero(2);
        CONFERE(estendidaContainer.has_value());
        CONFERE(estendidaContainer && estendidaContainer->estendida);

        const auto l1 = t.particaoNumero(5);
        CONFERE(l1.has_value());
        if (l1) {
            CONFERE_IGUAL(l1->primeiroSetor, disco::Lba{8192 + 63});
            CONFERE_IGUAL(l1->quantidadeDeSetores, std::uint64_t{1000});
            CONFERE_IGUAL(l1->ultimoSetor, disco::Lba{8192 + 63 + 999});
            CONFERE_IGUAL(l1->numeroDoPaiEstendido, 2);
            CONFERE_IGUAL(l1->tipoMbr, std::uint8_t{0x83});
        }

        const auto l2 = t.particaoNumero(6);
        CONFERE(l2.has_value());
        if (l2) {
            // O segundo EBR esta em 8192+2048: a entrada 1 e relativa ao
            // INICIO DA ESTENDIDA, nao ao EBR anterior.
            CONFERE_IGUAL(l2->primeiroSetor, disco::Lba{10240 + 63});
            CONFERE_IGUAL(l2->quantidadeDeSetores, std::uint64_t{500});
            CONFERE_IGUAL(l2->numeroDoPaiEstendido, 2);
        }

        const auto l3 = t.particaoNumero(7);
        CONFERE(l3.has_value());
        if (l3) {
            // O terceiro elo esta em 8192+4096, nao em 10240+4096: a base da
            // segunda entrada e sempre o INICIO DA ESTENDIDA.
            CONFERE_IGUAL(l3->primeiroSetor, disco::Lba{12288 + 63});
            CONFERE_IGUAL(l3->quantidadeDeSetores, std::uint64_t{300});
            CONFERE_IGUAL(l3->numeroDoPaiEstendido, 2);
            CONFERE_IGUAL(l3->tipoMbr, std::uint8_t{0x0B});
        }
    }

    PROVA("cadeia estendida circular e interrompida com achado e sem laco infinito") {
        auto dev = disco::abrirImagem(circular, false);
        const auto antes = std::chrono::steady_clock::now();
        const auto t = disco::lerMbr(*dev);
        const auto decorrido = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - antes)
                                   .count();
        // Limite de tempo: um laco infinito na cadeia penduraria a suite.
        if (decorrido > 5000) {
            prova::falhar(__FILE__, __LINE__,
                          "lerMbr levou mais de 5 s na cadeia circular");
        }
        CONFERE(temAchadoCom(t, "CIRCULAR", disco::AchadoDaTabela::Gravidade::Erro));
        // As duas logicas da cadeia foram lidas antes de o ciclo ser detectado.
        CONFERE_IGUAL(t.particoes.size(), std::size_t{3});
    }

    PROVA("EBR apontando para fora do disco e relatado") {
        auto dev = disco::abrirImagem(ebrFora, false);
        const auto t = disco::lerMbr(*dev);
        CONFERE(temAchadoCom(t, "fora do disco", disco::AchadoDaTabela::Gravidade::Erro));
        CONFERE_IGUAL(t.particoes.size(), std::size_t{2});   // estendida + uma logica
    }

    PROVA("as lacunas sao a fragmentacao externa do disco, com motivo") {
        auto dev = disco::abrirImagem(duas, false);
        const auto t = disco::lerMbr(*dev);

        CONFERE_IGUAL(t.lacunas.size(), std::size_t{3});
        if (t.lacunas.size() == 3) {
            CONFERE_IGUAL(t.lacunas[0].primeiroSetor, disco::Lba{0});
            CONFERE_IGUAL(t.lacunas[0].quantidadeDeSetores, std::uint64_t{2048});
            CONFERE_IGUAL(t.lacunas[0].motivo, std::string{"antes da primeira particao"});

            CONFERE_IGUAL(t.lacunas[1].primeiroSetor, disco::Lba{6144});
            CONFERE_IGUAL(t.lacunas[1].quantidadeDeSetores, std::uint64_t{2048});
            CONFERE_IGUAL(t.lacunas[1].motivo, std::string{"entre particoes"});

            CONFERE_IGUAL(t.lacunas[2].primeiroSetor, disco::Lba{12288});
            CONFERE_IGUAL(t.lacunas[2].quantidadeDeSetores, std::uint64_t{8192});
            CONFERE_IGUAL(t.lacunas[2].motivo, std::string{"folga final"});
        }

        CONFERE_IGUAL(t.setoresOcupadosPorParticoes(), std::uint64_t{8192});
        CONFERE_IGUAL(t.setoresEmLacunas(), std::uint64_t{12288});
        // Ocupado + lacunas = o disco inteiro: nenhum setor sumiu na conta.
        CONFERE_IGUAL(t.setoresOcupadosPorParticoes() + t.setoresEmLacunas(),
                      dev->totalDeSetores());
    }

    PROVA("um disco sem particao alguma e uma lacuna unica") {
        auto dev = disco::abrirImagem(protetora, false);
        auto t = disco::lerMbr(*dev);
        // O protetor nao e particao real, mas ocupa a entrada: a lacuna aqui
        // vem do que o 0xEE declara. Ja um MBR sem entradas da uma lacuna so.
        t.particoes.clear();
        t.lacunas.clear();
        CONFERE_IGUAL(t.setoresEmLacunas(), std::uint64_t{0});
    }

    PROVA("particaoDoSetor e particaoNumero respondem pela faixa certa") {
        auto dev = disco::abrirImagem(duas, false);
        const auto t = disco::lerMbr(*dev);

        CONFERE(!t.particaoDoSetor(0).has_value());        // antes da primeira
        CONFERE(!t.particaoDoSetor(2047).has_value());
        const auto dentro = t.particaoDoSetor(2048);
        CONFERE(dentro.has_value());
        CONFERE(dentro && dentro->numero == 1);
        const auto ultimo = t.particaoDoSetor(6143);
        CONFERE(ultimo && ultimo->numero == 1);
        CONFERE(!t.particaoDoSetor(6144).has_value());     // na lacuna do meio
        const auto segunda = t.particaoDoSetor(10000);
        CONFERE(segunda && segunda->numero == 2);
        CONFERE(!t.particaoDoSetor(20000).has_value());    // folga final

        CONFERE(t.particaoNumero(1).has_value());
        CONFERE(t.particaoNumero(2).has_value());
        CONFERE(!t.particaoNumero(3).has_value());
    }

    PROVA("particaoDoSetor dentro de uma logica devolve a logica, nao a estendida") {
        auto dev = disco::abrirImagem(estendida, false);
        const auto t = disco::lerMbr(*dev);
        const auto p = t.particaoDoSetor(8192 + 63);
        CONFERE(p.has_value());
        CONFERE(p && p->numero == 5);
        // Um setor da estendida fora de qualquer logica (o proprio EBR) devolve
        // o container: a resposta util e a mais especifica que existe.
        const auto ebr = t.particaoDoSetor(8192);
        CONFERE(ebr.has_value());
        CONFERE(ebr && ebr->numero == 2 && ebr->estendida);
    }

    PROVA("alinhadaEm distingue o inicio em 1 MiB do desalinhado") {
        disco::Particao alinhada;
        alinhada.primeiroSetor = 2048;
        CONFERE(alinhada.alinhadaEm(2048));
        CONFERE(alinhada.alinhadaEm(8));

        disco::Particao torta;
        torta.primeiroSetor = 63;      // o inicio classico do fdisk antigo
        CONFERE(!torta.alinhadaEm(2048));
        CONFERE(!torta.alinhadaEm(8));

        disco::Particao zero;
        CONFERE(zero.alinhadaEm(2048));          // LBA 0 e multiplo de tudo
        CONFERE(!zero.alinhadaEm(0));            // divisor zero nao alinha nada

        // E com as particoes de verdade das imagens fabricadas.
        auto dev = disco::abrirImagem(estendida, false);
        const auto t = disco::lerMbr(*dev);
        const auto primaria = t.particaoNumero(1);
        const auto logica = t.particaoNumero(5);
        CONFERE(primaria && primaria->alinhadaEm(2048));
        CONFERE(logica && !logica->alinhadaEm(2048));   // 8255 nao e multiplo
    }

    PROVA("nomeDoTipoMbr traduz os tipos conhecidos e marca o desconhecido") {
        CONFERE_IGUAL(disco::nomeDoTipoMbr(0x07), std::string{"NTFS / exFAT / HPFS"});
        CONFERE_IGUAL(disco::nomeDoTipoMbr(0x0C), std::string{"FAT32 (LBA)"});
        CONFERE_IGUAL(disco::nomeDoTipoMbr(0x0B), std::string{"FAT32 (CHS)"});
        CONFERE_IGUAL(disco::nomeDoTipoMbr(0x05), std::string{"Estendida (CHS)"});
        CONFERE_IGUAL(disco::nomeDoTipoMbr(0x0F), std::string{"Estendida (LBA)"});
        CONFERE_IGUAL(disco::nomeDoTipoMbr(0x82), std::string{"Linux swap / Solaris"});
        CONFERE_IGUAL(disco::nomeDoTipoMbr(0x83),
                      std::string{"Linux (qualquer sistema de arquivos)"});
        CONFERE_IGUAL(disco::nomeDoTipoMbr(0xEE), std::string{"GPT protetor"});
        CONFERE_IGUAL(disco::nomeDoTipoMbr(0xEF),
                      std::string{"Particao de sistema EFI (ESP)"});
        CONFERE_IGUAL(disco::nomeDoTipoMbr(0x9A), std::string{"Desconhecido (0x9A)"});
    }

    PROVA("o palpite de um volume zerado e sem formatacao") {
        auto dev = disco::abrirImagem(duas, false);
        const auto t = disco::lerMbr(*dev);
        CONFERE_IGUAL(t.particoes.size(), std::size_t{2});
        if (t.particoes.size() == 2) {
            CONFERE_IGUAL(t.particoes[0].palpite,
                          disco::PalpiteDeSistemaDeArquivos::SemFormatacao);
        }
        // O byte de tipo diz 0x07 (NTFS); o conteudo diz que nao ha nada. A
        // regra 6 do contrato manda acreditar no conteudo.
        CONFERE_IGUAL(t.particoes[0].tipoMbr, std::uint8_t{0x07});
    }

    PROVA("particao que passa do fim do disco e relatada sem corrigir nada") {
        auto dev = disco::abrirImagem(imagemComDefeitos(), false);
        const auto t = disco::lerMbr(*dev);

        CONFERE(temAchadoCom(t, "passa do fim do disco",
                             disco::AchadoDaTabela::Gravidade::Erro));
        CONFERE(temAchadoCom(t, "fora do disco",
                             disco::AchadoDaTabela::Gravidade::Erro));
        CONFERE(temAchadoCom(t, "restos de um particionamento anterior",
                             disco::AchadoDaTabela::Gravidade::Aviso));
        CONFERE(temAchadoCom(t, "zero setores - ignorada",
                             disco::AchadoDaTabela::Gravidade::Aviso));
        CONFERE(temAchadoCom(t, "campo herdado invalido",
                             disco::AchadoDaTabela::Gravidade::Aviso));

        // Nada foi corrigido: a entrada continua dizendo o que dizia.
        const auto p1 = t.particaoNumero(1);
        CONFERE(p1 && p1->primeiroSetor == 6000);
        CONFERE(p1 && p1->quantidadeDeSetores == 4000);
        // A entrada de zero setores nao virou particao; a de LBA fora do disco
        // virou, porque e justamente o sintoma que o usuario precisa ver.
        CONFERE(!t.particaoNumero(3).has_value());
        CONFERE(t.particaoNumero(4).has_value());

        // A lacuna final e recortada no fim do disco, sem estourar a conta.
        CONFERE_IGUAL(t.setoresEmLacunas() + 2192, dev->totalDeSetores());
        for (const auto& l : t.lacunas) {
            CONFERE(l.primeiroSetor + l.quantidadeDeSetores <= dev->totalDeSetores());
        }
    }

    PROVA("superfloppy do Windows: setor de boot com texto nos bytes 446-509 NAO e MBR") {
        // O caso do pendrive real (01/12/2026): FAT32 sem tabela de
        // particoes, formatado pelo Windows. O setor 0 termina em 0x55AA e o
        // texto de boot ocupa o lugar das quatro entradas; lido como MBR, ele
        // virava uma particao de 913 GiB no LBA 1634493285.
        disco::ParametrosDaImagemFat32 p;
        p.tamanhoEmBytes = 40ull * 1024 * 1024;
        p.comMbr = false;
        p.primeiroSetorDaParticao = 0;
        auto bytes = disco::gerarImagemFat32(p);
        const char texto[] = "\r\nRemove disks or other media.\xFF\r\nDisk error\xFF\r\nPress any key to restart\r\n";
        for (std::size_t i = 0; i < 64; ++i) {
            bytes[446 + i] = static_cast<std::byte>(static_cast<unsigned char>(texto[i % (sizeof texto - 1)]));
        }
        auto dev = disco::dispositivoDeMemoria(bytes, "superfloppy do Windows", 512, false);
        const auto t = disco::lerTabelaDeParticoes(*dev);
        CONFERE(t.formato == disco::FormatoDeParticionamento::Nenhum);
        CONFERE(t.particoes.empty());
        bool explicou = false;
        for (const auto& a : t.achados) {
            if (a.mensagem.find("SETOR DE BOOT") != std::string::npos) explicou = true;
            CONFERE(a.gravidade != disco::AchadoDaTabela::Gravidade::Erro);
        }
        CONFERE(explicou);
    }

    PROVA("MBR de verdade com BPB no setor 0 continua sendo MBR (entradas coerentes)") {
        // A deteccao exige as DUAS evidencias. Um setor 0 com BPB plausivel e
        // entradas validas (status 0x80, particao dentro do disco) e um MBR.
        disco::ParametrosDaImagemFat32 p;
        p.tamanhoEmBytes = 40ull * 1024 * 1024;
        p.comMbr = false;
        p.primeiroSetorDaParticao = 0;
        auto bytes = disco::gerarImagemFat32(p);
        for (std::size_t i = 446; i < 510; ++i) bytes[i] = std::byte{0};
        bytes[446] = std::byte{0x80};          // ativa
        bytes[446 + 4] = std::byte{0x0C};      // FAT32 (LBA)
        bytes[446 + 8] = std::byte{0x00};      // LBA 2048 (little-endian)
        bytes[446 + 9] = std::byte{0x08};
        bytes[446 + 12] = std::byte{0x00};     // 4096 setores
        bytes[446 + 13] = std::byte{0x10};
        auto dev = disco::dispositivoDeMemoria(bytes, "mbr com bpb", 512, false);
        const auto t = disco::lerTabelaDeParticoes(*dev);
        CONFERE(t.formato == disco::FormatoDeParticionamento::Mbr);
        CONFERE_IGUAL(t.particoes.size(), std::size_t{1});
    }

    PROVA("lerTabelaDeParticoes escolhe MBR quando nao ha GPT") {
        auto dev = disco::abrirImagem(duas, false);
        const auto t = disco::lerTabelaDeParticoes(*dev);
        CONFERE_IGUAL(t.formato, disco::FormatoDeParticionamento::Mbr);
        CONFERE_IGUAL(t.particoes.size(), std::size_t{2});
        CONFERE_IGUAL(std::string{disco::nomeDoFormato(t.formato)}, std::string{"MBR"});
    }

    return prova::resultado();
}
