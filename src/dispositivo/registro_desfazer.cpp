// ---------------------------------------------------------------------------
// src/dispositivo/registro_desfazer.cpp  -  camada 1: journal e protecao R/W
//
// Toda escrita do programa passa por aqui, e aqui ela e tratada como uma
// TRANSACAO, na mesma sequencia que um sistema de arquivos com journaling usa:
//
//      1. confere os BITS DE PROTECAO da faixa (as faixas vitais declaradas
//         pelo sistema de arquivos: tabela de particoes, FAT, MFT, $Bitmap);
//      2. le o conteudo ANTERIOR - o registro de undo, que e o que permite
//         voltar atras;
//      3. pede confirmacao explicita a quem esta na frente da maquina;
//      4. grava;
//      5. RELE e compara - sem isso, "gravou" e apenas uma suposicao;
//      6. anota tudo num arquivo de texto persistente.
//
// E a mesma tecnica que o programa INSPECIONA no $LogFile do NTFS. A matriz de
// faixas protegidas, por sua vez, sao os bits de protecao de leitura e escrita
// da unidade de gerencia de memoria, aplicados a faixas de LBA em vez de a
// paginas.
//
// FORMATO DO ARQUIVO DE REGISTRO (texto, legivel, anexavel ao relatorio):
//
//      # DiskEditor - registro de desfazer v1
//      # gerado em 2026-10-29T14:03:11
//      ANOTACAO <id>
//      INSTANTE <ISO 8601 local>
//      LBA <primeiro setor>
//      SETORES <quantidade>
//      ORIGEM <texto livre ate o fim da linha>
//      VERIFICADA <0|1>
//      DESFEITA <0|1>
//      ANTES <n bytes>
//      <32 bytes em hexadecimal por linha>
//      DEPOIS <n bytes>
//      <32 bytes em hexadecimal por linha>
//      FIM
//
// Linhas que comecam com '#' sao comentario. A ordem dos campos e fixa; o
// leitor e tolerante a linhas em branco. O hexadecimal e maiusculo e separado
// por espaco para que um `diff` entre dois registros seja legivel a olho.
// ---------------------------------------------------------------------------
#include "disco/dispositivo/registro_desfazer.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <mutex>
#include <sstream>
#include <utility>

