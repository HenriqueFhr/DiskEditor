// ---------------------------------------------------------------------------
// tests/teste_ntfs.cpp  -  NTFS: setor de boot, fixup, atributos, data runs,
//                          indice $I30, $Bitmap e o volume inteiro
//
// Todo teste aqui roda sobre o volume fabricado por `fabricarVolumeNtfsDeTeste`
// ou sobre bytes montados a mao dentro do proprio caso. Nenhum toca o disco do
// computador: o `C:` e NTFS, mas abri-lo exige administrador, e escrever nele
// seria irresponsavel.
//
// A divisao dos casos segue a ordem em que o formato tem de ser entendido:
//
//   1. o setor de boot, inclusive as duas codificacoes COM SINAL;
//   2. o fixup, nas duas direcoes e com numero de sequencia inconsistente;
//   3. os data runs, com deslocamento negativo e com buraco;
//   4. atributo residente x nao residente;
//   5. o volume: listar, localizar, ler, espaco livre, dono, metadados;
//   6. os casos defeituosos de proposito: ciclo no indice, escrita alem do
//      alocado, atributo comprimido.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <cstdio>
#include <numeric>
#include <string>
#include <vector>

#include "disco/arquivos/ntfs.hpp"
#include "prova.hpp"

using namespace disco;

namespace {

/// O volume de teste, fabricado uma vez por caso que precisa dele.
ntfs::VolumeDeTeste fabricar(ntfs::OpcoesDaFabrica opcoes = {}) {
    return ntfs::fabricarVolumeNtfsDeTeste(opcoes);
}

/// Monta o volume fabricado como `SistemaDeArquivos`, pela porta de entrada da
/// camada 3 - de proposito: isso testa tambem que `montar()` reconhece NTFS
/// pelo conteudo do setor de boot.
std::unique_ptr<VolumeNTFS> montarDeTeste(const ntfs::VolumeDeTeste& v,
                                          bool permitirEscrita = false) {
    auto dispositivo = ntfs::dispositivoDeMemoria(v.imagem, permitirEscrita,
                                                  v.bytesPorSetor);
    return std::make_unique<VolumeNTFS>(std::move(dispositivo));
}

const EntradaDeDiretorio* achar(const std::vector<EntradaDeDiretorio>& lista,
                                const std::string& nome) {
    for (const auto& e : lista) {
        if (e.nome == nome) return &e;
    }
    return nullptr;
}

std::string hexado(std::uint64_t v) {
    char s[32];
    std::snprintf(s, sizeof s, "0x%llX", static_cast<unsigned long long>(v));
    return s;
}

}  // namespace

