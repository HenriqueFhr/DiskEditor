// ---------------------------------------------------------------------------
// tests/teste_escalonador.cpp  -  a fila de prontos de E/S
//
// O desafio de testar um escalonador e torna-lo DETERMINISTICO. A solucao aqui
// e um dispositivo com PORTAO: a primeira leitura que chega ao meio fica
// presa, de modo que a servidora esta ocupada enquanto as outras requisicoes
// entram na fila, uma a uma, em ordem conferida. Quando o portao abre, a fila
// tem exatamente o conteudo que o teste montou, e a ordem de atendimento passa
// a ser consequencia unica da politica.
//
// E, de passagem, a demonstracao de que `lerSetores` leva a thread chamadora
// de EXECUCAO para ESPERA: as threads do teste ficam todas bloqueadas dentro de
// `lerSetores` enquanto o portao esta fechado.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

#include "disco/dispositivo/escalonador_io.hpp"
#include "prova.hpp"

namespace {

constexpr std::size_t kBps = 512;

std::vector<std::byte> setorEsperado(disco::Lba lba, std::size_t bps = kBps) {
    std::vector<std::byte> setor(bps);
    for (std::size_t i = 0; i < bps; ++i) {
        const auto deslocamento = static_cast<unsigned>((i % 8) * 8);
        setor[i] = static_cast<std::byte>((lba >> deslocamento) & 0xFFu);
    }
    return setor;
}

std::string fabricarImagem(const char* nome, std::uint64_t setores) {
    const std::string caminho =
        (std::filesystem::temp_directory_path() / nome).string();
    std::ofstream saida(caminho, std::ios::binary | std::ios::trunc);
    for (disco::Lba l = 0; l < setores; ++l) {
        const auto setor = setorEsperado(l);
        saida.write(reinterpret_cast<const char*>(setor.data()),
                    static_cast<std::streamsize>(setor.size()));
    }
    return caminho;
}

bool conferirSetores(const std::vector<std::byte>& buffer, disco::Lba inicio,
                     std::size_t n) {
    if (buffer.size() != n * kBps) return false;
    for (std::size_t s = 0; s < n; ++s) {
        const auto esperado = setorEsperado(inicio + s);
        if (!std::equal(esperado.begin(), esperado.end(),
                        buffer.begin() + static_cast<std::ptrdiff_t>(s * kBps))) {
            return false;
        }
    }
    return true;
}

/// Dispositivo que prende a PRIMEIRA leitura ate ser liberado. E o equivalente,
/// no teste, de um disco lento: e a lentidao do dispositivo que faz a fila de
/// prontos existir.
class DispositivoComPortao final : public disco::Dispositivo {
public:
    explicit DispositivoComPortao(disco::DispositivoPtr abaixo)
        : abaixo_(std::move(abaixo)) {}

    [[nodiscard]] const disco::InfoDispositivo& info() const override {
        return abaixo_->info();
    }

    void lerSetores(disco::Lba inicio, std::size_t quantidade,
                    std::span<std::byte> destino, disco::Prioridade p) override {
        {
            std::unique_lock<std::mutex> trava(mtx_);
            if (!primeiraChegou_) {
                primeiraChegou_ = true;
                aviso_.notify_all();
                aviso_.wait(trava, [this] { return liberado_; });
            }
        }
        abaixo_->lerSetores(inicio, quantidade, destino, p);
    }

    void escreverSetores(disco::Lba inicio, std::size_t quantidade,
                         std::span<const std::byte> origem,
                         disco::Prioridade p) override {
        abaixo_->escreverSetores(inicio, quantidade, origem, p);
    }

    void esperarPrimeira() {
        std::unique_lock<std::mutex> trava(mtx_);
        aviso_.wait(trava, [this] { return primeiraChegou_; });
    }