namespace disco {

bool FaixaProtegida::contem(Lba lba, std::size_t quantidade) const {
    // "Contem" no sentido que interessa a protecao: ha SOBREPOSICAO entre
    // [lba, lba+quantidade) e [primeiroSetor, primeiroSetor+quantidadeDeSetores).
    // Uma escrita que cobre apenas a metade do cabecalho da GPT e tao fatal
    // quanto uma que o cobre inteiro, logo a sobreposicao parcial tambem conta.
    if (quantidade == 0 || quantidadeDeSetores == 0) return false;
    const Lba fimDoPedido = lba + quantidade;
    const Lba fimDaFaixa = primeiroSetor + quantidadeDeSetores;
    return lba < fimDaFaixa && primeiroSetor < fimDoPedido;
}

std::vector<std::size_t> AnotacaoDeEscrita::bytesAlterados() const {
    std::vector<std::size_t> saida;
    const std::size_t comum = std::min(antes.size(), depois.size());
    for (std::size_t i = 0; i < comum; ++i) {
        if (antes[i] != depois[i]) saida.push_back(i);
    }
    // Tamanhos diferentes nao deveriam ocorrer (antes e depois sao o mesmo
    // numero de setores), mas se ocorrerem o excedente e, por definicao,
    // alterado - e melhor relatar demais que de menos.
    for (std::size_t i = comum; i < std::max(antes.size(), depois.size()); ++i) {
        saida.push_back(i);
    }
    return saida;
}

namespace {

[[nodiscard]] std::string instanteAtual() {
    const auto agora = std::chrono::system_clock::now();
    const std::time_t bruto = std::chrono::system_clock::to_time_t(agora);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &bruto);
#else
    localtime_r(&bruto, &local);
#endif
    char texto[32];
    std::snprintf(texto, sizeof texto, "%04d-%02d-%02dT%02d:%02d:%02d",
                  local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                  local.tm_hour, local.tm_min, local.tm_sec);
    return texto;
}

void escreverHex(std::ostream& saida, const std::vector<std::byte>& dados) {
    constexpr std::size_t kPorLinha = 32;
    for (std::size_t i = 0; i < dados.size(); ++i) {
        char par[4];
        std::snprintf(par, sizeof par, "%02X", std::to_integer<unsigned>(dados[i]));
        saida << par;
        const bool ultimo = (i + 1 == dados.size());
        saida << ((i + 1) % kPorLinha == 0 || ultimo ? '\n' : ' ');
    }
    if (dados.empty()) saida << '\n';
}

/// Converte um campo numerico do registro, com mensagem util no erro. Um
/// arquivo de registro corrompido e ESTRUTURA ILEGIVEL, nao falha de
/// dispositivo: sem esta conversao, um `std::invalid_argument` da biblioteca
/// padrao vazaria pela camada 1 com a mensagem "stoull", que nao diz nada a
/// quem esta na frente da maquina.
[[nodiscard]] std::uint64_t inteiroDoCampo(const std::string& texto, const char* campo) {
    try {
        std::size_t consumidos = 0;
        const std::uint64_t valor = std::stoull(texto, &consumidos);
        if (consumidos == 0) throw std::invalid_argument("vazio");
        return valor;
    } catch (const std::exception&) {
        throw ErroDeEstrutura(std::string("registro de desfazer invalido: o campo ") +
                              campo + " traz '" + texto + "', que nao e um numero");
    }
}

[[nodiscard]] std::vector<std::byte> lerHex(std::istream& entrada, std::size_t quantos) {
    std::vector<std::byte> dados;
    dados.reserve(quantos);
    std::string palavra;
    while (dados.size() < quantos && (entrada >> palavra)) {
        unsigned valor = 0;
        if (palavra.size() != 2 ||
            std::sscanf(palavra.c_str(), "%2x", &valor) != 1) {
            throw ErroDeEstrutura(
                "registro de desfazer invalido: '" + palavra +
                "' nao e um par hexadecimal no bloco de bytes");
        }
        dados.push_back(static_cast<std::byte>(valor & 0xFFu));
    }
    // Bloco truncado: carregar um `antes` incompleto seria pior que recusar o
    // arquivo, porque um desfazer com meio setor gravaria lixo no disco.
    if (dados.size() != quantos) {
        char msg[200];
        std::snprintf(msg, sizeof msg,
                      "registro de desfazer invalido: o bloco declara %zu bytes e "
                      "traz apenas %zu",
                      quantos, dados.size());
        throw ErroDeEstrutura(msg);
    }
    return dados;
}

/// Primeira palavra da linha e o resto, para os campos de texto livre.
[[nodiscard]] std::pair<std::string, std::string> partirLinha(const std::string& linha) {
    const std::size_t espaco = linha.find(' ');
    if (espaco == std::string::npos) return {linha, std::string{}};
    return {linha.substr(0, espaco), linha.substr(espaco + 1)};
}

}  // namespace

// ---------------------------------------------------------------------------

struct RegistroDeDesfazer::Impl {
    DispositivoPtr abaixo;
    Config cfg;
    InfoDispositivo info;

    mutable std::mutex mtx;
    std::vector<FaixaProtegida> protecoes;
    std::vector<AnotacaoDeEscrita> anotacoes;
    std::uint64_t proximoId{1};
    Confirmador confirmador;

    void salvar() const {
        if (cfg.arquivoDoRegistro.empty()) return;
        // Historico vazio nao sobrescreve arquivo nenhum. O registro existe
        // justamente para que o desfazer sobreviva ao fechamento do programa:
        // se abrir e fechar a sessao truncasse o arquivo, a sessao anterior
        // perderia o seu journal sem ter alterado um byte do disco.
        if (anotacoes.empty()) return;
        std::ofstream saida(cfg.arquivoDoRegistro, std::ios::binary | std::ios::trunc);
        if (!saida) {
            throw ErroDeDispositivo("nao foi possivel gravar o registro de desfazer em '" +
                                    cfg.arquivoDoRegistro + "'");
        }
        saida << "# DiskEditor - registro de desfazer v1\n";
        saida << "# gerado em " << instanteAtual() << "\n";
        saida << "# dispositivo " << info.descricao << "\n";
        for (const AnotacaoDeEscrita& a : anotacoes) {
            saida << "ANOTACAO " << a.id << "\n";
            saida << "INSTANTE " << a.instante << "\n";
            saida << "LBA " << a.primeiroSetor << "\n";
            saida << "SETORES " << a.quantidadeDeSetores << "\n";
            saida << "ORIGEM " << a.origem << "\n";
            saida << "VERIFICADA " << (a.verificada ? 1 : 0) << "\n";
            saida << "DESFEITA " << (a.desfeita ? 1 : 0) << "\n";
            saida << "ANTES " << a.antes.size() << "\n";
            escreverHex(saida, a.antes);
            saida << "DEPOIS " << a.depois.size() << "\n";
            escreverHex(saida, a.depois);
            saida << "FIM\n";
        }
    }
};

