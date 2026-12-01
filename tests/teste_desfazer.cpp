// ---------------------------------------------------------------------------
// tests/teste_desfazer.cpp  -  o journal de escrita e os bits de protecao
//
// O registro de desfazer e o decorador que transforma cada escrita numa
// TRANSACAO: confere os bits de protecao da faixa, le o conteudo anterior,
// pede confirmacao, grava, rele e compara, e anota tudo. Os testes seguem
// exatamente essa sequencia, um caso por etapa, mais os casos em que a
// transacao tem de ser RECUSADA.
//
// Todas as escritas acontecem sobre arquivos .img temporarios, como manda a
// secao 6 do contrato: nunca sobre disco real. Cada caso fabrica a sua propria
// imagem, com um setor preenchido de forma previsivel, para que o `antes` e o
// `depois` do journal possam ser conferidos byte a byte.
//
// O caso que mais costuma estar errado em implementacoes de protecao por faixa
// e a SOBREPOSICAO PARCIAL: uma escrita que comeca antes da faixa e termina
// dentro dela e tao fatal quanto uma que a cobre inteira. Por isso ha um caso
// so para as cinco posicoes relativas possiveis.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "disco/dispositivo/registro_desfazer.hpp"
#include "prova.hpp"

namespace {

constexpr std::size_t kBps = 512;

/// Conteudo canonico do setor: depende do LBA, para que uma restauracao que
/// escreva o setor errado nao passe despercebida.
std::vector<std::byte> setorPadrao(disco::Lba lba) {
    std::vector<std::byte> s(kBps);
    for (std::size_t i = 0; i < kBps; ++i) {
        s[i] = static_cast<std::byte>((lba * 31 + i * 7 + 3) & 0xFF);
    }
    return s;
}

std::string fabricarImagem(const char* nome, std::uint64_t setores = 32) {
    const std::string caminho =
        prova::caminhoTemporario(nome);
    std::ofstream saida(caminho, std::ios::binary | std::ios::trunc);
    for (disco::Lba l = 0; l < setores; ++l) {
        const auto s = setorPadrao(l);
        saida.write(reinterpret_cast<const char*>(s.data()),
                    static_cast<std::streamsize>(s.size()));
    }
    return caminho;
}

/// Um setor novo: o padrao do LBA com alguns bytes trocados nos deslocamentos
/// dados. E o que permite conferir `bytesAlterados()` contra uma lista exata.
std::vector<std::byte> setorAlteradoEm(disco::Lba lba,
                                       const std::vector<std::size_t>& offsets) {
    auto s = setorPadrao(lba);
    for (const std::size_t o : offsets) {
        s[o] = static_cast<std::byte>(std::to_integer<unsigned>(s[o]) ^ 0xFFu);
    }
    return s;
}

disco::RegistroDeDesfazer::Config configSemConfirmacao(std::string arquivo = {}) {
    disco::RegistroDeDesfazer::Config cfg;
    cfg.arquivoDoRegistro = std::move(arquivo);
    cfg.exigirConfirmacao = true;   // e o padrao; sem confirmador, nao bloqueia
    cfg.verificarDepoisDeGravar = true;
    return cfg;
}

disco::FaixaProtegida faixa(disco::Lba inicio, std::uint64_t quantidade,
                            std::string motivo) {
    disco::FaixaProtegida f;
    f.primeiroSetor = inicio;
    f.quantidadeDeSetores = quantidade;
    f.motivo = std::move(motivo);
    f.leituraPermitida = true;
    f.escritaPermitida = false;
    return f;
}

/// Escreve pela interface da CAMADA 1, nao pelo tipo concreto: e assim que o
/// resto do programa chama (e so a declaracao da classe base traz o valor
/// padrao de `prioridade`).
void escrever(disco::Dispositivo& dev, disco::Lba inicio, std::size_t quantidade,
              const std::vector<std::byte>& dados) {
    dev.escreverSetores(inicio, quantidade, dados);
}

/// Captura a mensagem de uma `EscritaNegada`, para conferir que ela DIZ qual
/// faixa impediu a escrita e por que. Uma recusa sem explicacao obrigaria o
/// usuario a adivinhar.
std::string mensagemDaRecusa(disco::Dispositivo& dev, disco::Lba inicio,
                             std::size_t quantidade,
                             const std::vector<std::byte>& dados) {
    try {
        dev.escreverSetores(inicio, quantidade, dados);
    } catch (const disco::EscritaNegada& e) {
        return e.what();
    } catch (const std::exception& e) {
        return std::string("outra excecao: ") + e.what();
    }
    return {};
}

/// Dispositivo em memoria que GRAVA ERRADO de proposito: inverte um byte de
/// cada setor escrito. Serve para provar que a etapa 5 do journal - reler e
/// comparar - de fato acontece. Sem ele, "gravou" seria apenas uma suposicao.
class DispositivoTraicoeiro final : public disco::Dispositivo {
public:
    explicit DispositivoTraicoeiro(std::uint64_t setores)
        : dados_(static_cast<std::size_t>(setores) * kBps, std::byte{0}) {
        info_.descricao = "dispositivo que grava errado";
        info_.caminho = "(memoria)";
        info_.bytesPorSetorLogico = kBps;
        info_.bytesPorSetorFisico = kBps;
        info_.totalDeSetores = setores;
        info_.somenteLeitura = false;
        for (disco::Lba l = 0; l < setores; ++l) {
            const auto s = setorPadrao(l);
            std::copy(s.begin(), s.end(),
                      dados_.begin() + static_cast<std::ptrdiff_t>(l * kBps));
        }
    }

    [[nodiscard]] const disco::InfoDispositivo& info() const override { return info_; }

    void lerSetores(disco::Lba inicio, std::size_t quantidade,
                    std::span<std::byte> destino, disco::Prioridade) override {
        exigeSetoresValidos(inicio, quantidade);
        exigeBufferDeSetores(destino.size(), quantidade);
        const auto base = static_cast<std::ptrdiff_t>(inicio * kBps);
        std::copy(dados_.begin() + base,
                  dados_.begin() + base + static_cast<std::ptrdiff_t>(destino.size()),
                  destino.begin());
    }

