// ---------------------------------------------------------------------------
// src/ui/sessao.cpp  -  CAMADA 4: o estado compartilhado do programa
//
// A `Sessao` e o unico ponto de encontro entre os paineis. Ela guarda o alvo
// aberto, a tabela de particoes, o volume montado e os gerenciadores.
//
// Sobre a trava: as TAREFAS tambem leem daqui, em outras threads. Trocar de
// alvo destroi o dispositivo e o volume, e uma varredura em andamento estaria
// com ponteiro para eles. Por isso toda troca de alvo:
//
//   1. cancela as tarefas e ESPERA por elas;
//   2. so entao destroi o que estava aberto.
//
// Omitir o passo 1 produz um uso de memoria liberada que aparece como queda
// aleatoria do programa - o tipo de defeito que custa um dia para encontrar.
// ---------------------------------------------------------------------------
#include "disco/ui/painel.hpp"
#include "disco/nucleo/diario.hpp"

#include <filesystem>
#include <mutex>
#include <optional>
#include <utility>

namespace disco::ui {

namespace {
/// As travas da GUI esperam 60 s antes de a deteccao periodica corrigir um
/// impasse sozinha. Com os 5 s padrao, o impasse provocado na tela sumia
/// antes de dar tempo de mostrar o grafo, as quatro condicoes e o botao
/// "corrigir impasse" (achado no ensaio de 01/12/2026). A prevencao continua
/// ligada por padrao: o impasse so acontece quando ela e desmarcada.
GerenciadorDeTravas::Config configDasTravasDaGui() {
    GerenciadorDeTravas::Config c;
    c.limiteDeEsperaMs = 60000;
    return c;
}
}  // namespace

struct Sessao::Impl {
    mutable std::mutex mutex;

    // camada 1
    PilhaDeDispositivos pilha;
    // camada 2
    std::optional<TabelaDeParticoes> tabela;
    // camada 3
    DispositivoPtr volumeRecortado;
    SistemaDeArquivosPtr volume;
    int numeroDaParticaoMontada{-1};

    // camada 0
    GerenciadorDeTarefas tarefas;
    GerenciadorDeTravas travas{configDasTravasDaGui()};

    // navegacao, compartilhada entre os paineis
    std::string caminho{"\\"};
    Lba foco{0};
    std::optional<EntradaDeDiretorio> selecionada;

    std::string erro;
    std::vector<DiscoDoSistema> discos;

