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
#include "disco/dispositivo/pasta_protegida.hpp"
#include "disco/nucleo/diario.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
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
    // `quantos` vem do ARQUIVO ("ANTES 512"), que pode ser forjado: reservar
    // o valor declarado de uma vez pediria gigabytes antes de ler um byte
    // (regra 8 da secao 6 do contrato). Reserva-se ate 1 MiB, e o vetor cresce
    // conforme os pares hexadecimais de fato aparecem.
    dados.reserve(std::min<std::size_t>(quantos, std::size_t{1} << 20));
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
    /// Vazio: registro em uso. Preenchido quando o arquivo foi recusado ao
    /// carregar; ver `RegistroDeDesfazer::bloqueio`.
    std::string bloqueio;

    /// Recusa escrita e desfazer enquanto o registro estiver bloqueado.
    /// Chamar SEM a trava na mao.
    void exigirSemBloqueio(const char* operacao) {
        std::string motivo;
        {
            std::lock_guard<std::mutex> trava(mtx);
            motivo = bloqueio;
        }
        if (motivo.empty()) return;
        diario::aviso("recusa", std::string(operacao) + " recusado: registro de desfazer bloqueado");
        throw EscritaNegada(
            std::string(operacao) + " recusado: o registro de desfazer '" +
            cfg.arquivoDoRegistro + "' nao pode ser usado (" + motivo +
            "). Sem ele a escrita nao seria reversivel. Corrija ou mova o arquivo e "
            "abra o alvo de novo; a leitura continua liberada.");
    }
    Confirmador confirmador;

    /// Tira uma anotacao do historico em memoria. Chamar com a trava na mao.
    void retirar(std::uint64_t id) {
        anotacoes.erase(std::remove_if(anotacoes.begin(), anotacoes.end(),
                                       [id](const AnotacaoDeEscrita& a) { return a.id == id; }),
                        anotacoes.end());
    }

    [[nodiscard]] std::vector<std::string> confiaveis() const {
        return cfg.sidsConfiaveis.empty() ? sidsConfiaveisPadrao() : cfg.sidsConfiaveis;
    }

    /// Registro de disco fisico: a pasta e o arquivo tem de estar protegidos
    /// antes de qualquer leitura. Um arquivo que outro processo pode ter
    /// gravado nao e carregado, porque o desfazer o aplicaria ao disco.
    void exigirRegistroProtegido(bool arquivoTemDeExistir) const {
        if (!cfg.exigirArquivoProtegido) return;
        const std::filesystem::path arquivo(cfg.arquivoDoRegistro);
        const auto sids = confiaveis();
        const auto pasta = conferirProtecao(arquivo.parent_path(), sids);
        if (!pasta.protegida) {
            diario::aviso("registro", "registro de desfazer recusado: " + pasta.motivo);
            throw EscritaNegada(
                "registro de desfazer recusado: " + pasta.motivo +
                ". O registro de um disco fisico so e usado de uma pasta que apenas "
                "administradores gravam. Causa comum: abrir a pasta no Explorer e "
                "clicar em 'Continuar', que da ao seu usuario controle total. Para "
                "corrigir SEM perder o registro, num terminal de administrador: "
                "icacls \"" + arquivo.parent_path().string() +
                "\" /remove:g <a conta citada acima>");
        }
        std::error_code erro;
        if (!arquivoTemDeExistir && !std::filesystem::exists(arquivo, erro)) return;
        const auto doArquivo = conferirProtecao(arquivo, sids);
        if (!doArquivo.protegida) {
            diario::aviso("registro", "registro de desfazer recusado: " + doArquivo.motivo);
            throw EscritaNegada("registro de desfazer recusado: " + doArquivo.motivo +
                                ". Ele pode ter sido gravado fora do programa e nao e "
                                "usado; apague-o como administrador.");
        }
    }

    void salvar(bool mesmoVazio = false) const {
        if (cfg.arquivoDoRegistro.empty()) return;
        // Registro bloqueado: o arquivo que esta la nunca e sobrescrito.
        if (!bloqueio.empty()) return;
        // Historico vazio nao sobrescreve arquivo nenhum. O registro existe
        // justamente para que o desfazer sobreviva ao fechamento do programa:
        // se abrir e fechar a sessao truncasse o arquivo, a sessao anterior
        // perderia o seu journal sem ter alterado um byte do disco.
        // A excecao e `mesmoVazio`: depois de retirar a anotacao de uma escrita
        // que falhou, o arquivo (gravado no passo 4 com ela) e apagado.
        if (anotacoes.empty()) {
            if (mesmoVazio) {
                std::error_code erro;
                std::filesystem::remove(cfg.arquivoDoRegistro, erro);
            }
            return;
        }

        // Disco fisico: a pasta e criada protegida (ou conferida, se ja
        // existe) ANTES de abrir o arquivo. Como isto roda no passo 4 da
        // escrita, uma pasta insegura impede a gravacao no disco - o mesmo
        // efeito de um registro que nao pode ser salvo.
        if (cfg.exigirArquivoProtegido) {
            const std::filesystem::path arquivo(cfg.arquivoDoRegistro);
            garantirPastaProtegida(arquivo.parent_path(), confiaveis());
            exigirRegistroProtegido(/*arquivoTemDeExistir=*/false);
        }

        // ESCRITA ATOMICA: o registro novo vai para "<arquivo>.novo", e so
        // depois de gravado por inteiro e conferido ele toma o lugar do antigo
        // (rename, que no Windows substitui de uma vez). Ate 01/12/2026 o
        // arquivo era aberto com trunc e o resultado da escrita nao era
        // conferido: com o disco cheio, o registro ficava cortado, salvar()
        // terminava "bem", e a escrita no disco acontecia sem o desfazer - o
        // caso que o write-ahead existe para impedir. E uma queda no meio da
        // regravacao apagava tambem as anotacoes antigas.
        const std::string temporario = cfg.arquivoDoRegistro + ".novo";
        const auto falhar = [&](const std::string& motivo) {
            std::error_code erro;
            std::filesystem::remove(temporario, erro);
            throw ErroDeDispositivo("nao foi possivel gravar o registro de desfazer em '" +
                                    cfg.arquivoDoRegistro + "': " + motivo);
        };
        {
            std::ofstream saida(temporario, std::ios::binary | std::ios::trunc);
            if (!saida) falhar("o arquivo temporario nao pode ser criado");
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
            saida.flush();
            if (!saida) falhar("a escrita do registro falhou (disco cheio?)");
            saida.close();
            if (saida.fail()) falhar("o fechamento do registro falhou");
        }
        // O temporario herdou a DACL da pasta, mas o DONO e quem o criou; o
        // dono pode sempre trocar as permissoes do que e seu. Ele e protegido
        // ANTES de tomar o lugar do registro.
        if (cfg.exigirArquivoProtegido) {
            try {
                protegerArquivo(temporario, confiaveis());
            } catch (const std::exception& e) {
                falhar(e.what());
            }
        }
        std::error_code erroDaTroca;
        std::filesystem::rename(temporario, cfg.arquivoDoRegistro, erroDaTroca);
        if (erroDaTroca) falhar("a troca pelo registro novo falhou: " + erroDaTroca.message());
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
    d->exigirSemBloqueio("escrita");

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
        diario::aviso("recusa", std::string(msg) + " (" + d->info.descricao + ")");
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
        diario::info("recusa", "escrita em LBA " + std::to_string(inicio) +
                                   " cancelada na confirmacao do usuario");
        throw EscritaNegada("escrita cancelada na confirmacao do usuario");
    }

    // 4. anota ANTES de gravar (write-ahead logging, como o journal do NTFS):
    // o conteudo anterior vai para o arquivo do registro antes que um unico
    // byte do disco mude. Se o registro nao puder ser gravado - caminho
    // invalido, disco cheio - salvar() lanca e a escrita nao acontece. Na ordem
    // inversa, uma falha ao salvar deixaria o disco alterado sem nada que o
    // desfizesse, que e justamente o caso que o registro existe para evitar.
    //
    // O limite de anotacoes NAO e aplicado aqui: descartar a mais antiga antes
    // de saber se esta escrita vai acontecer perderia, numa falha, o desfazer
    // de uma escrita real. O descarte fica para o passo 7.
    const std::uint64_t id = anotacao.id;
    {
        std::lock_guard<std::mutex> trava(d->mtx);
        d->anotacoes.push_back(anotacao);
        try {
            d->salvar();
        } catch (const std::exception& e) {
            d->retirar(id);
            diario::aviso("recusa", "escrita em LBA " + std::to_string(inicio) +
                                        " NAO feita: o registro de desfazer nao pode ser "
                                        "gravado - " + e.what());
            throw;
        }
    }

    // 5. grava. Se a gravacao falhar, a anotacao sai do historico e o arquivo
    // e regravado sem ela - inclusive quando ela era a unica, caso em que o
    // arquivo e apagado: uma anotacao de escrita que nao aconteceu nao pode
    // ficar no registro para ser desfeita depois.
    try {
        d->abaixo->escreverSetores(inicio, quantidade, origem, prioridade);
    } catch (const std::exception& e) {
        diario::erro("escrita", "gravacao em LBA " + std::to_string(inicio) + " + " +
                                    std::to_string(quantidade) + " setores FALHOU: " +
                                    e.what() + "; anotacao " + std::to_string(id) +
                                    " retirada do registro");
        std::lock_guard<std::mutex> trava(d->mtx);
        d->retirar(id);
        try {
            d->salvar(/*mesmoVazio=*/true);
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
            // O disco ficou com OUTRA coisa. O "depois" da anotacao passa a ser o
            // que o disco de fato contem: e esse o estado que o desfazer precisa
            // reconhecer para restaurar o "antes" - que e justamente o que o
            // operador quer quando a gravacao saiu errada.
            anotacao.depois = confere;
            const auto offset = static_cast<std::size_t>(par.first - confere.begin());
            char msg[256];
            std::snprintf(msg, sizeof msg,
                          "a releitura de LBA %llu + %zu setores nao confere: o byte "
                          "%zu do bloco gravado difere do pretendido",
                          static_cast<unsigned long long>(inicio), quantidade, offset);
            divergencia = msg;
        }
    }

    // 7. registra a verificacao e aplica o limite de anotacoes, so em memoria.
    // A escrita ja aconteceu e a anotacao ja esta no arquivo desde o passo 4;
    // regravar o arquivo aqui so mudaria a marca VERIFICADA, dobraria a E/S de
    // cada escrita e, se falhasse, faria uma escrita bem-sucedida parecer
    // falha. O arquivo recebe a marca e o descarte na proxima gravacao (a
    // proxima escrita, um desfazer ou salvarRegistro()).
    {
        std::lock_guard<std::mutex> trava(d->mtx);
        for (AnotacaoDeEscrita& a : d->anotacoes) {
            if (a.id == id) {
                a.verificada = anotacao.verificada;
                a.depois = anotacao.depois;
            }
        }
        if (d->cfg.limiteDeAnotacoes > 0 &&
            d->anotacoes.size() > d->cfg.limiteDeAnotacoes) {
            d->anotacoes.erase(d->anotacoes.begin());
        }
        // Na divergencia o "depois" mudou, e o arquivo precisa dele para que o
        // desfazer funcione numa proxima sessao. Melhor esforco: a escrita ja
        // aconteceu e o erro que importa e o da divergencia, lancado abaixo.
        if (!divergencia.empty()) {
            try {
                d->salvar();
            } catch (...) {
            }
        }
    }

    // So metadados: onde, quanto e se conferiu. Os bytes ficam no registro de
    // desfazer, nunca no diario.
    if (!divergencia.empty()) {
        diario::erro("escrita", "anotacao " + std::to_string(id) + ": " + divergencia);
        throw ErroDeDispositivo(divergencia);
    }
    diario::info("escrita", "anotacao " + std::to_string(id) + ": LBA " +
                                std::to_string(inicio) + " + " + std::to_string(quantidade) +
                                " setor(es) em " + d->info.descricao + ", " +
                                std::to_string(anotacao.bytesAlterados().size()) +
                                " byte(s) alterado(s), " +
                                (anotacao.verificada ? "releitura confere"
                                                     : "sem releitura"));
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

