// ---------------------------------------------------------------------------
// src/nucleo/vetor_de_eventos.cpp  -  o vetor de tratadores e o despachante
//
// O percurso de um despacho segue os passos do slide 05, na ordem:
//
//   1. salva o contexto        copia da operacao interrompida e da mascara
//   2. identifica a origem     o numero do evento, a classe e quem o gerou
//   3. obtem o endereco        vetor_[numero].tratador
//   4. executa a rotina        com os mascaraveis mascarados, como o x86 faz
//                              ao entrar por uma porta de interrupcao
//   5. restaura o contexto     a operacao volta ao ponto em que estava e a
//                              mascara anterior e reposta
//
// Cada passo vira uma linha do registro, e o registro e o que o comando
// `eventos` e o teste mostram.
// ---------------------------------------------------------------------------
#include "disco/nucleo/vetor_de_eventos.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <exception>
#include <stdexcept>
#include <utility>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

namespace disco {
namespace {

constexpr std::size_t indice(TipoDeEvento t) { return static_cast<std::size_t>(t); }

struct Definicao {
    TipoDeEvento tipo;
    ClasseDeEvento classe;
    bool mascaravel;
    int prioridade;
    const char* rotina;
    const char* descricao;
    bool encerra;
};

// A tabela que o "SO" conhece. Prioridades: maior = mais urgente. Os
// sincronos tambem tem prioridade porque a tabela do slide a pede para todo
// evento, mas ela so ordena a fila de PENDENTES, e um sincrono nunca espera
// nela: e despachado no ponto em que a operacao o provoca.
constexpr Definicao kDefinicoes[kTamanhoDoVetor] = {
    {TipoDeEvento::FalhaDeLeitura, ClasseDeEvento::Sincrono, false, 12,
     "tratarFalhaDeLeitura",
     "o erro volta ao chamador, que decide: a inspecao de um disco com setor "
     "ilegivel continua no que for legivel",
     false},
    {TipoDeEvento::FalhaDeEscrita, ClasseDeEvento::Sincrono, false, 13,
     "tratarFalhaDeEscrita",
     "a escrita parou no meio: o chamador desfaz as unidades ja gravadas", false},
    {TipoDeEvento::ViolacaoDeProtecao, ClasseDeEvento::Sincrono, false, 11,
     "tratarViolacaoDeProtecao",
     "escrita recusada antes de tocar o meio (somente leitura ou faixa vital)",
     false},
    {TipoDeEvento::CrcDaGptInvalido, ClasseDeEvento::Sincrono, false, 6,
     "tratarCrcDaGpt",
     "a GPT primaria nao e confiavel: a leitura recorre a copia de seguranca e "
     "relata em achados",
     false},
    {TipoDeEvento::FixupIncorreto, ClasseDeEvento::Sincrono, false, 6,
     "tratarFixup",
     "setor do registro marcado como escrita interrompida (torn write); o byte "
     "original nao e inventado",
     false},
    {TipoDeEvento::AssinaturaDeBootAusente, ClasseDeEvento::Sincrono, false, 5,
     "tratarAssinaturaAusente",
     "o setor nao e reconhecido pelo conteudo: nada e montado sobre ele", false},
    {TipoDeEvento::RemocaoDoDispositivo, ClasseDeEvento::Assincrono, false, 15,
     "tratarRemocao",
     "meio ausente: a escrita em curso e abortada e a operacao termina", true},
    {TipoDeEvento::InterrupcaoForcada, ClasseDeEvento::Assincrono, false, 14,
     "tratarCtrlBreak",
     "Ctrl-Break: a escrita em curso e abortada e desfeita; a operacao termina",
     true},
    {TipoDeEvento::InterrupcaoDoUsuario, ClasseDeEvento::Assincrono, true, 8,
     "tratarCtrlC", "Ctrl-C: a operacao termina no proximo ponto seguro", true},
    {TipoDeEvento::Temporizador, ClasseDeEvento::Assincrono, true, 4,
     "tratarTemporizador", "prazo esgotado: a operacao termina no proximo ponto seguro",
     true},
};

std::string minusculas(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string textoDoContexto(const ContextoDaOperacao& c) {
    if (c.operacao.empty()) return "nenhuma operacao em curso";
    std::string s = "operacao '" + c.operacao + "' na unidade " + std::to_string(c.unidade);
    if (!c.descricao.empty()) s += " (" + c.descricao + ")";
    return s;
}

}  // namespace

const char* nomeDoTipo(TipoDeEvento tipo) {
    switch (tipo) {
        case TipoDeEvento::FalhaDeLeitura:          return "falha de leitura";
        case TipoDeEvento::FalhaDeEscrita:          return "falha de escrita";
        case TipoDeEvento::ViolacaoDeProtecao:      return "violacao de protecao";
        case TipoDeEvento::CrcDaGptInvalido:        return "CRC32 da GPT invalido";
        case TipoDeEvento::FixupIncorreto:          return "fixup incorreto";
        case TipoDeEvento::AssinaturaDeBootAusente: return "assinatura de boot ausente";
        case TipoDeEvento::RemocaoDoDispositivo:    return "remocao do dispositivo";
        case TipoDeEvento::InterrupcaoForcada:      return "Ctrl-Break";
        case TipoDeEvento::InterrupcaoDoUsuario:    return "Ctrl-C";
        case TipoDeEvento::Temporizador:            return "temporizador";
    }
    return "?";
}

const char* nomeDaClasse(ClasseDeEvento classe) {
    return classe == ClasseDeEvento::Sincrono ? "sincrono (excecao)"
                                              : "assincrono (interrupcao)";
}

const char* nomeDoModo(ModoDeMascara modo) {
    switch (modo) {
        case ModoDeMascara::Habilitado: return "habilitado";
        case ModoDeMascara::Adiar:      return "mascarado (adia)";
        case ModoDeMascara::Descartar:  return "mascarado (descarta)";
    }
    return "?";
}

const char* nomeDoDesfecho(RegistroDeEvento::Desfecho d) {
    switch (d) {
        case RegistroDeEvento::Desfecho::Tratado:    return "tratado";
        case RegistroDeEvento::Desfecho::Adiado:     return "adiado";
        case RegistroDeEvento::Desfecho::Descartado: return "descartado";
        case RegistroDeEvento::Desfecho::Recusado:   return "recusado";
    }
    return "?";
}

std::optional<TipoDeEvento> tipoPorNome(const std::string& nome) {
    const std::string n = minusculas(nome);
    struct Apelido { const char* texto; TipoDeEvento tipo; };
    static constexpr Apelido kApelidos[] = {
        {"leitura", TipoDeEvento::FalhaDeLeitura},
        {"escrita", TipoDeEvento::FalhaDeEscrita},
        {"protecao", TipoDeEvento::ViolacaoDeProtecao},
        {"crc-gpt", TipoDeEvento::CrcDaGptInvalido},
        {"fixup", TipoDeEvento::FixupIncorreto},
        {"assinatura", TipoDeEvento::AssinaturaDeBootAusente},
        {"remocao", TipoDeEvento::RemocaoDoDispositivo},
        {"ctrl-break", TipoDeEvento::InterrupcaoForcada},
        {"ctrl-c", TipoDeEvento::InterrupcaoDoUsuario},
        {"temporizador", TipoDeEvento::Temporizador},
    };
    for (const auto& a : kApelidos) {
        if (n == a.texto) return a.tipo;
    }
    for (std::size_t i = 0; i < kTamanhoDoVetor; ++i) {
        const auto t = static_cast<TipoDeEvento>(i);
        if (n == minusculas(nomeDoTipo(t))) return t;
    }
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// DespachanteDeEventos
// ---------------------------------------------------------------------------
DespachanteDeEventos::DespachanteDeEventos() {
    for (std::size_t i = 0; i < kTamanhoDoVetor; ++i) {
        const Definicao& d = kDefinicoes[i];
        EntradaDoVetor e;
        e.tipo = d.tipo;
        e.classe = d.classe;
        e.mascaravel = d.mascaravel;
        e.prioridade = d.prioridade;
        e.rotina = d.rotina;
        const std::string descricao = d.descricao;
        const bool encerra = d.encerra;
        e.tratador = [descricao, encerra](const Evento&) {
            return RespostaDoTratador{descricao, encerra};
        };
        vetor_[indice(d.tipo)] = std::move(e);
        mascara_[i] = ModoDeMascara::Habilitado;
    }
}

std::vector<EntradaDoVetor> DespachanteDeEventos::vetor() const {
    std::lock_guard<std::mutex> t(mutex_);
    return {vetor_.begin(), vetor_.end()};
}

EntradaDoVetor DespachanteDeEventos::entrada(TipoDeEvento tipo) const {
    std::lock_guard<std::mutex> t(mutex_);
    return vetor_[indice(tipo)];
}

void DespachanteDeEventos::instalar(TipoDeEvento tipo, std::string nomeDaRotina,
                                    Tratador tratador) {
    if (!tratador) throw std::invalid_argument("instalar: rotina vazia");
    std::lock_guard<std::mutex> t(mutex_);
    vetor_[indice(tipo)].rotina = std::move(nomeDaRotina);
    vetor_[indice(tipo)].tratador = std::move(tratador);
}

void DespachanteDeEventos::anotar(RegistroDeEvento linha) {
    // Limite para que uma varredura de um disco muito danificado nao esgote a
    // memoria com o registro; os contadores continuam exatos.
    constexpr std::size_t kLimiteDoRegistro = 4096;
    if (registro_.size() < kLimiteDoRegistro) registro_.push_back(std::move(linha));
}

void DespachanteDeEventos::sinalizar(Evento evento) {
    std::uint64_t sequencia = 0;
    {
        std::lock_guard<std::mutex> t(mutex_);
        const std::size_t i = indice(evento.tipo);
        sequencia = proximaSequencia_++;
        ++contadores_[i].sinalizados;

        if (vetor_[i].classe == ClasseDeEvento::Assincrono) {
            // A interrupcao nao e atendida por quem a gera: fica pendente ate
            // a proxima fronteira da operacao, ou e retida pela mascara.
            const ModoDeMascara modo =
                vetor_[i].mascaravel ? mascara_[i] : ModoDeMascara::Habilitado;
            if (modo == ModoDeMascara::Descartar) {
                ++contadores_[i].descartados;
                RegistroDeEvento r;
                r.sequencia = sequencia;
                r.evento = std::move(evento);
                r.desfecho = RegistroDeEvento::Desfecho::Descartado;
                anotar(std::move(r));
                return;
            }
            if (modo == ModoDeMascara::Adiar) {
                ++contadores_[i].adiados;
                RegistroDeEvento r;
                r.sequencia = sequencia;
                r.evento = evento;
                r.desfecho = RegistroDeEvento::Desfecho::Adiado;
                anotar(std::move(r));
            }
            pendentes_.push_back(Pendente{sequencia, std::move(evento)});
            return;
        }
    }
    // Sincrono: a excecao e tratada no ponto exato em que a operacao a causou.
    despachar(sequencia, std::move(evento));
}

std::size_t DespachanteDeEventos::atenderPendentes() {
    std::lock_guard<std::recursive_mutex> serie(despacho_);
    std::size_t atendidos = 0;
    for (;;) {
        Pendente escolhido;
        {
            std::lock_guard<std::mutex> t(mutex_);
            auto melhor = pendentes_.end();
            for (auto it = pendentes_.begin(); it != pendentes_.end(); ++it) {
                const std::size_t i = indice(it->evento.tipo);
                const bool habilitado = !vetor_[i].mascaravel ||
                                        mascara_[i] == ModoDeMascara::Habilitado;
                if (!habilitado) continue;
                if (melhor == pendentes_.end()) {
                    melhor = it;
                    continue;
                }
                const int p = vetor_[i].prioridade;
                const int pm = vetor_[indice(melhor->evento.tipo)].prioridade;
                // Maior prioridade primeiro; empate, quem chegou antes.
                if (p > pm || (p == pm && it->sequencia < melhor->sequencia)) melhor = it;
            }
            if (melhor == pendentes_.end()) break;
            escolhido = std::move(*melhor);
            pendentes_.erase(melhor);
        }
        despachar(escolhido.sequencia, std::move(escolhido.evento));
        ++atendidos;
    }
    return atendidos;
}

void DespachanteDeEventos::despachar(std::uint64_t sequencia, Evento evento) {
    std::lock_guard<std::recursive_mutex> serie(despacho_);

    const std::size_t i = indice(evento.tipo);
    ContextoDaOperacao salvo;
    std::array<ModoDeMascara, kTamanhoDoVetor> mascaraSalva{};
    EntradaDoVetor e;
    int profundidade = 0;
    {
        std::lock_guard<std::mutex> t(mutex_);
        // Passo 1: salva o contexto. Como a porta de interrupcao do x86, a
        // entrada na rotina mascara os eventos mascaraveis (os que ja estavam
        // em modo de descarte continuam descartando).
        salvo = contexto_;
        mascaraSalva = mascara_;
        for (std::size_t k = 0; k < kTamanhoDoVetor; ++k) {
            if (vetor_[k].mascaravel && mascara_[k] == ModoDeMascara::Habilitado) {
                mascara_[k] = ModoDeMascara::Adiar;
            }
        }
        // Passo 3 (lido aqui, sob a trava): o endereco da rotina no vetor.
        e = vetor_[i];
        profundidade = profundidade_++;
    }

    RegistroDeEvento r;
    r.sequencia = sequencia;
    r.profundidade = profundidade;
    r.passos.push_back("1 salva contexto: " + textoDoContexto(salvo) +
                       "; registrador de mascara guardado");
    r.passos.push_back("2 identifica a origem: evento " + std::to_string(i) + " (" +
                       nomeDoTipo(evento.tipo) + "), " + nomeDaClasse(e.classe) + ", " +
                       (e.mascaravel ? "mascaravel" : "NAO mascaravel") + ", vindo de '" +
                       evento.origem + "'");
    r.passos.push_back("3 obtem o endereco no vetor: vetor[" + std::to_string(i) +
                       "] -> " + e.rotina);

    // Passo 4: a rotina roda SEM a trava de estado, para que possa consultar
    // ou alterar o despachante (e ate provocar um evento sincrono aninhado).
    RespostaDoTratador resposta;
    try {
        resposta = e.tratador(evento);
    } catch (const std::exception& erro) {
        resposta.descricao = std::string("a rotina lancou: ") + erro.what();
    }

    bool abortou = false;
    if (e.classe == ClasseDeEvento::Assincrono && !e.mascaravel && salvo.ehEscrita) {
        abortou = true;
    }
    r.passos.push_back("4 trata: " + resposta.descricao +
                       (abortou ? " [escrita em curso ABORTADA]" : ""));
    r.passos.push_back("5 restaura contexto: volta a " + textoDoContexto(salvo) +
                       "; mascara restaurada");
    r.resposta = resposta.descricao;
    r.abortouEscrita = abortou;
    r.evento = std::move(evento);
    r.desfecho = RegistroDeEvento::Desfecho::Tratado;

    std::lock_guard<std::mutex> t(mutex_);
    // Passo 5: restaura. A mascara volta a ser a de antes da entrada, como o
    // IRET repoe as flags.
    contexto_ = salvo;
    mascara_ = mascaraSalva;
    --profundidade_;
    ++contadores_[i].tratados;
    if (abortou) escritaAbortada_ = true;
    if (resposta.encerrarOperacao) encerramentoPedido_ = true;
    r.ordemDeAtendimento = proximoAtendimento_++;
    anotar(std::move(r));
}

bool DespachanteDeEventos::mascarar(TipoDeEvento tipo, ModoDeMascara modo) {
    std::lock_guard<std::mutex> t(mutex_);
    const std::size_t i = indice(tipo);
    if (!vetor_[i].mascaravel) {
        RegistroDeEvento r;
        r.sequencia = proximaSequencia_++;
        r.evento.tipo = tipo;
        r.evento.origem = "mascarar";
        r.evento.detalhe = "tentativa de mascarar um evento nao mascaravel: recusada";
        r.desfecho = RegistroDeEvento::Desfecho::Recusado;
        anotar(std::move(r));
        return false;
    }
    mascara_[i] = modo;
    return true;
}

void DespachanteDeEventos::desmascarar(TipoDeEvento tipo) {
    std::lock_guard<std::mutex> t(mutex_);
    mascara_[indice(tipo)] = ModoDeMascara::Habilitado;
}

ModoDeMascara DespachanteDeEventos::mascara(TipoDeEvento tipo) const {
    std::lock_guard<std::mutex> t(mutex_);
    return mascara_[indice(tipo)];
}

std::array<ModoDeMascara, kTamanhoDoVetor> DespachanteDeEventos::registradorDeMascara()
    const {
    std::lock_guard<std::mutex> t(mutex_);
    return mascara_;
}

void DespachanteDeEventos::restaurarMascara(
    const std::array<ModoDeMascara, kTamanhoDoVetor>& mascara) {
    std::lock_guard<std::mutex> t(mutex_);
    for (std::size_t i = 0; i < kTamanhoDoVetor; ++i) {
        if (vetor_[i].mascaravel) mascara_[i] = mascara[i];
    }
}

ContextoDaOperacao DespachanteDeEventos::iniciarOperacao(std::string nome, bool ehEscrita) {
    std::lock_guard<std::mutex> t(mutex_);
    ContextoDaOperacao anterior = contexto_;
    // Operacao de primeiro nivel comeca sem pedidos herdados; uma aninhada
    // (escrita dentro de varredura) preserva o pedido de encerramento da de
    // fora. O aborto de escrita e sempre zerado: ele vale para UMA escrita.
    if (anterior.operacao.empty()) encerramentoPedido_ = false;
    if (ehEscrita) escritaAbortada_ = false;
    contexto_ = ContextoDaOperacao{std::move(nome), ehEscrita, 0, {}};
    return anterior;
}

void DespachanteDeEventos::avancarOperacao(std::uint64_t unidade, std::string descricao) {
    std::lock_guard<std::mutex> t(mutex_);
    contexto_.unidade = unidade;
    contexto_.descricao = std::move(descricao);
}

void DespachanteDeEventos::encerrarOperacao(ContextoDaOperacao anterior) {
    std::lock_guard<std::mutex> t(mutex_);
    contexto_ = std::move(anterior);
}

ContextoDaOperacao DespachanteDeEventos::contexto() const {
    std::lock_guard<std::mutex> t(mutex_);
    return contexto_;
}

bool DespachanteDeEventos::escritaAbortada() const {
    std::lock_guard<std::mutex> t(mutex_);
    return escritaAbortada_;
}

bool DespachanteDeEventos::encerramentoPedido() const {
    std::lock_guard<std::mutex> t(mutex_);
    return encerramentoPedido_;
}

void DespachanteDeEventos::limparPedidos() {
    std::lock_guard<std::mutex> t(mutex_);
    escritaAbortada_ = false;
    encerramentoPedido_ = false;
}

std::vector<RegistroDeEvento> DespachanteDeEventos::registro() const {
    std::lock_guard<std::mutex> t(mutex_);
    return registro_;
}

ContadoresDoTipo DespachanteDeEventos::contadores(TipoDeEvento tipo) const {
    std::lock_guard<std::mutex> t(mutex_);
    return contadores_[indice(tipo)];
}

std::size_t DespachanteDeEventos::pendentes() const {
    std::lock_guard<std::mutex> t(mutex_);
    return pendentes_.size();
}

void DespachanteDeEventos::limparRegistro() {
    std::lock_guard<std::mutex> t(mutex_);
    registro_.clear();
    contadores_ = {};
    proximoAtendimento_ = 1;
}

// ---------------------------------------------------------------------------
// Auxiliares RAII
// ---------------------------------------------------------------------------
OperacaoEmCurso::OperacaoEmCurso(DespachanteDeEventos& d, std::string nome, bool ehEscrita)
    : d_(d), anterior_(d.iniciarOperacao(std::move(nome), ehEscrita)) {}

OperacaoEmCurso::~OperacaoEmCurso() { d_.encerrarOperacao(std::move(anterior_)); }

SecaoSemInterrupcoes::SecaoSemInterrupcoes(DespachanteDeEventos& d)
    : d_(d), anterior_(d.registradorDeMascara()) {
    for (std::size_t i = 0; i < kTamanhoDoVetor; ++i) {
        const auto t = static_cast<TipoDeEvento>(i);
        // So os mascaraveis, e sem rebaixar um descarte para adiamento.
        if (d_.entrada(t).mascaravel && anterior_[i] == ModoDeMascara::Habilitado) {
            d_.mascarar(t, ModoDeMascara::Adiar);
        }
    }
}

SecaoSemInterrupcoes::~SecaoSemInterrupcoes() { d_.restaurarMascara(anterior_); }

// ---------------------------------------------------------------------------
// Ligacao com o console
//
// SetConsoleCtrlHandler recebe um ponteiro de funcao SEM contexto: o unico
// jeito de a rotina chegar ao despachante e um ponteiro de alcance de
// processo. E a unica variavel global mutavel deste modulo, e e atomica
// porque a rotina roda numa thread que o Windows cria para entrega-la.
// ---------------------------------------------------------------------------
namespace {

std::atomic<DespachanteDeEventos*>& despachanteDoConsole() {
    static std::atomic<DespachanteDeEventos*> d{nullptr};
    return d;
}

constexpr unsigned long kCtrlC = 0;      // CTRL_C_EVENT
constexpr unsigned long kCtrlBreak = 1;  // CTRL_BREAK_EVENT

bool rotinaDoConsole(unsigned long codigo) {
    DespachanteDeEventos* d = despachanteDoConsole().load();
    if (d == nullptr) return false;
    if (codigo == kCtrlC) {
        d->sinalizar(Evento{TipoDeEvento::InterrupcaoDoUsuario, "console",
                            "CTRL_C_EVENT entregue pelo Windows", std::nullopt});
        return true;   // tratado: o processo NAO e encerrado
    }
    if (codigo == kCtrlBreak) {
        d->sinalizar(Evento{TipoDeEvento::InterrupcaoForcada, "console",
                            "CTRL_BREAK_EVENT entregue pelo Windows", std::nullopt});
        return true;
    }
    return false;      // fechar a janela, logoff: o comportamento padrao segue
}

#if defined(_WIN32)
BOOL WINAPI rotinaDoConsoleWindows(DWORD codigo) {
    return rotinaDoConsole(static_cast<unsigned long>(codigo)) ? TRUE : FALSE;
}
#endif

}  // namespace

LigacaoDoConsole::LigacaoDoConsole(DespachanteDeEventos& d) {
    DespachanteDeEventos* esperado = nullptr;
    if (!despachanteDoConsole().compare_exchange_strong(esperado, &d)) {
        throw std::logic_error("ja existe um despachante ligado ao console");
    }
#if defined(_WIN32)
    ::SetConsoleCtrlHandler(rotinaDoConsoleWindows, TRUE);
#endif
}

LigacaoDoConsole::~LigacaoDoConsole() {
#if defined(_WIN32)
    ::SetConsoleCtrlHandler(rotinaDoConsoleWindows, FALSE);
#endif
    despachanteDoConsole().store(nullptr);
}

bool LigacaoDoConsole::simularSinal(unsigned long codigo) { return rotinaDoConsole(codigo); }

}  // namespace disco