// ---------------------------------------------------------------------------

RegistroDeDesfazer::RegistroDeDesfazer(DispositivoPtr abaixo, Config config)
    : d(std::make_unique<Impl>()) {
    if (!abaixo) throw ErroDeDispositivo("registro de desfazer sem dispositivo abaixo");
    d->abaixo = std::move(abaixo);
    d->cfg = std::move(config);
    d->info = d->abaixo->info();
}

RegistroDeDesfazer::~RegistroDeDesfazer() {
    try {
        std::lock_guard<std::mutex> trava(d->mtx);
        d->salvar();
    } catch (...) {
        // Destrutor nao propaga.
    }
}

const InfoDispositivo& RegistroDeDesfazer::info() const { return d->info; }

void RegistroDeDesfazer::lerSetores(Lba inicio, std::size_t quantidade,
                                    std::span<std::byte> destino, Prioridade prioridade) {
    exigeSetoresValidos(inicio, quantidade);
    exigeBufferDeSetores(destino.size(), quantidade);

    // A leitura tambem respeita o bit de protecao de LEITURA, quando a faixa o
    // nega - e o caso de uma faixa marcada como ilegivel pela ferramenta.
    {
        std::lock_guard<std::mutex> trava(d->mtx);
        for (const FaixaProtegida& f : d->protecoes) {
            if (!f.leituraPermitida && f.contem(inicio, quantidade)) {
                char msg[256];
                std::snprintf(msg, sizeof msg,
                              "leitura negada em LBA %llu + %zu setores: a faixa "
                              "[%llu, %llu) esta protegida (%s)",
                              static_cast<unsigned long long>(inicio), quantidade,
                              static_cast<unsigned long long>(f.primeiroSetor),
                              static_cast<unsigned long long>(f.primeiroSetor +
                                                              f.quantidadeDeSetores),
                              f.motivo.c_str());
                throw EscritaNegada(msg);
            }
        }
    }
    d->abaixo->lerSetores(inicio, quantidade, destino, prioridade);
}

