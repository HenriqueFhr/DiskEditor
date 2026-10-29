// ---------------------------------------------------------------------------
// tests/teste_cache.cpp  -  o cache de setores como memoria virtual
//
// Os testes trabalham sobre uma imagem fabricada aqui mesmo, em que CADA SETOR
// e preenchido com o proprio numero de LBA repetido. Assim qualquer leitura e
// verificavel byte a byte, e uma moldura que devolva o bloco errado nao passa
// despercebida.
//
// As sequencias de referencia sao montadas a mao para que a VITIMA de cada
// politica seja previsivel - inclusive o caso classico em que FIFO e LRU
// divergem, que e o que mostra que as duas politicas sao de fato diferentes e
// nao dois nomes para o mesmo codigo.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include "disco/dispositivo/cache_setores.hpp"
#include "prova.hpp"

namespace {

constexpr std::size_t kBps = 512;

/// Conteudo canonico do setor: o proprio LBA, repetido ate encher o setor.
std::vector<std::byte> setorEsperado(disco::Lba lba, std::size_t bps = kBps) {
    std::vector<std::byte> setor(bps);
    for (std::size_t i = 0; i < bps; ++i) {
        const auto deslocamento = static_cast<unsigned>((i % 8) * 8);
        setor[i] = static_cast<std::byte>((lba >> deslocamento) & 0xFFu);
    }
    return setor;
}

std::string fabricarImagem(const char* nome, std::uint64_t setores,
                           std::size_t bps = kBps) {
    const std::string caminho =
        (std::filesystem::temp_directory_path() / nome).string();
    std::ofstream saida(caminho, std::ios::binary | std::ios::trunc);
    for (disco::Lba l = 0; l < setores; ++l) {
        const auto setor = setorEsperado(l, bps);
        saida.write(reinterpret_cast<const char*>(setor.data()),
                    static_cast<std::streamsize>(setor.size()));
    }
    return caminho;
}

/// Confere que o buffer contem exatamente os setores [inicio, inicio+n).
bool conferirSetores(const std::vector<std::byte>& buffer, disco::Lba inicio,
                     std::size_t n, std::size_t bps = kBps) {
    if (buffer.size() != n * bps) return false;
    for (std::size_t s = 0; s < n; ++s) {
        const auto esperado = setorEsperado(inicio + s, bps);
        if (!std::equal(esperado.begin(), esperado.end(),
                        buffer.begin() + static_cast<std::ptrdiff_t>(s * bps))) {
            return false;
        }
    }
    return true;
}

/// Conjunto de blocos residentes, para conferir a escolha da vitima.
std::set<disco::Lba> residentes(const disco::CacheDeSetores& cache) {
    std::set<disco::Lba> blocos;
    for (const auto& m : cache.molduras()) {
        if (m.valida) blocos.insert(m.primeiroSetor);
    }
    return blocos;
}

/// Referencia um setor por vez, com bloco de um setor: a sequencia de
/// referencias fica igualzinha a dos exercicios de substituicao de paginas.
void referenciar(disco::Dispositivo& dev, const std::vector<disco::Lba>& sequencia) {
    for (const disco::Lba l : sequencia) {
        (void)dev.ler(l, 1);
    }
}

disco::CacheDeSetores::Config configDeBlocoUnitario(
    std::size_t molduras, disco::PoliticaDeSubstituicao politica) {
    disco::CacheDeSetores::Config cfg;
    cfg.setoresPorBloco = 1;    // uma pagina = um setor: sequencia legivel
    cfg.molduras = molduras;
    cfg.substituicao = politica;
    cfg.escrita = disco::PoliticaDeEscrita::WriteThrough;
    return cfg;
}

}  // namespace