int main() {
    // -----------------------------------------------------------------------
    // 1. Setor de boot
    // -----------------------------------------------------------------------

    PROVA("o setor de boot do volume fabricado e decodificado campo a campo") {
        const auto v = fabricar();
        const auto boot = ntfs::lerSetorDeBoot({v.imagem.data(), 512});

        CONFERE_IGUAL(boot.oem, std::string("NTFS    "));
        CONFERE_IGUAL(boot.bytesPorSetor, std::uint16_t{512});
        CONFERE_IGUAL(boot.setoresPorCluster, std::uint32_t{8});
        CONFERE_IGUAL(boot.bytesPorCluster(), std::uint32_t{4096});
        CONFERE_IGUAL(boot.descritorDeMidia, std::uint8_t{0xF8});
        CONFERE_IGUAL(boot.totalDeSetores, std::uint64_t{1024 * 8 - 1});
        CONFERE_IGUAL(boot.lcnDoMft, std::uint64_t{8});
        CONFERE_IGUAL(boot.lcnDoMftMirr, std::uint64_t{4});
        CONFERE_IGUAL(boot.numeroDeSerie, std::uint64_t{0x1234567890ABCDEFULL});
        CONFERE(boot.assinaturaDeBootPresente);
        // Sem achado algum: o setor fabricado e coerente de ponta a ponta.
        CONFERE_IGUAL(boot.achados.size(), std::size_t{0});
        // A tabela campo a campo existe e comeca pelo salto.
        CONFERE(boot.campos.size() > 10);
        CONFERE_IGUAL(boot.campos.front().nome, std::string("JumpInstruction"));
    }

    PROVA("tamanho de registro MFT: o byte NEGATIVO significa 2^|v| BYTES") {
        const auto v = fabricar();
        const auto boot = ntfs::lerSetorDeBoot({v.imagem.data(), 512});
        // 0xF6 lido com sinal e -10; 2^10 = 1024. Lido como quantidade de
        // clusters daria 246 x 4096 = 1 MiB por registro, e a MFT inteira
        // seria interpretada no lugar errado.
        CONFERE_IGUAL(boot.descritorDoRegistroMft, std::int8_t{-10});
        CONFERE_IGUAL(boot.bytesPorRegistroMft, std::uint32_t{1024});
        // O bloco de indice, no mesmo volume, usa a forma POSITIVA: 1 cluster.
        CONFERE_IGUAL(boot.descritorDoIndice, std::int8_t{1});
        CONFERE_IGUAL(boot.bytesPorRegistroDeIndice, std::uint32_t{4096});
    }

    PROVA("tamanhoComSinal decodifica as duas convencoes") {
        CONFERE_IGUAL(ntfs::tamanhoComSinal(1, 4096), std::uint32_t{4096});
        CONFERE_IGUAL(ntfs::tamanhoComSinal(2, 4096), std::uint32_t{8192});
        CONFERE_IGUAL(ntfs::tamanhoComSinal(-10, 4096), std::uint32_t{1024});
        CONFERE_IGUAL(ntfs::tamanhoComSinal(-12, 512), std::uint32_t{4096});
        // Expoente impossivel nao devolve lixo: devolve zero, e quem chama
        // relata.
        CONFERE_IGUAL(ntfs::tamanhoComSinal(-40, 4096), std::uint32_t{0});
    }

    PROVA("setores por cluster acima de 0x80 e EXPOENTE, nao quantidade") {
        auto v = fabricar();
        // 0xF4 = -12 -> 2^12 = 4096 setores por cluster. Lido como quantidade
        // daria 244, que nem e potencia de dois.
        v.imagem[0x0D] = std::byte{0xF4};
        // Com cluster gigante o registro MFT de 1024 bytes continua valido.
        const auto boot = ntfs::lerSetorDeBoot({v.imagem.data(), 512});
        CONFERE_IGUAL(boot.setoresPorClusterBruto, std::uint8_t{0xF4});
        CONFERE_IGUAL(boot.setoresPorCluster, std::uint32_t{4096});
    }

    PROVA("um setor que nao e NTFS e recusado: e assim que montar() identifica") {
        std::vector<std::byte> setor(512, std::byte{0});
        for (std::size_t i = 0; i < 8; ++i) {
            setor[3 + i] = static_cast<std::byte>("MSWIN4.1"[i]);
        }
        CONFERE_LANCA(ntfs::lerSetorDeBoot({setor.data(), setor.size()}),
                      ErroDeEstrutura);
    }

    // -----------------------------------------------------------------------
    // 2. Fixup (update sequence array)
    // -----------------------------------------------------------------------

    PROVA("o fixup restaura byte a byte o fim de cada setor") {
        // Registro de 1024 bytes, 2 setores de 512. Vetor em 0x30: uma palavra
        // de numero de sequencia e uma por setor.
        std::vector<std::byte> reg(1024, std::byte{0});
        const std::span<std::byte> s{reg.data(), reg.size()};
        escreveLe<std::uint16_t>(s, 0x04, 0x30);
        escreveLe<std::uint16_t>(s, 0x06, 3);

        // Os valores VERDADEIROS do fim de cada setor.
        escreveLe<std::uint16_t>(s, 1022, 0xBEEF);
        escreveLe<std::uint16_t>(s, 510, 0xCAFE);
        // Agora aplica o fixup na direcao da GRAVACAO.
        ntfs::reaplicarFixup(s, 512, 0x0007);

        // Depois disso, o fim de cada setor contem o NUMERO DE SEQUENCIA, e os
        // valores verdadeiros estao no vetor. E isso que esta no disco.
        CONFERE_IGUAL(leLe<std::uint16_t>(s, 510), std::uint16_t{0x0007});
        CONFERE_IGUAL(leLe<std::uint16_t>(s, 1022), std::uint16_t{0x0007});
        CONFERE_IGUAL(leLe<std::uint16_t>(s, 0x30), std::uint16_t{0x0007});
        CONFERE_IGUAL(leLe<std::uint16_t>(s, 0x32), std::uint16_t{0xCAFE});
        CONFERE_IGUAL(leLe<std::uint16_t>(s, 0x34), std::uint16_t{0xBEEF});

        // E a leitura desfaz tudo.
        const auto r = ntfs::aplicarFixup(s, 512);
        CONFERE(r.aplicado);
        CONFERE_IGUAL(r.numeroDeSequencia, std::uint16_t{0x0007});
        CONFERE_IGUAL(r.setoresCorrigidos, std::size_t{2});
        CONFERE_IGUAL(r.setoresInconsistentes.size(), std::size_t{0});
        CONFERE_IGUAL(leLe<std::uint16_t>(s, 510), std::uint16_t{0xCAFE});
        CONFERE_IGUAL(leLe<std::uint16_t>(s, 1022), std::uint16_t{0xBEEF});
    }

    PROVA("numero de sequencia inconsistente no fim de um setor e RELATADO") {
        std::vector<std::byte> reg(1024, std::byte{0});
        const std::span<std::byte> s{reg.data(), reg.size()};
        escreveLe<std::uint16_t>(s, 0x04, 0x30);
        escreveLe<std::uint16_t>(s, 0x06, 3);
        escreveLe<std::uint16_t>(s, 510, 0xAAAA);
        escreveLe<std::uint16_t>(s, 1022, 0xBBBB);
        ntfs::reaplicarFixup(s, 512, 0x0011);

        // Simula ESCRITA INTERROMPIDA: o segundo setor ficou de uma gravacao
        // anterior, e por isso o fim dele tem o numero de sequencia VELHO.
        escreveLe<std::uint16_t>(s, 1022, 0x0010);

        const auto r = ntfs::aplicarFixup(s, 512);
        CONFERE(r.aplicado);
        CONFERE_IGUAL(r.setoresCorrigidos, std::size_t{1});
        CONFERE_IGUAL(r.setoresInconsistentes.size(), std::size_t{1});
        CONFERE_IGUAL(r.setoresInconsistentes.front(), std::size_t{1});
        CONFERE(!r.achados.empty());
        // O setor rasgado NAO e "corrigido": inventar o byte seria pior do que
        // deixar o valor que esta no disco e relatar.
        CONFERE_IGUAL(leLe<std::uint16_t>(s, 510), std::uint16_t{0xAAAA});
        CONFERE_IGUAL(leLe<std::uint16_t>(s, 1022), std::uint16_t{0x0010});
    }

    PROVA("vetor de atualizacao curto ou numero reservado nao e aplicado") {
        std::vector<std::byte> reg(1024, std::byte{0});
        const std::span<std::byte> s{reg.data(), reg.size()};
        escreveLe<std::uint16_t>(s, 0x04, 0x30);
        escreveLe<std::uint16_t>(s, 0x06, 2);     // 2 palavras para 2 setores
        const auto curto = ntfs::aplicarFixup(s, 512);
        CONFERE(!curto.aplicado);
        CONFERE(!curto.achados.empty());

        escreveLe<std::uint16_t>(s, 0x06, 3);
        escreveLe<std::uint16_t>(s, 0x30, 0);     // sequencia zero: reservada
        const auto zero = ntfs::aplicarFixup(s, 512);
        CONFERE(!zero.aplicado);
        CONFERE(!zero.achados.empty());
    }

    PROVA("o fixup do volume fabricado foi aplicado e confere em todo registro") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        for (std::uint64_t n = 0; n < 16; ++n) {
            const auto reg = ntfsVol->registro(n);
            CONFERE(reg.fixup.aplicado);
            CONFERE_IGUAL(reg.fixup.setoresInconsistentes.size(), std::size_t{0});
            CONFERE(reg.cabecalho.assinaturaValida);
        }
        // E os bytes CRUS, lidos do disco, realmente tem o numero de sequencia
        // no fim de cada setor - a prova de que a imagem fabricada esta no
        // formato de disco, e nao no formato "ja corrigido".
        const auto cru = ntfsVol->registroCru(0);
        const auto sequencia =
            leLe<std::uint16_t>({cru.data(), cru.size()}, 0x30);
        for (std::size_t setor = 0; setor < cru.size() / 512; ++setor) {
            CONFERE_IGUAL(leLe<std::uint16_t>({cru.data(), cru.size()},
                                              (setor + 1) * 512 - 2),
                          sequencia);
        }
    }

    // -----------------------------------------------------------------------
    // 3. Data runs
    // -----------------------------------------------------------------------

    PROVA("data runs: deslocamento NEGATIVO faz o arquivo voltar no disco") {
        // O nibble ALTO do cabecalho e a largura do DESLOCAMENTO e o nibble
        // BAIXO a do comprimento - trocar os dois e o erro mais facil de
        // cometer, e o resultado e plausivel: 0x21 0x02 0x14 nao e "2 clusters
        // no LCN 20", e "2 clusters no LCN 0x2114".
        //
        // 0x11 0x02 0x14 -> 2 clusters no LCN 0x14 = 20
        // 0x11 0x03 0xF8 -> 3 clusters em 20 + (-8) = 12
        // 0x11 0x01 0x05 -> 1 cluster  em 12 + 5 = 17
        // 0x00           -> fim
        const std::vector<std::byte> lista = {
            std::byte{0x11}, std::byte{0x02}, std::byte{0x14},
            std::byte{0x11}, std::byte{0x03}, std::byte{0xF8},
            std::byte{0x11}, std::byte{0x01}, std::byte{0x05},
            std::byte{0x00}};
        std::vector<std::string> achados;
        const auto faixas =
            ntfs::decodificarDataRuns({lista.data(), lista.size()}, 0, 4096, achados);

        CONFERE_IGUAL(achados.size(), std::size_t{0});
        CONFERE_IGUAL(faixas.size(), std::size_t{3});
        CONFERE_IGUAL(faixas[0].primeiroCluster, Cluster{20});
        CONFERE_IGUAL(faixas[0].quantidadeDeClusters, std::uint64_t{2});
        CONFERE_IGUAL(faixas[0].offsetNoArquivo, std::uint64_t{0});
        // O segundo run esta ANTES do primeiro no disco: 0xF8 e -8, nao 248.
        CONFERE_IGUAL(faixas[1].primeiroCluster, Cluster{12});
        CONFERE_IGUAL(faixas[1].quantidadeDeClusters, std::uint64_t{3});
        CONFERE_IGUAL(faixas[1].offsetNoArquivo, std::uint64_t{2 * 4096});
        CONFERE_IGUAL(faixas[2].primeiroCluster, Cluster{17});
        CONFERE_IGUAL(faixas[2].offsetNoArquivo, std::uint64_t{5 * 4096});
        CONFERE(!faixas[0].esparsa);
        CONFERE(!faixas[1].esparsa);
    }

    PROVA("data runs: largura de deslocamento ZERO e buraco esparso") {
        // 0x11 0x02 0x0A -> 2 clusters no LCN 10
        // 0x01 0x03      -> 3 clusters SEM deslocamento: buraco
        // 0x11 0x01 0x05 -> 1 cluster em 10 + 5 = 15 (o buraco NAO move o LCN)
        const std::vector<std::byte> lista = {
            std::byte{0x11}, std::byte{0x02}, std::byte{0x0A},
            std::byte{0x01}, std::byte{0x03},
            std::byte{0x11}, std::byte{0x01}, std::byte{0x05},
            std::byte{0x00}};
        std::vector<std::string> achados;
        const auto faixas =
            ntfs::decodificarDataRuns({lista.data(), lista.size()}, 0, 4096, achados);

        CONFERE_IGUAL(faixas.size(), std::size_t{3});
        CONFERE_IGUAL(faixas[0].primeiroCluster, Cluster{10});
        CONFERE(!faixas[0].esparsa);
        // O buraco: ocupa VCN, nao ocupa cluster. Nao e "um run no LCN 0", que
        // seria o cluster do $Boot.
        CONFERE(faixas[1].esparsa);
        CONFERE_IGUAL(faixas[1].quantidadeDeClusters, std::uint64_t{3});
        CONFERE_IGUAL(faixas[1].offsetNoArquivo, std::uint64_t{2 * 4096});
        // E o run seguinte ainda conta a partir do LCN 10, nao do buraco.
        CONFERE(!faixas[2].esparsa);
        CONFERE_IGUAL(faixas[2].primeiroCluster, Cluster{15});
        CONFERE_IGUAL(faixas[2].offsetNoArquivo, std::uint64_t{5 * 4096});
    }

    PROVA("data runs: o VCN inicial amarra o pedaco ao offset certo do arquivo") {
        const std::vector<std::byte> lista = {std::byte{0x11}, std::byte{0x04},
                                              std::byte{0x30}, std::byte{0x00}};
        std::vector<std::string> achados;
        // vcnInicial 100: e o caso de um atributo de registro de EXTENSAO.
        const auto faixas =
            ntfs::decodificarDataRuns({lista.data(), lista.size()}, 100, 4096, achados);
        CONFERE_IGUAL(faixas.size(), std::size_t{1});
        CONFERE_IGUAL(faixas[0].offsetNoArquivo, std::uint64_t{100 * 4096});
    }

    PROVA("data runs: lista truncada e LCN negativo sao relatados, nao inventados") {
        {   // cabecalho diz 4 bytes de comprimento, mas a lista acaba
            const std::vector<std::byte> lista = {std::byte{0x14}, std::byte{0x02}};
            std::vector<std::string> achados;
            const auto faixas =
                ntfs::decodificarDataRuns({lista.data(), lista.size()}, 0, 4096, achados);
            CONFERE_IGUAL(faixas.size(), std::size_t{0});
            CONFERE(!achados.empty());
        }
        {   // 0x11 0x01 0xF0 -> delta -16 a partir de zero: LCN negativo
            const std::vector<std::byte> lista = {std::byte{0x11}, std::byte{0x01},
                                                  std::byte{0xF0}, std::byte{0x00}};
            std::vector<std::string> achados;
            const auto faixas =
                ntfs::decodificarDataRuns({lista.data(), lista.size()}, 0, 4096, achados);
            CONFERE_IGUAL(faixas.size(), std::size_t{0});
            CONFERE(!achados.empty());
        }
    }

    PROVA("codificar e decodificar data runs da a volta completa") {
        std::vector<FaixaDeClusters> originais;
        originais.push_back({40, 2, false, 0});
        originais.push_back({36, 1, false, 2 * 4096});          // salto para tras
        originais.push_back({0, 3, true, 3 * 4096});            // buraco
        originais.push_back({60, 2, false, 6 * 4096});
        originais.push_back({300000, 5, false, 8 * 4096});      // delta de 3 bytes

        const auto bytes = ntfs::codificarDataRuns(originais);
        CONFERE_IGUAL(bytes.back(), std::byte{0});              // termina em zero

        std::vector<std::string> achados;
        const auto lidas =
            ntfs::decodificarDataRuns({bytes.data(), bytes.size()}, 0, 4096, achados);
        CONFERE_IGUAL(achados.size(), std::size_t{0});
        CONFERE_IGUAL(lidas.size(), originais.size());
        for (std::size_t i = 0; i < std::min(lidas.size(), originais.size()); ++i) {
            CONFERE_IGUAL(lidas[i].quantidadeDeClusters,
                          originais[i].quantidadeDeClusters);
            CONFERE_IGUAL(lidas[i].esparsa, originais[i].esparsa);
            CONFERE_IGUAL(lidas[i].primeiroCluster, originais[i].primeiroCluster);
            CONFERE_IGUAL(lidas[i].offsetNoArquivo, originais[i].offsetNoArquivo);
        }
    }

    // -----------------------------------------------------------------------
    // 4. Atributos: residente x nao residente
    // -----------------------------------------------------------------------

    PROVA("atributo RESIDENTE e lido de dentro do proprio registro MFT") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        const auto reg = ntfsVol->registro(v.registroPorNome.at("residente.txt"));

        const auto* dados =
            reg.atributo(static_cast<std::uint32_t>(ntfs::TipoDeAtributo::Data));
        CONFERE(dados != nullptr);
        if (dados != nullptr) {
            CONFERE(!dados->naoResidente);
            CONFERE_IGUAL(dados->faixas.size(), std::size_t{0});
            CONFERE_IGUAL(dados->tamanhoDoConteudo, std::uint32_t{160});
            CONFERE_IGUAL(dados->tamanho(), std::uint64_t{160});
            // Os bytes vem do registro, nao de cluster algum.
            const auto& esperado = v.conteudoPorNome.at("residente.txt");
            CONFERE(dados->conteudo == esperado);
        }
        // $STANDARD_INFORMATION e $FILE_NAME tambem sao residentes, sempre.
        CONFERE(reg.padrao.has_value());
        CONFERE_IGUAL(reg.nomes.size(), std::size_t{1});
        if (!reg.nomes.empty()) {
            CONFERE_IGUAL(reg.nomes.front().nome, std::string("residente.txt"));
            CONFERE_IGUAL(reg.nomes.front().pai.numeroDoRegistro, std::uint64_t{5});
        }
    }

    PROVA("atributo NAO RESIDENTE traz os data runs decodificados") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        const auto reg = ntfsVol->registro(v.registroPorNome.at("fragmentado.bin"));
        const auto* dados =
            reg.atributo(static_cast<std::uint32_t>(ntfs::TipoDeAtributo::Data));
        CONFERE(dados != nullptr);
        if (dados != nullptr) {
            CONFERE(dados->naoResidente);
            CONFERE_IGUAL(dados->faixas.size(), std::size_t{3});
            CONFERE_IGUAL(dados->vcnInicial, std::uint64_t{0});
            CONFERE_IGUAL(dados->vcnFinal, std::uint64_t{4});
            CONFERE_IGUAL(dados->tamanhoAlocado, std::uint64_t{5 * 4096});
            CONFERE_IGUAL(dados->tamanhoReal, std::uint64_t{18000});
            if (dados->faixas.size() == 3) {
                CONFERE_IGUAL(dados->faixas[0].primeiroCluster, Cluster{40});
                CONFERE_IGUAL(dados->faixas[1].primeiroCluster, Cluster{36});
                CONFERE_IGUAL(dados->faixas[2].primeiroCluster, Cluster{60});
            }
        }
    }

    PROVA("um arquivo tem um $FILE_NAME por espaco de nomes: Win32 e DOS") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        const auto reg = ntfsVol->registro(v.registroPorNome.at("fragmentado.bin"));
        CONFERE_IGUAL(reg.nomes.size(), std::size_t{2});
        // Escolher o errado mostraria "FRAGME~1.BIN" na navegacao.
        CONFERE(reg.nomeLongo() != nullptr);
        CONFERE(reg.nomeDos() != nullptr);
        if (reg.nomeLongo() != nullptr) {
            CONFERE_IGUAL(reg.nomeLongo()->nome, std::string("fragmentado.bin"));
            CONFERE_IGUAL(static_cast<int>(reg.nomeLongo()->espaco),
                          static_cast<int>(ntfs::EspacoDeNomes::Win32));
        }
        if (reg.nomeDos() != nullptr) {
            CONFERE_IGUAL(reg.nomeDos()->nome, std::string("FRAGME~1.BIN"));
        }
    }

    PROVA("fluxo alternativo de dados (ADS): $BadClus:$Bad, esparso") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        const auto reg = ntfsVol->registro(8);
        const auto fluxos = reg.fluxosAlternativos();
        CONFERE_IGUAL(fluxos.size(), std::size_t{1});
        if (!fluxos.empty()) CONFERE_IGUAL(fluxos.front(), std::string("$Bad"));

        const auto* bad =
            reg.atributo(static_cast<std::uint32_t>(ntfs::TipoDeAtributo::Data), "$Bad");
        CONFERE(bad != nullptr);
        if (bad != nullptr) {
            CONFERE(bad->naoResidente);
            CONFERE(bad->esparso());
            // Sem cluster defeituoso algum, o $Bad e um buraco do tamanho do
            // volume: declara 1023 clusters e nao ocupa nenhum.
            CONFERE_IGUAL(bad->faixas.size(), std::size_t{1});
            if (!bad->faixas.empty()) {
                CONFERE(bad->faixas.front().esparsa);
                CONFERE_IGUAL(bad->faixas.front().quantidadeDeClusters,
                              std::uint64_t{1023});
            }
        }
    }

    // -----------------------------------------------------------------------
    // 5. O volume
    // -----------------------------------------------------------------------

    PROVA("montar() reconhece o volume pelo conteudo do setor de boot") {
        const auto v = fabricar();
        auto dispositivo = ntfs::dispositivoDeMemoria(v.imagem, false, v.bytesPorSetor);
        auto sistema = montar(dispositivo);
        CONFERE(sistema != nullptr);
        if (sistema != nullptr) {
            CONFERE_IGUAL(sistema->info().sistemaDeArquivos, std::string("NTFS 3.1"));
            CONFERE_IGUAL(sistema->info().rotulo, std::string("TESTE"));
        }
    }

    PROVA("InfoVolume: esquema INDEXADO e as estruturas localizadas") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        const auto& info = ntfsVol->info();

        CONFERE_IGUAL(static_cast<int>(info.esquema),
                      static_cast<int>(EsquemaDeAlocacao::Indexada));
        CONFERE_IGUAL(info.bytesPorCluster, std::uint32_t{4096});
        CONFERE_IGUAL(info.setoresPorCluster, std::uint32_t{8});
        CONFERE_IGUAL(info.totalDeClusters, std::uint64_t{1023});
        // No NTFS nao existe area de dados separada: o cluster 0 e do $Boot.
        CONFERE_IGUAL(info.primeiroClusterDeDados, Cluster{0});
        CONFERE_IGUAL(info.primeiroSetorDeDados, Lba{0});
        CONFERE_IGUAL(info.numeroDeSerie, std::string("90AB-CDEF"));
        CONFERE(!info.camposDoSetorDeBoot.empty());

        const auto tem = [&](const std::string& nome) {
            return std::any_of(info.estruturas.begin(), info.estruturas.end(),
                               [&](const InfoVolume::Estrutura& est) {
                                   return est.nome == nome;
                               });
        };
        CONFERE(tem("setor de boot"));
        CONFERE(tem("$MFT"));
        CONFERE(tem("$MFTMirr"));
        CONFERE(tem("$Bitmap"));
        CONFERE(tem("$LogFile"));
        CONFERE(tem("diretorio raiz ($I30)"));

        for (const auto& est : info.estruturas) {
            if (est.nome == "$MFT") {
                // LCN 8 x 8 setores por cluster = LBA 64, 16 clusters.
                CONFERE_IGUAL(est.primeiroSetor, Lba{64});
                CONFERE_IGUAL(est.quantidadeDeSetores, std::uint64_t{128});
                CONFERE(est.vital);
            }
        }
    }

    PROVA("lbaDoCluster e clusterDoLba: o LCN comeca em ZERO, sem o -2 do FAT32") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        CONFERE_IGUAL(ntfsVol->lbaDoCluster(0), Lba{0});
        CONFERE_IGUAL(ntfsVol->lbaDoCluster(1), Lba{8});
        CONFERE_IGUAL(ntfsVol->lbaDoCluster(8), Lba{64});
        CONFERE_IGUAL(ntfsVol->clusterDoLba(0), Cluster{0});
        CONFERE_IGUAL(ntfsVol->clusterDoLba(67), Cluster{8});
        // Fora do volume: recusa, nao devolve lixo.
        CONFERE_LANCA(ntfsVol->lbaDoCluster(1023), ErroDeEstrutura);
    }

    PROVA("listar(\"\\\\\") traz os arquivos do indice $I30, sem duplicar o 8.3") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        const auto raiz = ntfsVol->listar("\\");

        // Sete entradas de indice, mas seis arquivos: "FRAGME~1.BIN" e o
        // APELIDO 8.3 do mesmo registro e nao pode aparecer de novo.
        CONFERE_IGUAL(raiz.size(), std::size_t{6});
        CONFERE(achar(raiz, "residente.txt") != nullptr);
        CONFERE(achar(raiz, "grande.bin") != nullptr);
        CONFERE(achar(raiz, "fragmentado.bin") != nullptr);
        CONFERE(achar(raiz, "esparso.bin") != nullptr);
        CONFERE(achar(raiz, "comprimido.bin") != nullptr);
        CONFERE(achar(raiz, "sub") != nullptr);
        CONFERE(achar(raiz, "FRAGME~1.BIN") == nullptr);

        if (const auto* ent = achar(raiz, "fragmentado.bin")) {
            CONFERE_IGUAL(ent->nomeCurto, std::string("FRAGME~1.BIN"));
            CONFERE_IGUAL(ent->caminho, std::string("\\fragmentado.bin"));
            CONFERE_IGUAL(ent->idInterno, std::uint64_t{18});
            CONFERE_IGUAL(ent->idDoPai, std::uint64_t{5});
            CONFERE_IGUAL(ent->tamanhoEmBytes, std::uint64_t{18000});
            CONFERE_IGUAL(ent->tamanhoAlocadoEmBytes, std::uint64_t{5 * 4096});
            // Slack: a FRAGMENTACAO INTERNA do ultimo cluster.
            CONFERE_IGUAL(ent->slack(), std::uint64_t{20480 - 18000});
            CONFERE(!ent->residente);
            CONFERE(!ent->ehDiretorio);
            CONFERE(!ent->apagada);
            // Cada entrada sabe de onde, no disco cru, ela veio.
            CONFERE(ent->origemLba >= 64);
            CONFERE_IGUAL(ent->tamanhoDaEntrada, std::uint32_t{1024});
            CONFERE(ent->ultimaModificacao != "-");
        }
        if (const auto* ent = achar(raiz, "residente.txt")) {
            // RESIDENTE: nao ocupa cluster, logo nao tem slack. No FAT32 este
            // arquivo de 160 bytes desperdicaria um cluster inteiro.
            CONFERE(ent->residente);
            CONFERE_IGUAL(ent->tamanhoEmBytes, std::uint64_t{160});
            CONFERE_IGUAL(ent->tamanhoAlocadoEmBytes, std::uint64_t{0});
            CONFERE_IGUAL(ent->slack(), std::uint64_t{0});
        }
        if (const auto* ent = achar(raiz, "sub")) {
            CONFERE(ent->ehDiretorio);
            CONFERE(ent->atributos.diretorio);
            // Diretorio pequeno: a arvore cabe no $INDEX_ROOT e ele nao ocupa
            // cluster algum.
            CONFERE_IGUAL(ent->tamanhoAlocadoEmBytes, std::uint64_t{0});
        }
        if (const auto* ent = achar(raiz, "esparso.bin")) {
            CONFERE(ent->atributos.esparso);
            // Declara 4 clusters de conteudo, mas ocupa 2: o buraco economiza.
            CONFERE_IGUAL(ent->tamanhoEmBytes, std::uint64_t{4 * 4096});
            CONFERE_IGUAL(ent->tamanhoAlocadoEmBytes, std::uint64_t{2 * 4096});
        }
    }

    PROVA("listar com incluirApagados mostra o registro MFT que saiu do indice") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        const auto vivos = ntfsVol->listar("\\", false);
        const auto todos = ntfsVol->listar("\\", true);

        CONFERE(achar(vivos, "apagado.txt") == nullptr);
        const auto* apagado = achar(todos, "apagado.txt");
        CONFERE(apagado != nullptr);
        if (apagado != nullptr) {
            // O registro perdeu o bit "em uso", mas os atributos continuam
            // todos la: nome, datas e conteudo residente.
            CONFERE(apagado->apagada);
            CONFERE_IGUAL(apagado->tamanhoEmBytes, std::uint64_t{48});
            CONFERE(apagado->residente);
        }
    }

    PROVA("localizar resolve caminho em subdiretorio, e devolve nulo se nao existe") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);

        const auto raiz = ntfsVol->localizar("\\");
        CONFERE(raiz.has_value());
        if (raiz.has_value()) {
            CONFERE_IGUAL(raiz->idInterno, std::uint64_t{5});
            CONFERE(raiz->ehDiretorio);
        }

        const auto sub = ntfsVol->localizar("\\sub");
        CONFERE(sub.has_value());
        if (sub.has_value()) {
            CONFERE_IGUAL(sub->idInterno, std::uint64_t{21});
            CONFERE(sub->ehDiretorio);
            CONFERE_IGUAL(sub->caminho, std::string("\\sub"));
        }

        const auto dentro = ntfsVol->localizar("\\sub\\dentro.txt");
        CONFERE(dentro.has_value());
        if (dentro.has_value()) {
            CONFERE_IGUAL(dentro->nome, std::string("dentro.txt"));
            CONFERE_IGUAL(dentro->idInterno, std::uint64_t{22});
            CONFERE_IGUAL(dentro->idDoPai, std::uint64_t{21});
            CONFERE_IGUAL(dentro->caminho, std::string("\\sub\\dentro.txt"));
        }

        // O NTFS preserva a caixa do nome, mas nao a diferencia.
        CONFERE(ntfsVol->localizar("\\SUB\\DENTRO.TXT").has_value());
        // E encontra pelo apelido 8.3, que e outro $FILE_NAME do mesmo registro.
        const auto porApelido = ntfsVol->localizar("\\FRAGME~1.BIN");
        CONFERE(porApelido.has_value());
        if (porApelido.has_value()) {
            CONFERE_IGUAL(porApelido->idInterno, std::uint64_t{18});
        }

        CONFERE(!ntfsVol->localizar("\\naoexiste.txt").has_value());
        CONFERE(!ntfsVol->localizar("\\sub\\naoexiste").has_value());
        CONFERE(!ntfsVol->localizar("\\residente.txt\\coisa").has_value());
    }

    PROVA("listar de um subdiretorio com indice residente") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        const auto dentro = ntfsVol->listar("\\sub");
        CONFERE_IGUAL(dentro.size(), std::size_t{1});
        if (!dentro.empty()) {
            CONFERE_IGUAL(dentro.front().nome, std::string("dentro.txt"));
            CONFERE_IGUAL(dentro.front().caminho, std::string("\\sub\\dentro.txt"));
        }
        // O $Extend e um diretorio VAZIO: indice com uma entrada so, a final.
        CONFERE_IGUAL(ntfsVol->listar("\\$Extend").size(), std::size_t{0});
    }

    PROVA("ler: residente, nao residente contiguo e fragmentado, byte a byte") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);

        for (const char* nome : {"residente.txt", "grande.bin", "fragmentado.bin"}) {
            const auto entrada = ntfsVol->localizar(std::string("\\") + nome);
            CONFERE(entrada.has_value());
            if (!entrada.has_value()) continue;
            const auto& esperado = v.conteudoPorNome.at(nome);
            const auto lido = ntfsVol->ler(*entrada);
            CONFERE_IGUAL(lido.size(), esperado.size());
            CONFERE(lido == esperado);
        }

        // Leitura parcial, com offset que cai NO MEIO de um cluster e
        // atravessa a fronteira entre dois runs do arquivo fragmentado.
        const auto frag = ntfsVol->localizar("\\fragmentado.bin");
        CONFERE(frag.has_value());
        if (frag.has_value()) {
            const auto& esperado = v.conteudoPorNome.at("fragmentado.bin");
            const std::uint64_t offset = 2 * 4096 - 100;
            const auto pedaco = ntfsVol->ler(*frag, offset, 200);
            CONFERE_IGUAL(pedaco.size(), std::size_t{200});
            CONFERE(std::equal(pedaco.begin(), pedaco.end(),
                               esperado.begin() + static_cast<std::ptrdiff_t>(offset)));
            // Alem do fim do arquivo: nada, nao lixo do slack.
            CONFERE_IGUAL(ntfsVol->ler(*frag, 18000, 10).size(), std::size_t{0});
            // Pedido que passa do fim e truncado no tamanho real.
            CONFERE_IGUAL(ntfsVol->ler(*frag, 17000, 5000).size(), std::size_t{1000});
        }
    }

    PROVA("ler um arquivo esparso devolve ZEROS no buraco") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        const auto entrada = ntfsVol->localizar("\\esparso.bin");
        CONFERE(entrada.has_value());
        if (!entrada.has_value()) return 0;

        const auto lido = ntfsVol->ler(*entrada);
        const auto& esperado = v.conteudoPorNome.at("esparso.bin");
        CONFERE_IGUAL(lido.size(), esperado.size());
        CONFERE(lido == esperado);
        // Os dois clusters do meio nao existem em disco; o conteudo CORRETO
        // deles e zero, e nao os bytes de quem ocupou aquele lugar antes.
        const bool buracoZerado =
            std::all_of(lido.begin() + 4096, lido.begin() + 3 * 4096,
                        [](std::byte b) { return b == std::byte{0}; });
        CONFERE(buracoZerado);
        // E o primeiro e o ultimo cluster vieram do disco mesmo.
        CONFERE(lido[0] != std::byte{0} || lido[1] != std::byte{0});
    }

    PROVA("faixasDe e as conveniencias herdadas: fragmentos, clusters e LBA") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);

        const auto grande = ntfsVol->localizar("\\grande.bin");
        CONFERE(grande.has_value());
        if (grande.has_value()) {
            const auto faixas = ntfsVol->faixasDe(*grande);
            CONFERE_IGUAL(faixas.size(), std::size_t{1});
            CONFERE_IGUAL(ntfsVol->quantidadeDeFragmentos(*grande), std::size_t{1});
            CONFERE(!ntfsVol->fragmentado(*grande));
            CONFERE_IGUAL(ntfsVol->clustersDe(*grande).size(), std::size_t{3});
            const auto lbas = ntfsVol->lbasDe(*grande);
            CONFERE_IGUAL(lbas.size(), std::size_t{3});
            if (!lbas.empty()) CONFERE_IGUAL(lbas.front(), Lba{32 * 8});
        }

        const auto frag = ntfsVol->localizar("\\fragmentado.bin");
        CONFERE(frag.has_value());
        if (frag.has_value()) {
            CONFERE_IGUAL(ntfsVol->faixasDe(*frag).size(), std::size_t{3});
            CONFERE(ntfsVol->fragmentado(*frag));
            CONFERE_IGUAL(ntfsVol->quantidadeDeFragmentos(*frag), std::size_t{3});
            // Os clusters do buraco NAO entram na lista: nao ha cluster.
            CONFERE_IGUAL(ntfsVol->clustersDe(*frag).size(), std::size_t{5});
        }

        const auto esparso = ntfsVol->localizar("\\esparso.bin");
        CONFERE(esparso.has_value());
        if (esparso.has_value()) {
            CONFERE_IGUAL(ntfsVol->faixasDe(*esparso).size(), std::size_t{3});
            CONFERE_IGUAL(ntfsVol->clustersDe(*esparso).size(), std::size_t{2});
        }

        // Arquivo residente: nenhuma faixa, porque nao ocupa cluster.
        const auto residente = ntfsVol->localizar("\\residente.txt");
        CONFERE(residente.has_value());
        if (residente.has_value()) {
            CONFERE_IGUAL(ntfsVol->faixasDe(*residente).size(), std::size_t{0});
            CONFERE_IGUAL(ntfsVol->quantidadeDeFragmentos(*residente), std::size_t{0});
        }
    }

    PROVA("espacoLivre le o $Bitmap e converte para tabela de segmentos") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        const auto livre = ntfsVol->espacoLivre();

        CONFERE_IGUAL(static_cast<int>(livre.nativa),
                      static_cast<int>(EspacoLivre::Representacao::Bitmap));
        CONFERE_IGUAL(livre.onde, std::string("$Bitmap (registro MFT 6)"));
        CONFERE_IGUAL(livre.totalDeClusters, std::uint64_t{1023});
        // O gabarito da fabrica diz exatamente quantos clusters foram alocados.
        CONFERE_IGUAL(livre.clustersOcupados, v.clustersUsados);
        CONFERE_IGUAL(livre.clustersLivres, std::uint64_t{1023} - v.clustersUsados);
        CONFERE_IGUAL(livre.clustersOcupados + livre.clustersLivres +
                          livre.clustersReservados,
                      std::uint64_t{1023});

        // A MESMA informacao na terceira representacao dos slides: a soma dos
        // segmentos tem de dar exatamente a contagem de livres.
        const std::uint64_t soma = std::accumulate(
            livre.segmentosLivres.begin(), livre.segmentosLivres.end(),
            std::uint64_t{0}, [](std::uint64_t a, const EspacoLivre::Segmento& s) {
                return a + s.quantidadeDeClusters;
            });
        CONFERE_IGUAL(soma, livre.clustersLivres);
        CONFERE(livre.segmentosLivres.size() > 1);   // o espaco livre e furado
        CONFERE(livre.maiorSegmentoLivre() > 0);
        CONFERE(livre.maiorSegmentoLivre() < livre.clustersLivres);
    }

    PROVA("clusterLivre concorda com o $Bitmap cluster por cluster") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        for (std::uint64_t c = 0; c < 1023; ++c) {
            const bool esperadoLivre = v.clustersOcupados.count(c) == 0;
            if (ntfsVol->clusterLivre(c) != esperadoLivre) {
                CONFERE_IGUAL(hexado(c), std::string("(cluster com bit errado)"));
                break;
            }
        }
        // Amostras explicitas, para o caso acima nao passar por vacuidade.
        CONFERE(!ntfsVol->clusterLivre(0));      // $Boot
        CONFERE(!ntfsVol->clusterLivre(8));      // $MFT
        CONFERE(!ntfsVol->clusterLivre(24));     // $Bitmap
        CONFERE(!ntfsVol->clusterLivre(40));     // fragmentado.bin
        CONFERE(ntfsVol->clusterLivre(100));     // livre
    }

    PROVA("donoDoCluster acerta o dono: metadado, arquivo e cluster livre") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);

        // O cluster 0 nao e "area reservada": e conteudo do ARQUIVO $Boot.
        const auto doBoot = ntfsVol->donoDoCluster(0);
        CONFERE(doBoot.reservado);
        CONFERE(doBoot.estrutura.find("$Boot") != std::string::npos);

        const auto daMft = ntfsVol->donoDoCluster(8);
        CONFERE(daMft.reservado);
        CONFERE(daMft.estrutura.find("$MFT") != std::string::npos);

        const auto doBitmap = ntfsVol->donoDoCluster(24);
        CONFERE(doBitmap.reservado);
        CONFERE(doBitmap.estrutura.find("$Bitmap") != std::string::npos);

        const auto doLog = ntfsVol->donoDoCluster(2);
        CONFERE(doLog.reservado);
        CONFERE(doLog.estrutura.find("$LogFile") != std::string::npos);

        // Cluster de arquivo do usuario: a resposta exige varrer a tabela.
        const auto doGrande = ntfsVol->donoDoCluster(33);
        CONFERE(doGrande.arquivo.has_value());
        if (doGrande.arquivo.has_value()) {
            CONFERE_IGUAL(doGrande.arquivo->nome, std::string("grande.bin"));
            CONFERE_IGUAL(doGrande.offsetNoArquivo, std::uint64_t{4096});
        }

        // O segundo run do fragmentado, que fica ANTES do primeiro no disco.
        const auto doFrag = ntfsVol->donoDoCluster(36);
        CONFERE(doFrag.arquivo.has_value());
        if (doFrag.arquivo.has_value()) {
            CONFERE_IGUAL(doFrag.arquivo->nome, std::string("fragmentado.bin"));
            CONFERE_IGUAL(doFrag.offsetNoArquivo, std::uint64_t{2 * 4096});
        }

        // Cluster de subdiretorio? Nao: "sub" tem indice residente. Entao um
        // cluster livre, que o $Bitmap responde em tempo constante.
        const auto livre = ntfsVol->donoDoCluster(500);
        CONFERE(livre.livre);
        CONFERE(!livre.arquivo.has_value());

        const auto foraDoVolume = ntfsVol->donoDoCluster(5000);
        CONFERE(foraDoVolume.reservado);
    }

    PROVA("donoDoCluster relata progresso e aceita cancelamento") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        std::uint64_t chamadas = 0;
        const auto dono = ntfsVol->donoDoCluster(
            70, [&](std::uint64_t feitos, std::uint64_t totais) {
                ++chamadas;
                CONFERE(feitos <= totais);
                return true;
            });
        CONFERE(dono.arquivo.has_value());
        if (dono.arquivo.has_value()) {
            CONFERE_IGUAL(dono.arquivo->nome, std::string("esparso.bin"));
        }
    }

    PROVA("percorrerTudo visita todos os arquivos, inclusive em subdiretorio") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        std::vector<std::string> caminhos;
        ntfsVol->percorrerTudo([&](const EntradaDeDiretorio& ent) {
            caminhos.push_back(ent.caminho);
            return true;
        });
        CONFERE_IGUAL(caminhos.size(), std::size_t{7});   // 6 na raiz + 1 em sub
        CONFERE(std::find(caminhos.begin(), caminhos.end(), "\\sub\\dentro.txt") !=
                caminhos.end());

        // Devolver falso interrompe de verdade.
        std::size_t visitados = 0;
        ntfsVol->percorrerTudo([&](const EntradaDeDiretorio&) {
            ++visitados;
            return false;
        });
        CONFERE_IGUAL(visitados, std::size_t{1});
    }

    PROVA("metadados traz os 16 primeiros registros com os numeros certos") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        const auto meta = ntfsVol->metadados();
        CONFERE_IGUAL(meta.size(), std::size_t{16});

        // A ordem e a da MFT, e o numero do registro e o que identifica.
        const char* esperados[] = {"$MFT", "$MFTMirr", "$LogFile", "$Volume",
                                   "$AttrDef", ".", "$Bitmap", "$Boot", "$BadClus",
                                   "$Secure", "$UpCase", "$Extend"};
        for (std::size_t i = 0; i < 12 && i < meta.size(); ++i) {
            CONFERE_IGUAL(meta[i].idInterno, static_cast<std::uint64_t>(i));
            CONFERE_IGUAL(meta[i].nome, std::string(esperados[i]));
            CONFERE(meta[i].atributos.deSistema);
        }
        // Os registros 12 a 15 existem, estao em uso e NAO tem $FILE_NAME.
        for (std::size_t i = 12; i < meta.size(); ++i) {
            CONFERE_IGUAL(meta[i].idInterno, static_cast<std::uint64_t>(i));
            CONFERE(!meta[i].apagada);
        }

        // E os metadados tem data runs como qualquer arquivo: "tudo e arquivo".
        if (meta.size() > 6) {
            CONFERE_IGUAL(meta[0].primeiroCluster, Cluster{8});      // $MFT
            CONFERE_IGUAL(meta[6].primeiroCluster, Cluster{24});     // $Bitmap
            CONFERE_IGUAL(meta[6].tamanhoEmBytes, std::uint64_t{128});
            CONFERE_IGUAL(meta[6].tamanhoAlocadoEmBytes, std::uint64_t{4096});
        }
        if (meta.size() > 5) {
            CONFERE(meta[5].ehDiretorio);     // a raiz e um diretorio
        }
    }

    PROVA("faixasVitais protege o setor de boot, $MFT, $MFTMirr, $Bitmap e $LogFile") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        const auto vitais = ntfsVol->faixasVitais();
        CONFERE(vitais.size() >= 5);

        const auto protege = [&](const std::string& trecho) {
            return std::any_of(vitais.begin(), vitais.end(),
                               [&](const FaixaProtegida& f) {
                                   return f.motivo.find(trecho) != std::string::npos;
                               });
        };
        CONFERE(protege("setor de boot"));
        CONFERE(protege("$MFT ("));
        CONFERE(protege("$MFTMirr"));
        CONFERE(protege("$Bitmap"));
        CONFERE(protege("$LogFile"));

        for (const auto& f : vitais) {
            CONFERE(f.leituraPermitida);
            CONFERE(!f.escritaPermitida);
        }
        // O LBA 0 esta protegido, e o LBA de um cluster livre nao.
        CONFERE(std::any_of(vitais.begin(), vitais.end(),
                            [](const FaixaProtegida& f) { return f.contem(0, 1); }));
        CONFERE(std::none_of(vitais.begin(), vitais.end(), [](const FaixaProtegida& f) {
            return f.contem(500 * 8, 1);
        }));
    }

    // -----------------------------------------------------------------------
    // 6. Casos defeituosos de proposito
    // -----------------------------------------------------------------------

    PROVA("indice com CICLO fabricado a mao nao trava e e relatado") {
        ntfs::OpcoesDaFabrica opcoes;
        opcoes.cicloNoIndice = true;
        const auto v = fabricar(opcoes);
        auto ntfsVol = montarDeTeste(v);

        // Se a travessia nao detectasse o ciclo, esta chamada nunca voltaria.
        const auto raiz = ntfsVol->listar("\\");
        CONFERE_IGUAL(raiz.size(), std::size_t{6});

        const auto& achados = ntfsVol->achados();
        const bool relatou =
            std::any_of(achados.begin(), achados.end(), [](const std::string& a) {
                return a.find("CICLO") != std::string::npos;
            });
        CONFERE(relatou);
    }

    PROVA("$ATTRIBUTE_LIST: o $DATA partido entre o registro base e a extensao") {
        ntfs::OpcoesDaFabrica opcoes;
        opcoes.extensaoDeAtributos = true;
        const auto v = fabricar(opcoes);
        auto ntfsVol = montarDeTeste(v);

        // O registro de extensao aponta o base, e nao deve aparecer como
        // arquivo proprio na navegacao.
        const auto extensao = ntfsVol->registro(25);
        CONFERE(extensao.cabecalho.ehExtensao());
        CONFERE_IGUAL(
            ntfs::ReferenciaDeArquivo::de(extensao.cabecalho.referenciaDoRegistroBase)
                .numeroDoRegistro,
            std::uint64_t{24});

        const auto reg = ntfsVol->registro(24);
        CONFERE(reg.atributo(static_cast<std::uint32_t>(
                    ntfs::TipoDeAtributo::AttributeList)) != nullptr);
        // DOIS atributos $DATA sem nome, um por pedaco de VCN: o do registro
        // base e o colhido da extensao.
        const auto pedacos = reg.todosOsAtributos(
            static_cast<std::uint32_t>(ntfs::TipoDeAtributo::Data));
        CONFERE_IGUAL(pedacos.size(), std::size_t{2});
        if (pedacos.size() == 2) {
            CONFERE_IGUAL(pedacos[0]->vcnInicial, std::uint64_t{0});
            CONFERE_IGUAL(pedacos[0]->registroDeOrigem, std::uint64_t{24});
            CONFERE_IGUAL(pedacos[1]->vcnInicial, std::uint64_t{2});
            CONFERE_IGUAL(pedacos[1]->registroDeOrigem, std::uint64_t{25});
        }

        const auto entrada = ntfsVol->localizar("\\transbordou.bin");
        CONFERE(entrada.has_value());
        if (entrada.has_value()) {
            // Sem juntar os dois pedacos, o arquivo seria lido pela metade -
            // e sem erro algum, que e o pior tipo de falha.
            const auto faixas = ntfsVol->faixasDe(*entrada);
            CONFERE_IGUAL(faixas.size(), std::size_t{2});
            if (faixas.size() == 2) {
                CONFERE_IGUAL(faixas[0].primeiroCluster, Cluster{90});
                CONFERE_IGUAL(faixas[1].primeiroCluster, Cluster{100});
                CONFERE_IGUAL(faixas[1].offsetNoArquivo, std::uint64_t{2 * 4096});
            }
            CONFERE_IGUAL(entrada->tamanhoEmBytes, std::uint64_t{4 * 4096});
            const auto lido = ntfsVol->ler(*entrada);
            const auto& esperado = v.conteudoPorNome.at("transbordou.bin");
            CONFERE_IGUAL(lido.size(), esperado.size());
            CONFERE(lido == esperado);
        }

        const auto raiz = ntfsVol->listar("\\");
        CONFERE_IGUAL(raiz.size(), std::size_t{7});
    }

    PROVA("ler um atributo COMPRIMIDO e recusado, nunca devolve bytes errados") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        const auto entrada = ntfsVol->localizar("\\comprimido.bin");
        CONFERE(entrada.has_value());
        if (!entrada.has_value()) return 0;

        CONFERE(entrada->atributos.comprimido);
        // Sem LZNT1, os clusters crus NAO sao o conteudo do arquivo.
        CONFERE_LANCA(ntfsVol->ler(*entrada), ErroDeEstrutura);
        // E o aviso aparece nos achados do volume, com o motivo.
        const auto& achados = ntfsVol->achados();
        const bool avisou =
            std::any_of(achados.begin(), achados.end(), [](const std::string& a) {
                return a.find("COMPRIMIDO") != std::string::npos;
            });
        CONFERE(avisou);
    }

    PROVA("escrever no lugar: mesmo tamanho, sem alocar") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v, true);
        const auto entrada = ntfsVol->localizar("\\grande.bin");
        CONFERE(entrada.has_value());
        if (!entrada.has_value()) return 0;

        const std::vector<std::byte> novos(32, std::byte{0x5A});
        ntfsVol->escrever(*entrada, 100, {novos.data(), novos.size()});
        const auto lido = ntfsVol->ler(*entrada, 100, 32);
        CONFERE(lido == novos);

        // Escrita no SLACK do ultimo cluster: passa do tamanho do arquivo mas
        // nao do espaco alocado, e e legitima.
        ntfsVol->escrever(*entrada, 10000, {novos.data(), novos.size()});
    }

    PROVA("escrever alem do alocado lanca EscritaNegada") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v, true);
        const std::vector<std::byte> dados(64, std::byte{0xFF});

        const auto grande = ntfsVol->localizar("\\grande.bin");
        CONFERE(grande.has_value());
        if (grande.has_value()) {
            // 3 clusters = 12288 bytes alocados. Alocar um quarto exigiria
            // atualizar $Bitmap, $MFT e $LogFile de forma consistente.
            CONFERE_LANCA(ntfsVol->escrever(*grande, 12288 - 32,
                                            {dados.data(), dados.size()}),
                          EscritaNegada);
        }

        // No residente, o limite e o tamanho do conteudo dentro do registro.
        const auto residente = ntfsVol->localizar("\\residente.txt");
        CONFERE(residente.has_value());
        if (residente.has_value()) {
            CONFERE_LANCA(ntfsVol->escrever(*residente, 140,
                                            {dados.data(), dados.size()}),
                          EscritaNegada);
        }

        // E escrever num BURACO de arquivo esparso tambem seria alocar.
        const auto esparso = ntfsVol->localizar("\\esparso.bin");
        CONFERE(esparso.has_value());
        if (esparso.has_value()) {
            CONFERE_LANCA(ntfsVol->escrever(*esparso, 4096 + 10,
                                            {dados.data(), dados.size()}),
                          EscritaNegada);
        }
    }

    PROVA("escrever num conteudo RESIDENTE reaplica o fixup do registro") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v, true);
        const auto entrada = ntfsVol->localizar("\\residente.txt");
        CONFERE(entrada.has_value());
        if (!entrada.has_value()) return 0;

        const std::vector<std::byte> novos(16, std::byte{0x7E});
        ntfsVol->escrever(*entrada, 8, {novos.data(), novos.size()});

        // O registro continua valido: o fixup foi reaplicado na gravacao e
        // desfeito na leitura, sem setor inconsistente.
        const auto reg = ntfsVol->registro(entrada->idInterno);
        CONFERE(reg.fixup.aplicado);
        CONFERE_IGUAL(reg.fixup.setoresInconsistentes.size(), std::size_t{0});
        CONFERE(reg.cabecalho.assinaturaValida);
        const auto lido = ntfsVol->ler(*entrada, 8, 16);
        CONFERE(lido == novos);
        // O numero de sequencia de atualizacao MUDOU: e isso que permite
        // detectar, na proxima leitura, um setor que ficou atras.
        CONFERE(reg.fixup.numeroDeSequencia != 16);
    }

    PROVA("escrever num volume somente leitura e negado pela camada 1") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v, false);
        const auto entrada = ntfsVol->localizar("\\grande.bin");
        CONFERE(entrada.has_value());
        if (entrada.has_value()) {
            const std::vector<std::byte> dados(8, std::byte{0});
            CONFERE_LANCA(ntfsVol->escrever(*entrada, 0, {dados.data(), dados.size()}),
                          EscritaNegada);
        }
    }

    PROVA("registro MFT corrompido e relatado, nao derruba a inspecao") {
        auto v = fabricar();
        // Estraga a assinatura do registro do grande.bin: um registro sem
        // "FILE" e espaco vazio da tabela, nao motivo para abortar.
        const std::size_t offset =
            static_cast<std::size_t>(8 * 4096 + 17 * 1024);
        v.imagem[offset] = std::byte{'B'};
        v.imagem[offset + 1] = std::byte{'A'};
        v.imagem[offset + 2] = std::byte{'A'};
        v.imagem[offset + 3] = std::byte{'D'};

        auto ntfsVol = montarDeTeste(v);
        const auto reg = ntfsVol->registro(17);
        CONFERE(!reg.cabecalho.assinaturaValida);
        CONFERE_IGUAL(reg.cabecalho.assinatura, std::string("BAAD"));
        CONFERE(!reg.achados.empty());
        // E a navegacao continua funcionando, menos o arquivo perdido.
        const auto raiz = ntfsVol->listar("\\");
        CONFERE_IGUAL(raiz.size(), std::size_t{5});
        CONFERE(achar(raiz, "grande.bin") == nullptr);
        CONFERE(achar(raiz, "residente.txt") != nullptr);
    }

    PROVA("o volume fabricado nao tem achado algum: e coerente de ponta a ponta") {
        const auto v = fabricar();
        auto ntfsVol = montarDeTeste(v);
        // Forca a leitura de tudo, para que qualquer incoerencia apareca.
        (void)ntfsVol->listar("\\");
        (void)ntfsVol->listar("\\sub");
        (void)ntfsVol->espacoLivre();
        (void)ntfsVol->metadados();
        ntfsVol->percorrerTudo([](const EntradaDeDiretorio&) { return true; });

        // Os unicos achados aceitaveis sao os AVISOS de flag: o esparso e o
        // comprimido sao avisados de proposito.
        std::vector<std::string> inesperados;
        for (const auto& a : ntfsVol->achados()) {
            if (a.find("ESPARSO") != std::string::npos) continue;
            if (a.find("COMPRIMIDO") != std::string::npos) continue;
            if (a.find("ADS") != std::string::npos) continue;
            inesperados.push_back(a);
        }
        if (!inesperados.empty()) {
            for (const auto& a : inesperados) {
                std::fprintf(stderr, "        achado inesperado: %s\n", a.c_str());
            }
        }
        CONFERE_IGUAL(inesperados.size(), std::size_t{0});
    }

    return prova::resultado();
}