void RegistroDeDesfazer::escreverSetores(Lba inicio, std::size_t quantidade,
                                         std::span<const std::byte> origem,
                                         Prioridade prioridade) {
    exigePermissaoDeEscrita();
    exigeSetoresValidos(inicio, quantidade);
    exigeBufferDeSetores(origem.size(), quantidade);

    // 1. bits de protecao da faixa
    if (const auto impedimento = protecaoQueImpede(inicio, quantidade)) {
        char msg[320];
        std::snprintf(msg, sizeof msg,
                      "escrita negada em LBA %llu + %zu setores: sobrepoe a faixa "
                      "protegida [%llu, %llu) - %s",
                      static_cast<unsigned long long>(inicio), quantidade,
                      static_cast<unsigned long long>(impedimento->primeiroSetor),
                      static_cast<unsigned long long>(impedimento->primeiroSetor +
                                                      impedimento->quantidadeDeSetores),
                      impedimento->motivo.empty() ? "estrutura vital"
                                                  : impedimento->motivo.c_str());
        throw EscritaNegada(msg);
    }

    // 2. o conteudo anterior: o registro de undo propriamente dito
    AnotacaoDeEscrita anotacao;
    anotacao.primeiroSetor = inicio;
    anotacao.quantidadeDeSetores = quantidade;
    anotacao.instante = instanteAtual();
    anotacao.antes.assign(quantidade * bytesPorSetor(), std::byte{});
    d->abaixo->lerSetores(inicio, quantidade, anotacao.antes, prioridade);
    anotacao.depois.assign(origem.begin(), origem.end());

    Confirmador confirmador;
    {
        std::lock_guard<std::mutex> trava(d->mtx);
        anotacao.id = d->proximoId++;   // o id e tomado sob a trava: duas
        anotacao.origem = "escrita de setores";  // tarefas nunca recebem o mesmo
        if (d->cfg.exigirConfirmacao) confirmador = d->confirmador;
    }

    // 3. confirmacao explicita de quem esta na frente da maquina
    if (confirmador && !confirmador(anotacao)) {
        throw EscritaNegada("escrita cancelada na confirmacao do usuario");
    }

    // 4. anota ANTES de gravar (write-ahead logging, como o journal do NTFS):
    // o conteudo anterior vai para o arquivo do registro antes que um unico
    // byte do disco mude. Se o registro nao puder ser gravado - caminho
    // invalido, disco cheio - salvar() lanca e a escrita nao acontece. Na ordem
    // inversa, uma falha ao salvar deixaria o disco alterado sem nada que o
    // desfizesse, que e justamente o caso que o registro existe para evitar.
    const std::uint64_t id = anotacao.id;
    {
        std::lock_guard<std::mutex> trava(d->mtx);
        d->anotacoes.push_back(anotacao);
        if (d->cfg.limiteDeAnotacoes > 0 &&
            d->anotacoes.size() > d->cfg.limiteDeAnotacoes) {
            d->anotacoes.erase(d->anotacoes.begin());
        }
        try {
            d->salvar();
        } catch (...) {
            d->anotacoes.erase(
                std::remove_if(d->anotacoes.begin(), d->anotacoes.end(),
                               [id](const AnotacaoDeEscrita& a) { return a.id == id; }),
                d->anotacoes.end());
            throw;
        }
    }

    // 5. grava. Se a gravacao falhar, a anotacao sai do historico em memoria.
    // O arquivo pode ficar com ela; o desfazer confere o conteudo atual antes
    // de restaurar e recusa uma anotacao cujo "depois" nao esta no disco.
    try {
        d->abaixo->escreverSetores(inicio, quantidade, origem, prioridade);
    } catch (...) {
        std::lock_guard<std::mutex> trava(d->mtx);
        d->anotacoes.erase(
            std::remove_if(d->anotacoes.begin(), d->anotacoes.end(),
                           [id](const AnotacaoDeEscrita& a) { return a.id == id; }),
            d->anotacoes.end());
        try {
            d->salvar();
        } catch (...) {
            // a falha que importa e a da gravacao, relancada abaixo
        }
        throw;
    }

    // 6. rele e compara
    std::string divergencia;
    if (d->cfg.verificarDepoisDeGravar) {
        std::vector<std::byte> confere(quantidade * bytesPorSetor());
        d->abaixo->sincronizar();
        d->abaixo->lerSetores(inicio, quantidade, confere, prioridade);
        const auto par = std::mismatch(confere.begin(), confere.end(),
                                       anotacao.depois.begin(), anotacao.depois.end());
        if (par.first == confere.end() && par.second == anotacao.depois.end()) {
            anotacao.verificada = true;
        } else {
            const auto offset = static_cast<std::size_t>(par.first - confere.begin());
            char msg[256];
            std::snprintf(msg, sizeof msg,
                          "a releitura de LBA %llu + %zu setores nao confere: o byte "
                          "%zu do bloco gravado difere do pretendido",
                          static_cast<unsigned long long>(inicio), quantidade, offset);
            divergencia = msg;
        }
    }

    // 7. registra o resultado da verificacao. A anotacao ja esta no registro
    // desde o passo 4 - inclusive quando a verificacao falhou, porque e
    // justamente nesse caso que o operador precisa do conteudo anterior.
    if (anotacao.verificada) {
        std::lock_guard<std::mutex> trava(d->mtx);
        for (AnotacaoDeEscrita& a : d->anotacoes) {
            if (a.id == id) a.verificada = true;
        }
        d->salvar();
    }

    if (!divergencia.empty()) throw ErroDeDispositivo(divergencia);
}

void RegistroDeDesfazer::sincronizar() { d->abaixo->sincronizar(); }

// -- protecao por faixa -----------------------------------------------------

void RegistroDeDesfazer::protegerFaixa(FaixaProtegida faixa) {
    std::lock_guard<std::mutex> trava(d->mtx);
    d->protecoes.push_back(std::move(faixa));
}

void RegistroDeDesfazer::limparProtecoes() {
    std::lock_guard<std::mutex> trava(d->mtx);
    d->protecoes.clear();
}