    void escreverSetores(disco::Lba inicio, std::size_t quantidade,
                         std::span<const std::byte> origem,
                         disco::Prioridade) override {
        exigeSetoresValidos(inicio, quantidade);
        exigeBufferDeSetores(origem.size(), quantidade);
        const auto base = static_cast<std::size_t>(inicio * kBps);
        std::copy(origem.begin(), origem.end(),
                  dados_.begin() + static_cast<std::ptrdiff_t>(base));
        // A traicao: um byte sai diferente do pedido.
        dados_[base + 7] = static_cast<std::byte>(
            std::to_integer<unsigned>(dados_[base + 7]) ^ 0xFFu);
    }

private:
    disco::InfoDispositivo info_;
    std::vector<std::byte> dados_;
};

/// Envolve outro dispositivo e, com `falhar` ligado, recusa toda escrita como
/// um meio protegido contra gravacao. Serve para exercitar a retirada da
/// anotacao quando a gravacao falha depois do write-ahead.
class FalhaNaEscrita final : public disco::Dispositivo {
public:
    explicit FalhaNaEscrita(disco::DispositivoPtr abaixo) : abaixo_(std::move(abaixo)) {}
    [[nodiscard]] const disco::InfoDispositivo& info() const override { return abaixo_->info(); }
    void lerSetores(disco::Lba inicio, std::size_t quantidade, std::span<std::byte> destino,
                    disco::Prioridade p) override {
        abaixo_->lerSetores(inicio, quantidade, destino, p);
    }
    void escreverSetores(disco::Lba inicio, std::size_t quantidade,
                         std::span<const std::byte> origem, disco::Prioridade p) override {
        if (falhar) throw disco::ErroDeDispositivo("meio protegido contra gravacao (erro 19)");
        abaixo_->escreverSetores(inicio, quantidade, origem, p);
    }
    bool falhar{false};

private:
    disco::DispositivoPtr abaixo_;
};

bool contemTrecho(const std::string& texto, const std::string& trecho) {
    return texto.find(trecho) != std::string::npos;
}

}  // namespace