bool RegistroDeDesfazer::desfazer(std::uint64_t id, bool forcar) {
    // Primeiro: com o registro bloqueado nao ha historico confiavel, e a
    // resposta certa e "bloqueado", nao "anotacao nao encontrada".
    d->exigirSemBloqueio("desfazer");
    Lba inicio = 0;
    std::size_t quantidade = 0;
    std::vector<std::byte> antes;
    std::vector<std::byte> depois;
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
        depois = it->depois;
    }

    exigePermissaoDeEscrita();
    exigeSetoresValidos(inicio, quantidade);

    // O disco ainda esta como a escrita o deixou? E a cautela de um journal
    // real, que so desfaz transacoes cujo estado reconhece. Sem ela, um
    // registro carregado de arquivo seria aplicado as cegas: a outro disco que
    // recebeu o mesmo numero PhysicalDriveN, ou por cima de uma escrita
    // posterior feita por outra ferramenta.
    if (!forcar) {
        std::vector<std::byte> atual(quantidade * bytesPorSetor());
        d->abaixo->lerSetores(inicio, quantidade, atual, Prioridade::Interativa);
        if (atual != depois) {
            diario::aviso("desfazer", "anotacao " + std::to_string(id) + " (LBA " +
                                          std::to_string(inicio) +
                                          ") recusada: o disco nao contem mais o que a "
                                          "escrita deixou");
            throw EscritaNegada(
                "desfazer recusado para a anotacao " + std::to_string(id) +
                ": o disco nao contem mais o que essa escrita deixou (LBA " +
                std::to_string(inicio) +
                "). Alguem gravou por cima, ou o registro e de outro disco; "
                "restaurar agora destruiria dados que o registro nao conhece");
        }
    }
    // A pasta e o arquivo do registro ainda estao protegidos? salvar(), la
    // embaixo, faz esta conferencia - mas DEPOIS de o disco ser restaurado.
    // Com a pasta afrouxada no meio da sessao (o "Continuar" do Explorer da
    // ao usuario controle total), o disco voltava e o registro continuava
    // dizendo que a escrita estava pendente. Conferir ANTES mantem disco e
    // registro de acordo: ou os dois mudam, ou nenhum. Achado na tela, em
    // 01/12/2026, no ensaio da demonstracao.
    d->exigirRegistroProtegido(/*arquivoTemDeExistir=*/false);

    // O desfazer vai direto ao dispositivo de baixo, sem passar pelas
    // protecoes nem pela confirmacao: restaurar o conteudo original de uma
    // faixa NAO pode ser recusado por ela ser vital - e exatamente a faixa
    // vital que mais precisa de volta o conteudo que tinha. E o rollback do
    // journal.
    const auto faixaVital = protecaoQueImpede(inicio, quantidade);
    d->abaixo->escreverSetores(inicio, quantidade, antes, Prioridade::Interativa);
    d->abaixo->sincronizar();

    // Um desfazer forcado, ou que regrava uma faixa vital, e exatamente o que
    // um registro adulterado faria: vai como AVISO, para ser achado depois.
    std::string texto = "anotacao " + std::to_string(id) + " desfeita: LBA " +
                        std::to_string(inicio) + " + " + std::to_string(quantidade) +
                        " setor(es) em " + d->info.descricao;
    if (forcar) texto += " (FORCADO, sem conferir o disco)";
    if (faixaVital) texto += " (faixa protegida: " + faixaVital->motivo + ")";
    if (forcar || faixaVital) {
        diario::aviso("desfazer", texto);
    } else {
        diario::info("desfazer", texto);
    }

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
        try {
            if (desfazer(id)) ++feitas;
        } catch (const EscritaNegada&) {
            // O disco mudou por cima desta anotacao: pula, sem restaurar.
        }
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

