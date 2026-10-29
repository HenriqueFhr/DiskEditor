// ---------------------------------------------------------------------------
// src/arquivos/fat32/volume_fat32.cpp  -  montagem, FAT, alocacao e espaco livre
//
// Este arquivo trata do que a FAT32 tem de mais caracteristico: a TABELA DE
// ALOCACAO. Ela e, ao mesmo tempo,
//
//   * o mapa de utilizacao do disco (slide 16: "a FAT e um mapa de utilizacao
//     do disco"), porque uma entrada igual a zero significa cluster livre;
//   * a lista encadeada de blocos de cada arquivo (slide 15: alocacao
//     encadeada), porque a entrada do cluster N guarda o numero do proximo;
//   * a lista encadeada de blocos LIVRES do controle de espaco livre, cuja
//     ponta e o campo `FSI_Nxt_Free` do FSInfo.
//
// Tres representacoes de ementa na MESMA estrutura de disco, e e por isso que
// `espacoLivre()` consegue devolver a representacao nativa e a conversao para
// tabela de segmentos sem ler nada a mais.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <cstdio>
#include <memory>
#include <unordered_set>
#include <utility>

#include "disco/arquivos/fat32.hpp"
#include "disco/nucleo/bytes.hpp"

namespace disco {
namespace {

std::string dec(std::uint64_t v) { return std::to_string(v); }

/// Entrada de diretorio sintetica para um arquivo de METADADOS (FAT1, FAT2,
/// FSInfo, diretorio raiz). Eles nao tem entrada de diretorio no disco - no
/// FAT32 os metadados nao sao arquivos, ao contrario do NTFS -, mas aparecem
/// na mesma lista para que a camada 4 os inspecione com o mesmo codigo.
EntradaDeDiretorio metadado(std::string nome, Lba primeiroSetor,
                            std::uint64_t setores, std::size_t bytesPorSetor,
                            std::string observacao) {
    EntradaDeDiretorio e;
    e.nome = std::move(nome);
    e.nomeCurto = e.nome;
    e.caminho = "<" + e.nome + ">";
    e.ehDiretorio = false;
    e.tamanhoEmBytes = setores * bytesPorSetor;
    e.tamanhoAlocadoEmBytes = e.tamanhoEmBytes;
    e.atributos.oculto = true;
    e.atributos.deSistema = true;
    e.atributos.somenteLeitura = true;
    e.criacao = "-";
    e.ultimaModificacao = "-";
    e.ultimoAcesso = "-";
    e.modificacaoDoRegistro = observacao;
    e.origemLba = primeiroSetor;
    e.origemOffset = 0;
    e.tamanhoDaEntrada = 0;
    return e;
}

}  // namespace

// ---------------------------------------------------------------------------
// Montagem
// ---------------------------------------------------------------------------

VolumeFAT32::VolumeFAT32(DispositivoPtr volume) : volume_(std::move(volume)) {
    if (!volume_) throw ErroDeEstrutura("volume nulo");

    const auto setorDeBoot = volume_->ler(0, 1, Prioridade::Interativa);
    bpb_ = decodificarBpb(setorDeBoot);

    // O BPB declara o tamanho do setor; o dispositivo tambem. Se discordarem,
    // toda a aritmetica de LBA sairia errada - e melhor recusar o volume do
    // que decodificar com a regua trocada.
    if (bpb_.bytesPorSetor != volume_->bytesPorSetor()) {
        throw ErroDeEstrutura("BPB_BytsPerSec (" + dec(bpb_.bytesPorSetor) +
                              ") diferente do setor do dispositivo (" +
                              dec(volume_->bytesPorSetor()) + ")");
    }
    if (bpb_.primeiroSetorDeDados() >= volume_->totalDeSetores()) {
        throw ErroDeEstrutura("a area de dados comeca fora do dispositivo");
    }
    // Aqui ja NAO se recusa mais: a partir deste ponto o volume e FAT32 e as
    // inconsistencias sao RELATADAS, porque um volume corrompido tambem precisa
    // ser inspecionavel (regra 4 da arquitetura).
    if (bpb_.totalDeSetores() > volume_->totalDeSetores()) {
        anotar("o BPB declara " + dec(bpb_.totalDeSetores()) +
               " setores, mas o dispositivo tem " + dec(volume_->totalDeSetores()) +
               ": volume truncado ou tabela de particoes errada");
    }

    // -- FSInfo ------------------------------------------------------------
    if (bpb_.setorDoFsInfo != 0 && bpb_.setorDoFsInfo < volume_->totalDeSetores()) {
        try {
            const auto setor = volume_->ler(bpb_.setorDoFsInfo, 1);
            fsinfo_ = decodificarFsInfo(setor);
            fsinfo_.setor = bpb_.setorDoFsInfo;
            if (!fsinfo_.assinaturasValidas) {
                anotar("o setor FSInfo (LBA " + dec(bpb_.setorDoFsInfo) +
                       ") esta sem as assinaturas RRaA/rrAa: os contadores de "
                       "clusters livres nao sao confiaveis");
            }
        } catch (const ErroDeDispositivo& erro) {
            anotar(std::string("FSInfo ilegivel: ") + erro.what());
        }
    } else {
        anotar("BPB_FSInfo nulo ou fora do volume: sem cache de clusters livres");
    }

    // -- InfoVolume --------------------------------------------------------
    info_.sistemaDeArquivos = nomeDoTipoDeFat(bpb_.tipo());
    info_.rotulo = bpb_.rotulo;
    char serie[16];
    std::snprintf(serie, sizeof serie, "%04X-%04X", (bpb_.numeroDeSerie >> 16) & 0xFFFFu,
                  bpb_.numeroDeSerie & 0xFFFFu);
    info_.numeroDeSerie = serie;
    info_.bytesPorSetor = bpb_.bytesPorSetor;
    info_.setoresPorCluster = bpb_.setoresPorCluster;
    info_.bytesPorCluster = bpb_.bytesPorCluster();
    info_.totalDeSetores = bpb_.totalDeSetores();
    info_.totalDeClusters = bpb_.contagemDeClusters();
    info_.primeiroClusterDeDados = kPrimeiroClusterDeDados;
    info_.primeiroSetorDeDados = bpb_.primeiroSetorDeDados();
    // A FAT32 e o exemplo canonico de ALOCACAO ENCADEADA dos slides.
    info_.esquema = EsquemaDeAlocacao::Encadeada;
    info_.camposDoSetorDeBoot = descreverBpb(bpb_, setorDeBoot);
    camposDoFsInfo_ = descreverFsInfo(fsinfo_);

    // O rotulo autoritativo e a entrada de rotulo do diretorio raiz; BS_VolLab
    // e so uma copia que o Windows nao atualiza. A leitura e protegida porque a
    // raiz de um volume corrompido pode ser ilegivel, e isso nao pode impedir a
    // montagem.
    try {
        for (const auto& e : lerDiretorio(bpb_.clusterDaRaiz, "\\", false)) {
            if (e.atributos.deSistema && e.tamanhoDaEntrada == kTamanhoDaEntrada &&
                e.nome.rfind("[rotulo] ", 0) == 0) {
                info_.rotulo = e.nome.substr(9);
                break;
            }
        }
    } catch (const std::exception& erro) {
        anotar(std::string("diretorio raiz ilegivel na montagem: ") + erro.what());
    }

    // -- onde ficam as estruturas -----------------------------------------
    const auto um = static_cast<std::uint64_t>(1);
    info_.estruturas.push_back({"setor de boot", 0, um, true,
                                "BPB: o volume se descreve aqui. Sem ele os bytes "
                                "seguintes sao ruido"});
    if (fsinfo_.presente) {
        info_.estruturas.push_back({"FSInfo", bpb_.setorDoFsInfo, um, true,
                                    "cache de clusters livres e ponta da lista de livres"});
    }
    if (bpb_.setorDeBootDeReserva != 0) {
        info_.estruturas.push_back({"setor de boot de reserva",
                                    bpb_.setorDeBootDeReserva, 2, true,
                                    "copia do setor de boot e do FSInfo: redundancia "
                                    "da propria estrutura"});
    }
    for (std::uint32_t i = 0; i < bpb_.numeroDeFats; ++i) {
        info_.estruturas.push_back(
            {"FAT" + dec(i + 1), bpb_.primeiroSetorDaFat(i), bpb_.setoresDeFat(), true,
             i == 0 ? "tabela de alocacao: lista encadeada de clusters e mapa de livres"
                    : "copia de seguranca da propria FAT (BPB_NumFATs = " +
                          dec(bpb_.numeroDeFats) + ")"});
    }
    {
        // O diretorio raiz da FAT32 e um arquivo comum: ocupa clusters da area
        // de dados e pode crescer. Localiza-lo exige percorrer a cadeia.
        const auto cadeia = cadeiaDe(bpb_.clusterDaRaiz);
        if (!cadeia.clusters.empty()) {
            info_.estruturas.push_back(
                {"diretorio raiz", lbaDoCluster(cadeia.clusters.front()),
                 cadeia.clusters.size() * bpb_.setoresPorCluster, false,
                 "cluster " + dec(bpb_.clusterDaRaiz) + ", " +
                     dec(cadeia.clusters.size()) +
                     " cluster(s): na FAT32 a raiz nao tem posicao nem tamanho fixos"});
        }
    }
    info_.estruturas.push_back({"area de dados", bpb_.primeiroSetorDeDados(),
                                bpb_.setoresDeDados(), false,
                                dec(bpb_.contagemDeClusters()) + " clusters de " +
                                    tamanhoLegivel(bpb_.bytesPorCluster())});
}

void VolumeFAT32::anotar(std::string aviso) { avisos_.push_back(std::move(aviso)); }

SistemaDeArquivosPtr montarFat32(DispositivoPtr volume) {
    return std::make_unique<VolumeFAT32>(std::move(volume));
}

// ---------------------------------------------------------------------------
// Traducao de endereco logico (cluster) para fisico (LBA)
// ---------------------------------------------------------------------------

Lba VolumeFAT32::lbaDoCluster(Cluster cluster) const {
    // Esta e a traducao de endereco LOGICO para FISICO da ementa, e e a mesma
    // conta do relocador da MMU: endereco_fisico = base + indice x tamanho.
    // A base e `primeiroSetorDeDados`; o "-2" existe porque os clusters 0 e 1
    // nao representam area de dados - suas entradas na FAT guardam o descritor
    // de midia e um marcador reservado.
    if (cluster < kPrimeiroClusterDeDados || cluster > bpb_.ultimoCluster()) {
        throw ErroDeEstrutura("cluster " + dec(cluster) +
                              " fora da area de dados [2, " +
                              dec(bpb_.ultimoCluster()) + "]");
    }
    return static_cast<Lba>(bpb_.primeiroSetorDeDados()) +
           (cluster - kPrimeiroClusterDeDados) * bpb_.setoresPorCluster;
}

Cluster VolumeFAT32::clusterDoLba(Lba lba) const {
    // Devolve 0 - que nunca enderece dados - para dizer "este setor nao e da
    // area de dados": e o caso do setor de boot, do FSInfo e das FAT.
    const auto primeiro = static_cast<Lba>(bpb_.primeiroSetorDeDados());
    if (lba < primeiro) return 0;
    const Cluster c =
        kPrimeiroClusterDeDados + (lba - primeiro) / bpb_.setoresPorCluster;
    return c > bpb_.ultimoCluster() ? 0 : c;
}

// ---------------------------------------------------------------------------
// A tabela de alocacao
// ---------------------------------------------------------------------------

Lba VolumeFAT32::lbaDaEntradaDaFat(Cluster cluster, std::uint32_t copia) const {
    const std::uint64_t offset = cluster * 4;   // 4 bytes por entrada na FAT32
    return bpb_.primeiroSetorDaFat(copia) + offset / bpb_.bytesPorSetor;
}

std::uint32_t VolumeFAT32::entradaDaFat(Cluster cluster) {
    const std::uint64_t offsetNaFat = cluster * 4;
    const std::uint64_t bytesDaFat =
        static_cast<std::uint64_t>(bpb_.setoresDeFat()) * bpb_.bytesPorSetor;
    if (offsetNaFat + 4 > bytesDaFat) {
        throw ErroDeEstrutura("entrada da FAT do cluster " + dec(cluster) +
                              " cai fora da tabela");
    }

    const auto setorNaFat = static_cast<std::uint32_t>(offsetNaFat / bpb_.bytesPorSetor);
    const std::uint32_t bloco = setorNaFat / kSetoresPorBlocoDaFat;
    const std::uint32_t primeiroSetorDoBloco = bloco * kSetoresPorBlocoDaFat;

    std::lock_guard<std::mutex> trava(travaDaFat_);
    auto it = blocosDaFat_.find(bloco);
    if (it == blocosDaFat_.end()) {
        // Leitura SOB DEMANDA, em blocos: a FAT de um volume de 2 TB tem
        // 512 MiB e nao caberia confortavelmente na memoria de uma vez. E o
        // mesmo motivo pelo qual a memoria virtual carrega paginas, e nao o
        // programa inteiro.
        const std::uint32_t quantos =
            std::min(kSetoresPorBlocoDaFat, bpb_.setoresDeFat() - primeiroSetorDoBloco);
        auto dados = volume_->ler(bpb_.primeiroSetorDaFat(0) + primeiroSetorDoBloco,
                                  quantos, Prioridade::Normal);
        if (blocosDaFat_.size() >= kMaxBlocosEmCache) {
            // Substituicao FIFO, a mais simples das politicas dos slides.
            blocosDaFat_.erase(ordemDosBlocos_.front());
            ordemDosBlocos_.pop_front();
        }
        it = blocosDaFat_.emplace(bloco, std::move(dados)).first;
        ordemDosBlocos_.push_back(bloco);
    }

    const std::size_t dentroDoBloco = static_cast<std::size_t>(
        offsetNaFat - static_cast<std::uint64_t>(primeiroSetorDoBloco) * bpb_.bytesPorSetor);
    const auto cru = leLe<std::uint32_t>(it->second, dentroDoBloco);
    // A MASCARA DOS 28 BITS. Os 4 bits altos sao reservados e um driver real
    // os ignora; compara-los faria um volume perfeitamente valido parecer
    // corrompido.
    return cru & kFatMascara28Bits;
}

std::string VolumeFAT32::descricaoDaEntradaDaFat(std::uint32_t valor) {
    if (valor == kFatEntradaLivre) return "LIVRE";
    if (valor == kFatEntradaReservada) return "RESERVADO";
    if (valor == kFatClusterDefeituoso) return "CLUSTER DEFEITUOSO (0x0FFFFFF7)";
    if (valor >= kFatFimDeCadeia) return "FIM DE CADEIA (EOC)";
    return "-> proximo cluster " + dec(valor);
}

CadeiaDeClusters VolumeFAT32::cadeiaDe(Cluster primeiro) {
    CadeiaDeClusters r;
    if (primeiro == 0) return r;            // arquivo de tamanho zero
    if (!clusterValido(primeiro)) {
        r.foraDeFaixa = true;
        return r;
    }

    // PROTECAO CONTRA CADEIA CIRCULAR. Um volume corrompido pode ter a entrada
    // de um cluster apontando para um cluster anterior da mesma cadeia; sem o
    // conjunto de visitados, o percurso giraria para sempre e travaria o
    // programa. Um driver de verdade faz exatamente esta verificacao (e e o
    // erro que o chkdsk relata como "cross-linked" / "circular chain").
    std::unordered_set<Cluster> visitados;
    const std::uint64_t limite = bpb_.contagemDeClusters() + 1;
    Cluster atual = primeiro;
    while (true) {
        if (!visitados.insert(atual).second || r.clusters.size() > limite) {
            r.circular = true;
            break;
        }
        r.clusters.push_back(atual);

        std::uint32_t proximo = 0;
        try {
            proximo = entradaDaFat(atual);
        } catch (const ErroDeEstrutura&) {
            r.foraDeFaixa = true;
            break;
        }
        if (proximo >= kFatFimDeCadeia) {
            r.terminouEmFimDeCadeia = true;
            break;
        }
        if (proximo == kFatClusterDefeituoso) {
            r.defeituoso = true;
            break;
        }
        if (!clusterValido(proximo)) {
            // Inclui 0 (cluster livre no meio da cadeia, tipico de arquivo
            // apagado) e 1 (reservado).
            r.foraDeFaixa = true;
            break;
        }
        atual = proximo;
    }
    return r;
}

ComparacaoDeFats VolumeFAT32::compararFats() {
    ComparacaoDeFats r;
    if (bpb_.numeroDeFats < 2) return r;
    r.comparada = true;
    r.iguais = true;

    const std::uint32_t setores = bpb_.setoresDeFat();
    const std::uint32_t passo = kSetoresPorBlocoDaFat;
    for (std::uint32_t s = 0; s < setores; s += passo) {
        const std::uint32_t quantos = std::min(passo, setores - s);
        const auto a = volume_->ler(bpb_.primeiroSetorDaFat(0) + s, quantos,
                                    Prioridade::Lote);
        const auto b = volume_->ler(bpb_.primeiroSetorDaFat(1) + s, quantos,
                                    Prioridade::Lote);
        for (std::size_t i = 0; i + 4 <= a.size(); i += 4) {
            const auto va = leLe<std::uint32_t>(a, i) & kFatMascara28Bits;
            const auto vb = leLe<std::uint32_t>(b, i) & kFatMascara28Bits;
            if (va != vb) {
                if (r.iguais) {
                    r.primeiraDivergencia =
                        (static_cast<std::uint64_t>(s) * bpb_.bytesPorSetor + i) / 4;
                }
                r.iguais = false;
                ++r.entradasDivergentes;
            }
        }
    }
    return r;
}

// ---------------------------------------------------------------------------
// Alocacao: a cadeia agrupada em faixas contiguas
// ---------------------------------------------------------------------------

std::vector<FaixaDeClusters> VolumeFAT32::faixasDe(const EntradaDeDiretorio& entrada) {
    std::vector<FaixaDeClusters> faixas;
    if (entrada.primeiroCluster < kPrimeiroClusterDeDados) return faixas;

    std::vector<Cluster> clusters;
    bool presumida = false;
    if (entrada.apagada) {
        // A exclusao LIBEROU a cadeia na FAT: ela nao existe mais, e nao ha
        // como percorre-la. A unica saida e a estrategia classica de
        // recuperacao - presumir que o arquivo estava em clusters CONTIGUOS a
        // partir do primeiro, que ainda consta na entrada de diretorio. Funciona
        // para arquivo nao fragmentado; para os demais so resta file carving.
        std::uint32_t valor = 0;
        try {
            valor = entradaDaFat(entrada.primeiroCluster);
        } catch (const ErroDeEstrutura&) {
        }
        if (valor == kFatEntradaLivre) {
            presumida = true;
            const auto bytesPorCluster = bpb_.bytesPorCluster();
            const std::uint64_t n =
                bytesPorCluster == 0
                    ? 0
                    : (entrada.tamanhoEmBytes + bytesPorCluster - 1) / bytesPorCluster;
            for (std::uint64_t i = 0; i < n; ++i) {
                const Cluster c = entrada.primeiroCluster + i;
                if (!clusterValido(c)) break;
                clusters.push_back(c);
            }
        }
    }
    if (!presumida) {
        clusters = cadeiaDe(entrada.primeiroCluster).clusters;
    }
    if (clusters.empty()) return faixas;

    // AGRUPAMENTO EM FAIXAS CONTIGUAS. A lista de faixas e a resposta concreta
    // a pergunta de alocacao do slide 15: uma faixa so = o arquivo esta
    // contiguo; varias faixas = o arquivo esta fragmentado, e cada faixa e um
    // dos "extents" em que ele se quebrou.
    const auto bytesPorCluster = static_cast<std::uint64_t>(bpb_.bytesPorCluster());
    FaixaDeClusters atual;
    atual.primeiroCluster = clusters.front();
    atual.quantidadeDeClusters = 1;
    atual.offsetNoArquivo = 0;
    std::uint64_t consumidos = 1;
    for (std::size_t i = 1; i < clusters.size(); ++i) {
        if (clusters[i] == clusters[i - 1] + 1) {
            ++atual.quantidadeDeClusters;
        } else {
            faixas.push_back(atual);
            atual = FaixaDeClusters{};
            atual.primeiroCluster = clusters[i];
            atual.quantidadeDeClusters = 1;
            atual.offsetNoArquivo = consumidos * bytesPorCluster;
        }
        ++consumidos;
    }
    faixas.push_back(atual);
    return faixas;
}

std::uint64_t VolumeFAT32::tamanhoAlocadoDe(Cluster primeiro,
                                            std::uint64_t tamanhoEmBytes) {
    const auto bytesPorCluster = static_cast<std::uint64_t>(bpb_.bytesPorCluster());
    if (primeiro < kPrimeiroClusterDeDados || bytesPorCluster == 0) return 0;
    const auto cadeia = cadeiaDe(primeiro);
    if (!cadeia.clusters.empty()) {
        return cadeia.clusters.size() * bytesPorCluster;
    }
    // Cadeia liberada (entrada apagada): o espaco alocado que o arquivo TINHA
    // ainda e calculavel a partir do tamanho, e e isso que o slack precisa.
    return ((tamanhoEmBytes + bytesPorCluster - 1) / bytesPorCluster) * bytesPorCluster;
}

// ---------------------------------------------------------------------------
// Leitura e escrita do conteudo
// ---------------------------------------------------------------------------

std::vector<std::byte> VolumeFAT32::ler(const EntradaDeDiretorio& entrada,
                                        std::uint64_t offset, std::uint64_t tamanho) {
    const auto faixas = faixasDe(entrada);
    const auto bytesPorCluster = static_cast<std::uint64_t>(bpb_.bytesPorCluster());
    std::uint64_t alocado = 0;
    for (const auto& f : faixas) alocado += f.quantidadeDeClusters * bytesPorCluster;

    // Um diretorio tem DIR_FileSize igual a zero por definicao da
    // especificacao: o tamanho dele e o que a cadeia de clusters diz.
    std::uint64_t limite = entrada.ehDiretorio || entrada.tamanhoEmBytes == 0
                               ? alocado
                               : std::min(entrada.tamanhoEmBytes, alocado);
    if (offset >= limite) return {};
    const std::uint64_t restante = limite - offset;
    const std::uint64_t pedido = tamanho == 0 ? restante : std::min(tamanho, restante);

    std::vector<std::byte> saida;
    saida.reserve(static_cast<std::size_t>(pedido));
    for (const auto& f : faixas) {
        const std::uint64_t inicioDaFaixa = f.offsetNoArquivo;
        const std::uint64_t fimDaFaixa =
            inicioDaFaixa + f.quantidadeDeClusters * bytesPorCluster;
        const std::uint64_t de = std::max(offset, inicioDaFaixa);
        const std::uint64_t ate = std::min(offset + pedido, fimDaFaixa);
        if (de >= ate) continue;

        // O offset pode cair NO MEIO de um cluster; `lerFaixa` e o unico lugar
        // do programa que resolve desalinhamento, e e exatamente para isto.
        const std::uint64_t offsetNoDispositivo =
            lbaDoCluster(f.primeiroCluster) * bpb_.bytesPorSetor + (de - inicioDaFaixa);
        auto pedaco = volume_->lerFaixa(offsetNoDispositivo,
                                        static_cast<std::size_t>(ate - de));
        saida.insert(saida.end(), pedaco.begin(), pedaco.end());
    }
    return saida;
}

void VolumeFAT32::escrever(const EntradaDeDiretorio& entrada, std::uint64_t offset,
                           std::span<const std::byte> dados) {
    const auto faixas = faixasDe(entrada);
    const auto bytesPorCluster = static_cast<std::uint64_t>(bpb_.bytesPorCluster());
    std::uint64_t alocado = 0;
    for (const auto& f : faixas) alocado += f.quantidadeDeClusters * bytesPorCluster;

    // Escrita NO LUGAR: nao muda o tamanho e nao aloca cluster novo. Alocar
    // exigiria atualizar a FAT, as duas copias dela, o FSInfo e a entrada de
    // diretorio de forma consistente - uma transacao que, sem journal, deixa o
    // volume corrompido se faltar energia no meio. O limite e o ESPACO
    // ALOCADO, nao o tamanho do arquivo: escrever no slack e legitimo e e uma
    // das demonstracoes do trabalho.
    if (dados.empty()) return;
    if (offset + dados.size() > alocado) {
        throw EscritaNegada(
            "a escrita (offset " + dec(offset) + " + " + dec(dados.size()) +
            " bytes) passa do espaco alocado do arquivo (" + dec(alocado) +
            " bytes): seria preciso alocar cluster novo, o que esta fora do escopo");
    }

    std::uint64_t jaGravados = 0;
    for (const auto& f : faixas) {
        const std::uint64_t inicioDaFaixa = f.offsetNoArquivo;
        const std::uint64_t fimDaFaixa =
            inicioDaFaixa + f.quantidadeDeClusters * bytesPorCluster;
        const std::uint64_t de = std::max(offset, inicioDaFaixa);
        const std::uint64_t ate = std::min(offset + dados.size(), fimDaFaixa);
        if (de >= ate) continue;

        const std::uint64_t offsetNoDispositivo =
            lbaDoCluster(f.primeiroCluster) * bpb_.bytesPorSetor + (de - inicioDaFaixa);
        volume_->escreverFaixa(
            offsetNoDispositivo,
            dados.subspan(static_cast<std::size_t>(jaGravados),
                          static_cast<std::size_t>(ate - de)));
        jaGravados += ate - de;
    }
}

// ---------------------------------------------------------------------------
// Espaco livre: as tres representacoes dos slides sobre os mesmos dados
// ---------------------------------------------------------------------------

bool VolumeFAT32::clusterLivre(Cluster cluster) {
    if (!clusterValido(cluster)) return false;
    return entradaDaFat(cluster) == kFatEntradaLivre;
}

EspacoLivre VolumeFAT32::espacoLivre() {
    EspacoLivre e;
    e.totalDeClusters = bpb_.contagemDeClusters();
    // A FAT32 anota o espaco livre na propria FAT: entrada igual a zero
    // significa cluster livre, e `FSI_Nxt_Free` e a ponta por onde o driver
    // comeca a procurar. E a LISTA ENCADEADA do controle de espaco livre dos
    // slides - nao um bitmap, como no NTFS.
    e.nativa = EspacoLivre::Representacao::ListaEncadeada;
    e.onde = "FAT1 + FSInfo";
    // Os clusters 0 e 1 nao existem: suas entradas na FAT estao reservadas para
    // o descritor de midia e um marcador.
    e.clustersReservados = 2;

    const Cluster ultimo = bpb_.ultimoCluster();
    Cluster inicioDoSegmento = 0;
    std::uint64_t tamanhoDoSegmento = 0;
    for (Cluster c = kPrimeiroClusterDeDados; c <= ultimo; ++c) {
        std::uint32_t valor = 0;
        try {
            valor = entradaDaFat(c);
        } catch (const ErroDeEstrutura&) {
            anotar("a FAT termina antes do cluster " + dec(c) +
                   ": BPB_FATSz32 e pequeno demais para a area de dados");
            break;
        }
        if (valor == kFatEntradaLivre) {
            ++e.clustersLivres;
            if (tamanhoDoSegmento == 0) inicioDoSegmento = c;
            ++tamanhoDoSegmento;
            continue;
        }
        if (valor == kFatClusterDefeituoso) {
            ++e.clustersDefeituosos;
        } else {
            ++e.clustersOcupados;
        }
        if (tamanhoDoSegmento != 0) {
            // CONVERSAO para a TABELA DE SEGMENTOS (endereco + contador), a
            // terceira representacao dos slides, obtida da lista encadeada sem
            // ler um byte a mais. Muitos segmentos curtos significam que um
            // arquivo grande novo ja nascera fragmentado.
            e.segmentosLivres.push_back({inicioDoSegmento, tamanhoDoSegmento});
            tamanhoDoSegmento = 0;
        }
    }
    if (tamanhoDoSegmento != 0) {
        e.segmentosLivres.push_back({inicioDoSegmento, tamanhoDoSegmento});
    }

    // Comparacao com o CACHE do FSInfo. A especificacao admite que ele esteja
    // errado; divergencia e sintoma de desmontagem suja.
    if (fsinfo_.presente && fsinfo_.assinaturasValidas &&
        fsinfo_.clustersLivres != 0xFFFFFFFFu) {
        if (fsinfo_.clustersLivres != e.clustersLivres) {
            const std::string msg =
                "FSI_Free_Count diz " + dec(fsinfo_.clustersLivres) +
                " clusters livres, mas a varredura da FAT encontrou " +
                dec(e.clustersLivres) + ": o FSInfo e um cache e esta desatualizado";
            e.onde += " (DIVERGENCIA: " + msg + ")";
            anotar(msg);
        } else {
            e.onde += " (FSI_Free_Count confere)";
        }
    }
    return e;
}

// ---------------------------------------------------------------------------
// A pergunta inversa: de quem e este cluster?
// ---------------------------------------------------------------------------

bool VolumeFAT32::pertenceAoDiretorioRaiz(Cluster c) {
    for (Cluster r : cadeiaDe(bpb_.clusterDaRaiz).clusters) {
        if (r == c) return true;
    }
    return false;
}

DonoDoCluster VolumeFAT32::donoDoCluster(
    Cluster cluster,
    const std::function<bool(std::uint64_t, std::uint64_t)>& aoProgresso) {
    DonoDoCluster dono;
    if (!clusterValido(cluster)) {
        dono.reservado = true;
        dono.estrutura = "fora da area de dados (setor de boot, FSInfo ou FAT)";
        return dono;
    }

    // A FAT responde SE o cluster esta ocupado em O(1) - e e so isso que um
    // bitmap tambem responderia. Dizer POR QUEM obriga a varrer a tabela de
    // arquivos inteira, e e esse custo assimetrico que o slide deixa implicito.
    const std::uint32_t valor = entradaDaFat(cluster);
    if (valor == kFatEntradaLivre) {
        dono.livre = true;
        return dono;
    }
    if (valor == kFatClusterDefeituoso) {
        dono.reservado = true;
        dono.estrutura = "cluster defeituoso (0x0FFFFFF7)";
        return dono;
    }
    if (pertenceAoDiretorioRaiz(cluster)) {
        dono.reservado = true;
        dono.estrutura = "diretorio raiz";
        return dono;
    }

    const std::uint64_t totais = bpb_.contagemDeClusters();
    std::uint64_t inspecionados = 0;
    bool cancelado = false;
    percorrerTudo([&](const EntradaDeDiretorio& e) {
        const auto faixas = faixasDe(e);
        for (const auto& f : faixas) {
            inspecionados += f.quantidadeDeClusters;
            if (cluster >= f.primeiroCluster && cluster <= f.ultimoCluster()) {
                dono.arquivo = e;
                dono.offsetNoArquivo =
                    f.offsetNoArquivo + (cluster - f.primeiroCluster) *
                                            bpb_.bytesPorCluster();
                return false;   // achou: interrompe a varredura
            }
        }
        if (aoProgresso && !aoProgresso(std::min(inspecionados, totais), totais)) {
            cancelado = true;
            return false;       // a tarefa foi cancelada
        }
        return true;
    });

    if (!dono.arquivo && !cancelado) {
        // Cluster ocupado sem dono e inconsistencia real: ou e cadeia perdida
        // (lost chain, o que o chkdsk recolhe em FILE0000.CHK), ou o arquivo
        // dono tem a entrada de diretorio danificada.
        dono.estrutura = "cluster ocupado sem dono (cadeia perdida)";
    }
    return dono;
}

void VolumeFAT32::percorrerTudo(
    const std::function<bool(const EntradaDeDiretorio&)>& visitar) {
    // Travessia iterativa, com conjunto de diretorios ja visitados: um volume
    // corrompido pode ter o ".." de um subdiretorio apontando para um
    // descendente, fechando um CICLO no grafo de diretorios. Sem esta protecao,
    // a recursao nao terminaria.
    std::unordered_set<Cluster> visitados;
    std::vector<std::pair<Cluster, std::string>> pilha;
    pilha.emplace_back(bpb_.clusterDaRaiz, "\\");
    visitados.insert(bpb_.clusterDaRaiz);

    while (!pilha.empty()) {
        const auto [cluster, caminho] = pilha.back();
        pilha.pop_back();

        std::vector<EntradaDeDiretorio> entradas;
        try {
            entradas = lerDiretorio(cluster, caminho, false);
        } catch (const std::exception& erro) {
            anotar("diretorio " + caminho + " ilegivel: " + erro.what());
            continue;
        }
        for (const auto& e : entradas) {
            if (!visitar(e)) return;
            if (e.ehDiretorio && e.primeiroCluster >= kPrimeiroClusterDeDados &&
                visitados.insert(e.primeiroCluster).second) {
                pilha.emplace_back(e.primeiroCluster, e.caminho);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Metadados e protecao
// ---------------------------------------------------------------------------

std::vector<EntradaDeDiretorio> VolumeFAT32::metadados() {
    std::vector<EntradaDeDiretorio> lista;
    const auto bps = static_cast<std::size_t>(bpb_.bytesPorSetor);

    lista.push_back(metadado("setor de boot", 0, 1, bps,
                             "BPB: onde o volume se descreve"));
    for (std::uint32_t i = 0; i < bpb_.numeroDeFats; ++i) {
        lista.push_back(metadado(
            "FAT" + dec(i + 1), bpb_.primeiroSetorDaFat(i), bpb_.setoresDeFat(), bps,
            i == 0 ? "tabela de alocacao: " + dec(bpb_.contagemDeClusters() + 2) +
                         " entradas de 4 bytes (28 bits uteis)"
                   : "copia de seguranca da FAT1"));
    }
    if (fsinfo_.presente) {
        lista.push_back(metadado("FSInfo", fsinfo_.setor, 1, bps,
                                 "cache de clusters livres (FSI_Free_Count) e ponta "
                                 "da lista de livres (FSI_Nxt_Free)"));
    }
    if (bpb_.setorDeBootDeReserva != 0) {
        lista.push_back(metadado("setor de boot de reserva", bpb_.setorDeBootDeReserva,
                                 1, bps, "copia do BPB"));
    }

    // O diretorio raiz e o unico "metadado" que vive na area de dados, porque
    // na FAT32 ele e um arquivo comum. Aparece como diretorio, com cadeia.
    auto raiz = entradaDaRaiz();
    const auto cadeia = cadeiaDe(bpb_.clusterDaRaiz);
    raiz.tamanhoAlocadoEmBytes =
        cadeia.clusters.size() * static_cast<std::uint64_t>(bpb_.bytesPorCluster());
    if (!cadeia.clusters.empty()) {
        raiz.origemLba = lbaDoCluster(cadeia.clusters.front());
    }
    lista.push_back(raiz);
    return lista;
}

std::vector<FaixaProtegida> VolumeFAT32::faixasVitais() const {
    std::vector<FaixaProtegida> faixas;
    faixas.push_back({0, 1, "setor de boot (BPB)", true, false});
    if (bpb_.setorDoFsInfo != 0) {
        faixas.push_back({bpb_.setorDoFsInfo, 1, "FSInfo", true, false});
    }
    if (bpb_.setorDeBootDeReserva != 0) {
        faixas.push_back({bpb_.setorDeBootDeReserva, 2,
                          "copia do setor de boot e do FSInfo", true, false});
    }
    for (std::uint32_t i = 0; i < bpb_.numeroDeFats; ++i) {
        faixas.push_back({bpb_.primeiroSetorDaFat(i), bpb_.setoresDeFat(),
                          "FAT" + dec(i + 1) +
                              " (tabela de alocacao: destrui-la perde todos os arquivos)",
                          true, false});
    }
    return faixas;
}

}  // namespace disco
