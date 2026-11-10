// ---------------------------------------------------------------------------
// tests/teste_eventos.cpp  -  o vetor de interrupcao, em modo usuario
//
// Tres grupos de casos:
//
//  1. o despachante em si: vetor, classificacao, os cinco passos, mascara com
//     contagem, prioridade dos pendentes, nao mascaraveis;
//  2. a escrita interrompivel: o Ctrl-C mascarado espera a escrita terminar, o
//     nao mascaravel a aborta e desfaz, e para TODO ponto de injecao o meio
//     termina inteiro antigo ou inteiro novo. Um caso usa duas threads, com
//     sincronizacao por variavel de condicao, sem sleep;
//  3. os eventos reais: cada um disparado por uma estrutura fabricada
//     corrompida e percorrida pelas mesmas funcoes que a CLI usa.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "disco/arquivos/fat32.hpp"
#include "disco/arquivos/ntfs.hpp"
#include "disco/arquivos/sondas_de_eventos.hpp"
#include "disco/dispositivo/dispositivo_observado.hpp"
#include "disco/dispositivo/registro_desfazer.hpp"
#include "disco/nucleo/vetor_de_eventos.hpp"
#include "disco/particao/tabela_particoes.hpp"
#include "prova.hpp"

using namespace disco;

namespace {

constexpr std::size_t kBps = 512;

Evento ev(TipoDeEvento t, std::string origem = "teste") {
    return Evento{t, std::move(origem), "", std::nullopt};
}

/// Os registros tratados, na ordem em que foram atendidos.
std::vector<TipoDeEvento> ordemDosTratados(const DespachanteDeEventos& d) {
    auto reg = d.registro();
    std::vector<RegistroDeEvento> tratados;
    for (auto& r : reg) {
        if (r.desfecho == RegistroDeEvento::Desfecho::Tratado) tratados.push_back(r);
    }
    std::sort(tratados.begin(), tratados.end(), [](const auto& a, const auto& b) {
        return a.ordemDeAtendimento < b.ordemDeAtendimento;
    });
    std::vector<TipoDeEvento> s;
    for (const auto& r : tratados) s.push_back(r.evento.tipo);
    return s;
}

std::uint64_t tratados(const DespachanteDeEventos& d, TipoDeEvento t) {
    return d.contadores(t).tratados;
}

std::uint64_t totalDeSincronosTratados(const DespachanteDeEventos& d) {
    std::uint64_t n = 0;
    for (const auto& e : d.vetor()) {
        if (e.classe == ClasseDeEvento::Sincrono) n += d.contadores(e.tipo).tratados;
    }
    return n;
}

std::vector<std::byte> padrao(std::size_t setores, std::uint8_t semente) {
    std::vector<std::byte> v(setores * kBps);
    for (std::size_t i = 0; i < v.size(); ++i) {
        v[i] = static_cast<std::byte>((i * 7 + semente) & 0xFF);
    }
    return v;
}

/// Dispositivo de memoria com falhas programaveis. Envolve um dispositivo de
/// memoria verdadeiro e falha a partir da escrita numero `falharDaEscrita`
/// (contando de 1), com a mensagem no formato da camada 1.
class DispositivoComFalha final : public Dispositivo {
public:
    DispositivoComFalha(DispositivoPtr meio, std::size_t falharDaEscrita,
                        bool falharSempreDepois, unsigned long codigo)
        : meio_(std::move(meio)),
          falharDaEscrita_(falharDaEscrita),
          sempre_(falharSempreDepois),
          codigo_(codigo) {}

    const InfoDispositivo& info() const override { return meio_->info(); }

    void lerSetores(Lba inicio, std::size_t n, std::span<std::byte> destino,
                    Prioridade p) override {
        if (falharLeitura_) {
            throw ErroDeDispositivo("falha ao ler o setor " + std::to_string(inicio) +
                                    ": Erro de dados (verificacao ciclica de "
                                    "redundancia). (erro " +
                                    std::to_string(codigo_) + ")");
        }
        meio_->lerSetores(inicio, n, destino, p);
    }

    void escreverSetores(Lba inicio, std::size_t n, std::span<const std::byte> origem,
                         Prioridade p) override {
        ++escritas_;
        const bool falha = sempre_ ? escritas_ >= falharDaEscrita_
                                   : escritas_ == falharDaEscrita_;
        if (falha) {
            throw ErroDeDispositivo("falha ao gravar o setor " + std::to_string(inicio) +
                                    ": dispositivo (erro " + std::to_string(codigo_) +
                                    ")");
        }
        meio_->escreverSetores(inicio, n, origem, p);
    }

    bool falharLeitura_{false};

private:
    DispositivoPtr meio_;
    std::size_t falharDaEscrita_;
    bool sempre_;
    unsigned long codigo_;
    std::size_t escritas_{0};
};

/// Dispositivo que PARA dentro da escrita de numero `pararNa` ate ser
/// liberado. Serve ao caso de duas threads: a outra thread sabe com certeza
/// que a escrita esta em curso quando sinaliza o Ctrl-C.
class DispositivoComPortao final : public Dispositivo {
public:
    DispositivoComPortao(DispositivoPtr meio, std::size_t pararNa)
        : meio_(std::move(meio)), pararNa_(pararNa) {}

    const InfoDispositivo& info() const override { return meio_->info(); }
    void lerSetores(Lba i, std::size_t n, std::span<std::byte> d, Prioridade p) override {
        meio_->lerSetores(i, n, d, p);
    }
    void escreverSetores(Lba inicio, std::size_t n, std::span<const std::byte> origem,
                         Prioridade p) override {
        if (++escritas_ == pararNa_) {
            std::unique_lock<std::mutex> t(m_);
            entrou_ = true;
            cv_.notify_all();
            cv_.wait(t, [&] { return liberado_; });
        }
        meio_->escreverSetores(inicio, n, origem, p);
    }