    void liberar() {
        {
            std::lock_guard<std::mutex> trava(mtx_);
            liberado_ = true;
        }
        aviso_.notify_all();
    }

private:
    disco::DispositivoPtr abaixo_;
    std::mutex mtx_;
    std::condition_variable aviso_;
    bool primeiraChegou_{false};
    bool liberado_{false};
};

/// Espera a fila atingir o tamanho pedido. Sem isso a ORDEM DE CHEGADA das
/// requisicoes do teste seria dada pelo acaso do escalonador do Windows.
bool esperarFila(const disco::EscalonadorDeIO& esc, std::size_t tamanho) {
    for (int tentativa = 0; tentativa < 5000; ++tentativa) {
        if (esc.estatisticas().tamanhoAtualDaFila == tamanho) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

struct Execucao {
    std::vector<disco::Lba> ordemDeAtendimento;
    std::uint64_t deslocamentoTotal{0};
    bool filaMontada{true};
    bool dadosCorretos{true};
};

/// Roda a sequencia de LBAs sob a politica dada. `lbas[0]` e a requisicao que
/// prende a servidora; as demais entram na fila em ordem garantida.
Execucao rodar(const std::string& imagem, disco::PoliticaDeEscalonamento politica,
               const std::vector<disco::Lba>& lbas) {
    Execucao saida;
    auto portao = std::make_shared<DispositivoComPortao>(disco::abrirImagem(imagem));

    disco::EscalonadorDeIO::Config cfg;
    cfg.politica = politica;
    cfg.servidoras = 1;
    cfg.quantumEmSetores = 0;   // requisicoes de um setor: quantum irrelevante
    disco::EscalonadorDeIO esc(portao, cfg);

    std::vector<std::thread> tarefas;
    std::vector<std::vector<std::byte>> buffers(lbas.size());
    std::vector<char> ok(lbas.size(), 1);

    const auto pedir = [&](std::size_t i) {
        tarefas.emplace_back([&, i] {
            buffers[i] = esc.ler(lbas[i], 1);
            ok[i] = conferirSetores(buffers[i], lbas[i], 1) ? 1 : 0;
        });
    };

    pedir(0);
    portao->esperarPrimeira();          // a servidora esta presa no meio
    for (std::size_t i = 1; i < lbas.size(); ++i) {
        pedir(i);
        if (!esperarFila(esc, i)) saida.filaMontada = false;
    }
    portao->liberar();
    for (std::thread& t : tarefas) t.join();

    for (const disco::RequisicaoAtendida& r : esc.historico()) {
        saida.ordemDeAtendimento.push_back(r.inicio);
    }
    saida.deslocamentoTotal = esc.estatisticas().deslocamentoTotalDoCabecote;
    saida.dadosCorretos = std::all_of(ok.begin(), ok.end(), [](char c) { return c == 1; });
    return saida;
}

}  // namespace

int main() {
    const std::string imagem = fabricarImagem("diskeditor_teste_esc.img", 2048);

    // Sequencia montada a mao. A primeira requisicao (LBA 500) prende a
    // servidora; as quatro seguintes entram na fila nesta ordem.
    const std::vector<disco::Lba> sequencia{500, 100, 400, 90, 1000};

    PROVA("FCFS atende na ordem de chegada") {
        const auto r = rodar(imagem, disco::PoliticaDeEscalonamento::Fcfs, sequencia);
        CONFERE(r.filaMontada);
        CONFERE(r.dadosCorretos);
        CONFERE(r.ordemDeAtendimento == sequencia);
        // 500 + |100-501| + |400-101| + |90-401| + |1000-91|
        CONFERE_IGUAL(r.deslocamentoTotal, std::uint64_t{2420});
    }

    PROVA("SSTF atende o LBA mais proximo do cabecote") {
        const auto r = rodar(imagem, disco::PoliticaDeEscalonamento::Sstf, sequencia);
        CONFERE(r.filaMontada);
        CONFERE(r.dadosCorretos);
        const std::vector<disco::Lba> esperada{500, 400, 100, 90, 1000};
        CONFERE(r.ordemDeAtendimento == esperada);
        // 500 + 101 + 301 + 11 + 909
        CONFERE_IGUAL(r.deslocamentoTotal, std::uint64_t{1822});
        CONFERE(r.deslocamentoTotal < 2420u);   // menos que o FCFS, como no slide
    }

    PROVA("SCAN varre num sentido e depois inverte") {
        const auto r = rodar(imagem, disco::PoliticaDeEscalonamento::Scan, sequencia);
        CONFERE(r.filaMontada);
        CONFERE(r.dadosCorretos);
        // Do LBA 501 para cima acha so o 1000; esgotado o sentido, inverte e
        // desce atendendo 400, 100 e 90.
        const std::vector<disco::Lba> esperada{500, 1000, 400, 100, 90};
        CONFERE(r.ordemDeAtendimento == esperada);
        // 500 + 499 + 601 + 301 + 11
        CONFERE_IGUAL(r.deslocamentoTotal, std::uint64_t{1912});
    }

    PROVA("C-SCAN volta ao inicio sem atender no caminho de volta") {
        const auto r = rodar(imagem, disco::PoliticaDeEscalonamento::CScan, sequencia);
        CONFERE(r.filaMontada);
        CONFERE(r.dadosCorretos);
        const std::vector<disco::Lba> esperada{500, 1000, 90, 100, 400};
        CONFERE(r.ordemDeAtendimento == esperada);
    }

    PROVA("a prioridade passa na frente, e o LBA desempata por chegada") {
        auto portao = std::make_shared<DispositivoComPortao>(disco::abrirImagem(imagem));
        disco::EscalonadorDeIO::Config cfg;
        cfg.politica = disco::PoliticaDeEscalonamento::Prioridade;
        cfg.servidoras = 1;
        cfg.quantumEmSetores = 0;
        cfg.envelhecimento = false;   // sem envelhecimento a ordem e estatica
        disco::EscalonadorDeIO esc(portao, cfg);

        std::vector<std::thread> tarefas;
        tarefas.emplace_back([&] { (void)esc.ler(500, 1, disco::Prioridade::Normal); });
        portao->esperarPrimeira();
        tarefas.emplace_back([&] { (void)esc.ler(10, 1, disco::Prioridade::Lote); });
        CONFERE(esperarFila(esc, 1));
        tarefas.emplace_back([&] { (void)esc.ler(20, 1, disco::Prioridade::Normal); });
        CONFERE(esperarFila(esc, 2));
        tarefas.emplace_back([&] { (void)esc.ler(30, 1, disco::Prioridade::Interativa); });
        CONFERE(esperarFila(esc, 3));
        portao->liberar();
        for (std::thread& t : tarefas) t.join();

        std::vector<disco::Lba> ordem;
        for (const auto& r : esc.historico()) ordem.push_back(r.inicio);
        const std::vector<disco::Lba> esperada{500, 30, 20, 10};
        CONFERE(ordem == esperada);
        // A requisicao de lote foi preterida duas vezes (perdeu para a
        // interativa e para a normal): e o indicio de starvation que o
        // envelhecimento existe para corrigir.
        CONFERE_IGUAL(esc.estatisticas().maiorEsperaNaFila, std::uint64_t{2});
        CONFERE_IGUAL(esc.estatisticas().maiorFilaObservada, std::size_t{3});
    }

    PROVA("o quantum preempta a requisicao e ela volta ao fim da fila") {
        auto meio = disco::abrirImagem(imagem);
        disco::EscalonadorDeIO::Config cfg;
        cfg.politica = disco::PoliticaDeEscalonamento::Circular;
        cfg.servidoras = 1;
        cfg.quantumEmSetores = 2;
        disco::EscalonadorDeIO esc(meio, cfg);

        CONFERE(conferirSetores(esc.ler(100, 5), 100, 5));
        const auto est = esc.estatisticas();
        CONFERE_IGUAL(est.requisicoes, std::uint64_t{1});
        CONFERE_IGUAL(est.setoresTransferidos, std::uint64_t{5});
        CONFERE_IGUAL(est.preempcoes, std::uint64_t{2});      // 2 + 2 + 1 setores
        CONFERE_IGUAL(est.trocasDeContexto, std::uint64_t{3});
        CONFERE_IGUAL(est.deslocamentoTotalDoCabecote, std::uint64_t{100});
        CONFERE_IGUAL(esc.historico().at(0).preempcoes, std::uint32_t{2});
        CONFERE(disco::escalonamentoEhPreemptivo(disco::PoliticaDeEscalonamento::Circular));
        CONFERE(!disco::escalonamentoEhPreemptivo(disco::PoliticaDeEscalonamento::Fcfs));
    }

    PROVA("comparar politicas reexecuta a sequencia sem tocar no disco") {
        // O exercicio classico de escalonamento de disco, com os LBAs
        // multiplicados por 100 para que o avanco do cabecote de um setor por
        // requisicao nao mude os desempates.
        const std::vector<disco::Lba> pedidos{9800, 18300, 3700, 12200,
                                              1400, 12400, 6500, 6700};
        std::vector<disco::RequisicaoAtendida> seq;
        std::uint64_t id = 1;
        for (const disco::Lba l : pedidos) {
            disco::RequisicaoAtendida r;
            r.id = id++;
            r.inicio = l;
            r.quantidadeDeSetores = 1;
            r.chegadaMs = 0.0;      // todas ja na fila: comparacao de ordem pura
            seq.push_back(r);
        }

        auto meio = disco::abrirImagem(imagem);
        disco::EscalonadorDeIO esc(meio, disco::EscalonadorDeIO::Config{});
        const auto tabela = esc.compararPoliticas(seq, 5300);
        CONFERE_IGUAL(tabela.size(), std::size_t{9});

        const auto achar = [&](disco::PoliticaDeEscalonamento p) {
            return *std::find_if(tabela.begin(), tabela.end(),
                                 [p](const disco::EscalonadorDeIO::Comparacao& c) {
                                     return c.politica == p;
                                 });
        };

        const auto fcfs = achar(disco::PoliticaDeEscalonamento::Fcfs);
        CONFERE(fcfs.ordemDeAtendimento == pedidos);
        CONFERE_IGUAL(fcfs.deslocamentoTotal, std::uint64_t{63999});

        const auto sstf = achar(disco::PoliticaDeEscalonamento::Sstf);
        const std::vector<disco::Lba> ordemSstf{6500, 6700, 3700,  1400,
                                                9800, 12200, 12400, 18300};
        CONFERE(sstf.ordemDeAtendimento == ordemSstf);
        CONFERE_IGUAL(sstf.deslocamentoTotal, std::uint64_t{23597});
        // O resultado que o slide promete: SSTF desloca menos o cabecote.
        CONFERE(sstf.deslocamentoTotal < fcfs.deslocamentoTotal);
        CONFERE(sstf.turnaroundMedio < fcfs.turnaroundMedio);

        const auto scan = achar(disco::PoliticaDeEscalonamento::Scan);
        const std::vector<disco::Lba> ordemScan{6500, 6700, 9800, 12200,
                                                12400, 18300, 3700, 1400};
        CONFERE(scan.ordemDeAtendimento == ordemScan);
        CONFERE_IGUAL(scan.deslocamentoTotal, std::uint64_t{29897});
        CONFERE(scan.deslocamentoTotal < fcfs.deslocamentoTotal);

        const auto sjf = achar(disco::PoliticaDeEscalonamento::Sjf);
        CONFERE_IGUAL(sjf.ordemDeAtendimento.size(), pedidos.size());
        for (const auto& c : tabela) {
            CONFERE_IGUAL(c.ordemDeAtendimento.size(), pedidos.size());
            CONFERE(c.turnaroundMedio > 0.0);
        }
    }

    PROVA("SJF atende primeiro a requisicao menor") {
        std::vector<disco::RequisicaoAtendida> seq;
        const std::vector<std::size_t> tamanhos{64, 8, 32, 1};
        std::uint64_t id = 1;
        for (const std::size_t n : tamanhos) {
            disco::RequisicaoAtendida r;
            r.id = id;
            r.inicio = 1000 * id;
            r.quantidadeDeSetores = n;
            r.chegadaMs = 0.0;
            seq.push_back(r);
            ++id;
        }
        auto meio = disco::abrirImagem(imagem);
        disco::EscalonadorDeIO esc(meio, disco::EscalonadorDeIO::Config{});
        const auto tabela = esc.compararPoliticas(seq, 0);
        const auto sjf = *std::find_if(
            tabela.begin(), tabela.end(),
            [](const disco::EscalonadorDeIO::Comparacao& c) {
                return c.politica == disco::PoliticaDeEscalonamento::Sjf;
            });
        const std::vector<disco::Lba> esperada{4000, 2000, 3000, 1000};
        CONFERE(sjf.ordemDeAtendimento == esperada);
    }

    PROVA("varias servidoras atendem uma fila unica sem corromper dado") {
        auto meio = disco::abrirImagem(imagem);
        disco::EscalonadorDeIO::Config cfg;
        cfg.politica = disco::PoliticaDeEscalonamento::Sstf;
        cfg.servidoras = 4;
        cfg.quantumEmSetores = 8;
        disco::EscalonadorDeIO esc(meio, cfg);

        constexpr std::size_t kThreads = 8;
        constexpr std::size_t kPorThread = 16;
        std::vector<char> ok(kThreads, 1);
        std::vector<std::thread> tarefas;
        for (std::size_t t = 0; t < kThreads; ++t) {
            tarefas.emplace_back([&, t] {
                for (std::size_t i = 0; i < kPorThread; ++i) {
                    const disco::Lba lba = (t * 97 + i * 13) % 2000;
                    const auto dados = esc.ler(lba, 4, disco::Prioridade::Normal);
                    if (!conferirSetores(dados, lba, 4)) ok[t] = 0;
                }
            });
        }
        for (std::thread& t : tarefas) t.join();
        CONFERE(std::all_of(ok.begin(), ok.end(), [](char c) { return c == 1; }));

        const auto est = esc.estatisticas();
        CONFERE_IGUAL(est.requisicoes, std::uint64_t{kThreads * kPorThread});
        CONFERE_IGUAL(est.setoresTransferidos, std::uint64_t{kThreads * kPorThread * 4});
        CONFERE(est.turnaroundMedioMs >= est.esperaMediaMs);
        CONFERE_IGUAL(esc.historico().size(), kThreads * kPorThread);
        CONFERE(esc.estatisticas().tamanhoAtualDaFila == 0);
    }

    PROVA("o destrutor nao deixa thread pendurada nem requisicao orfa") {
        // Se alguma servidora nao fosse acordada no encerramento, este caso
        // simplesmente nunca terminaria - e o proprio teste e a prova.
        for (int volta = 0; volta < 20; ++volta) {
            auto meio = disco::abrirImagem(imagem);
            disco::EscalonadorDeIO::Config cfg;
            cfg.servidoras = 3;
            disco::EscalonadorDeIO esc(meio, cfg);
            if (volta % 2 == 0) {
                std::vector<std::thread> tarefas;
                for (int i = 0; i < 4; ++i) {
                    tarefas.emplace_back([&esc, i] {
                        (void)esc.ler(static_cast<disco::Lba>(i * 11), 2);
                    });
                }
                for (std::thread& t : tarefas) t.join();
            }
        }
        CONFERE(true);
    }

    PROVA("o escalonador devolve o dado certo e confere limites") {
        auto meio = disco::abrirImagem(imagem);
        disco::EscalonadorDeIO esc(meio, disco::EscalonadorDeIO::Config{});
        CONFERE(conferirSetores(esc.ler(0, 1), 0, 1));
        CONFERE(conferirSetores(esc.ler(2047, 1), 2047, 1));
        CONFERE_LANCA(esc.ler(2048, 1), disco::ErroDeDispositivo);
        CONFERE_LANCA(esc.ler(2040, 16), disco::ErroDeDispositivo);
        std::vector<std::byte> nada(kBps, std::byte{});
        CONFERE_LANCA(esc.escreverSetores(0, 1, nada, disco::Prioridade::Normal),
                      disco::EscritaNegada);   // imagem aberta somente leitura
        CONFERE_IGUAL(esc.posicaoDoCabecote(), disco::Lba{2048});
    }

    PROVA("os nomes das politicas vao e voltam") {
        const disco::PoliticaDeEscalonamento todas[] = {
            disco::PoliticaDeEscalonamento::Fcfs,
            disco::PoliticaDeEscalonamento::Sjf,
            disco::PoliticaDeEscalonamento::Circular,
            disco::PoliticaDeEscalonamento::Prioridade,
            disco::PoliticaDeEscalonamento::MultiplasFilas,
            disco::PoliticaDeEscalonamento::MultiplasFilasRealimentadas,
            disco::PoliticaDeEscalonamento::Sstf,
            disco::PoliticaDeEscalonamento::Scan,
            disco::PoliticaDeEscalonamento::CScan,
        };
        for (const auto p : todas) {
            CONFERE(disco::escalonamentoPorNome(disco::nomeDoEscalonamento(p)) == p);
        }
        CONFERE_LANCA(disco::escalonamentoPorNome("elevador-quantico"),
                      disco::ErroDeDispositivo);
    }

    return prova::resultado();
}