std::string RegistroDeDesfazer::bloqueio() const {
    std::lock_guard<std::mutex> trava(d->mtx);
    return d->bloqueio;
}

void RegistroDeDesfazer::carregarRegistro() {
    if (d->cfg.arquivoDoRegistro.empty()) return;
    try {
        lerRegistroDoArquivo();
    } catch (const std::exception& e) {
        // O registro existe e nao pode ser usado: o alvo continua legivel, mas
        // a escrita fica BLOQUEADA ate o arquivo ser resolvido. Seguir com um
        // historico vazio faria a proxima gravacao sobrescrever o arquivo e
        // apagar o que ainda desse para recuperar dele.
        {
            std::lock_guard<std::mutex> trava(d->mtx);
            d->bloqueio = e.what();
        }
        diario::aviso("registro", "registro de desfazer '" + d->cfg.arquivoDoRegistro +
                                      "' recusado ao carregar; escrita bloqueada: " + e.what());
        throw;
    }
    std::lock_guard<std::mutex> trava(d->mtx);
    d->bloqueio.clear();
}

void RegistroDeDesfazer::lerRegistroDoArquivo() {
    d->exigirRegistroProtegido(/*arquivoTemDeExistir=*/true);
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
    // Nenhuma grafia de dispositivo + sufixo e um arquivo gravavel, entao o
    // nome do registro e o nome do dispositivo com os separadores trocados
    // por '_'.
    const auto ehBarra = [](char c) { return c == '\\' || c == '/'; };
    if (!alvoEhDispositivo(alvo)) return alvo + ".desfazer.txt";

    std::size_t i = 0;
    while (i < alvo.size() && (ehBarra(alvo[i]) || alvo[i] == '.' || alvo[i] == '?')) ++i;
    std::string nome;
    for (; i < alvo.size(); ++i) {
        const char c = alvo[i];
        const bool proibido = ehBarra(c) || c == ':' || c == '*' || c == '?' || c == '"' ||
                              c == '<' || c == '>' || c == '|';
        nome += proibido ? '_' : c;
    }
    while (!nome.empty() && nome.back() == '_') nome.pop_back();
    if (nome.empty()) nome = "dispositivo";

    // A pasta e FIXA: %ProgramData%\DiskEditor, a mesma na CLI e na GUI. A
    // pasta atual nao serve (a GUI aberta por um atalho pode ter como pasta
    // atual C:\Windows\System32). E ate 01/12/2026 era %LOCALAPPDATA%, que
    // QUALQUER processo do usuario grava sem elevacao: um registro plantado
    // ali seria aplicado ao disco pelo programa elevado. O %ProgramData% deixa
    // o usuario criar pastas, mas nao mexer nas que o administrador criou; a
    // pasta e criada com dono Administradores e permissoes so de
    // administrador na primeira gravacao (pasta_protegida.cpp), e conferida
    // antes de cada leitura.
    std::filesystem::path base("C:\\ProgramData");
    if (const char* dados = std::getenv("ProgramData"); dados != nullptr && *dados != '\0') {
        base = dados;
    }
    return (base / "DiskEditor" / (nome + ".desfazer.txt")).string();
}

// ---------------------------------------------------------------------------
// A montagem da pilha. Ver pilha.cpp.
// ---------------------------------------------------------------------------

}  // namespace disco