    Impl() {
        // A enumeracao nao exige privilegio, logo pode ser feita na abertura.
        try {
            discos = listarDiscosDoSistema();
        } catch (const std::exception&) {
            // Sem discos listados o programa segue util sobre imagens.
        }
    }
};

Sessao::Sessao() : d(std::make_unique<Impl>()) {}
Sessao::~Sessao() {
    d->tarefas.cancelarTudo();
    d->tarefas.aguardarTodas();
}

// ---------------------------------------------------------------------------
// Abertura e fechamento
// ---------------------------------------------------------------------------
namespace {

/// Protecoes que valem para qualquer alvo, antes de o sistema de arquivos
/// declarar as suas. A lista vem da camada 2 e e a MESMA que a CLI aplica no
/// `editar`: as duas portas de escrita protegem exatamente o mesmo.
void protegerEstruturasDeParticionamento(RegistroDeDesfazer* desfazer,
                                         const TabelaDeParticoes& tabela,
                                         std::uint64_t totalDeSetores) {
    if (desfazer == nullptr) return;
    for (auto& faixa : faixasDoParticionamento(tabela, totalDeSetores)) {
        desfazer->protegerFaixa(std::move(faixa));
    }
}

/// Carrega o registro de desfazer, se existir, SEM impedir que o alvo abra.
/// Um registro malformado, truncado ou sem protecao deixa o RegistroDeDesfazer
/// bloqueado (escrita e desfazer recusados, arquivo intocado) e devolve o
/// motivo, para a barra de estado e o painel de desfazer. Ate 01/12/2026 a
/// excecao subia e a imagem nem abria - nem para ler.
[[nodiscard]] std::string carregarRegistroSemImpedir(RegistroDeDesfazer* registro,
                                                     const std::string& arquivo) {
    std::error_code erro;
    if (registro == nullptr || !std::filesystem::exists(arquivo, erro)) return {};
    try {
        registro->carregarRegistro();
    } catch (const std::exception& e) {
        return std::string("registro de desfazer recusado - o alvo abriu, mas a escrita "
                           "esta BLOQUEADA: ") +
               e.what();
    }
    return {};
}

}  // namespace

void Sessao::abrirImagem(const std::string& caminho, bool permitirEscrita) {
    // Fora da trava: cancelar e esperar pode demorar, e segurar a trava aqui
    // impediria a propria tarefa de progredir ate o cancelamento.
    d->tarefas.cancelarTudo();
    d->tarefas.aguardarTodas();
    // O alvo atual e solto ANTES de abrir o novo (ver abrirDiscoFisico).
    fechar();

    auto meio = disco::abrirImagem(caminho, permitirEscrita);
    // O registro de desfazer vai para o MESMO arquivo que a CLI usa,
    // "<imagem>.desfazer.txt": uma edicao feita por uma porta pode ser desfeita
    // pela outra, e o journal sobrevive ao fechamento da janela.
    RegistroDeDesfazer::Config configDeDesfazer;
    configDeDesfazer.arquivoDoRegistro = caminhoPadraoDoRegistro(caminho);
    auto pilha = montarPilha(std::move(meio), {}, {}, configDeDesfazer);
    const std::string recusaDoRegistro =
        carregarRegistroSemImpedir(pilha.desfazer, configDeDesfazer.arquivoDoRegistro);
    auto tabela = lerTabelaDeParticoes(*pilha.topo);
    protegerEstruturasDeParticionamento(pilha.desfazer, tabela,
                                        pilha.topo->totalDeSetores());

    std::lock_guard<std::mutex> trava(d->mutex);
    d->volume.reset();
    d->volumeRecortado.reset();
    d->numeroDaParticaoMontada = -1;
    d->pilha = std::move(pilha);
    d->tabela = std::move(tabela);
    d->caminho = "\\";
    d->foco = 0;
    d->selecionada.reset();
    if (!recusaDoRegistro.empty()) d->erro = recusaDoRegistro;
}

void Sessao::abrirDiscoFisico(const std::string& caminho, bool permitirEscrita) {
    d->tarefas.cancelarTudo();
    d->tarefas.aguardarTodas();

    // O alvo atual e solto ANTES de abrir o novo. Reabrir o mesmo pendrive
    // para escrita sem fechar antes criava o disco novo enquanto o antigo
    // ainda segurava a trava do volume: o novo nao conseguia trava-lo, e
    // quando o antigo era destruido o Windows remontava o volume - e a
    // gravacao seguinte saia "Access is denied". Achado no ensaio de
    // 01/12/2026. Se a abertura nova falhar, fica sem alvo, o que e explicito.
    fechar();

    // O disco do sistema nunca tem a escrita liberada, mesmo que pedida. Nao e
    // conservadorismo: o Windows recusaria a gravacao de todo modo, e abrir com
    // GENERIC_WRITE sem necessidade so aumenta o risco.
    bool escrita = permitirEscrita;
    for (const auto& disc : d->discos) {
        if (disc.caminho == caminho && disc.ehDiscoDoSistema) {
            escrita = false;
            break;
        }
    }

    auto meio = disco::abrirDiscoFisico(caminho, escrita);
    // O mesmo arquivo de registro da CLI ("PhysicalDriveN.desfazer.txt"): sem
    // ele, o journal de um disco fisico ficava so na memoria e sumia ao
    // fechar a janela.
    RegistroDeDesfazer::Config configDeDesfazer;
    configDeDesfazer.arquivoDoRegistro = caminhoPadraoDoRegistro(caminho);
    // Pasta e arquivo do registro conferidos antes de ler e de gravar: e um
    // processo elevado que aplica este registro ao disco.
    configDeDesfazer.exigirArquivoProtegido = true;
    auto pilha = montarPilha(std::move(meio), {}, {}, configDeDesfazer);
    // Um registro recusado (sem protecao, malformado) NAO impede abrir o disco
    // para leitura; a escrita fica bloqueada e o motivo e mostrado.
    const std::string recusaDoRegistro =
        carregarRegistroSemImpedir(pilha.desfazer, configDeDesfazer.arquivoDoRegistro);
    auto tabela = lerTabelaDeParticoes(*pilha.topo);
    protegerEstruturasDeParticionamento(pilha.desfazer, tabela,
                                        pilha.topo->totalDeSetores());

    std::lock_guard<std::mutex> trava(d->mutex);
    d->volume.reset();
    d->volumeRecortado.reset();
    d->numeroDaParticaoMontada = -1;
    d->pilha = std::move(pilha);
    d->tabela = std::move(tabela);
    d->caminho = "\\";
    d->foco = 0;
    d->selecionada.reset();

    if (!recusaDoRegistro.empty()) d->erro = recusaDoRegistro;
    if (escrita != permitirEscrita) {
        diario::aviso("recusa", "'" + caminho +
                                    "' e o disco do sistema: aberto em somente leitura "
                                    "mesmo com a escrita pedida");
        d->erro =
            "escrita recusada: este e o disco do sistema, aberto em somente leitura";
    }
}

void Sessao::fechar() {
    d->tarefas.cancelarTudo();
    d->tarefas.aguardarTodas();

    std::lock_guard<std::mutex> trava(d->mutex);
    d->volume.reset();
    d->volumeRecortado.reset();
    d->numeroDaParticaoMontada = -1;
    d->tabela.reset();
    d->pilha = {};
    d->caminho = "\\";
    d->foco = 0;
    d->selecionada.reset();
}

bool Sessao::abertoAlgumAlvo() const {
    std::lock_guard<std::mutex> trava(d->mutex);
    return static_cast<bool>(d->pilha);
}

// ---------------------------------------------------------------------------
// Montagem
// ---------------------------------------------------------------------------
void Sessao::montarParticao(int n) {
    d->tarefas.cancelarTudo();
    d->tarefas.aguardarTodas();

    DispositivoPtr recorte;
    {
        std::lock_guard<std::mutex> trava(d->mutex);
        if (!d->pilha) throw ErroDeDispositivo("nenhum alvo aberto");

        if (n == 0) {
            // Midia sem tabela de particoes (pendrive "superfloppy", imagem de
            // volume solto): o alvo inteiro e um volume so.
            recorte = d->pilha.topo;
        } else {
            if (!d->tabela) throw ErroDeEstrutura("tabela de particoes nao lida");
            const auto particao = d->tabela->particaoNumero(n);
            if (!particao) {
                throw ErroDeEstrutura("particao " + std::to_string(n) + " nao existe");
            }
            recorte = recortarVolume(d->pilha.topo, particao->primeiroSetor,
                                     particao->quantidadeDeSetores,
                                     "particao " + std::to_string(n) + " (" +
                                         particao->tipoLegivel + ")",
                                     !d->pilha.topo->somenteLeitura());
        }
    }

    // A montagem le o disco e pode demorar: feita FORA da trava, para nao
    // bloquear o desenho da interface enquanto acontece.
    auto sistema = montar(recorte);
    if (!sistema) {
        // A mesma explicacao da CLI: BitLocker, exFAT, FAT12/16, ext, swap.
        const auto motivo = explicacaoDeNaoMontavel(palpitarSistemaDeArquivos(*recorte, 0));
        if (!motivo.empty()) {
            throw ErroDeEstrutura("esta particao nao pode ser montada: " + motivo);
        }
    }
    if (!sistema) {
        throw ErroDeEstrutura(
            "nenhum sistema de arquivos reconhecido nesta particao - o setor de "
            "boot nao corresponde a FAT32 nem a NTFS");
    }

    // O sistema de arquivos sabe onde estao as suas estruturas vitais; o
    // registro de desfazer passa a recusar escrita nelas.
    std::vector<FaixaProtegida> vitais = sistema->faixasVitais();

    std::lock_guard<std::mutex> trava(d->mutex);
    d->volumeRecortado = std::move(recorte);
    d->volume = std::move(sistema);
    d->numeroDaParticaoMontada = n;
    d->caminho = "\\";
    d->selecionada.reset();

    // Tambem com n == 0 (volume que ocupa o alvo inteiro, sem tabela de
    // particoes): ate 01/12/2026 a condicao era `n != 0`, e num pendrive
    // superfloppy a FAT ficava gravavel pela GUI.
    if (d->pilha.desfazer != nullptr) {
        const auto particao = d->tabela ? d->tabela->particaoNumero(n) : std::nullopt;
        const Lba base = particao ? particao->primeiroSetor : 0;
        for (auto& faixa : vitais) {
            // As faixas vem em LBA do VOLUME; o registro de desfazer trabalha
            // em LBA do DISCO. Somar a base e a mesma traducao de endereco
            // logico para fisico que o recorte de volume faz na leitura.
            faixa.primeiroSetor += base;
            d->pilha.desfazer->protegerFaixa(faixa);
        }
    }
}

void Sessao::desmontar() {
    d->tarefas.cancelarTudo();
    d->tarefas.aguardarTodas();

    std::lock_guard<std::mutex> trava(d->mutex);
    d->volume.reset();
    d->volumeRecortado.reset();
    d->numeroDaParticaoMontada = -1;
    d->selecionada.reset();
}

// ---------------------------------------------------------------------------
// Consulta
// ---------------------------------------------------------------------------
std::optional<InfoDispositivo> Sessao::infoDoAlvo() const {
    std::lock_guard<std::mutex> trava(d->mutex);
    if (!d->pilha) return std::nullopt;
    return d->pilha.topo->info();
}

std::optional<TabelaDeParticoes> Sessao::tabelaDeParticoes() const {
    std::lock_guard<std::mutex> trava(d->mutex);
    return d->tabela;
}

std::optional<InfoVolume> Sessao::infoDoVolume() const {
    std::lock_guard<std::mutex> trava(d->mutex);
    if (!d->volume) return std::nullopt;
    return d->volume->info();
}

int Sessao::particaoMontada() const {
    std::lock_guard<std::mutex> trava(d->mutex);
    return d->numeroDaParticaoMontada;
}

std::vector<DiscoDoSistema> Sessao::discosDoSistema() const {
    std::lock_guard<std::mutex> trava(d->mutex);
    return d->discos;
}

std::string Sessao::consumirErro() {
    std::lock_guard<std::mutex> trava(d->mutex);
    return std::exchange(d->erro, std::string{});
}

void Sessao::relatarErro(std::string mensagem) {
    // Todo erro que a interface mostra passa por aqui; o diario guarda o que a
    // barra de estado so mostra ate o proximo.
    diario::erro("gui", mensagem);
    std::lock_guard<std::mutex> trava(d->mutex);
    d->erro = std::move(mensagem);
}

// ---------------------------------------------------------------------------
// Acesso direto - o chamador precisa segurar trava()
// ---------------------------------------------------------------------------
std::unique_lock<std::mutex> Sessao::trava() const {
    return std::unique_lock<std::mutex>(d->mutex);
}

Dispositivo* Sessao::dispositivo() const { return d->pilha.topo.get(); }
Dispositivo* Sessao::dispositivoDoVolume() const { return d->volumeRecortado.get(); }
SistemaDeArquivos* Sessao::volume() const { return d->volume.get(); }
CacheDeSetores* Sessao::cache() const { return d->pilha.cache; }
EscalonadorDeIO* Sessao::escalonador() const { return d->pilha.escalonador; }
RegistroDeDesfazer* Sessao::desfazer() const { return d->pilha.desfazer; }

GerenciadorDeTarefas& Sessao::tarefas() { return d->tarefas; }
GerenciadorDeTravas& Sessao::travas() { return d->travas; }

// ---------------------------------------------------------------------------
// Navegacao
// ---------------------------------------------------------------------------
void Sessao::irParaSetor(Lba lba) {
    std::lock_guard<std::mutex> trava(d->mutex);
    d->foco = lba;
}

void Sessao::irParaCluster(Cluster cluster) {
    std::lock_guard<std::mutex> trava(d->mutex);
    if (!d->volume) return;

    // O cluster e endereco do VOLUME; o editor hexadecimal mostra o DISCO.
    Lba lba = d->volume->lbaDoCluster(cluster);
    if (d->numeroDaParticaoMontada > 0 && d->tabela) {
        if (const auto p = d->tabela->particaoNumero(d->numeroDaParticaoMontada)) {
            lba += p->primeiroSetor;
        }
    }
    d->foco = lba;
}

void Sessao::selecionarEntrada(const EntradaDeDiretorio& entrada) {
    std::lock_guard<std::mutex> trava(d->mutex);
    d->selecionada = entrada;
}

void Sessao::limparSelecao() {
    std::lock_guard<std::mutex> trava(d->mutex);
    d->selecionada.reset();
}

Lba Sessao::setorEmFoco() const {
    std::lock_guard<std::mutex> trava(d->mutex);
    return d->foco;
}

std::optional<EntradaDeDiretorio> Sessao::entradaSelecionada() const {
    std::lock_guard<std::mutex> trava(d->mutex);
    return d->selecionada;
}

std::string Sessao::caminhoAtual() const {
    std::lock_guard<std::mutex> trava(d->mutex);
    return d->caminho;
}

void Sessao::definirCaminhoAtual(std::string caminho) {
    std::lock_guard<std::mutex> trava(d->mutex);
    d->caminho = std::move(caminho);
}

}  // namespace disco::ui