std::vector<FaixaProtegida> RegistroDeDesfazer::faixasProtegidas() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    return d->protecoes;
}

std::optional<FaixaProtegida> RegistroDeDesfazer::protecaoQueImpede(
    Lba inicio, std::size_t quantidade) const {
    std::lock_guard<std::mutex> trava(d->mtx);
    for (const FaixaProtegida& f : d->protecoes) {
        if (!f.escritaPermitida && f.contem(inicio, quantidade)) return f;
    }
    return std::nullopt;
}

void RegistroDeDesfazer::definirConfirmador(Confirmador f) {
    std::lock_guard<std::mutex> trava(d->mtx);
    d->confirmador = std::move(f);
}

// -- historico e desfazer ---------------------------------------------------

std::vector<AnotacaoDeEscrita> RegistroDeDesfazer::anotacoes() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    return d->anotacoes;
}

std::size_t RegistroDeDesfazer::quantidadeDeAnotacoes() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    return d->anotacoes.size();
}

std::optional<AnotacaoDeEscrita> RegistroDeDesfazer::desfazerUltima() {
    std::uint64_t id = 0;
    {
        std::lock_guard<std::mutex> trava(d->mtx);
        for (auto it = d->anotacoes.rbegin(); it != d->anotacoes.rend(); ++it) {
            if (!it->desfeita) { id = it->id; break; }
        }
    }
    if (id == 0) return std::nullopt;
    if (!desfazer(id)) return std::nullopt;

    std::lock_guard<std::mutex> trava(d->mtx);
    for (const AnotacaoDeEscrita& a : d->anotacoes) {
        if (a.id == id) return a;
    }
    return std::nullopt;
}

bool RegistroDeDesfazer::desfazer(std::uint64_t id) {
    Lba inicio = 0;
    std::size_t quantidade = 0;
    std::vector<std::byte> antes;
    {
        std::lock_guard<std::mutex> trava(d->mtx);
        const auto it = std::find_if(d->anotacoes.begin(), d->anotacoes.end(),
                                     [id](const AnotacaoDeEscrita& a) {
                                         return a.id == id && !a.desfeita;
                                     });
        if (it == d->anotacoes.end()) return false;
        inicio = it->primeiroSetor;
        quantidade = it->quantidadeDeSetores;
        antes = it->antes;
    }

    exigePermissaoDeEscrita();
    // O desfazer vai direto ao dispositivo de baixo, sem passar pelas
    // protecoes nem pela confirmacao: restaurar o conteudo original de uma
    // faixa NAO pode ser recusado por ela ser vital - e exatamente a faixa
    // vital que mais precisa de volta o conteudo que tinha. E o rollback do
    // journal.
    d->abaixo->escreverSetores(inicio, quantidade, antes, Prioridade::Interativa);
    d->abaixo->sincronizar();

    std::lock_guard<std::mutex> trava(d->mtx);
    for (AnotacaoDeEscrita& a : d->anotacoes) {
        if (a.id == id) a.desfeita = true;
    }
    d->salvar();
    return true;
}

std::size_t RegistroDeDesfazer::desfazerTudo() {
    std::vector<std::uint64_t> pendentes;
    {
        std::lock_guard<std::mutex> trava(d->mtx);
        for (auto it = d->anotacoes.rbegin(); it != d->anotacoes.rend(); ++it) {
            if (!it->desfeita) pendentes.push_back(it->id);
        }
    }
    std::size_t feitas = 0;
    // Da mais recente para a mais antiga: se duas escritas tocaram o mesmo
    // setor, so essa ordem reconstroi o conteudo inicial.
    for (const std::uint64_t id : pendentes) {
        if (desfazer(id)) ++feitas;
    }
    return feitas;
}