int main() {
    // ---------------------------------------------------- o journal propriamente
    PROVA("a escrita registra o antes e o depois e aponta os bytes alterados") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_1.img");
        auto meio = disco::abrirImagem(caminho, true);
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao());

        const std::vector<std::size_t> alterados{0, 1, 255, 511};
        const auto novo = setorAlteradoEm(4, alterados);
        escrever(reg, 4, 1, novo);

        CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{1});
        const auto anotacoes = reg.anotacoes();
        if (anotacoes.empty()) continue;
        const auto& a = anotacoes[0];
        CONFERE_IGUAL(a.id, std::uint64_t{1});
        CONFERE_IGUAL(a.primeiroSetor, disco::Lba{4});
        CONFERE_IGUAL(a.quantidadeDeSetores, std::size_t{1});
        CONFERE(!a.instante.empty());
        CONFERE(a.verificada);                       // etapa 5: releu e conferiu
        CONFERE(!a.desfeita);
        CONFERE(a.antes == setorPadrao(4));          // o conteudo original
        CONFERE(a.depois == novo);
        CONFERE(a.bytesAlterados() == alterados);
    }

    PROVA("desfazerUltima restaura o setor byte a byte") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_2.img");
        auto meio = disco::abrirImagem(caminho, true);
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao());

        escrever(reg, 7, 1, setorAlteradoEm(7, {10, 20, 30}));
        CONFERE(reg.ler(7, 1) != setorPadrao(7));

        const auto desfeita = reg.desfazerUltima();
        CONFERE(desfeita.has_value());
        CONFERE(desfeita && desfeita->id == 1);
        CONFERE(desfeita && desfeita->desfeita);
        CONFERE(reg.ler(7, 1) == setorPadrao(7));    // restaurado byte a byte

        // Nao ha mais nada a desfazer.
        CONFERE(!reg.desfazerUltima().has_value());
        CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{1});
    }

    PROVA("desfazer por id atinge a anotacao escolhida, e so ela") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_3.img");
        auto meio = disco::abrirImagem(caminho, true);
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao());

        const auto novo2 = setorAlteradoEm(2, {5});
        const auto novo3 = setorAlteradoEm(3, {6});
        escrever(reg, 2, 1, novo2);
        escrever(reg, 3, 1, novo3);

        CONFERE(reg.desfazer(1));                    // desfaz a primeira
        CONFERE(reg.ler(2, 1) == setorPadrao(2));
        CONFERE(reg.ler(3, 1) == novo3);             // a segunda continua gravada
        CONFERE(!reg.desfazer(1));                   // ja desfeita
        CONFERE(!reg.desfazer(999));                 // id inexistente
    }

    PROVA("desfazerTudo volta na ordem inversa e reconstroi o conteudo inicial") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_4.img");
        auto meio = disco::abrirImagem(caminho, true);
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao());

        // Duas escritas no MESMO setor: so a ordem inversa reconstroi o
        // conteudo inicial, porque o `antes` da segunda e o `depois` da primeira.
        escrever(reg, 9, 1, setorAlteradoEm(9, {0}));
        escrever(reg, 9, 1, setorAlteradoEm(9, {0, 1, 2}));
        escrever(reg, 11, 2, [] {
            std::vector<std::byte> dois(kBps * 2, std::byte{0xCD});
            return dois;
        }());

        CONFERE_IGUAL(reg.desfazerTudo(), std::size_t{3});
        CONFERE(reg.ler(9, 1) == setorPadrao(9));
        CONFERE(reg.ler(11, 1) == setorPadrao(11));
        CONFERE(reg.ler(12, 1) == setorPadrao(12));
        CONFERE_IGUAL(reg.desfazerTudo(), std::size_t{0});
        for (const auto& a : reg.anotacoes()) CONFERE(a.desfeita);
    }

    // ------------------------------------------------- bits de protecao de faixa
    PROVA("FaixaProtegida::contem acerta as cinco posicoes relativas") {
        const auto f = faixa(100, 10, "cabecalho GPT");   // faixa [100, 110)

        CONFERE(!f.contem(90, 10));     // termina exatamente onde a faixa comeca
        CONFERE(f.contem(95, 10));      // comeca antes e termina DENTRO
        CONFERE(f.contem(100, 1));      // primeiro setor da faixa
        CONFERE(f.contem(104, 2));      // inteiramente dentro
        CONFERE(f.contem(109, 1));      // ultimo setor da faixa
        CONFERE(f.contem(105, 10));     // comeca dentro e termina DEPOIS
        CONFERE(f.contem(50, 200));     // engloba a faixa toda
        CONFERE(!f.contem(110, 10));    // comeca exatamente onde a faixa termina
        CONFERE(!f.contem(200, 1));     // longe
        CONFERE(!f.contem(105, 0));     // pedido de zero setores nao sobrepoe nada

        const auto vazia = faixa(100, 0, "faixa degenerada");
        CONFERE(!vazia.contem(100, 1)); // faixa de zero setores nao protege nada
    }

    PROVA("protecaoQueImpede devolve a faixa que recusa a escrita parcial") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_5.img");
        auto meio = disco::abrirImagem(caminho, true);
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao());
        reg.protegerFaixa(faixa(10, 4, "tabela de particoes"));   // [10, 14)

        CONFERE(!reg.protecaoQueImpede(0, 10).has_value());   // [0, 10): encosta
        CONFERE(reg.protecaoQueImpede(8, 4).has_value());     // comeca antes
        CONFERE(reg.protecaoQueImpede(12, 4).has_value());    // termina depois
        CONFERE(reg.protecaoQueImpede(0, 32).has_value());    // engloba
        CONFERE(reg.protecaoQueImpede(11, 1).has_value());    // dentro
        CONFERE(!reg.protecaoQueImpede(14, 2).has_value());   // depois do fim
        const auto quem = reg.protecaoQueImpede(13, 8);
        CONFERE(quem.has_value());
        CONFERE(quem && quem->motivo == "tabela de particoes");

        CONFERE_IGUAL(reg.faixasProtegidas().size(), std::size_t{1});
        reg.limparProtecoes();
        CONFERE(reg.faixasProtegidas().empty());
        CONFERE(!reg.protecaoQueImpede(11, 1).has_value());
    }

    PROVA("escrita em faixa protegida lanca EscritaNegada dizendo a faixa e o motivo") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_6.img");
        auto meio = disco::abrirImagem(caminho, true);
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao());
        reg.protegerFaixa(faixa(10, 4, "cabecalho GPT"));

        const std::vector<std::byte> um(kBps, std::byte{0x5A});
        const std::vector<std::byte> dois(kBps * 2, std::byte{0x5A});

        CONFERE_LANCA(escrever(reg, 11, 1, um), disco::EscritaNegada);
        // Sobreposicao PARCIAL: comeca fora, termina dentro.
        const auto msg = mensagemDaRecusa(reg, 9, 2, dois);
        CONFERE(contemTrecho(msg, "escrita negada"));
        CONFERE(contemTrecho(msg, "[10, 14)"));          // qual faixa
        CONFERE(contemTrecho(msg, "cabecalho GPT"));     // por que
        CONFERE(contemTrecho(msg, "LBA 9"));             // o que se tentou

        // Nada foi gravado nem anotado: a transacao foi recusada na etapa 1.
        CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{0});
        CONFERE(reg.ler(9, 2) == [] {
            auto v = setorPadrao(9);
            const auto s10 = setorPadrao(10);
            v.insert(v.end(), s10.begin(), s10.end());
            return v;
        }());

        // Fora da faixa, a mesma escrita passa.
        escrever(reg, 20, 1, um);
        CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{1});
    }

    PROVA("uma faixa com escrita permitida nao impede nada") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_7.img");
        auto meio = disco::abrirImagem(caminho, true);
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao());
        auto liberada = faixa(10, 4, "area de dados");
        liberada.escritaPermitida = true;
        reg.protegerFaixa(liberada);
        CONFERE(!reg.protecaoQueImpede(11, 1).has_value());
        const std::vector<std::byte> um(kBps, std::byte{0x11});
        escrever(reg, 11, 1, um);
        CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{1});
    }

    PROVA("faixa sem permissao de leitura tambem recusa a leitura") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_8.img");
        auto meio = disco::abrirImagem(caminho, true);
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao());
        auto ilegivel = faixa(5, 2, "setores defeituosos");
        ilegivel.leituraPermitida = false;
        reg.protegerFaixa(ilegivel);
        CONFERE_LANCA(reg.ler(5, 1), disco::EscritaNegada);
        CONFERE(reg.ler(7, 1) == setorPadrao(7));   // fora da faixa, le normal
    }

    // ------------------------------------------------------------- confirmacao
    PROVA("confirmador que devolve falso cancela a escrita") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_9.img");
        auto meio = disco::abrirImagem(caminho, true);
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao());

        int convites = 0;
        disco::AnotacaoDeEscrita vista;
        reg.definirConfirmador([&](const disco::AnotacaoDeEscrita& a) {
            ++convites;
            vista = a;
            return false;
        });

        const auto novo = setorAlteradoEm(6, {1, 2, 3});
        CONFERE_LANCA(escrever(reg, 6, 1, novo), disco::EscritaNegada);
        CONFERE_IGUAL(convites, 1);
        // A confirmacao recebe o antes e o depois completos: e com eles que a
        // interface monta o hexdump comparativo.
        CONFERE(vista.antes == setorPadrao(6));
        CONFERE(vista.depois == novo);
        CONFERE(vista.bytesAlterados().size() == 3);
        // O disco nao foi tocado e nada entrou no historico.
        CONFERE(reg.ler(6, 1) == setorPadrao(6));
        CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{0});
    }

    PROVA("confirmador que devolve verdadeiro deixa a escrita passar") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_10.img");
        auto meio = disco::abrirImagem(caminho, true);
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao());

        int convites = 0;
        reg.definirConfirmador([&](const disco::AnotacaoDeEscrita&) {
            ++convites;
            return true;
        });

        const auto novo = setorAlteradoEm(6, {1});
        escrever(reg, 6, 1, novo);
        CONFERE_IGUAL(convites, 1);
        CONFERE(reg.ler(6, 1) == novo);
        CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{1});
    }

    PROVA("sem exigir confirmacao o confirmador nem e consultado") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_11.img");
        auto meio = disco::abrirImagem(caminho, true);
        auto cfg = configSemConfirmacao();
        cfg.exigirConfirmacao = false;
        disco::RegistroDeDesfazer reg(meio, cfg);

        int convites = 0;
        reg.definirConfirmador([&](const disco::AnotacaoDeEscrita&) {
            ++convites;
            return false;   // recusaria, se fosse consultado
        });
        const auto novo = setorAlteradoEm(6, {1});
        escrever(reg, 6, 1, novo);
        CONFERE_IGUAL(convites, 0);
        CONFERE(reg.ler(6, 1) == novo);
    }

    // -------------------------------------------------------------- verificacao
    PROVA("verificarDepoisDeGravar detecta a divergencia da releitura") {
        auto traicoeiro = std::make_shared<DispositivoTraicoeiro>(16);
        disco::RegistroDeDesfazer reg(traicoeiro, configSemConfirmacao());

        const auto novo = setorAlteradoEm(3, {100});
        // A divergencia e falha do DISPOSITIVO, nao da estrutura: propaga.
        CONFERE_LANCA(escrever(reg, 3, 1, novo), disco::ErroDeDispositivo);

        // A anotacao existe mesmo assim - e justamente nela que esta o conteudo
        // anterior de que o operador precisa para voltar atras.
        CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{1});
        const auto anotacoes = reg.anotacoes();
        if (anotacoes.empty()) continue;
        CONFERE(!anotacoes[0].verificada);
        CONFERE(anotacoes[0].antes == setorPadrao(3));

        // E o desfazer continua funcionando apesar da divergencia.
        CONFERE(reg.desfazer(1));
    }

    PROVA("sem verificar depois de gravar a anotacao nao fica verificada") {
        auto traicoeiro = std::make_shared<DispositivoTraicoeiro>(16);
        auto cfg = configSemConfirmacao();
        cfg.verificarDepoisDeGravar = false;
        disco::RegistroDeDesfazer reg(traicoeiro, cfg);
        escrever(reg, 3, 1, setorAlteradoEm(3, {100}));
        const auto anotacoes = reg.anotacoes();
        CONFERE_IGUAL(anotacoes.size(), std::size_t{1});
        CONFERE(!anotacoes.empty() && !anotacoes[0].verificada);
    }

    PROVA("verificar por id rele o disco e percebe o que mudou depois") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_12.img");
        auto meio = disco::abrirImagem(caminho, true);
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao());

        escrever(reg, 5, 1, setorAlteradoEm(5, {0}));
        auto r = reg.verificar(1);
        CONFERE(r.confere);
        CONFERE(!r.mensagem.empty());

        // Outra escrita no mesmo setor: a anotacao 1 nao descreve mais o disco.
        escrever(reg, 5, 1, setorAlteradoEm(5, {0, 400}));
        r = reg.verificar(1);
        CONFERE(!r.confere);
        CONFERE_IGUAL(r.primeiroByteDivergente, std::size_t{400});
        CONFERE(contemTrecho(r.mensagem, "divergiu"));
        CONFERE(reg.verificar(2).confere);

        // Desfeita, a anotacao passa a ser conferida contra o `antes`.
        CONFERE(reg.desfazer(2));
        CONFERE(reg.verificar(2).confere);

        const auto inexistente = reg.verificar(4242);
        CONFERE(!inexistente.confere);
        CONFERE(contemTrecho(inexistente.mensagem, "nao existe anotacao"));
    }

    // -------------------------------------------------------------- persistencia
    PROVA("salvar e carregar o registro preservam as anotacoes") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_13.img");
        const std::string registro =
            prova::caminhoTemporario("diskeditor_teste_desfazer.log");
        std::filesystem::remove(registro);

        std::vector<disco::AnotacaoDeEscrita> originais;
        {
            auto meio = disco::abrirImagem(caminho, true);
            disco::RegistroDeDesfazer reg(meio, configSemConfirmacao(registro));
            escrever(reg, 2, 1, setorAlteradoEm(2, {0, 511}));
            escrever(reg, 14, 2, std::vector<std::byte>(kBps * 2, std::byte{0x7E}));
            CONFERE(reg.desfazer(1));
            reg.salvarRegistro();
            originais = reg.anotacoes();
        }
        CONFERE(std::filesystem::exists(registro));

        {
            auto meio = disco::abrirImagem(caminho, true);
            disco::RegistroDeDesfazer reg(meio, configSemConfirmacao(registro));
            CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{0});
            reg.carregarRegistro();
            const auto lidas = reg.anotacoes();
            CONFERE_IGUAL(lidas.size(), originais.size());
            if (lidas.size() != originais.size()) continue;
            for (std::size_t i = 0; i < lidas.size(); ++i) {
                CONFERE_IGUAL(lidas[i].id, originais[i].id);
                CONFERE_IGUAL(lidas[i].instante, originais[i].instante);
                CONFERE_IGUAL(lidas[i].primeiroSetor, originais[i].primeiroSetor);
                CONFERE_IGUAL(lidas[i].quantidadeDeSetores,
                              originais[i].quantidadeDeSetores);
                CONFERE_IGUAL(lidas[i].origem, originais[i].origem);
                CONFERE_IGUAL(lidas[i].verificada, originais[i].verificada);
                CONFERE_IGUAL(lidas[i].desfeita, originais[i].desfeita);
                CONFERE(lidas[i].antes == originais[i].antes);
                CONFERE(lidas[i].depois == originais[i].depois);
            }
            // O proximo id continua de onde parou: dois registros nao colidem.
            escrever(reg, 20, 1, setorAlteradoEm(20, {1}));
            const auto depois = reg.anotacoes();
            CONFERE(!depois.empty() && depois.back().id == originais.back().id + 1);

            // A anotacao carregada ainda pode ser desfeita: o desfazer
            // sobrevive ao fechamento do programa, que e a razao de o registro
            // ser persistente.
            CONFERE(reg.desfazer(2));
            CONFERE(reg.ler(14, 1) == setorPadrao(14));
        }
    }

    PROVA("carregar um registro inexistente lanca ErroDeDispositivo") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_19.img");
        const std::string inexistente =
            prova::caminhoTemporario("diskeditor_nao_existe.log");
        std::filesystem::remove(inexistente);
        auto meio = disco::abrirImagem(caminho, false);
        auto cfg = configSemConfirmacao(inexistente);
        auto reg = std::make_unique<disco::RegistroDeDesfazer>(meio, cfg);
        CONFERE_LANCA(reg->carregarRegistro(), disco::ErroDeDispositivo);
        // Sem arquivo configurado, carregar e salvar simplesmente nao fazem nada.
        disco::RegistroDeDesfazer soMemoria(meio, configSemConfirmacao());
        soMemoria.carregarRegistro();
        soMemoria.salvarRegistro();
        CONFERE_IGUAL(soMemoria.quantidadeDeAnotacoes(), std::size_t{0});
    }

    PROVA("um registro corrompido e recusado com erro de estrutura") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_24.img");
        const std::string registro =
            prova::caminhoTemporario("diskeditor_registro_torto.log");
        {
            std::ofstream saida(registro, std::ios::trunc);
            saida << "# DiskEditor - registro de desfazer v1\n";
            saida << "ANOTACAO isto nao e um numero\n";
            saida << "FIM\n";
        }
        auto meio = disco::abrirImagem(caminho, false);
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao(registro));
        // Um journal ilegivel e estrutura irrecuperavel, nao falha de
        // dispositivo: o erro tem de ser de estrutura, e nao uma excecao
        // qualquer da biblioteca padrao vazando pela camada 1.
        CONFERE_LANCA(reg.carregarRegistro(), disco::ErroDeEstrutura);
        CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{0});
    }

    PROVA("um registro com bloco hexadecimal truncado e recusado") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_25.img");
        const std::string registro =
            prova::caminhoTemporario("diskeditor_registro_curto.log");
        {
            std::ofstream saida(registro, std::ios::trunc);
            saida << "ANOTACAO 1\n";
            saida << "INSTANTE 2026-10-30T12:00:00\n";
            saida << "LBA 3\n";
            saida << "SETORES 1\n";
            saida << "ORIGEM teste\n";
            saida << "VERIFICADA 1\n";
            saida << "DESFEITA 0\n";
            saida << "ANTES 512\n";
            saida << "00 11 22\n";          // faltam 509 bytes
            saida << "DEPOIS 512\n";
            saida << "FIM\n";
        }
        auto meio = disco::abrirImagem(caminho, false);
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao(registro));
        // Carregar um `antes` incompleto seria pior que recusar: um desfazer
        // com meio setor gravaria lixo no disco.
        CONFERE_LANCA(reg.carregarRegistro(), disco::ErroDeEstrutura);
    }

    PROVA("abrir e fechar uma sessao nao apaga o registro da sessao anterior") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_26.img");
        const std::string registro =
            prova::caminhoTemporario("diskeditor_registro_sessao.log");
        std::filesystem::remove(registro);

        {   // primeira sessao: grava uma alteracao e fecha
            auto meio = disco::abrirImagem(caminho, true);
            disco::RegistroDeDesfazer reg(meio, configSemConfirmacao(registro));
            escrever(reg, 4, 1, setorAlteradoEm(4, {0}));
        }
        const auto tamanhoDepoisDaPrimeira = std::filesystem::file_size(registro);
        CONFERE(tamanhoDepoisDaPrimeira > 0);

        {   // segunda sessao: so abre e fecha, sem carregar nem escrever.
            // O journal existe para sobreviver ao fechamento do programa; se um
            // simples abrir-e-fechar o truncasse, o desfazer da sessao anterior
            // estaria perdido.
            auto meio = disco::abrirImagem(caminho, true);
            disco::RegistroDeDesfazer reg(meio, configSemConfirmacao(registro));
        }
        CONFERE_IGUAL(std::filesystem::file_size(registro), tamanhoDepoisDaPrimeira);

        {   // terceira sessao: o desfazer da primeira ainda pode ser aplicado
            auto meio = disco::abrirImagem(caminho, true);
            disco::RegistroDeDesfazer reg(meio, configSemConfirmacao(registro));
            reg.carregarRegistro();
            CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{1});
            CONFERE(reg.desfazer(1));
            CONFERE(reg.ler(4, 1) == setorPadrao(4));
        }
    }

    // ----------------------------------------------------- a edicao hexadecimal
    PROVA("escreverFaixa desalinhada registra o setor inteiro e so os bytes trocados") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_20.img");
        auto meio = disco::abrirImagem(caminho, true);
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao());

        // Tres bytes no meio do setor 6: o caminho de toda edicao hexadecimal.
        // A leitura-modificacao-escrita acontece em `Dispositivo::escreverFaixa`,
        // e o journal tem de anotar o SETOR INTEIRO, antes e depois.
        const std::uint64_t offset = 6 * kBps + 100;
        const std::vector<std::byte> tres{std::byte{0xAA}, std::byte{0xBB},
                                          std::byte{0xCC}};
        reg.escreverFaixa(offset, tres);

        const auto anotacoes = reg.anotacoes();
        CONFERE_IGUAL(anotacoes.size(), std::size_t{1});
        if (anotacoes.empty()) continue;
        CONFERE_IGUAL(anotacoes[0].primeiroSetor, disco::Lba{6});
        CONFERE_IGUAL(anotacoes[0].quantidadeDeSetores, std::size_t{1});
        CONFERE(anotacoes[0].antes == setorPadrao(6));
        const auto alterados = anotacoes[0].bytesAlterados();
        CONFERE(alterados == std::vector<std::size_t>({100, 101, 102}));
        CONFERE(reg.lerFaixa(offset, 3) == tres);
        // O resto do setor foi preservado: read-modify-write de verdade.
        CONFERE(reg.lerFaixa(6 * kBps, 100) ==
                [] {
                    const auto s = setorPadrao(6);
                    return std::vector<std::byte>(s.begin(), s.begin() + 100);
                }());

        CONFERE(reg.desfazerUltima().has_value());
        CONFERE(reg.ler(6, 1) == setorPadrao(6));
    }

    PROVA("uma escrita que atravessa dois setores anota os dois") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_21.img");
        auto meio = disco::abrirImagem(caminho, true);
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao());

        // Quatro bytes a cavalo da fronteira entre os setores 9 e 10.
        const std::uint64_t offset = 10 * kBps - 2;
        const std::vector<std::byte> quatro(4, std::byte{0xF0});
        reg.escreverFaixa(offset, quatro);

        const auto anotacoes = reg.anotacoes();
        CONFERE_IGUAL(anotacoes.size(), std::size_t{1});
        if (anotacoes.empty()) continue;
        CONFERE_IGUAL(anotacoes[0].primeiroSetor, disco::Lba{9});
        CONFERE_IGUAL(anotacoes[0].quantidadeDeSetores, std::size_t{2});
        CONFERE_IGUAL(anotacoes[0].antes.size(), kBps * 2);
        const auto alterados = anotacoes[0].bytesAlterados();
        CONFERE(alterados == std::vector<std::size_t>({510, 511, 512, 513}));
        CONFERE(reg.desfazerUltima().has_value());
        CONFERE(reg.ler(9, 2) == [] {
            auto v = setorPadrao(9);
            const auto s = setorPadrao(10);
            v.insert(v.end(), s.begin(), s.end());
            return v;
        }());
    }

    // ------------------------------------------------------------ somente leitura
    PROVA("escrita num dispositivo somente leitura lanca EscritaNegada") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_14.img");
        auto meio = disco::abrirImagem(caminho, false);   // sem liberar escrita
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao());
        CONFERE(reg.somenteLeitura());

        const std::vector<std::byte> um(kBps, std::byte{0x99});
        const auto msg = mensagemDaRecusa(reg, 3, 1, um);
        CONFERE(contemTrecho(msg, "somente leitura"));
        CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{0});
        CONFERE(reg.ler(3, 1) == setorPadrao(3));   // a leitura continua valendo
    }

    PROVA("o limite de anotacoes descarta a mais antiga") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_22.img");
        auto meio = disco::abrirImagem(caminho, true);
        auto cfg = configSemConfirmacao();
        cfg.limiteDeAnotacoes = 2;
        disco::RegistroDeDesfazer reg(meio, cfg);

        escrever(reg, 1, 1, setorAlteradoEm(1, {0}));
        escrever(reg, 2, 1, setorAlteradoEm(2, {0}));
        escrever(reg, 3, 1, setorAlteradoEm(3, {0}));
        CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{2});
        const auto anotacoes = reg.anotacoes();
        CONFERE(anotacoes.size() == 2 && anotacoes.front().id == 2);
        CONFERE(!reg.desfazer(1));      // a mais antiga saiu do historico
        CONFERE(reg.desfazer(3));
    }

    PROVA("varias tarefas escrevendo ao mesmo tempo recebem ids distintos") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_23.img");
        auto meio = disco::abrirImagem(caminho, true);
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao());

        // O historico e o contador de id sao REGIAO CRITICA: quatro tarefas
        // escrevendo em setores distintos nao podem perder anotacao nem
        // repetir id.
        constexpr int kTarefas = 4;
        constexpr int kEscritasPorTarefa = 8;
        std::vector<std::thread> tarefas;
        const auto antes = std::chrono::steady_clock::now();
        for (int t = 0; t < kTarefas; ++t) {
            tarefas.emplace_back([&reg, t] {
                for (int i = 0; i < kEscritasPorTarefa; ++i) {
                    const auto lba = static_cast<disco::Lba>(t + 1);
                    escrever(reg, lba, 1, setorAlteradoEm(lba, {static_cast<std::size_t>(i)}));
                }
            });
        }
        for (auto& tarefa : tarefas) tarefa.join();
        const auto decorrido = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - antes)
                                   .count();
        if (decorrido > 30000) {
            prova::falhar(__FILE__, __LINE__,
                          "as escritas concorrentes levaram mais de 30 s");
        }

        const auto anotacoes = reg.anotacoes();
        CONFERE_IGUAL(anotacoes.size(),
                      std::size_t{kTarefas * kEscritasPorTarefa});
        std::vector<std::uint64_t> ids;
        for (const auto& a : anotacoes) ids.push_back(a.id);
        std::sort(ids.begin(), ids.end());
        CONFERE(std::adjacent_find(ids.begin(), ids.end()) == ids.end());
        CONFERE(!ids.empty() && ids.front() == 1);
        CONFERE(!ids.empty() &&
                ids.back() == static_cast<std::uint64_t>(kTarefas * kEscritasPorTarefa));

        // Desfazendo tudo, o disco volta ao estado inicial, setor por setor.
        CONFERE(reg.desfazerTudo() > 0);
        for (int t = 0; t < kTarefas; ++t) {
            const auto lba = static_cast<disco::Lba>(t + 1);
            CONFERE(reg.ler(lba, 1) == setorPadrao(lba));
        }
    }

    // ------------------------------------------------------- a pilha de niveis
    PROVA("montarPilha entrega a pilha inteira com os observadores preenchidos") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_15.img", 64);
        auto meio = disco::abrirImagem(caminho, false);
        auto pilha = disco::montarPilha(meio);

        CONFERE(static_cast<bool>(pilha));
        CONFERE(pilha.topo != nullptr);
        CONFERE(pilha.meio == meio);
        CONFERE(pilha.cache != nullptr);
        CONFERE(pilha.escalonador != nullptr);
        CONFERE(pilha.desfazer != nullptr);
        // O topo E o registro de desfazer: nenhuma escrita escapa dele.
        CONFERE(pilha.topo.get() == static_cast<disco::Dispositivo*>(pilha.desfazer));
        CONFERE_IGUAL(pilha.topo->totalDeSetores(), std::uint64_t{64});
        CONFERE_IGUAL(pilha.topo->bytesPorSetor(), kBps);

        // Uma leitura pela pilha completa devolve o mesmo que a leitura direta
        // do meio - e a independencia de dispositivo: o cliente nao percebe
        // quantos niveis existem embaixo.
        for (const disco::Lba l : {disco::Lba{0}, disco::Lba{1}, disco::Lba{17},
                                   disco::Lba{63}}) {
            CONFERE(pilha.topo->ler(l, 1) == pilha.meio->ler(l, 1));
            CONFERE(pilha.topo->ler(l, 1) == setorPadrao(l));
        }
        // Uma leitura de varios setores, para passar por mais de um bloco de cache.
        CONFERE(pilha.topo->ler(10, 20) == pilha.meio->ler(10, 20));
        // O cache de fato foi exercitado pela pilha.
        CONFERE(pilha.cache->estatisticas().consultas > 0);
    }

    PROVA("montarPilha com zero molduras dispensa o cache sem quebrar a pilha") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_16.img", 64);
        auto meio = disco::abrirImagem(caminho, false);
        disco::CacheDeSetores::Config semCache;
        semCache.molduras = 0;          // a linha de base: hierarquia sem cache
        auto pilha = disco::montarPilha(meio, semCache);

        CONFERE(static_cast<bool>(pilha));
        CONFERE_IGUAL(pilha.cache, static_cast<disco::CacheDeSetores*>(nullptr));
        CONFERE(pilha.escalonador != nullptr);
        CONFERE(pilha.desfazer != nullptr);
        CONFERE(pilha.topo->ler(5, 3) == pilha.meio->ler(5, 3));
        CONFERE(pilha.topo->ler(5, 3) == [] {
            auto v = setorPadrao(5);
            for (disco::Lba l = 6; l <= 7; ++l) {
                const auto s = setorPadrao(l);
                v.insert(v.end(), s.begin(), s.end());
            }
            return v;
        }());
    }

    PROVA("a pilha sobre meio somente leitura recusa a escrita pela regra") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_17.img");
        auto meio = disco::abrirImagem(caminho, false);
        auto pilha = disco::montarPilha(meio);
        const std::vector<std::byte> um(kBps, std::byte{0x01});
        const auto msg = mensagemDaRecusa(*pilha.topo, 3, 1, um);
        CONFERE(contemTrecho(msg, "somente leitura"));
        CONFERE_IGUAL(pilha.desfazer->quantidadeDeAnotacoes(), std::size_t{0});
    }

    PROVA("a escrita pela pilha inteira e registrada e pode ser desfeita") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_18.img");
        auto meio = disco::abrirImagem(caminho, true);
        auto pilha = disco::montarPilha(meio);

        const auto novo = setorAlteradoEm(8, {3, 4});
        pilha.topo->escreverSetores(8, 1, novo);
        CONFERE_IGUAL(pilha.desfazer->quantidadeDeAnotacoes(), std::size_t{1});
        CONFERE(pilha.topo->ler(8, 1) == novo);

        CONFERE(pilha.desfazer->desfazerUltima().has_value());
        CONFERE(pilha.topo->ler(8, 1) == setorPadrao(8));
        pilha.topo->sincronizar();
        // E no meio fisico, sob todos os niveis, o conteudo tambem voltou.
        CONFERE(pilha.meio->ler(8, 1) == setorPadrao(8));
    }

    // ------------------------------------------- write-ahead: registro primeiro
    // Antes desta regra, o setor era gravado e SO DEPOIS o registro ia para o
    // arquivo. Num disco fisico o caminho padrao era "\\.\PhysicalDriveN.
    // desfazer.txt", que nao e arquivo: a gravacao do registro falhava e o disco
    // ficava alterado sem nada que o desfizesse.
    PROVA("registro impossivel de gravar impede a escrita e o disco fica intacto") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_19.img");
        auto meio = disco::abrirImagem(caminho, true);
        const auto registro = (std::filesystem::path(caminho).parent_path() /
                               "diskeditor_pasta_que_nao_existe" / "x.desfazer.txt")
                                  .string();
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao(registro));

        CONFERE_LANCA(escrever(reg, 4, 1, setorAlteradoEm(4, {0, 1})),
                      disco::ErroDeDispositivo);
        CONFERE(meio->ler(4, 1) == setorPadrao(4));
        CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{0});
    }

    // O registro e regravado por inteiro a cada escrita. Ate 01/12/2026 isso
    // era feito com trunc no proprio arquivo e sem conferir a escrita: uma
    // falha no meio (disco cheio) deixava o registro cortado, salvar()
    // terminava "bem" e o setor era gravado sem o desfazer.
    PROVA("registro e gravado por inteiro antes de trocar o antigo (escrita atomica)") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_atomico.img");
        const auto registro = caminho + ".desfazer.txt";
        std::error_code erro;
        std::filesystem::remove(registro, erro);
        std::filesystem::remove_all(registro + ".novo", erro);
        {
            auto meio = disco::abrirImagem(caminho, true);
            disco::RegistroDeDesfazer reg(meio, configSemConfirmacao(registro));
            escrever(reg, 3, 1, setorAlteradoEm(3, {0}));
            CONFERE(std::filesystem::exists(registro));
            CONFERE(!std::filesystem::exists(registro + ".novo"));   // nada sobra
        }
        std::string antigo;
        {
            std::ifstream e(registro, std::ios::binary);
            antigo.assign(std::istreambuf_iterator<char>(e), std::istreambuf_iterator<char>());
        }

        // Uma PASTA com o nome do temporario: o arquivo temporario nao pode
        // ser criado, como num disco cheio ou sem permissao.
        std::filesystem::create_directory(registro + ".novo");
        {
            auto meio = disco::abrirImagem(caminho, true);
            disco::RegistroDeDesfazer reg(meio, configSemConfirmacao(registro));
            reg.carregarRegistro();
            CONFERE_LANCA(escrever(reg, 5, 1, setorAlteradoEm(5, {1})), disco::ErroDeDispositivo);
            CONFERE(meio->ler(5, 1) == setorPadrao(5));   // o setor nao mudou
        }
        std::string depois;
        {
            std::ifstream e(registro, std::ios::binary);
            depois.assign(std::istreambuf_iterator<char>(e), std::istreambuf_iterator<char>());
        }
        CONFERE(depois == antigo);   // e o registro antigo continua inteiro
        std::filesystem::remove_all(registro + ".novo", erro);
        std::filesystem::remove(registro, erro);
        std::filesystem::remove(caminho, erro);
    }

    // Um registro que nao pode ser lido nao impede ABRIR o alvo (a GUI segue
    // para leitura), mas bloqueia toda escrita e nunca e sobrescrito. Ate
    // 01/12/2026 a GUI nem abria a imagem; e, se seguisse com historico
    // vazio, a proxima gravacao apagaria o arquivo.
    PROVA("registro ilegivel: carga lanca, escrita e desfazer bloqueados, arquivo intocado") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_ilegivel.img");
        const auto registro = caminho + ".desfazer.txt";
        const std::string corrompido =
            "# DiskEditor - registro de desfazer v1\nANOTACAO 1\nLBA abc\nFIM\n";
        std::ofstream(registro, std::ios::binary | std::ios::trunc) << corrompido;
        {
            auto meio = disco::abrirImagem(caminho, true);
            disco::RegistroDeDesfazer reg(meio, configSemConfirmacao(registro));
            CONFERE(reg.bloqueio().empty());
            CONFERE_LANCA(reg.carregarRegistro(), disco::ErroDeEstrutura);
            CONFERE(!reg.bloqueio().empty());
            CONFERE(reg.bloqueio().find("LBA") != std::string::npos);
            // Ler continua possivel.
            CONFERE(reg.ler(4, 1) == setorPadrao(4));
            // Escrever e desfazer, nao.
            CONFERE_LANCA(escrever(reg, 4, 1, setorAlteradoEm(4, {0})), disco::EscritaNegada);
            CONFERE(meio->ler(4, 1) == setorPadrao(4));
            CONFERE_LANCA(reg.desfazer(1, /*forcar=*/true), disco::EscritaNegada);
        }   // o destrutor salvaria o registro: nao pode sobrescrever
        std::string depois;
        {
            std::ifstream e(registro, std::ios::binary);
            depois.assign(std::istreambuf_iterator<char>(e), std::istreambuf_iterator<char>());
        }
        CONFERE(depois == corrompido);
        std::error_code erro;
        std::filesystem::remove(registro, erro);
        std::filesystem::remove(caminho, erro);
    }

    PROVA("registro forjado declarando um bloco gigante e recusado sem alocar gigabytes") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_gigante.img");
        const auto registro = caminho + ".desfazer.txt";
        std::ofstream(registro, std::ios::binary | std::ios::trunc)
            << "ANOTACAO 1\nLBA 4\nSETORES 1\nANTES 999999999999\nAA BB\nFIM\n";
        {
            auto meio = disco::abrirImagem(caminho, true);
            disco::RegistroDeDesfazer reg(meio, configSemConfirmacao(registro));
            // Truncado (declara quase 1 TB e traz 2 bytes): recusado como
            // estrutura invalida, e nao com bad_alloc.
            CONFERE_LANCA(reg.carregarRegistro(), disco::ErroDeEstrutura);
            CONFERE(!reg.bloqueio().empty());
        }
        std::error_code erro;
        std::filesystem::remove(registro, erro);
        std::filesystem::remove(caminho, erro);
    }

    PROVA("o caminho padrao do registro de um disco fisico e um arquivo valido") {
        CONFERE_IGUAL(disco::caminhoPadraoDoRegistro("teste.img"),
                      std::string("teste.img.desfazer.txt"));
        const auto nome = [](const char* alvo) {
            return std::filesystem::path(disco::caminhoPadraoDoRegistro(alvo))
                .filename()
                .string();
        };
        // Todas as grafias do mesmo disco dao o mesmo arquivo.
        CONFERE_IGUAL(nome("\\\\.\\PhysicalDrive2"), std::string("PhysicalDrive2.desfazer.txt"));
        CONFERE_IGUAL(nome("//./PhysicalDrive2"), std::string("PhysicalDrive2.desfazer.txt"));
        CONFERE_IGUAL(nome("\\\\?\\PhysicalDrive2"), std::string("PhysicalDrive2.desfazer.txt"));
        CONFERE_IGUAL(nome("\\\\.\\C:"), std::string("C.desfazer.txt"));
        CONFERE_IGUAL(nome("\\\\.\\GLOBALROOT\\Device\\Harddisk2\\DR0"),
                      std::string("GLOBALROOT_Device_Harddisk2_DR0.desfazer.txt"));
        // E nenhum fica no espaco de dispositivos do Windows.
        const auto completo = disco::caminhoPadraoDoRegistro("//./PhysicalDrive2");
        CONFERE(completo.rfind("\\\\", 0) != 0 && completo.rfind("//", 0) != 0);
    }

    // ------------------------------- desfazer confere o disco antes de restaurar
    PROVA("desfazer recusa quando o disco nao contem mais o 'depois' da anotacao") {
        // O caso real: o registro "PhysicalDrive2.desfazer.txt" foi feito com o
        // pendrive A e e carregado com o pendrive B, que recebeu o mesmo numero.
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_20.img");
        auto meio = disco::abrirImagem(caminho, true);
        disco::RegistroDeDesfazer reg(meio, configSemConfirmacao());
        escrever(reg, 6, 1, setorAlteradoEm(6, {1, 2, 3}));

        const auto outroConteudo = setorAlteradoEm(6, {100});
        meio->escreverSetores(6, 1, outroConteudo, disco::Prioridade::Normal);   // por fora

        CONFERE_LANCA(reg.desfazer(1), disco::EscritaNegada);
        CONFERE(meio->ler(6, 1) == outroConteudo);          // nada foi restaurado
        CONFERE_IGUAL(reg.desfazerTudo(), std::size_t{0});   // e o desfazerTudo pula
        CONFERE(meio->ler(6, 1) == outroConteudo);

        CONFERE(reg.desfazer(1, /*forcar=*/true));           // so com forcar
        CONFERE(meio->ler(6, 1) == setorPadrao(6));
    }

    // --------------------------------- escrita que falha depois do write-ahead
    PROVA("escrita que falha nao deixa anotacao fantasma no arquivo do registro") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_21.img");
        const auto registro = prova::caminhoTemporario("diskeditor_teste_desfazer_21.txt");
        std::filesystem::remove(registro);
        auto falho = std::make_shared<FalhaNaEscrita>(disco::abrirImagem(caminho, true));
        falho->falhar = true;
        disco::RegistroDeDesfazer reg(falho, configSemConfirmacao(registro));

        CONFERE_LANCA(escrever(reg, 4, 1, setorAlteradoEm(4, {0})), disco::ErroDeDispositivo);
        CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{0});
        // O passo 4 gravou o arquivo com a anotacao; a falha o apagou.
        CONFERE(!std::filesystem::exists(registro));
    }

    PROVA("escrita que falha com o historico cheio nao perde a anotacao mais antiga") {
        const auto caminho = fabricarImagem("diskeditor_teste_desfazer_22.img");
        const auto registro = prova::caminhoTemporario("diskeditor_teste_desfazer_22.txt");
        std::filesystem::remove(registro);
        auto falho = std::make_shared<FalhaNaEscrita>(disco::abrirImagem(caminho, true));
        auto cfg = configSemConfirmacao(registro);
        cfg.limiteDeAnotacoes = 1;
        disco::RegistroDeDesfazer reg(falho, cfg);

        escrever(reg, 4, 1, setorAlteradoEm(4, {0}));        // anotacao 1, real
        falho->falhar = true;
        CONFERE_LANCA(escrever(reg, 5, 1, setorAlteradoEm(5, {0})), disco::ErroDeDispositivo);

        // A anotacao 1 continua, em memoria e no arquivo, e ainda desfaz.
        CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{1});
        disco::RegistroDeDesfazer outra(disco::abrirImagem(caminho, true),
                                        configSemConfirmacao(registro));
        outra.carregarRegistro();
        CONFERE_IGUAL(outra.quantidadeDeAnotacoes(), std::size_t{1});
        CONFERE(outra.desfazer(1));
        CONFERE(outra.ler(4, 1) == setorPadrao(4));
    }

    PROVA("montarPilha sem meio lanca ErroDeDispositivo") {
        CONFERE_LANCA(disco::montarPilha(nullptr), disco::ErroDeDispositivo);
    }

    return prova::resultado();
}