    void esperarEntrada() {
        std::unique_lock<std::mutex> t(m_);
        cv_.wait(t, [&] { return entrou_; });
    }
    void liberar() {
        std::lock_guard<std::mutex> t(m_);
        liberado_ = true;
        cv_.notify_all();
    }

private:
    DispositivoPtr meio_;
    std::size_t pararNa_;
    std::size_t escritas_{0};
    std::mutex m_;
    std::condition_variable cv_;
    bool entrou_{false};
    bool liberado_{false};
};

DispositivoPtr memoria(std::size_t setores, std::uint8_t semente) {
    return dispositivoDeMemoria(padrao(setores, semente), "memoria", kBps, true);
}

}  // namespace

int main() {
    // =======================================================================
    // 1. O despachante
    // =======================================================================
    PROVA("o vetor tem uma entrada por tipo, na posicao do proprio numero") {
        DespachanteDeEventos d;
        const auto v = d.vetor();
        CONFERE_IGUAL(v.size(), kTamanhoDoVetor);
        for (std::size_t i = 0; i < v.size(); ++i) {
            CONFERE_IGUAL(static_cast<std::size_t>(v[i].tipo), i);
            CONFERE(!v[i].rotina.empty());
            CONFERE(static_cast<bool>(v[i].tratador));
        }
    }

    PROVA("classificacao: excecoes sincronas e nao mascaraveis; interrupcoes com NMI") {
        DespachanteDeEventos d;
        for (const auto t : {TipoDeEvento::FalhaDeLeitura, TipoDeEvento::FalhaDeEscrita,
                             TipoDeEvento::ViolacaoDeProtecao, TipoDeEvento::CrcDaGptInvalido,
                             TipoDeEvento::FixupIncorreto,
                             TipoDeEvento::AssinaturaDeBootAusente}) {
            CONFERE(d.entrada(t).classe == ClasseDeEvento::Sincrono);
            CONFERE(!d.entrada(t).mascaravel);
        }
        CONFERE(d.entrada(TipoDeEvento::RemocaoDoDispositivo).classe ==
                ClasseDeEvento::Assincrono);
        CONFERE(!d.entrada(TipoDeEvento::RemocaoDoDispositivo).mascaravel);
        CONFERE(!d.entrada(TipoDeEvento::InterrupcaoForcada).mascaravel);
        CONFERE(d.entrada(TipoDeEvento::InterrupcaoDoUsuario).mascaravel);
        CONFERE(d.entrada(TipoDeEvento::Temporizador).mascaravel);
        // Os nao mascaraveis estao acima de todos os mascaraveis.
        CONFERE(d.entrada(TipoDeEvento::InterrupcaoForcada).prioridade >
                d.entrada(TipoDeEvento::InterrupcaoDoUsuario).prioridade);
        CONFERE(d.entrada(TipoDeEvento::RemocaoDoDispositivo).prioridade >
                d.entrada(TipoDeEvento::InterrupcaoForcada).prioridade);
    }

    PROVA("tipoPorNome reconhece apelidos e nomes completos") {
        CONFERE(tipoPorNome("ctrl-c") == TipoDeEvento::InterrupcaoDoUsuario);
        CONFERE(tipoPorNome("Remocao") == TipoDeEvento::RemocaoDoDispositivo);
        CONFERE(tipoPorNome("crc32 da gpt invalido") == TipoDeEvento::CrcDaGptInvalido);
        CONFERE(!tipoPorNome("inexistente").has_value());
    }

    PROVA("instalar troca so a rotina: classe, mascara e prioridade sao do tipo") {
        DespachanteDeEventos d;
        const auto antes = d.entrada(TipoDeEvento::Temporizador);
        int chamadas = 0;
        d.instalar(TipoDeEvento::Temporizador, "minhaRotina", [&](const Evento&) {
            ++chamadas;
            return RespostaDoTratador{"feito", false};
        });
        const auto depois = d.entrada(TipoDeEvento::Temporizador);
        CONFERE_IGUAL(depois.rotina, std::string("minhaRotina"));
        CONFERE_IGUAL(depois.prioridade, antes.prioridade);
        CONFERE(depois.mascaravel == antes.mascaravel);
        d.sinalizar(ev(TipoDeEvento::Temporizador));
        CONFERE_IGUAL(d.atenderPendentes(), std::size_t{1});
        CONFERE_IGUAL(chamadas, 1);
    }

    PROVA("sincrono e despachado na hora, com os cinco passos na ordem do slide") {
        DespachanteDeEventos d;
        OperacaoEmCurso op(d, "varredura de teste", false);
        d.avancarOperacao(7, "setor 7");
        d.sinalizar(Evento{TipoDeEvento::CrcDaGptInvalido, "gpt", "lido x", 1});
        const auto reg = d.registro();
        CONFERE_IGUAL(reg.size(), std::size_t{1});
        CONFERE(reg[0].desfecho == RegistroDeEvento::Desfecho::Tratado);
        CONFERE_IGUAL(reg[0].passos.size(), std::size_t{5});
        for (std::size_t i = 0; i < reg[0].passos.size(); ++i) {
            CONFERE_IGUAL(reg[0].passos[i].substr(0, 2), std::to_string(i + 1) + " ");
        }
        CONFERE(reg[0].passos[0].find("varredura de teste") != std::string::npos);
        CONFERE(reg[0].passos[0].find("unidade 7") != std::string::npos);
        CONFERE(reg[0].passos[2].find("vetor[3] -> tratarCrcDaGpt") != std::string::npos);
        CONFERE(reg[0].passos[4].find("unidade 7") != std::string::npos);
        CONFERE_IGUAL(d.pendentes(), std::size_t{0});
    }

    PROVA("assincrono fica pendente ate a fronteira de instrucao") {
        DespachanteDeEventos d;
        int chamadas = 0;
        d.instalar(TipoDeEvento::InterrupcaoDoUsuario, "r", [&](const Evento&) {
            ++chamadas;
            return RespostaDoTratador{"ok", true};
        });
        d.sinalizar(ev(TipoDeEvento::InterrupcaoDoUsuario));
        CONFERE_IGUAL(chamadas, 0);
        CONFERE_IGUAL(d.pendentes(), std::size_t{1});
        CONFERE(!d.encerramentoPedido());
        CONFERE_IGUAL(d.atenderPendentes(), std::size_t{1});
        CONFERE_IGUAL(chamadas, 1);
        CONFERE(d.encerramentoPedido());
    }

    PROVA("com varios pendentes, atende o de maior prioridade primeiro; empate e FIFO") {
        DespachanteDeEventos d;
        d.sinalizar(ev(TipoDeEvento::Temporizador, "t"));
        d.sinalizar(ev(TipoDeEvento::InterrupcaoDoUsuario, "c1"));
        d.sinalizar(ev(TipoDeEvento::RemocaoDoDispositivo, "r"));
        d.sinalizar(ev(TipoDeEvento::InterrupcaoDoUsuario, "c2"));
        d.sinalizar(ev(TipoDeEvento::InterrupcaoForcada, "b"));
        CONFERE_IGUAL(d.atenderPendentes(), std::size_t{5});
        const auto ordem = ordemDosTratados(d);
        const std::vector<TipoDeEvento> esperado = {
            TipoDeEvento::RemocaoDoDispositivo, TipoDeEvento::InterrupcaoForcada,
            TipoDeEvento::InterrupcaoDoUsuario, TipoDeEvento::InterrupcaoDoUsuario,
            TipoDeEvento::Temporizador};
        CONFERE(ordem == esperado);
        // Empate: c1 chegou antes de c2 e foi atendido antes.
        std::vector<std::string> origens;
        auto reg = d.registro();
        std::sort(reg.begin(), reg.end(), [](const auto& a, const auto& b) {
            return a.ordemDeAtendimento < b.ordemDeAtendimento;
        });
        for (const auto& r : reg) origens.push_back(r.evento.origem);
        CONFERE_IGUAL(origens[2], std::string("c1"));
        CONFERE_IGUAL(origens[3], std::string("c2"));
    }

    PROVA("mascarar adia e conta; desmascarar libera na proxima fronteira") {
        DespachanteDeEventos d;
        CONFERE(d.mascarar(TipoDeEvento::InterrupcaoDoUsuario));
        for (int i = 0; i < 3; ++i) d.sinalizar(ev(TipoDeEvento::InterrupcaoDoUsuario));
        CONFERE_IGUAL(d.atenderPendentes(), std::size_t{0});
        CONFERE_IGUAL(d.contadores(TipoDeEvento::InterrupcaoDoUsuario).adiados,
                      std::uint64_t{3});
        CONFERE_IGUAL(d.pendentes(), std::size_t{3});
        d.desmascarar(TipoDeEvento::InterrupcaoDoUsuario);
        // Desmascarar nao atende sozinho: e preciso uma fronteira.
        CONFERE_IGUAL(tratados(d, TipoDeEvento::InterrupcaoDoUsuario), std::uint64_t{0});
        CONFERE_IGUAL(d.atenderPendentes(), std::size_t{3});
        CONFERE_IGUAL(tratados(d, TipoDeEvento::InterrupcaoDoUsuario), std::uint64_t{3});
    }

    PROVA("mascara em modo descarte conta e esquece") {
        DespachanteDeEventos d;
        CONFERE(d.mascarar(TipoDeEvento::Temporizador, ModoDeMascara::Descartar));
        d.sinalizar(ev(TipoDeEvento::Temporizador));
        d.sinalizar(ev(TipoDeEvento::Temporizador));
        d.desmascarar(TipoDeEvento::Temporizador);
        CONFERE_IGUAL(d.atenderPendentes(), std::size_t{0});
        CONFERE_IGUAL(d.contadores(TipoDeEvento::Temporizador).descartados,
                      std::uint64_t{2});
        CONFERE_IGUAL(tratados(d, TipoDeEvento::Temporizador), std::uint64_t{0});
    }

    PROVA("nao mascaravel recusa a mascara e passa mesmo na secao sem interrupcoes") {
        DespachanteDeEventos d;
        CONFERE(!d.mascarar(TipoDeEvento::RemocaoDoDispositivo));
        CONFERE(!d.mascarar(TipoDeEvento::FixupIncorreto));
        const auto reg = d.registro();
        CONFERE_IGUAL(reg.size(), std::size_t{2});
        CONFERE(reg[0].desfecho == RegistroDeEvento::Desfecho::Recusado);
        {
            SecaoSemInterrupcoes sem(d);
            CONFERE(d.mascara(TipoDeEvento::InterrupcaoDoUsuario) == ModoDeMascara::Adiar);
            d.sinalizar(ev(TipoDeEvento::InterrupcaoDoUsuario));
            d.sinalizar(ev(TipoDeEvento::RemocaoDoDispositivo));
            CONFERE_IGUAL(d.atenderPendentes(), std::size_t{1});
            CONFERE_IGUAL(tratados(d, TipoDeEvento::RemocaoDoDispositivo), std::uint64_t{1});
            CONFERE_IGUAL(tratados(d, TipoDeEvento::InterrupcaoDoUsuario), std::uint64_t{0});
        }
        CONFERE(d.mascara(TipoDeEvento::InterrupcaoDoUsuario) == ModoDeMascara::Habilitado);
        CONFERE_IGUAL(d.atenderPendentes(), std::size_t{1});
    }

    PROVA("durante a rotina os mascaraveis ficam mascarados; o passo 5 restaura") {
        DespachanteDeEventos d;
        ModoDeMascara dentro = ModoDeMascara::Habilitado;
        d.instalar(TipoDeEvento::Temporizador, "r", [&](const Evento&) {
            dentro = d.mascara(TipoDeEvento::InterrupcaoDoUsuario);
            // Um Ctrl-C que chega DURANTE a rotina espera ela terminar.
            d.sinalizar(ev(TipoDeEvento::InterrupcaoDoUsuario));
            return RespostaDoTratador{"ok", false};
        });
        d.sinalizar(ev(TipoDeEvento::Temporizador));
        CONFERE_IGUAL(d.atenderPendentes(), std::size_t{2});
        CONFERE(dentro == ModoDeMascara::Adiar);
        CONFERE(d.mascara(TipoDeEvento::InterrupcaoDoUsuario) == ModoDeMascara::Habilitado);
        CONFERE_IGUAL(d.contadores(TipoDeEvento::InterrupcaoDoUsuario).adiados,
                      std::uint64_t{1});
        const auto ordem = ordemDosTratados(d);
        CONFERE(ordem.size() == 2 && ordem[0] == TipoDeEvento::Temporizador);
    }

    PROVA("excecao dentro de uma rotina e despachada aninhada, com profundidade 1") {
        DespachanteDeEventos d;
        d.instalar(TipoDeEvento::InterrupcaoDoUsuario, "r", [&](const Evento&) {
            d.sinalizar(ev(TipoDeEvento::FalhaDeLeitura));
            return RespostaDoTratador{"ok", false};
        });
        d.sinalizar(ev(TipoDeEvento::InterrupcaoDoUsuario));
        d.atenderPendentes();
        int aninhados = 0;
        for (const auto& r : d.registro()) {
            if (r.evento.tipo == TipoDeEvento::FalhaDeLeitura) {
                CONFERE_IGUAL(r.profundidade, 1);
                ++aninhados;
            }
        }
        CONFERE_IGUAL(aninhados, 1);
    }

    PROVA("rotina que lanca nao derruba o despacho: o passo 4 registra a falha") {
        DespachanteDeEventos d;
        d.instalar(TipoDeEvento::FalhaDeLeitura, "r", [](const Evento&) -> RespostaDoTratador {
            throw std::runtime_error("defeito na rotina");
        });
        d.sinalizar(ev(TipoDeEvento::FalhaDeLeitura));
        const auto reg = d.registro();
        CONFERE(reg.size() == 1 &&
                reg[0].passos[3].find("defeito na rotina") != std::string::npos);
    }

    PROVA("LigacaoDoConsole: Ctrl-C e Ctrl-Break viram eventos; so uma por vez") {
        DespachanteDeEventos d;
        CONFERE(!LigacaoDoConsole::simularSinal(0));   // sem ligacao: padrao do SO
        {
            LigacaoDoConsole ligacao(d);
            CONFERE_LANCA(LigacaoDoConsole{d}, std::logic_error);
            CONFERE(LigacaoDoConsole::simularSinal(0));
            CONFERE(LigacaoDoConsole::simularSinal(1));
            CONFERE(!LigacaoDoConsole::simularSinal(2));   // CTRL_CLOSE_EVENT
            CONFERE_IGUAL(d.pendentes(), std::size_t{2});
            d.atenderPendentes();
            const auto ordem = ordemDosTratados(d);
            CONFERE(ordem.size() == 2 && ordem[0] == TipoDeEvento::InterrupcaoForcada &&
                    ordem[1] == TipoDeEvento::InterrupcaoDoUsuario);
        }
        CONFERE(!LigacaoDoConsole::simularSinal(0));
    }

    // =======================================================================
    // 1b. Classificacao das falhas do dispositivo
    // =======================================================================
    PROVA("o codigo do Windows no fim da mensagem decide a causa da falha") {
        CONFERE(codigoDoWindowsNaMensagem("falha ao ler o setor 5: x (erro 23)") ==
                std::optional<unsigned long>{23});
        CONFERE(!codigoDoWindowsNaMensagem("sem codigo").has_value());
        CONFERE(classificarFalha("... (erro 23)") == CausaDaFalha::SetorIlegivel);
        CONFERE(classificarFalha("... (erro 1100)") == CausaDaFalha::FimDaMidia);
        CONFERE(classificarFalha("... (erro 1167)") == CausaDaFalha::DispositivoAusente);
        CONFERE(classificarFalha("... (erro 21)") == CausaDaFalha::DispositivoAusente);
        CONFERE(classificarFalha("faixa de setores fora do meio: LBA 9") ==
                CausaDaFalha::FimDaMidia);
        CONFERE(classificarFalha("... (erro 5)") == CausaDaFalha::Outra);
    }

    PROVA("ERROR_CRC numa leitura: evento sincrono, e a MESMA excecao continua saindo") {
        DespachanteDeEventos d;
        auto falho = std::make_shared<DispositivoComFalha>(memoria(8, 1), 0, false, 23);
        falho->falharLeitura_ = true;
        auto obs = observarDispositivo(falho, d);
        CONFERE_LANCA(obs->ler(3, 1), ErroDeDispositivo);
        CONFERE_IGUAL(tratados(d, TipoDeEvento::FalhaDeLeitura), std::uint64_t{1});
        CONFERE_IGUAL(d.contadores(TipoDeEvento::RemocaoDoDispositivo).sinalizados,
                      std::uint64_t{0});
        const auto reg = d.registro();
        CONFERE(reg.size() == 1 && reg[0].evento.setor == std::optional<std::uint64_t>{3});
        CONFERE(reg[0].evento.origem.find("setor ilegivel") != std::string::npos);
    }

    PROVA("leitura alem do fim de um dispositivo real: evento de fim da midia") {
        DespachanteDeEventos d;
        auto obs = observarDispositivo(memoria(8, 1), d);
        // Pela lerSetores, que e o caminho por onde a E/S passa. O atalho
        // ler() confere os limites ANTES de alocar o buffer (revisao de
        // seguranca, b2ba751: um campo forjado alocava gigabytes), entao um
        // pedido alem do fim e recusado sem chegar a nenhum dispositivo - nao
        // ha E/S a observar. O fim de midia relatado pelo Windows (erros 38 e
        // 1100) vem de dentro de lerSetores e continua sinalizado.
        std::vector<std::byte> destino(kBps);
        CONFERE_LANCA(obs->lerSetores(8, 1, destino, Prioridade::Interativa),
                      ErroDeDispositivo);
        const auto reg = d.registro();
        CONFERE(reg.size() == 1 &&
                reg[0].evento.origem.find("fim da midia") != std::string::npos);
    }

    PROVA("escrita negada: violacao de protecao, e a EscritaNegada original sai") {
        DespachanteDeEventos d;
        auto ro = dispositivoDeMemoria(padrao(8, 1), "ro", kBps, false);
        auto obs = observarDispositivo(ro, d);
        const auto dados = padrao(1, 9);
        CONFERE_LANCA(obs->escreverSetores(0, 1, dados), EscritaNegada);
        CONFERE_IGUAL(tratados(d, TipoDeEvento::ViolacaoDeProtecao), std::uint64_t{1});
    }

    PROVA("o decorador de observacao nao muda o resultado da leitura da tabela") {
        DespachanteDeEventos d;
        const auto img = fabricarAlvoComDefeito(DefeitoFabricado::Nenhum);
        auto puro = dispositivoDeMemoria(img, "puro", kBps, false);
        auto obs = observarDispositivo(dispositivoDeMemoria(img, "obs", kBps, false), d);
        const auto a = lerTabelaDeParticoes(*puro);
        const auto b = lerTabelaDeParticoes(*obs);
        CONFERE(a.formato == b.formato);
        CONFERE_IGUAL(a.particoes.size(), b.particoes.size());
        CONFERE_IGUAL(a.achados.size(), b.achados.size());
        CONFERE(a.particoes.size() == 1 &&
                a.particoes[0].primeiroSetor == b.particoes[0].primeiroSetor);
        CONFERE(d.registro().empty());
    }

    // =======================================================================
    // 2. A escrita interrompivel
    // =======================================================================
    const std::size_t kSetores = 8;
    const Lba kInicio = 4;

    PROVA("Ctrl-C durante a escrita e adiado: a escrita termina e ele e atendido depois") {
        DespachanteDeEventos d;
        auto meio = memoria(32, 1);
        const auto novos = padrao(kSetores, 77);
        OpcoesDaEscritaInterrompivel o;
        o.antesDaUnidade = [&](std::size_t u) {
            if (u == 3) d.sinalizar(ev(TipoDeEvento::InterrupcaoDoUsuario, "console"));
        };
        const auto r = escreverComInterrupcoes(*meio, d, kInicio, novos, o);
        CONFERE(r.desfecho == ResultadoDaEscritaInterrompivel::Desfecho::Concluida);
        CONFERE_IGUAL(r.unidadesGravadas, kSetores);
        CONFERE(r.encerramentoPedido);
        CONFERE(meio->ler(kInicio, kSetores) == novos);
        CONFERE_IGUAL(d.contadores(TipoDeEvento::InterrupcaoDoUsuario).adiados,
                      std::uint64_t{1});
        // Atendido FORA da escrita: o contexto salvo ja nao e a escrita.
        for (const auto& reg : d.registro()) {
            if (reg.desfecho != RegistroDeEvento::Desfecho::Tratado) continue;
            CONFERE(!reg.abortouEscrita);
            CONFERE(reg.passos[0].find("escrita") == std::string::npos);
        }
    }

    PROVA("Ctrl-Break (nao mascaravel) aborta a escrita e desfaz o que foi gravado") {
        DespachanteDeEventos d;
        auto meio = memoria(32, 1);
        const auto antes = meio->ler(kInicio, kSetores);
        const auto novos = padrao(kSetores, 77);
        OpcoesDaEscritaInterrompivel o;
        o.antesDaUnidade = [&](std::size_t u) {
            if (u == 5) d.sinalizar(ev(TipoDeEvento::InterrupcaoForcada, "console"));
        };
        const auto r = escreverComInterrupcoes(*meio, d, kInicio, novos, o);
        CONFERE(r.desfecho == ResultadoDaEscritaInterrompivel::Desfecho::Desfeita);
        CONFERE_IGUAL(r.unidadesGravadas, std::size_t{5});
        CONFERE_IGUAL(r.unidadesDesfeitas, std::size_t{5});
        CONFERE(meio->ler(kInicio, kSetores) == antes);
        bool abortou = false;
        for (const auto& reg : d.registro()) abortou = abortou || reg.abortouEscrita;
        CONFERE(abortou);
    }

    PROVA("para todo ponto de injecao e todo evento, o meio fica todo antigo ou todo novo") {
        const TipoDeEvento eventos[] = {
            TipoDeEvento::InterrupcaoDoUsuario, TipoDeEvento::Temporizador,
            TipoDeEvento::InterrupcaoForcada, TipoDeEvento::RemocaoDoDispositivo};
        int combinacoes = 0;
        for (const std::size_t porUnidade : {std::size_t{1}, std::size_t{3}}) {
            const std::size_t unidades = (kSetores + porUnidade - 1) / porUnidade;
            for (std::size_t k = 0; k < unidades; ++k) {
                for (const auto t : eventos) {
                    DespachanteDeEventos d;
                    auto meio = memoria(32, 1);
                    const auto antes = meio->ler(kInicio, kSetores);
                    const auto novos = padrao(kSetores, 99);
                    OpcoesDaEscritaInterrompivel o;
                    o.setoresPorUnidade = porUnidade;
                    o.antesDaUnidade = [&](std::size_t u) {
                        if (u == k) d.sinalizar(ev(t));
                    };
                    const auto r = escreverComInterrupcoes(*meio, d, kInicio, novos, o);
                    const auto depois = meio->ler(kInicio, kSetores);
                    CONFERE(depois == antes || depois == novos);
                    const bool nmi = !d.entrada(t).mascaravel;
                    CONFERE(depois == (nmi ? antes : novos));
                    CONFERE(r.encerramentoPedido);
                    ++combinacoes;
                }
            }
        }
        CONFERE_IGUAL(combinacoes, (8 + 3) * 4);
    }

    PROVA("falha transitoria de escrita: a unidade que falhou e desfeita junto") {
        DespachanteDeEventos d;
        auto base = memoria(32, 1);
        const auto antes = base->ler(kInicio, kSetores);
        auto falho = std::make_shared<DispositivoComFalha>(base, 4, false, 1117);
        auto obs = observarDispositivo(falho, d);
        const auto r = escreverComInterrupcoes(*obs, d, kInicio, padrao(kSetores, 5));
        CONFERE(r.desfecho == ResultadoDaEscritaInterrompivel::Desfecho::Desfeita);
        CONFERE_IGUAL(r.unidadesGravadas, std::size_t{3});
        CONFERE_IGUAL(r.unidadesDesfeitas, std::size_t{4});
        CONFERE(base->ler(kInicio, kSetores) == antes);
        CONFERE_IGUAL(tratados(d, TipoDeEvento::FalhaDeEscrita), std::uint64_t{1});
        CONFERE_IGUAL(d.contadores(TipoDeEvento::RemocaoDoDispositivo).sinalizados,
                      std::uint64_t{0});
    }

    PROVA("meio removido no meio da escrita: o desfazer tambem falha e o relato diz") {
        DespachanteDeEventos d;
        auto base = memoria(32, 1);
        // A partir da 4a escrita tudo falha com ERROR_DEVICE_NOT_CONNECTED.
        auto falho = std::make_shared<DispositivoComFalha>(base, 4, true, 1167);
        auto obs = observarDispositivo(falho, d);
        const auto r = escreverComInterrupcoes(*obs, d, kInicio, padrao(kSetores, 5));
        CONFERE(r.desfecho == ResultadoDaEscritaInterrompivel::Desfecho::Inconsistente);
        CONFERE_IGUAL(r.unidadesGravadas, std::size_t{3});
        CONFERE_IGUAL(r.unidadesDesfeitas, std::size_t{0});
        CONFERE_IGUAL(r.setoresNaoRestaurados.size(), std::size_t{4});
        CONFERE(r.setoresNaoRestaurados.front() == kInicio);
        // A remocao e uma interrupcao percebida na E/S: sinalizada uma vez por
        // escrita falha (a da unidade e as quatro do desfazer).
        CONFERE(d.contadores(TipoDeEvento::RemocaoDoDispositivo).tratados >= 1);
        CONFERE(r.encerramentoPedido);
    }

    PROVA("escrita recusada na metade (faixa protegida): desfaz so o que gravou") {
        // Um RegistroDeDesfazer de verdade, protegendo os setores 8 e 9: a
        // escrita de 4..11 grava 4..7, e recusada no 8 e volta ao original.
        DespachanteDeEventos d;
        auto base = memoria(32, 1);
        const auto antes = base->ler(kInicio, kSetores);
        RegistroDeDesfazer::Config cfg;
        cfg.exigirConfirmacao = false;
        auto pilha = montarPilha(base, CacheDeSetores::Config{}, EscalonadorDeIO::Config{},
                                 cfg);
        FaixaProtegida faixa;
        faixa.primeiroSetor = 8;
        faixa.quantidadeDeSetores = 2;
        faixa.motivo = "teste";
        pilha.desfazer->protegerFaixa(faixa);
        auto obs = observarDispositivo(pilha.topo, d);
        const auto r = escreverComInterrupcoes(*obs, d, kInicio, padrao(kSetores, 5));
        CONFERE(r.desfecho == ResultadoDaEscritaInterrompivel::Desfecho::Desfeita);
        CONFERE_IGUAL(r.unidadesGravadas, std::size_t{4});
        CONFERE_IGUAL(r.unidadesDesfeitas, std::size_t{4});
        CONFERE(r.setoresNaoRestaurados.empty());
        CONFERE(obs->ler(kInicio, kSetores) == antes);
        CONFERE_IGUAL(tratados(d, TipoDeEvento::ViolacaoDeProtecao), std::uint64_t{1});
    }

    PROVA("escrita concluida com Ctrl-C adiado fica no registro em arquivo e e desfeita") {
        // A escrita passa por um RegistroDeDesfazer que grava em arquivo; uma
        // pilha NOVA (outro "processo") carrega o arquivo e desfaz tudo. E o
        // caminho de 'eventos --escrever' seguido de 'desfazer'.
        const std::string arquivo = prova::caminhoTemporario("eventos-desfazer.txt");
        std::filesystem::remove(arquivo);
        auto base = memoria(32, 1);
        const auto antes = base->ler(kInicio, kSetores);
        RegistroDeDesfazer::Config cfg;
        cfg.exigirConfirmacao = false;
        cfg.arquivoDoRegistro = arquivo;
        {
            DespachanteDeEventos d;
            auto pilha = montarPilha(base, CacheDeSetores::Config{},
                                     EscalonadorDeIO::Config{}, cfg);
            OpcoesDaEscritaInterrompivel o;
            o.antesDaUnidade = [&](std::size_t u) {
                if (u == 2) d.sinalizar(ev(TipoDeEvento::InterrupcaoDoUsuario, "console"));
            };
            auto obs = observarDispositivo(pilha.topo, d);
            const auto r = escreverComInterrupcoes(*obs, d, kInicio, padrao(kSetores, 61), o);
            CONFERE(r.desfecho == ResultadoDaEscritaInterrompivel::Desfecho::Concluida);
            pilha.desfazer->salvarRegistro();
            pilha.topo->sincronizar();
        }
        CONFERE(base->ler(kInicio, kSetores) == padrao(kSetores, 61));
        CONFERE(std::filesystem::exists(arquivo));
        {
            auto pilha = montarPilha(base, CacheDeSetores::Config{},
                                     EscalonadorDeIO::Config{}, cfg);
            pilha.desfazer->carregarRegistro();
            CONFERE_IGUAL(pilha.desfazer->quantidadeDeAnotacoes(), kSetores);
            CONFERE_IGUAL(pilha.desfazer->desfazerTudo(), kSetores);
            pilha.topo->sincronizar();
        }
        CONFERE(base->ler(kInicio, kSetores) == antes);
        std::filesystem::remove(arquivo);
    }

    PROVA("nada gravado quando o conteudo anterior nao pode ser lido") {
        DespachanteDeEventos d;
        auto base = memoria(32, 1);
        auto falho = std::make_shared<DispositivoComFalha>(base, 1, true, 23);
        falho->falharLeitura_ = true;
        auto obs = observarDispositivo(falho, d);
        const auto r = escreverComInterrupcoes(*obs, d, kInicio, padrao(kSetores, 5));
        CONFERE(r.desfecho == ResultadoDaEscritaInterrompivel::Desfecho::NaoIniciada);
        CONFERE_IGUAL(r.unidadesGravadas, std::size_t{0});
        CONFERE_IGUAL(tratados(d, TipoDeEvento::FalhaDeLeitura), std::uint64_t{1});
    }

    PROVA("duas threads: Ctrl-C do console chega com a escrita parada no meio") {
        DespachanteDeEventos d;
        LigacaoDoConsole ligacao(d);
        auto base = memoria(32, 1);
        // A leitura do "antes" nao conta; a escrita da unidade 3 e a 4a.
        auto portao = std::make_shared<DispositivoComPortao>(base, 4);
        const auto novos = padrao(kSetores, 33);

        ResultadoDaEscritaInterrompivel r;
        std::thread escritora([&] {
            r = escreverComInterrupcoes(*portao, d, kInicio, novos);
        });
        portao->esperarEntrada();
        // A escrita esta DENTRO da unidade 3. O Ctrl-C vem desta outra thread,
        // pela mesma rotina que o Windows chamaria.
        const bool tratado = LigacaoDoConsole::simularSinal(0);
        const auto contexto = d.contexto();
        portao->liberar();
        escritora.join();

        CONFERE(tratado);
        CONFERE(contexto.ehEscrita);
        CONFERE_IGUAL(contexto.unidade, std::uint64_t{3});
        CONFERE(r.desfecho == ResultadoDaEscritaInterrompivel::Desfecho::Concluida);
        CONFERE(base->ler(kInicio, kSetores) == novos);
        CONFERE(r.encerramentoPedido);
        CONFERE_IGUAL(d.contadores(TipoDeEvento::InterrupcaoDoUsuario).adiados,
                      std::uint64_t{1});
        CONFERE_IGUAL(tratados(d, TipoDeEvento::InterrupcaoDoUsuario), std::uint64_t{1});
    }

    PROVA("duas threads: Ctrl-Break com a escrita parada no meio desfaz tudo") {
        DespachanteDeEventos d;
        LigacaoDoConsole ligacao(d);
        auto base = memoria(32, 1);
        const auto antes = base->ler(kInicio, kSetores);
        auto portao = std::make_shared<DispositivoComPortao>(base, 4);

        ResultadoDaEscritaInterrompivel r;
        std::thread escritora([&] {
            r = escreverComInterrupcoes(*portao, d, kInicio, padrao(kSetores, 33));
        });
        portao->esperarEntrada();
        LigacaoDoConsole::simularSinal(1);
        portao->liberar();
        escritora.join();

        // A unidade em curso termina (uma unidade nunca e partida); na
        // fronteira seguinte o NMI e atendido e as 4 unidades sao desfeitas.
        CONFERE(r.desfecho == ResultadoDaEscritaInterrompivel::Desfecho::Desfeita);
        CONFERE_IGUAL(r.unidadesGravadas, std::size_t{4});
        CONFERE_IGUAL(r.unidadesDesfeitas, std::size_t{4});
        CONFERE(base->ler(kInicio, kSetores) == antes);
    }

    // =======================================================================
    // 3. Eventos reais, por estrutura fabricada corrompida
    // =======================================================================
    const auto varrer = [](const std::vector<std::byte>& img, DespachanteDeEventos& d,
                           OpcoesDaVarredura o = {}) {
        auto obs = observarDispositivo(dispositivoDeMemoria(img, "alvo", kBps, false), d);
        return varrerComEventos(obs, d, o);
    };

    PROVA("imagem FAT32 intacta: varredura sem evento algum") {
        DespachanteDeEventos d;
        const auto r = varrer(fabricarAlvoComDefeito(DefeitoFabricado::Nenhum), d);
        CONFERE_IGUAL(totalDeSincronosTratados(d), std::uint64_t{0});
        CONFERE(!r.interrompida);
        CONFERE(r.estruturasExaminadas >= 3);
    }

    PROVA("CRC32 da GPT invalido: o decodificador concorda e o evento e sinalizado") {
        DespachanteDeEventos d;
        const auto img = fabricarAlvoComDefeito(DefeitoFabricado::CrcDaGpt);
        auto puro = dispositivoDeMemoria(img, "gpt", kBps, false);
        const auto tabela = lerTabelaDeParticoes(*puro);
        CONFERE(tabela.gpt.has_value());
        CONFERE(tabela.gpt && !tabela.gpt->crcDoCabecalhoConfere);
        varrer(img, d);
        CONFERE_IGUAL(tratados(d, TipoDeEvento::CrcDaGptInvalido), std::uint64_t{1});
        CONFERE_IGUAL(totalDeSincronosTratados(d), std::uint64_t{1});
    }

    PROVA("assinatura do setor 0 apagada: um evento, no LBA 0") {
        DespachanteDeEventos d;
        varrer(fabricarAlvoComDefeito(DefeitoFabricado::AssinaturaDoMbr), d);
        CONFERE_IGUAL(tratados(d, TipoDeEvento::AssinaturaDeBootAusente), std::uint64_t{1});
        for (const auto& r : d.registro()) {
            if (r.evento.tipo == TipoDeEvento::AssinaturaDeBootAusente) {
                CONFERE(r.evento.setor == std::optional<std::uint64_t>{0});
            }
        }
    }

    PROVA("assinatura do setor de boot do volume apagada: evento no LBA da particao") {
        DespachanteDeEventos d;
        varrer(fabricarAlvoComDefeito(DefeitoFabricado::AssinaturaDoVolume), d);
        CONFERE_IGUAL(tratados(d, TipoDeEvento::AssinaturaDeBootAusente), std::uint64_t{1});
        CONFERE_IGUAL(totalDeSincronosTratados(d), std::uint64_t{1});
        for (const auto& r : d.registro()) {
            if (r.evento.tipo == TipoDeEvento::AssinaturaDeBootAusente) {
                CONFERE(r.evento.setor == std::optional<std::uint64_t>{2048});
            }
        }
    }

    PROVA("fixup de registro MFT incorreto (fabrica): um evento, no setor certo") {
        DespachanteDeEventos d;
        varrer(fabricarAlvoComDefeito(DefeitoFabricado::FixupDoMft), d);
        CONFERE_IGUAL(tratados(d, TipoDeEvento::FixupIncorreto), std::uint64_t{1});
        CONFERE_IGUAL(totalDeSincronosTratados(d), std::uint64_t{1});
    }

    PROVA("fixup de registro MFT estragado pelo PROPRIO teste: o evento aponta o LBA") {
        // Independente da fabrica de defeitos: o teste escolhe o registro e o
        // setor, e confere o LBA exato no evento.
        auto vol = ntfs::fabricarVolumeNtfsDeTeste();
        const std::uint64_t reg = vol.registroPorNome.at("residente.txt");
        const std::size_t off = static_cast<std::size_t>(
            vol.lcnDoMft * vol.bytesPorCluster + reg * vol.bytesPorRegistroMft);
        vol.imagem[off + 2 * kBps - 1] ^= std::byte{0xFF};   // fim do setor 1
        DespachanteDeEventos d;
        varrer(vol.imagem, d);
        CONFERE_IGUAL(tratados(d, TipoDeEvento::FixupIncorreto), std::uint64_t{1});
        for (const auto& r : d.registro()) {
            if (r.evento.tipo == TipoDeEvento::FixupIncorreto) {
                CONFERE(r.evento.setor == std::optional<std::uint64_t>{off / kBps + 1});
            }
        }
    }

    PROVA("fixup de bloco INDX incorreto: evento vindo do indice da raiz") {
        DespachanteDeEventos d;
        varrer(fabricarAlvoComDefeito(DefeitoFabricado::FixupDoIndx), d);
        CONFERE(tratados(d, TipoDeEvento::FixupIncorreto) >= 1);
        bool doIndx = false;
        for (const auto& r : d.registro()) {
            doIndx = doIndx || (r.evento.tipo == TipoDeEvento::FixupIncorreto &&
                                r.evento.origem == "bloco INDX");
        }
        CONFERE(doIndx);
    }

    PROVA("volume NTFS intacto: nenhum evento") {
        DespachanteDeEventos d;
        varrer(ntfs::fabricarVolumeNtfsDeTeste().imagem, d);
        CONFERE_IGUAL(totalDeSincronosTratados(d), std::uint64_t{0});
    }

    PROVA("falha de leitura durante a varredura vira evento e a varredura continua") {
        DespachanteDeEventos d;
        auto base = dispositivoDeMemoria(fabricarAlvoComDefeito(DefeitoFabricado::Nenhum),
                                         "alvo", kBps, false);
        auto falho = std::make_shared<DispositivoComFalha>(base, 0, false, 23);
        falho->falharLeitura_ = true;
        const auto r = varrerComEventos(observarDispositivo(falho, d), d);
        CONFERE(tratados(d, TipoDeEvento::FalhaDeLeitura) >= 1);
        CONFERE(!r.interrompida);
        CONFERE(!r.passos.empty());
    }

    PROVA("Ctrl-C durante a varredura: encerra no ponto seguro seguinte") {
        DespachanteDeEventos d;
        OpcoesDaVarredura o;
        o.antesDaEstrutura = [&](std::size_t e) {
            if (e == 2) d.sinalizar(ev(TipoDeEvento::InterrupcaoDoUsuario, "console"));
        };
        const auto r = varrer(ntfs::fabricarVolumeNtfsDeTeste().imagem, d, o);
        CONFERE(r.interrompida);
        CONFERE_IGUAL(r.estruturasExaminadas, std::size_t{2});
        CONFERE_IGUAL(tratados(d, TipoDeEvento::InterrupcaoDoUsuario), std::uint64_t{1});
    }

    PROVA("temporizador mascarado (descarte) nao interrompe a varredura") {
        DespachanteDeEventos d;
        d.mascarar(TipoDeEvento::Temporizador, ModoDeMascara::Descartar);
        OpcoesDaVarredura o;
        o.antesDaEstrutura = [&](std::size_t e) {
            if (e == 1) d.sinalizar(ev(TipoDeEvento::Temporizador));
        };
        const auto r = varrer(ntfs::fabricarVolumeNtfsDeTeste().imagem, d, o);
        CONFERE(!r.interrompida);
        CONFERE_IGUAL(d.contadores(TipoDeEvento::Temporizador).descartados,
                      std::uint64_t{1});
    }

    return prova::resultado();
}