ResultadoDeVerificacao RegistroDeDesfazer::verificar(std::uint64_t id) {
    ResultadoDeVerificacao r;
    Lba inicio = 0;
    std::size_t quantidade = 0;
    std::vector<std::byte> esperado;
    bool desfeita = false;
    {
        std::lock_guard<std::mutex> trava(d->mtx);
        const auto it = std::find_if(
            d->anotacoes.begin(), d->anotacoes.end(),
            [id](const AnotacaoDeEscrita& a) { return a.id == id; });
        if (it == d->anotacoes.end()) {
            r.mensagem = "nao existe anotacao com esse id";
            return r;
        }
        inicio = it->primeiroSetor;
        quantidade = it->quantidadeDeSetores;
        desfeita = it->desfeita;
        esperado = desfeita ? it->antes : it->depois;
    }

    std::vector<std::byte> atual(quantidade * bytesPorSetor());
    d->abaixo->lerSetores(inicio, quantidade, atual, Prioridade::Interativa);

    const auto par = std::mismatch(atual.begin(), atual.end(), esperado.begin(),
                                   esperado.end());
    if (par.first == atual.end() && par.second == esperado.end()) {
        r.confere = true;
        r.mensagem = desfeita ? "o disco esta como antes da escrita (desfeita)"
                              : "o disco esta como ficou depois da escrita";
        return r;
    }
    r.confere = false;
    r.primeiroByteDivergente = static_cast<std::size_t>(par.first - atual.begin());
    char msg[200];
    std::snprintf(msg, sizeof msg,
                  "o conteudo do disco divergiu a partir do byte %zu do bloco",
                  r.primeiroByteDivergente);
    r.mensagem = msg;
    return r;
}

// -- persistencia -----------------------------------------------------------

void RegistroDeDesfazer::salvarRegistro() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    d->salvar();
}

const std::string& RegistroDeDesfazer::arquivoDoRegistro() const {
    // A Config e fixada no construtor e nunca muda: ler sem a trava e seguro.
    return d->cfg.arquivoDoRegistro;
}

void RegistroDeDesfazer::carregarRegistro() {
    if (d->cfg.arquivoDoRegistro.empty()) return;
    std::ifstream entrada(d->cfg.arquivoDoRegistro, std::ios::binary);
    if (!entrada) {
        throw ErroDeDispositivo("nao foi possivel ler o registro de desfazer em '" +
                                d->cfg.arquivoDoRegistro + "'");
    }

    std::vector<AnotacaoDeEscrita> lidas;
    std::uint64_t maiorId = 0;
    std::string linha;
    AnotacaoDeEscrita atual;
    bool dentro = false;

    while (std::getline(entrada, linha)) {
        if (!linha.empty() && linha.back() == '\r') linha.pop_back();
        if (linha.empty() || linha[0] == '#') continue;
        const auto [campo, resto] = partirLinha(linha);

        if (campo == "ANOTACAO") {
            atual = AnotacaoDeEscrita{};
            atual.id = inteiroDoCampo(resto, "ANOTACAO");
            dentro = true;
        } else if (!dentro) {
            continue;
        } else if (campo == "INSTANTE") {
            atual.instante = resto;
        } else if (campo == "LBA") {
            atual.primeiroSetor = inteiroDoCampo(resto, "LBA");
        } else if (campo == "SETORES") {
            atual.quantidadeDeSetores =
                static_cast<std::size_t>(inteiroDoCampo(resto, "SETORES"));
        } else if (campo == "ORIGEM") {
            atual.origem = resto;
        } else if (campo == "VERIFICADA") {
            atual.verificada = (resto == "1");
        } else if (campo == "DESFEITA") {
            atual.desfeita = (resto == "1");
        } else if (campo == "ANTES") {
            atual.antes =
                lerHex(entrada, static_cast<std::size_t>(inteiroDoCampo(resto, "ANTES")));
        } else if (campo == "DEPOIS") {
            atual.depois =
                lerHex(entrada, static_cast<std::size_t>(inteiroDoCampo(resto, "DEPOIS")));
        } else if (campo == "FIM") {
            maiorId = std::max(maiorId, atual.id);
            lidas.push_back(std::move(atual));
            atual = AnotacaoDeEscrita{};
            dentro = false;
        }
    }

    std::lock_guard<std::mutex> trava(d->mtx);
    d->anotacoes = std::move(lidas);
    d->proximoId = maiorId + 1;
}

std::string caminhoPadraoDoRegistro(const std::string& alvo) {
    const std::string prefixo = "\\\\.\\";
    if (alvo.rfind(prefixo, 0) == 0) {
        return alvo.substr(prefixo.size()) + ".desfazer.txt";
    }
    return alvo + ".desfazer.txt";
}

// ---------------------------------------------------------------------------
// A montagem da pilha. Ver pilha.cpp.
// ---------------------------------------------------------------------------

}  // namespace disco