int main() {
    const std::string imagem = fabricarImagem("diskeditor_teste_cache.img", 64);
    const std::string imagemTorta =
        fabricarImagem("diskeditor_teste_cache_torta.img", 11);

    PROVA("acerto e falta de pagina sao contados certo") {
        auto meio = disco::abrirImagem(imagem, false);
        disco::CacheDeSetores::Config cfg;
        cfg.setoresPorBloco = 8;
        cfg.molduras = 4;
        disco::CacheDeSetores cache(meio, cfg);

        const auto primeira = cache.ler(0, 1);
        CONFERE(conferirSetores(primeira, 0, 1));
        auto est = cache.estatisticas();
        CONFERE_IGUAL(est.consultas, 1u);
        CONFERE_IGUAL(est.faltas, 1u);           // page fault
        CONFERE_IGUAL(est.acertos, 0u);
        CONFERE_IGUAL(est.blocosLidosDoMeio, 1u);  // page in
        CONFERE_IGUAL(est.bytesLidosDoMeio, 8u * kBps);
        CONFERE_IGUAL(est.substituicoes, 0u);    // ainda havia moldura livre
        CONFERE_IGUAL(est.moldurasOcupadas, std::size_t{1});

        // Os outros sete setores do mesmo bloco ja estao na moldura: a
        // localidade espacial do slide, medida.
        for (disco::Lba l = 1; l < 8; ++l) {
            CONFERE(conferirSetores(cache.ler(l, 1), l, 1));
        }
        est = cache.estatisticas();
        CONFERE_IGUAL(est.consultas, 8u);
        CONFERE_IGUAL(est.acertos, 7u);
        CONFERE_IGUAL(est.faltas, 1u);
        CONFERE_IGUAL(est.blocosLidosDoMeio, 1u);
        CONFERE_IGUAL(est.bytesServidosDoCache, 8u * kBps);
        CONFERE_IGUAL(est.blocosDistintosReferenciados, std::size_t{1});
        CONFERE(est.taxaDeAcerto() > 0.87 && est.taxaDeAcerto() < 0.88);
    }

    PROVA("FIFO e LRU escolhem vitimas diferentes na mesma sequencia") {
        // O caso classico: 3 molduras e a sequencia 0,1,2,0,3.
        // O acesso extra ao bloco 0 nao muda a ordem de ENTRADA (FIFO ainda
        // tira o 0), mas muda a ordem de USO (LRU passa a tirar o 1).
        const std::vector<disco::Lba> sequencia{0, 1, 2, 0, 3};

        auto meio = disco::abrirImagem(imagem, false);
        disco::CacheDeSetores fifo(
            meio, configDeBlocoUnitario(3, disco::PoliticaDeSubstituicao::Fifo));
        referenciar(fifo, sequencia);
        const std::set<disco::Lba> esperadoFifo{1, 2, 3};
        CONFERE(residentes(fifo) == esperadoFifo);

        disco::CacheDeSetores lru(
            meio, configDeBlocoUnitario(3, disco::PoliticaDeSubstituicao::Lru));
        referenciar(lru, sequencia);
        const std::set<disco::Lba> esperadoLru{0, 2, 3};
        CONFERE(residentes(lru) == esperadoLru);

        const auto est = lru.estatisticas();
        CONFERE_IGUAL(est.consultas, 5u);
        CONFERE_IGUAL(est.acertos, 1u);          // o segundo acesso ao bloco 0
        CONFERE_IGUAL(est.faltas, 4u);
        CONFERE_IGUAL(est.substituicoes, 1u);    // so a entrada do bloco 3
        CONFERE_IGUAL(est.blocosDistintosReferenciados, std::size_t{4});
    }

    PROVA("NRU tira a moldura nao referenciada depois da varredura de limpeza") {
        auto meio = disco::abrirImagem(imagem, false);
        disco::CacheDeSetores nru(
            meio, configDeBlocoUnitario(4, disco::PoliticaDeSubstituicao::Nru));
        referenciar(nru, {0, 1, 2, 3});
        // Todas as quatro molduras estao referenciadas e limpas; a chegada do
        // bloco 4 provoca a limpeza dos bits e a vitima e a primeira moldura.
        referenciar(nru, {4});
        const auto retrato = nru.molduras();
        CONFERE_IGUAL(retrato[0].primeiroSetor, disco::Lba{4});
        CONFERE(retrato[0].referenciada);
        CONFERE(!retrato[0].modificada);
        const std::set<disco::Lba> esperado{1, 2, 3, 4};
        CONFERE(residentes(nru) == esperado);
    }

    PROVA("LFU tira a moldura de menor contador de referencias") {
        auto meio = disco::abrirImagem(imagem, false);
        disco::CacheDeSetores lfu(
            meio, configDeBlocoUnitario(2, disco::PoliticaDeSubstituicao::Lfu));
        referenciar(lfu, {0, 0, 0, 1});     // bloco 0 com 3 acessos, bloco 1 com 1
        referenciar(lfu, {2});
        const std::set<disco::Lba> esperado{0, 2};
        CONFERE(residentes(lfu) == esperado);
    }

    PROVA("segunda chance perdoa uma vez e apaga o bit de referencia") {
        auto meio = disco::abrirImagem(imagem, false);
        disco::CacheDeSetores relogio(
            meio, configDeBlocoUnitario(3, disco::PoliticaDeSubstituicao::SegundaChance));
        referenciar(relogio, {0, 1, 2, 0});
        referenciar(relogio, {3});
        // A agulha da uma volta apagando os tres bits e volta a moldura 0.
        const std::set<disco::Lba> esperado{1, 2, 3};
        CONFERE(residentes(relogio) == esperado);
        CONFERE_IGUAL(relogio.molduras()[0].primeiroSetor, disco::Lba{3});
    }

    PROVA("a politica aleatoria substitui e devolve o conteudo certo") {
        auto meio = disco::abrirImagem(imagem, false);
        disco::CacheDeSetores aleatoria(
            meio, configDeBlocoUnitario(3, disco::PoliticaDeSubstituicao::Aleatoria));
        for (disco::Lba l = 0; l < 20; ++l) {
            CONFERE(conferirSetores(aleatoria.ler(l, 1), l, 1));
        }
        const auto est = aleatoria.estatisticas();
        CONFERE_IGUAL(est.consultas, 20u);
        CONFERE_IGUAL(est.faltas, 20u);
        CONFERE_IGUAL(est.substituicoes, 17u);   // 20 faltas - 3 molduras livres
        CONFERE_IGUAL(est.moldurasOcupadas, std::size_t{3});
    }

    PROVA("trocar de politica em tempo de execucao muda a vitima") {
        auto meio = disco::abrirImagem(imagem, false);
        disco::CacheDeSetores cache(
            meio, configDeBlocoUnitario(3, disco::PoliticaDeSubstituicao::Fifo));
        referenciar(cache, {0, 1, 2, 0});
        cache.trocarPolitica(disco::PoliticaDeSubstituicao::Lru);
        referenciar(cache, {3});
        const std::set<disco::Lba> esperado{0, 2, 3};   // decisao do LRU
        CONFERE(residentes(cache) == esperado);
        CONFERE_IGUAL(disco::nomeDaPolitica(cache.config().substituicao),
                      std::string("lru"));
    }

    PROVA("write-through grava no meio na mesma operacao") {
        const std::string alvo = fabricarImagem("diskeditor_teste_cache_wt.img", 16);
        auto meio = disco::abrirImagem(alvo, true);
        auto cfg = configDeBlocoUnitario(4, disco::PoliticaDeSubstituicao::Lru);
        cfg.escrita = disco::PoliticaDeEscrita::WriteThrough;
        disco::CacheDeSetores cache(meio, cfg);

        std::vector<std::byte> novo(kBps, std::byte{0xAB});
        cache.escreverSetores(5, 1, novo, disco::Prioridade::Normal);

        // Leitura DIRETA do meio, sem passar pelo cache: o meio ja tem o dado.
        const auto doMeio = meio->ler(5, 1);
        CONFERE(doMeio == novo);

        const auto est = cache.estatisticas();
        CONFERE_IGUAL(est.escritasDeVolta, 0u);     // nao houve page out
        bool algumaSuja = false;
        for (const auto& m : cache.molduras()) algumaSuja = algumaSuja || m.modificada;
        CONFERE(!algumaSuja);
    }

    PROVA("a politica preguicosa segura a escrita ate a substituicao") {
        const std::string alvo = fabricarImagem("diskeditor_teste_cache_pr.img", 16);
        auto meio = disco::abrirImagem(alvo, true);
        auto cfg = configDeBlocoUnitario(1, disco::PoliticaDeSubstituicao::Fifo);
        cfg.escrita = disco::PoliticaDeEscrita::Preguicosa;
        disco::CacheDeSetores cache(meio, cfg);

        std::vector<std::byte> novo(kBps, std::byte{0x5A});
        cache.escreverSetores(3, 1, novo, disco::Prioridade::Normal);

        // O meio AINDA tem o conteudo antigo: a moldura esta suja, nada desceu.
        CONFERE(meio->ler(3, 1) == setorEsperado(3));
        CONFERE(cache.molduras()[0].modificada);
        CONFERE_IGUAL(cache.estatisticas().escritasDeVolta, 0u);

        // A unica moldura e tomada pelo bloco 9: page out da moldura suja.
        (void)cache.ler(9, 1);
        CONFERE_IGUAL(cache.estatisticas().escritasDeVolta, 1u);
        CONFERE(meio->ler(3, 1) == novo);
    }

    PROVA("sincronizar grava as molduras modificadas") {
        const std::string alvo = fabricarImagem("diskeditor_teste_cache_sinc.img", 16);
        auto meio = disco::abrirImagem(alvo, true);
        auto cfg = configDeBlocoUnitario(4, disco::PoliticaDeSubstituicao::Lru);
        cfg.escrita = disco::PoliticaDeEscrita::Preguicosa;
        disco::CacheDeSetores cache(meio, cfg);

        std::vector<std::byte> novo(kBps, std::byte{0x77});
        cache.escreverSetores(2, 1, novo, disco::Prioridade::Normal);
        CONFERE(meio->ler(2, 1) == setorEsperado(2));
        cache.sincronizar();
        CONFERE(meio->ler(2, 1) == novo);
        CONFERE_IGUAL(cache.estatisticas().escritasDeVolta, 1u);
        CONFERE(!cache.molduras()[0].modificada);
    }

    PROVA("uma leitura atravessa varios blocos") {
        auto meio = disco::abrirImagem(imagem, false);
        disco::CacheDeSetores::Config cfg;
        cfg.setoresPorBloco = 4;
        cfg.molduras = 8;
        disco::CacheDeSetores cache(meio, cfg);

        // LBA 2 + 10 setores cobre os blocos que comecam em 0, 4 e 8, e comeca
        // no meio do primeiro deles.
        CONFERE(conferirSetores(cache.ler(2, 10), 2, 10));
        const auto est = cache.estatisticas();
        CONFERE_IGUAL(est.consultas, 3u);
        CONFERE_IGUAL(est.faltas, 3u);
        CONFERE_IGUAL(est.blocosLidosDoMeio, 3u);
        CONFERE_IGUAL(est.bytesServidosDoCache, 10u * kBps);

        // Segunda passada pela mesma faixa: tudo em cache.
        CONFERE(conferirSetores(cache.ler(2, 10), 2, 10));
        CONFERE_IGUAL(cache.estatisticas().acertos, 3u);
        CONFERE_IGUAL(cache.estatisticas().faltas, 3u);
    }

    PROVA("o ultimo bloco do meio pode ser parcial") {
        // 11 setores com bloco de 4: o bloco que comeca no LBA 8 tem so 3.
        auto meio = disco::abrirImagem(imagemTorta, false);
        disco::CacheDeSetores::Config cfg;
        cfg.setoresPorBloco = 4;
        cfg.molduras = 2;
        disco::CacheDeSetores cache(meio, cfg);

        CONFERE_IGUAL(cache.totalDeSetores(), std::uint64_t{11});
        CONFERE(conferirSetores(cache.ler(8, 3), 8, 3));
        CONFERE(conferirSetores(cache.ler(0, 11), 0, 11));
        CONFERE_LANCA(cache.ler(9, 3), disco::ErroDeDispositivo);
    }

    PROVA("molduras zero significa sem cache, e a pilha continua funcionando") {
        auto meio = disco::abrirImagem(imagem, false);
        disco::CacheDeSetores::Config cfg;
        cfg.setoresPorBloco = 8;
        cfg.molduras = 0;
        disco::CacheDeSetores cache(meio, cfg);

        CONFERE(conferirSetores(cache.ler(0, 4), 0, 4));
        CONFERE(conferirSetores(cache.ler(0, 4), 0, 4));   // sem cache: falta de novo
        CONFERE(conferirSetores(cache.ler(20, 1), 20, 1));
        CONFERE(cache.molduras().empty());

        const auto est = cache.estatisticas();
        CONFERE_IGUAL(est.acertos, 0u);
        CONFERE_IGUAL(est.molduras, std::size_t{0});
        CONFERE_IGUAL(est.moldurasOcupadas, std::size_t{0});
        CONFERE(est.taxaDeAcerto() == 0.0);
        CONFERE(est.faltas == est.consultas);
        CONFERE_IGUAL(est.bytesServidosDoCache, 0u);
    }

    PROVA("zerar e esvaziar devolvem o cache ao estado inicial") {
        auto meio = disco::abrirImagem(imagem, false);
        disco::CacheDeSetores cache(
            meio, configDeBlocoUnitario(4, disco::PoliticaDeSubstituicao::Lru));
        referenciar(cache, {0, 1, 2, 3, 0});
        CONFERE_IGUAL(cache.estatisticas().consultas, 5u);
        cache.zerarEstatisticas();
        CONFERE_IGUAL(cache.estatisticas().consultas, 0u);
        CONFERE_IGUAL(cache.estatisticas().moldurasOcupadas, std::size_t{4});
        cache.esvaziar();
        CONFERE_IGUAL(cache.estatisticas().moldurasOcupadas, std::size_t{0});
        CONFERE(residentes(cache).empty());
        CONFERE(conferirSetores(cache.ler(1, 1), 1, 1));
    }

    return prova::resultado();
}
