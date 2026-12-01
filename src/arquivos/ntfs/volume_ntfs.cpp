// ---------------------------------------------------------------------------
// src/arquivos/ntfs/volume_ntfs.cpp  -  o volume NTFS
//
// Este arquivo amarra tudo: e o que transforma "um monte de setores" nas
// respostas da camada 3. A ordem em que ele faz as coisas na construcao e a
// propria ordem logica do NTFS, e vale como roteiro de leitura:
//
//   1. le o setor 0, a UNICA estrutura de posicao fixa do volume;
//   2. dele tira o LCN do $MFT - e com isso le o registro 0, que descreve o
//      proprio $MFT. Este e o problema do OVO E DA GALINHA do NTFS: a tabela
//      que diz onde estao os arquivos e ela mesma um arquivo, descrito dentro
//      dela. A saida e que o setor de boot guarda o endereco do PRIMEIRO
//      pedaco da MFT, o bastante para ler o registro 0 "a mao";
//   3. do registro 0 tira a lista de data runs do $MFT inteiro, e so entao
//      consegue ler qualquer registro - inclusive os que estao em um pedaco
//      posterior da MFT;
//   4. do registro 6 ($Bitmap) tira o mapa de blocos livres;
//   5. do registro 5 (a raiz) tira o indice $I30, por onde a navegacao comeca.
//
// Compare com o FAT32: la, o BPB da a posicao da FAT e da area de dados, e
// tudo e aritmetica. Aqui, quase nada e aritmetica - quase tudo e leitura de
// mais uma estrutura. E a diferenca entre alocacao encadeada com tabela fixa e
// alocacao INDEXADA com metadados que sao, eles proprios, arquivos.
// ---------------------------------------------------------------------------
#include "disco/arquivos/ntfs.hpp"

#include <algorithm>
#include <cstdio>
#include <set>
#include <unordered_set>
#include <utility>

namespace disco {
namespace {

std::string dec(std::uint64_t v) {
    char s[32];
    std::snprintf(s, sizeof s, "%llu", static_cast<unsigned long long>(v));
    return s;
}

constexpr std::uint32_t kTipoPadrao = static_cast<std::uint32_t>(
    ntfs::TipoDeAtributo::StandardInformation);
constexpr std::uint32_t kTipoListaDeAtributos =
    static_cast<std::uint32_t>(ntfs::TipoDeAtributo::AttributeList);
constexpr std::uint32_t kTipoNome =
    static_cast<std::uint32_t>(ntfs::TipoDeAtributo::FileName);
constexpr std::uint32_t kTipoNomeDeVolume =
    static_cast<std::uint32_t>(ntfs::TipoDeAtributo::VolumeName);
constexpr std::uint32_t kTipoInfoDeVolume =
    static_cast<std::uint32_t>(ntfs::TipoDeAtributo::VolumeInformation);
constexpr std::uint32_t kTipoDados = static_cast<std::uint32_t>(
    ntfs::TipoDeAtributo::Data);
constexpr std::uint32_t kTipoRaizDoIndice =
    static_cast<std::uint32_t>(ntfs::TipoDeAtributo::IndexRoot);
constexpr std::uint32_t kTipoAlocacaoDoIndice =
    static_cast<std::uint32_t>(ntfs::TipoDeAtributo::IndexAllocation);

/// Os nomes dos 16 primeiros registros, que o NTFS reserva para a propria
/// infraestrutura. Servem de rotulo quando o registro nao tem $FILE_NAME -
/// caso dos reservados 12 a 15, que existem mas nao tem nome algum.
const char* nomeDeMetadado(std::uint64_t numero) {
    switch (numero) {
        case 0:  return "$MFT";
        case 1:  return "$MFTMirr";
        case 2:  return "$LogFile";
        case 3:  return "$Volume";
        case 4:  return "$AttrDef";
        case 5:  return ".";
        case 6:  return "$Bitmap";
        case 7:  return "$Boot";
        case 8:  return "$BadClus";
        case 9:  return "$Secure";
        case 10: return "$UpCase";
        case 11: return "$Extend";
        default: break;
    }
    return "(registro reservado)";
}

const char* descricaoDeMetadado(std::uint64_t numero) {
    switch (numero) {
        case 0:  return "a propria tabela de arquivos: um registro por arquivo";
        case 1:  return "copia dos primeiros registros da MFT, para quando a MFT "
                        "estiver ilegivel";
        case 2:  return "o JOURNAL do NTFS: toda alteracao de metadado e anotada "
                        "aqui antes de ser aplicada";
        case 3:  return "nome e versao do volume";
        case 4:  return "definicao dos tipos de atributo";
        case 5:  return "o diretorio raiz, que no NTFS e um arquivo com indice "
                        "$I30 como qualquer outro diretorio";
        case 6:  return "o mapa de bits dos clusters: um bit por cluster do volume";
        case 7:  return "o setor de boot e o codigo de inicializacao, como ARQUIVO";
        case 8:  return "os clusters defeituosos, num fluxo alternativo esparso "
                        "chamado $Bad";
        case 9:  return "os descritores de seguranca (permissoes) de todo o volume";
        case 10: return "a tabela de conversao de caixa de todo o Unicode, usada "
                        "para comparar nomes sem diferenciar maiusculas";
        case 11: return "diretorio dos metadados opcionais ($Quota, $ObjId, $Reparse)";
        default: break;
    }
    return "reservado pelo formato";
}

/// Divide um caminho no estilo "\\Users\\henri" nos seus componentes.
std::vector<std::string> dividirCaminho(const std::string& caminho) {
    std::vector<std::string> partes;
    std::string atual;
    for (char c : caminho) {
        if (c == '\\' || c == '/') {
            if (!atual.empty()) partes.push_back(atual);
            atual.clear();
            continue;
        }
        atual += c;
    }
    if (!atual.empty()) partes.push_back(atual);
    return partes;
}

std::string juntarCaminho(const std::string& pai, const std::string& nome) {
    if (pai.empty() || pai == "\\") return "\\" + nome;
    return pai + "\\" + nome;
}

}  // namespace

// ---------------------------------------------------------------------------
// Construcao: o problema do ovo e da galinha
// ---------------------------------------------------------------------------

VolumeNTFS::VolumeNTFS(DispositivoPtr volume) : volume_(std::move(volume)) {
    if (!volume_) throw ErroDeEstrutura("VolumeNTFS: dispositivo nulo");

    // 1. O setor de boot. `lerFaixa` resolve o caso de o setor do DISPOSITIVO
    // ser maior que 512 bytes (disco de setor 4K com volume de setor logico
    // 512): pede-se bytes, nao setores.
    const auto setor = volume_->lerFaixa(0, 512, Prioridade::Interativa);
    boot_ = ntfs::lerSetorDeBoot({setor.data(), setor.size()});
    for (const auto& a : boot_.achados) anotar("setor de boot: " + a);

    bytesPorSetor_ = boot_.bytesPorSetor;
    setoresPorCluster_ = boot_.setoresPorCluster;
    bytesPorCluster_ = boot_.bytesPorCluster();
    bytesPorRegistro_ = boot_.bytesPorRegistroMft;
    bytesPorRegistroDeIndice_ = boot_.bytesPorRegistroDeIndice;
    totalDeClusters_ = setoresPorCluster_ != 0
                           ? boot_.totalDeSetores / setoresPorCluster_
                           : 0;

    if (bytesPorSetor_ != volume_->bytesPorSetor()) {
        anotar("o setor logico do volume (" + dec(bytesPorSetor_) +
               " bytes) difere do setor do dispositivo (" +
               dec(volume_->bytesPorSetor()) +
               " bytes): toda leitura passa por lerFaixa, que recorta em memoria");
    }

    // 2. O registro 0 lido "a mao", direto do LCN que o setor de boot informa.
    // Neste ponto `faixasDaMft_` esta vazia de proposito: e isso que faz
    // `offsetDoRegistro` usar o caminho de emergencia.
    const auto zero = registro(0);
    if (!zero.cabecalho.assinaturaValida) {
        throw ErroDeEstrutura(
            "o registro 0 da MFT (LCN " + dec(boot_.lcnDoMft) +
            ") nao comeca por 'FILE': o LCN do $MFT esta errado ou a MFT esta "
            "destruida");
    }

    // 3. A lista de runs do proprio $MFT. A partir daqui, qualquer registro.
    faixasDaMft_ = faixasDoFluxo(zero, kTipoDados);
    if (faixasDaMft_.empty()) {
        throw ErroDeEstrutura(
            "o registro 0 nao tem atributo $DATA nao residente: sem a lista de "
            "data runs do $MFT nao se le registro algum");
    }

    const auto* dadosDaMft = zero.atributo(kTipoDados);
    std::uint64_t bytesDaMft = 0;
    for (const auto& f : faixasDaMft_) {
        bytesDaMft += f.quantidadeDeClusters * bytesPorCluster_;
    }
    if (dadosDaMft != nullptr && dadosDaMft->tamanhoReal != 0) {
        // O tamanho REAL manda: a MFT costuma ter clusters alocados alem do
        // que esta em uso, e interpretar o excedente geraria registros falsos.
        bytesDaMft = std::min(bytesDaMft, dadosDaMft->tamanhoReal);
    }
    // A MFT nao pode ser maior que o proprio dispositivo. Um run esparso forjado
    // de terabytes faria `listar --apagados` visitar bilhoes de registros.
    const std::uint64_t bytesDoDispositivo =
        volume_->totalDeSetores() * static_cast<std::uint64_t>(volume_->bytesPorSetor());
    if (bytesDaMft > bytesDoDispositivo) {
        anotar("os data runs do $MFT descrevem " + dec(bytesDaMft) +
               " bytes, mais que o dispositivo inteiro (" + dec(bytesDoDispositivo) +
               "): a MFT foi limitada ao tamanho do dispositivo");
        bytesDaMft = bytesDoDispositivo;
    }
    totalDeRegistros_ = bytesPorRegistro_ != 0 ? bytesDaMft / bytesPorRegistro_ : 0;
    if (totalDeRegistros_ <= kRegistroDaRaiz) {
        anotar("a MFT tem apenas " + dec(totalDeRegistros_) +
               " registros: menos que os 16 que o formato reserva");
    }

    montarInfo();
}

void VolumeNTFS::anotar(std::string aviso) {
    // Dedupe e limite: `donoDoCluster` percorre a MFT inteira, e sem isto o
    // mesmo achado entraria uma vez por registro visitado.
    if (achados_.size() >= 400) return;
    if (std::find(achados_.begin(), achados_.end(), aviso) != achados_.end()) return;
    achados_.push_back(std::move(aviso));
}

SistemaDeArquivosPtr montarNtfs(DispositivoPtr volume) {
    return std::make_unique<VolumeNTFS>(std::move(volume));
}

// ---------------------------------------------------------------------------
// Traducao de endereco logico (LCN) para fisico (LBA)
// ---------------------------------------------------------------------------

Lba VolumeNTFS::lbaDoCluster(Cluster cluster) const {
    // A conta e a mesma relocacao da MMU - base + indice x tamanho -, mas com
    // uma diferenca que importa na hora de comparar os dois sistemas: no NTFS
    // NAO existe o "-2" do FAT32, porque o LCN comeca em 0 e o cluster 0 e um
    // cluster de verdade (e dele que o $Boot e feito). No FAT32, as entradas 0
    // e 1 da FAT guardam o descritor de midia e um marcador, e por isso a area
    // de dados comeca no cluster 2. Aqui nao ha area de dados separada: TODO o
    // volume e area de dados, metadados inclusive.
    if (totalDeClusters_ != 0 && cluster >= totalDeClusters_) {
        throw ErroDeEstrutura("LCN " + dec(cluster) + " fora do volume, que tem " +
                              dec(totalDeClusters_) + " clusters");
    }
    return cluster * setoresPorCluster_;
}

Cluster VolumeNTFS::clusterDoLba(Lba lba) const {
    if (setoresPorCluster_ == 0) return 0;
    return lba / setoresPorCluster_;
}

// ---------------------------------------------------------------------------
// Leitura de fluxos e de registros
// ---------------------------------------------------------------------------

std::vector<std::byte> VolumeNTFS::lerDoFluxo(const std::vector<FaixaDeClusters>& faixas,
                                              std::uint64_t offset,
                                              std::uint64_t tamanho, Prioridade p) {
    const auto bpc = static_cast<std::uint64_t>(bytesPorCluster_);
    std::uint64_t coberto = 0;
    for (const auto& f : faixas) {
        coberto = std::max(coberto, f.offsetNoArquivo + f.quantidadeDeClusters * bpc);
    }
    if (offset >= coberto) return {};
    const std::uint64_t restante = coberto - offset;
    const std::uint64_t pedido = tamanho == 0 ? restante : std::min(tamanho, restante);

    // O buffer comeca ZERADO, e isso nao e detalhe: e exatamente o conteudo
    // correto de um buraco de arquivo esparso, que nao tem cluster para ler.
    std::vector<std::byte> saida(static_cast<std::size_t>(pedido), std::byte{0});

    for (const auto& f : faixas) {
        const std::uint64_t inicio = f.offsetNoArquivo;
        const std::uint64_t fim = inicio + f.quantidadeDeClusters * bpc;
        const std::uint64_t de = std::max(offset, inicio);
        const std::uint64_t ate = std::min(offset + pedido, fim);
        if (de >= ate) continue;
        if (f.esparsa) continue;   // buraco: ja esta zerado

        const std::uint64_t offsetNoVolume = f.primeiroCluster * bpc + (de - inicio);
        auto pedaco =
            volume_->lerFaixa(offsetNoVolume, static_cast<std::size_t>(ate - de), p);
        std::copy(pedaco.begin(), pedaco.end(),
                  saida.begin() + static_cast<std::ptrdiff_t>(de - offset));
    }
    return saida;
}

std::uint64_t VolumeNTFS::offsetDoRegistro(std::uint64_t numero) const {
    const std::uint64_t offsetNoFluxo = numero * bytesPorRegistro_;
    if (faixasDaMft_.empty()) {
        // Caminho de emergencia, usado UMA vez na vida do objeto: antes de ler
        // o registro 0 nao se conhece a lista de runs do $MFT, e a unica
        // informacao disponivel e o LCN do primeiro pedaco dela.
        return boot_.lcnDoMft * bytesPorCluster_ + offsetNoFluxo;
    }
    const auto bpc = static_cast<std::uint64_t>(bytesPorCluster_);
    for (const auto& f : faixasDaMft_) {
        const std::uint64_t inicio = f.offsetNoArquivo;
        const std::uint64_t fim = inicio + f.quantidadeDeClusters * bpc;
        if (offsetNoFluxo >= inicio && offsetNoFluxo < fim) {
            return f.primeiroCluster * bpc + (offsetNoFluxo - inicio);
        }
    }
    throw ErroDeEstrutura("o registro " + dec(numero) +
                          " cai fora dos data runs do $MFT");
}

std::vector<std::byte> VolumeNTFS::registroCru(std::uint64_t numero) {
    if (faixasDaMft_.empty()) {
        return volume_->lerFaixa(offsetDoRegistro(numero), bytesPorRegistro_,
                                 Prioridade::Normal);
    }
    if (totalDeRegistros_ != 0 && numero >= totalDeRegistros_) {
        throw ErroDeEstrutura("registro " + dec(numero) + " fora da MFT, que tem " +
                              dec(totalDeRegistros_) + " registros");
    }
    return lerDoFluxo(faixasDaMft_, numero * bytesPorRegistro_, bytesPorRegistro_,
                      Prioridade::Normal);
}

void VolumeNTFS::gravarRegistro(std::uint64_t numero, std::span<const std::byte> bytes) {
    volume_->escreverFaixa(offsetDoRegistro(numero), bytes, Prioridade::Interativa);
}

ntfs::Registro VolumeNTFS::registro(std::uint64_t numero) {
    ntfs::Registro r;
    r.numero = numero;
    r.bytes = registroCru(numero);
    r.lba = offsetDoRegistro(numero) / bytesPorSetor_;

    if (r.bytes.size() < bytesPorRegistro_) {
        r.achados.push_back("registro " + dec(numero) + " lido incompleto (" +
                            dec(r.bytes.size()) + " de " + dec(bytesPorRegistro_) +
                            " bytes)");
        for (const auto& a : r.achados) anotar(a);
        return r;
    }

    // O FIXUP vem ANTES de qualquer outra coisa. Ler o cabecalho primeiro
    // funcionaria por acidente (o cabecalho fica longe do fim do setor), mas a
    // regra tem de ser absoluta: nenhum campo e confiavel antes disto.
    r.fixup = ntfs::aplicarFixup({r.bytes.data(), r.bytes.size()}, bytesPorSetor_);
    for (const auto& a : r.fixup.achados) {
        r.achados.push_back("registro " + dec(numero) + ": " + a);
    }

    r.cabecalho = ntfs::lerCabecalhoDeRegistro({r.bytes.data(), r.bytes.size()});
    if (!r.cabecalho.assinaturaValida) {
        // Registro nunca usado tem a assinatura "BAAD" (marcada pelo chkdsk) ou
        // esta simplesmente zerado. Nao e erro: e espaco vazio da tabela.
        r.achados.push_back("registro " + dec(numero) + " sem assinatura 'FILE' (tem '" +
                            r.cabecalho.assinatura + "')");
        for (const auto& a : r.achados) anotar(a);
        return r;
    }
    if (r.cabecalho.numeroDesteRegistro != 0 &&
        r.cabecalho.numeroDesteRegistro != numero) {
        r.achados.push_back("o registro lido como " + dec(numero) + " diz ser o " +
                            dec(r.cabecalho.numeroDesteRegistro) +
                            ": a MFT foi lida no lugar errado");
    }

    r.atributos = ntfs::lerAtributos({r.bytes.data(), r.bytes.size()}, r.cabecalho,
                                     bytesPorCluster_, r.achados);
    colherExtensoes(r);

    for (const auto& a : r.atributos) {
        if (a.naoResidente) continue;
        try {
            if (a.tipo == kTipoPadrao && !r.padrao.has_value()) {
                r.padrao = ntfs::lerInformacaoPadrao({a.conteudo.data(),
                                                      a.conteudo.size()});
            } else if (a.tipo == kTipoNome) {
                r.nomes.push_back(
                    ntfs::lerNomeDeArquivo({a.conteudo.data(), a.conteudo.size()}));
            }
        } catch (const ErroDeEstrutura& erro) {
            // Regra 4: estrutura invalida relata, nao impede a inspecao do
            // resto do registro.
            r.achados.push_back("registro " + dec(numero) + ": " + erro.what());
        }
    }

    for (const auto& a : r.achados) anotar(a);
    return r;
}

void VolumeNTFS::colherExtensoes(ntfs::Registro& reg) {
    const auto* lista = reg.atributo(kTipoListaDeAtributos);
    if (lista == nullptr) return;
    if (reg.cabecalho.ehExtensao()) return;   // extensao nao aponta extensao

    // O $ATTRIBUTE_LIST existe quando os atributos de um arquivo nao couberam
    // em um registro de 1 KiB - caso tipico de arquivo muito fragmentado, cuja
    // lista de data runs e enorme. Os atributos restantes vivem em REGISTROS
    // DE EXTENSAO, e sem junta-los a lista de runs fica truncada e o arquivo
    // seria lido pela metade.
    std::vector<std::byte> conteudo = lista->conteudo;
    if (lista->naoResidente) {
        // Uma lista real tem poucos KiB (o maximo pratico e 256 KiB). Zero em
        // lerDoFluxo significa "o fluxo inteiro", e um tamanho forjado com run
        // esparso gigante alocaria gigabytes: os dois casos sao recusados.
        constexpr std::uint64_t kMaximoDaLista = 256u * 1024;
        if (lista->tamanhoReal == 0 || lista->tamanhoReal > kMaximoDaLista) {
            reg.achados.push_back("registro " + dec(reg.numero) +
                                  ": $ATTRIBUTE_LIST nao residente com tamanho " +
                                  dec(lista->tamanhoReal) +
                                  " bytes, fora do plausivel - ignorado");
            return;
        }
        conteudo = lerDoFluxo(lista->faixas, 0, lista->tamanhoReal, Prioridade::Normal);
    }

    auto entradas = ntfs::lerListaDeAtributos({conteudo.data(), conteudo.size()},
                                              reg.achados);
    std::set<std::uint64_t> extras;
    for (const auto& e : entradas) {
        if (e.registro.numeroDoRegistro != reg.numero) {
            extras.insert(e.registro.numeroDoRegistro);
        }
    }
    if (extras.empty()) return;
    reg.achados.push_back(
        "registro " + dec(reg.numero) + " tem $ATTRIBUTE_LIST apontando " +
        dec(extras.size()) +
        " registro(s) de extensao: os atributos nao couberam em um registro so");

    for (std::uint64_t numero : extras) {
        if (extras.size() > 64) break;      // guarda contra lista corrompida
        try {
            auto bytes = registroCru(numero);
            if (bytes.size() < bytesPorRegistro_) continue;
            const auto fixup =
                ntfs::aplicarFixup({bytes.data(), bytes.size()}, bytesPorSetor_);
            for (const auto& a : fixup.achados) {
                reg.achados.push_back("extensao " + dec(numero) + ": " + a);
            }
            const auto cab = ntfs::lerCabecalhoDeRegistro({bytes.data(), bytes.size()});
            if (!cab.assinaturaValida) continue;
            if (ntfs::ReferenciaDeArquivo::de(cab.referenciaDoRegistroBase)
                    .numeroDoRegistro != reg.numero) {
                reg.achados.push_back(
                    "o registro " + dec(numero) +
                    " foi apontado como extensao, mas o seu registro base e outro");
                continue;
            }
            auto atributos = ntfs::lerAtributos({bytes.data(), bytes.size()}, cab,
                                                bytesPorCluster_, reg.achados);
            for (auto& a : atributos) {
                a.registroDeOrigem = numero;
                reg.atributos.push_back(std::move(a));
            }
        } catch (const std::exception& erro) {
            reg.achados.push_back("registro de extensao " + dec(numero) +
                                  " ilegivel: " + erro.what());
        }
    }
}

std::vector<FaixaDeClusters> VolumeNTFS::faixasDoFluxo(const ntfs::Registro& reg,
                                                       std::uint32_t tipo,
                                                       const std::string& nome) {
    std::vector<FaixaDeClusters> faixas;
    // Um fluxo pode estar partido em VARIOS atributos do mesmo tipo e nome,
    // cada um cobrindo uma faixa de VCN - e por isso que a ordenacao por VCN
    // inicial, feita por `todosOsAtributos`, e indispensavel.
    for (const auto* a : reg.todosOsAtributos(tipo, nome)) {
        if (!a->naoResidente) continue;
        faixas.insert(faixas.end(), a->faixas.begin(), a->faixas.end());
    }
    return faixas;
}

// ---------------------------------------------------------------------------
// Entradas de diretorio
// ---------------------------------------------------------------------------

std::optional<EntradaDeDiretorio> VolumeNTFS::entradaDoRegistro(std::uint64_t numero,
                                                                bool incluirLivres) {
    ntfs::Registro reg;
    try {
        reg = registro(numero);
    } catch (const std::exception& erro) {
        anotar("registro " + dec(numero) + " ilegivel: " + erro.what());
        return std::nullopt;
    }
    if (!reg.cabecalho.assinaturaValida) return std::nullopt;
    if (!reg.cabecalho.emUso && !incluirLivres) return std::nullopt;

    EntradaDeDiretorio e;
    e.idInterno = numero;
    e.ehDiretorio = reg.cabecalho.ehDiretorio;
    e.apagada = !reg.cabecalho.emUso;
    e.tamanhoDaEntrada = bytesPorRegistro_;
    e.origemLba = reg.lba;

    const auto* longo = reg.nomeLongo();
    const auto* curto = reg.nomeDos();
    if (longo != nullptr) {
        e.nome = longo->nome;
        e.idDoPai = longo->pai.numeroDoRegistro;
    } else if (numero < 16) {
        e.nome = nomeDeMetadado(numero);
        e.idDoPai = kRegistroDaRaiz;
    }
    if (curto != nullptr) e.nomeCurto = curto->nome;

    // O deslocamento de origem aponta o $FILE_NAME, que e o atributo que
    // CORRESPONDE a entrada de diretorio do FAT32. E isso que permite ao editor
    // hexadecimal pular para os bytes exatos que nomeiam o arquivo.
    const auto* atributoDoNome = reg.atributo(kTipoNome);
    if (atributoDoNome != nullptr && bytesPorSetor_ != 0) {
        const std::size_t off = atributoDoNome->offsetNoRegistro;
        e.origemLba = reg.lba + off / bytesPorSetor_;
        e.origemOffset = static_cast<std::uint32_t>(off % bytesPorSetor_);
    }

    if (reg.padrao.has_value()) {
        e.atributos = ntfs::atributosDeFlagsDos(reg.padrao->flagsDos);
        e.criacao = dataHoraWindows(reg.padrao->criacao);
        e.ultimaModificacao = dataHoraWindows(reg.padrao->modificacao);
        e.ultimoAcesso = dataHoraWindows(reg.padrao->ultimoAcesso);
        e.modificacaoDoRegistro = dataHoraWindows(reg.padrao->modificacaoDoRegistro);
    } else {
        e.criacao = "-";
        e.ultimaModificacao = "-";
        e.ultimoAcesso = "-";
        e.modificacaoDoRegistro = "-";
    }
    e.atributos.diretorio = e.ehDiretorio;

    const auto bpc = static_cast<std::uint64_t>(bytesPorCluster_);
    if (e.ehDiretorio) {
        // Um diretorio nao tem $DATA: o "conteudo" dele e o indice. Quando o
        // indice cabe no proprio registro MFT, o diretorio nao ocupa cluster
        // algum - exatamente como um arquivo pequeno residente.
        const auto faixas = faixasDoFluxo(reg, kTipoAlocacaoDoIndice, "$I30");
        for (const auto& f : faixas) {
            if (!f.esparsa) e.tamanhoAlocadoEmBytes += f.quantidadeDeClusters * bpc;
        }
        e.tamanhoEmBytes = e.tamanhoAlocadoEmBytes;
        if (!faixas.empty()) e.primeiroCluster = faixas.front().primeiroCluster;
        e.residente = faixas.empty();
    } else {
        const auto* dados = reg.atributo(kTipoDados);
        if (dados == nullptr) {
            e.residente = true;         // sem $DATA: arquivo de tamanho zero
        } else if (!dados->naoResidente) {
            // RESIDENTE: o conteudo esta dentro do registro MFT. O arquivo nao
            // ocupa cluster, e portanto nao tem slack space - a fragmentacao
            // interna que o FAT32 impoe a todo arquivo pequeno aqui nao existe.
            e.residente = true;
            e.tamanhoEmBytes = dados->tamanhoDoConteudo;
            e.tamanhoAlocadoEmBytes = 0;
            e.atributos.comprimido = e.atributos.comprimido || dados->comprimido();
        } else {
            e.tamanhoEmBytes = dados->tamanhoReal;
            e.tamanhoAlocadoEmBytes = dados->tamanhoAlocado;
            if (dados->esparso() || dados->comprimido() ||
                e.tamanhoAlocadoEmBytes == 0) {
                // Num atributo ESPARSO ou COMPRIMIDO, o campo "tamanho
                // alocado" do cabecalho cobre a faixa de VCN inteira, buracos
                // inclusive - e o NTFS guarda o espaco realmente gasto num
                // campo separado (o tamanho comprimido, em 0x40). Quem pergunta
                // "quanto disco este arquivo ocupa" quer o segundo numero, que
                // e exatamente a soma dos runs NAO esparsos: e nisso que a
                // economia do arquivo esparso aparece.
                e.tamanhoAlocadoEmBytes = 0;
                for (const auto& f : dados->faixas) {
                    if (!f.esparsa) e.tamanhoAlocadoEmBytes += f.quantidadeDeClusters * bpc;
                }
            }
            for (const auto& f : dados->faixas) {
                if (!f.esparsa) {
                    e.primeiroCluster = f.primeiroCluster;
                    break;
                }
            }
            e.atributos.comprimido = e.atributos.comprimido || dados->comprimido();
            e.atributos.esparso = e.atributos.esparso || dados->esparso();
            e.atributos.criptografado =
                e.atributos.criptografado || dados->criptografado();
        }
    }
    return e;
}

std::vector<EntradaDeDiretorio> VolumeNTFS::listar(const std::string& caminho,
                                                   bool incluirApagados) {
    const auto dir = localizar(caminho);
    if (!dir.has_value()) return {};
    if (!dir->ehDiretorio) {
        anotar("'" + caminho + "' nao e um diretorio");
        return {};
    }

    std::vector<EntradaDeDiretorio> saida;
    ntfs::Registro reg;
    try {
        reg = registro(dir->idInterno);
    } catch (const std::exception& erro) {
        anotar("diretorio '" + caminho + "' ilegivel: " + erro.what());
        return {};
    }

    // Colhe primeiro e interpreta depois: `entradaDoRegistro` le a MFT, e
    // chama-la de dentro da travessia da arvore misturaria duas leituras.
    std::vector<ntfs::EntradaDeIndice> doIndice;
    percorrerIndice(reg, [&](const ntfs::EntradaDeIndice& e) {
        doIndice.push_back(e);
        return true;
    });

    std::set<std::uint64_t> vistos;
    for (const auto& ie : doIndice) {
        // Um arquivo com nome longo tem DUAS entradas no indice: uma com o
        // $FILE_NAME Win32 e uma com o DOS. Mostrar as duas duplicaria o
        // arquivo na tela, por isso a do espaco DOS e descartada - o nome 8.3
        // ja vem em `nomeCurto`, lido do proprio registro.
        if (ie.nome.espaco == ntfs::EspacoDeNomes::Dos) continue;
        if (!vistos.insert(ie.arquivo.numeroDoRegistro).second) continue;

        auto entrada = entradaDoRegistro(ie.arquivo.numeroDoRegistro);
        if (!entrada.has_value()) continue;
        if (entrada->nome.empty()) entrada->nome = ie.nome.nome;
        entrada->idDoPai = dir->idInterno;
        entrada->caminho = juntarCaminho(dir->caminho, entrada->nome);
        saida.push_back(std::move(*entrada));
    }

    if (incluirApagados) {
        // O indice so tem arquivos VIVOS: quando um arquivo e apagado, a
        // entrada sai do indice e o registro MFT apenas perde o bit "em uso" -
        // os atributos continuam todos la. Varrer a MFT inteira em busca de
        // registros livres cujo $FILE_NAME aponte este diretorio e o que
        // mostra o lixo que o sistema de arquivos ainda guarda.
        for (std::uint64_t n = 16; n < totalDeRegistros_; ++n) {
            auto entrada = entradaDoRegistro(n, true);
            if (!entrada.has_value() || !entrada->apagada) continue;
            if (entrada->idDoPai != dir->idInterno) continue;
            if (vistos.count(n) != 0) continue;
            entrada->caminho = juntarCaminho(dir->caminho, entrada->nome);
            saida.push_back(std::move(*entrada));
        }
    }
    return saida;
}

std::optional<EntradaDeDiretorio> VolumeNTFS::localizar(const std::string& caminho) {
    auto raiz = entradaDoRegistro(kRegistroDaRaiz);
    if (!raiz.has_value()) {
        anotar("o registro 5 (diretorio raiz) nao pode ser lido");
        return std::nullopt;
    }
    // O $FILE_NAME da raiz e literalmente "."; na navegacao ela e "\".
    raiz->nome = "\\";
    raiz->caminho = "\\";
    raiz->ehDiretorio = true;
    raiz->idDoPai = kRegistroDaRaiz;

    const auto partes = dividirCaminho(caminho);
    std::optional<EntradaDeDiretorio> atual = std::move(raiz);
    for (const auto& parte : partes) {
        if (!atual.has_value() || !atual->ehDiretorio) return std::nullopt;
        // A resolucao e PASSO A PASSO, lendo o disco em cada nivel: e a
        // traducao nome -> posicao que define diretorio como tabela de
        // simbolos. Nenhum atalho: o caminho inteiro nunca existe em disco.
        atual = localizarEm(atual->idInterno, parte,
                            juntarCaminho(atual->caminho, parte));
    }
    return atual;
}

std::vector<FaixaDeClusters> VolumeNTFS::faixasDe(const EntradaDeDiretorio& entrada) {
    ntfs::Registro reg;
    try {
        reg = registro(entrada.idInterno);
    } catch (const std::exception& erro) {
        anotar("registro " + dec(entrada.idInterno) + " ilegivel: " + erro.what());
        return {};
    }
    if (entrada.ehDiretorio) {
        return faixasDoFluxo(reg, kTipoAlocacaoDoIndice, "$I30");
    }
    return faixasDoFluxo(reg, kTipoDados);
}

// ---------------------------------------------------------------------------
// Conteudo
// ---------------------------------------------------------------------------

std::vector<std::byte> VolumeNTFS::ler(const EntradaDeDiretorio& entrada,
                                       std::uint64_t offset, std::uint64_t tamanho) {
    const auto reg = registro(entrada.idInterno);

    const std::uint32_t tipo = entrada.ehDiretorio ? kTipoAlocacaoDoIndice : kTipoDados;
    const std::string nome = entrada.ehDiretorio ? "$I30" : std::string{};
    const auto* atributo = reg.atributo(tipo, nome);

    if (atributo == nullptr) {
        if (entrada.ehDiretorio) {
            // Diretorio pequeno: a arvore inteira esta no $INDEX_ROOT, dentro
            // do registro. Nao ha fluxo em cluster para ler.
            const auto* raiz = reg.atributo(kTipoRaizDoIndice, "$I30");
            if (raiz != nullptr) return raiz->conteudo;
        }
        return {};
    }

    if (atributo->comprimido()) {
        // Nunca devolver bytes silenciosamente errados: sem LZNT1, os clusters
        // crus de um fluxo comprimido NAO sao o conteudo do arquivo.
        throw ErroDeEstrutura(
            "'" + entrada.nome +
            "' tem o atributo marcado como COMPRIMIDO (LZNT1, unidade de " +
            dec(atributo->unidadeDeCompressao == 0
                    ? 0
                    : (std::uint64_t{1} << atributo->unidadeDeCompressao)) +
            " clusters). A descompressao nao esta implementada; devolver os "
            "clusters crus daria bytes errados, por isso a leitura e recusada");
    }
    if (atributo->criptografado()) {
        throw ErroDeEstrutura("'" + entrada.nome +
                              "' esta CRIPTOGRAFADO (EFS): os clusters em disco "
                              "estao cifrados e a chave nao esta no volume");
    }

    if (!atributo->naoResidente) {
        const auto& conteudo = atributo->conteudo;
        if (offset >= conteudo.size()) return {};
        const std::uint64_t restante = conteudo.size() - offset;
        const std::uint64_t pedido = tamanho == 0 ? restante : std::min(tamanho, restante);
        const auto de = static_cast<std::ptrdiff_t>(offset);
        return {conteudo.begin() + de,
                conteudo.begin() + de + static_cast<std::ptrdiff_t>(pedido)};
    }

    const auto faixas = faixasDoFluxo(reg, tipo, nome);
    const std::uint64_t limite = atributo->tamanhoReal != 0
                                     ? atributo->tamanhoReal
                                     : entrada.tamanhoAlocadoEmBytes;
    if (offset >= limite) return {};
    const std::uint64_t restante = limite - offset;
    const std::uint64_t pedido = tamanho == 0 ? restante : std::min(tamanho, restante);

    auto saida = lerDoFluxo(faixas, offset, pedido, Prioridade::Interativa);
    saida.resize(static_cast<std::size_t>(pedido), std::byte{0});

    // Alem do "tamanho inicializado", o NTFS garante ZEROS mesmo que o cluster
    // em disco contenha restos de outro arquivo. E o que impede um arquivo
    // recem-estendido de vazar dados de quem ocupou aquele cluster antes.
    if (atributo->tamanhoInicializado < limite &&
        offset + pedido > atributo->tamanhoInicializado) {
        const std::uint64_t de = std::max(offset, atributo->tamanhoInicializado);
        for (std::uint64_t i = de; i < offset + pedido; ++i) {
            saida[static_cast<std::size_t>(i - offset)] = std::byte{0};
        }
    }
    return saida;
}

void VolumeNTFS::escrever(const EntradaDeDiretorio& entrada, std::uint64_t offset,
                          std::span<const std::byte> dados) {
    if (dados.empty()) return;
    auto reg = registro(entrada.idInterno);
    const auto* atributo = reg.atributo(kTipoDados);
    if (atributo == nullptr) {
        throw EscritaNegada("'" + entrada.nome + "' nao tem atributo $DATA");
    }
    if (atributo->comprimido() || atributo->criptografado()) {
        throw EscritaNegada("'" + entrada.nome +
                            "' esta comprimido ou criptografado: gravar os bytes "
                            "crus destruiria o fluxo");
    }

    if (!atributo->naoResidente) {
        // O conteudo RESIDENTE vive dentro do registro MFT. Gravar exige
        // reaplicar o fixup: o registro em memoria esta com os bytes
        // verdadeiros no fim de cada setor, e o NTFS espera encontrar ali o
        // numero de sequencia. Gravar sem isso deixaria o registro invalido
        // para o proprio sistema operacional.
        // Sem somar offset + tamanho (a soma pode dar a volta em 64 bits e,
        // aqui, calcular um destino errado DENTRO do registro MFT).
        if (offset > atributo->tamanhoDoConteudo ||
            dados.size() > atributo->tamanhoDoConteudo - offset) {
            throw EscritaNegada(
                "a escrita (offset " + dec(offset) + " + " + dec(dados.size()) +
                " bytes) passa do conteudo residente de '" + entrada.nome + "' (" +
                dec(atributo->tamanhoDoConteudo) +
                " bytes): crescer exigiria converter o atributo para nao "
                "residente e alocar cluster, o que esta fora do escopo");
        }
        const auto offsetDoConteudo = leLe<std::uint16_t>(
            {reg.bytes.data(), reg.bytes.size()}, atributo->offsetNoRegistro + 0x14);
        const std::size_t destino =
            atributo->offsetNoRegistro + offsetDoConteudo + static_cast<std::size_t>(offset);
        if (destino + dados.size() > reg.bytes.size()) {
            throw EscritaNegada("a escrita cairia fora do registro MFT");
        }
        std::copy(dados.begin(), dados.end(),
                  reg.bytes.begin() + static_cast<std::ptrdiff_t>(destino));

        // O numero de sequencia MUDA a cada gravacao: e isso que permite
        // detectar, na proxima leitura, que um setor ficou de uma gravacao
        // anterior. Zero e 0xFFFF sao reservados.
        std::uint16_t sequencia =
            static_cast<std::uint16_t>(reg.fixup.numeroDeSequencia + 1);
        if (sequencia == 0 || sequencia == 0xFFFF) sequencia = 1;
        ntfs::reaplicarFixup({reg.bytes.data(), reg.bytes.size()}, bytesPorSetor_,
                             sequencia);
        gravarRegistro(entrada.idInterno, {reg.bytes.data(), reg.bytes.size()});
        return;
    }

    const auto faixas = faixasDoFluxo(reg, kTipoDados);
    const auto bpc = static_cast<std::uint64_t>(bytesPorCluster_);
    std::uint64_t coberto = 0;
    for (const auto& f : faixas) {
        coberto = std::max(coberto, f.offsetNoArquivo + f.quantidadeDeClusters * bpc);
    }
    // O limite e o ESPACO ALOCADO, nao o tamanho do arquivo: gravar no slack
    // space do ultimo cluster e legitimo, e e uma das demonstracoes do
    // trabalho. Passar disso exigiria alocar cluster novo e atualizar $Bitmap,
    // $MFT e $LogFile de forma consistente - uma transacao fora do escopo.
    if (offset > coberto || dados.size() > coberto - offset) {
        throw EscritaNegada(
            "a escrita (offset " + dec(offset) + " + " + dec(dados.size()) +
            " bytes) passa do espaco alocado de '" + entrada.nome + "' (" +
            dec(coberto) + " bytes): seria preciso alocar cluster novo");
    }

    std::uint64_t jaGravados = 0;
    for (const auto& f : faixas) {
        const std::uint64_t inicio = f.offsetNoArquivo;
        const std::uint64_t fim = inicio + f.quantidadeDeClusters * bpc;
        const std::uint64_t de = std::max(offset, inicio);
        const std::uint64_t ate = std::min(offset + dados.size(), fim);
        if (de >= ate) continue;
        if (f.esparsa) {
            throw EscritaNegada(
                "a escrita cai num BURACO de arquivo esparso (VCN " +
                dec(inicio / bpc) +
                "): o buraco nao tem cluster em disco, e materializa-lo "
                "significaria alocar");
        }
        const std::uint64_t offsetNoVolume = f.primeiroCluster * bpc + (de - inicio);
        volume_->escreverFaixa(
            offsetNoVolume,
            dados.subspan(static_cast<std::size_t>(jaGravados),
                          static_cast<std::size_t>(ate - de)),
            Prioridade::Interativa);
        jaGravados += ate - de;
    }
}

// ---------------------------------------------------------------------------
// Espaco livre: o $Bitmap
// ---------------------------------------------------------------------------

void VolumeNTFS::carregarBitmap() {
    if (bitmapCarregado_) return;
    bitmapCarregado_ = true;      // mesmo em caso de falha: nao tenta de novo
    try {
        const auto reg = registro(6);
        const auto* dados = reg.atributo(kTipoDados);
        if (dados == nullptr) {
            anotar("$Bitmap (registro 6) sem atributo $DATA");
            return;
        }
        if (!dados->naoResidente) {
            bitmap_ = dados->conteudo;
            return;
        }
        const auto faixas = faixasDoFluxo(reg, kTipoDados);
        // Um bit por cluster que o DISPOSITIVO comporta, arredondado a 8 bytes
        // como o NTFS grava. Alem disso nao ha cluster a descrever, e ler o
        // tamanho declarado num $Bitmap forjado (run esparso gigante) alocaria
        // gigabytes de zeros.
        const std::uint64_t clustersNoDispositivo =
            bytesPorCluster_ == 0
                ? 0
                : volume_->totalDeSetores() *
                      static_cast<std::uint64_t>(volume_->bytesPorSetor()) /
                      bytesPorCluster_;
        const std::uint64_t teto =
            ((std::min(totalDeClusters_, clustersNoDispositivo) + 63) / 64) * 8;
        if (dados->tamanhoReal > teto) {
            anotar("$Bitmap declara " + dec(dados->tamanhoReal) + " bytes, mas " +
                   dec(teto) + " bastam para os clusters do volume: o excedente "
                   "nao e lido");
        }
        // Tamanho zero em lerDoFluxo significa "ate o fim": aqui e mapa vazio.
        const std::uint64_t aLer = std::min(dados->tamanhoReal, teto);
        if (aLer != 0) bitmap_ = lerDoFluxo(faixas, 0, aLer, Prioridade::Normal);
        const std::uint64_t bitsNecessarios = totalDeClusters_;
        if (bitmap_.size() * 8 < bitsNecessarios) {
            anotar("$Bitmap tem " + dec(bitmap_.size() * 8) + " bits para " +
                   dec(bitsNecessarios) + " clusters: mapa curto demais");
        }
    } catch (const std::exception& erro) {
        anotar(std::string("$Bitmap ilegivel: ") + erro.what());
    }
}

bool VolumeNTFS::clusterLivre(Cluster cluster) {
    carregarBitmap();
    // Um BIT por cluster, na ordem do LCN: bit 0 do byte 0 e o cluster 0. E o
    // mapa de bits do controle de espaco livre dos slides, em sua forma mais
    // direta - e a razao de o NTFS responder "esta livre?" em tempo constante,
    // sem percorrer cadeia alguma como o FAT32.
    const std::uint64_t byte = cluster / 8;
    if (byte >= bitmap_.size()) return false;
    const auto mascara = static_cast<std::uint8_t>(1u << (cluster % 8));
    return (std::to_integer<std::uint8_t>(bitmap_[static_cast<std::size_t>(byte)]) &
            mascara) == 0;
}

EspacoLivre VolumeNTFS::espacoLivre() {
    carregarBitmap();
    EspacoLivre e;
    e.totalDeClusters = totalDeClusters_;
    e.nativa = EspacoLivre::Representacao::Bitmap;
    e.onde = "$Bitmap (registro MFT 6)";

    Cluster inicio = 0;
    std::uint64_t corrente = 0;
    for (Cluster c = 0; c < totalDeClusters_; ++c) {
        const std::uint64_t byte = c / 8;
        if (byte >= bitmap_.size()) {
            // Clusters que o mapa nao cobre nao podem ser alocados pelo driver;
            // contam como reservados, nao como livres.
            e.clustersReservados += totalDeClusters_ - c;
            break;
        }
        const auto mascara = static_cast<std::uint8_t>(1u << (c % 8));
        const bool livre =
            (std::to_integer<std::uint8_t>(bitmap_[static_cast<std::size_t>(byte)]) &
             mascara) == 0;
        if (livre) {
            ++e.clustersLivres;
            if (corrente == 0) inicio = c;
            ++corrente;
            continue;
        }
        ++e.clustersOcupados;
        if (corrente != 0) {
            e.segmentosLivres.push_back({inicio, corrente});
            corrente = 0;
        }
    }
    if (corrente != 0) e.segmentosLivres.push_back({inicio, corrente});

    // A MESMA informacao nas duas outras representacoes dos slides: o bitmap e
    // o que esta em disco; a tabela de segmentos acima e derivada dele, e e ela
    // que diz se um arquivo grande novo nascera fragmentado - o espaco livre
    // total pode ser enorme e ainda assim nao haver um segmento contiguo que
    // caiba o arquivo. Essa e a FRAGMENTACAO EXTERNA do espaco livre.
    return e;
}

// ---------------------------------------------------------------------------
// A pergunta inversa: de quem e este cluster
// ---------------------------------------------------------------------------

DonoDoCluster VolumeNTFS::donoDoCluster(
    Cluster cluster,
    const std::function<bool(std::uint64_t, std::uint64_t)>& aoProgresso) {
    DonoDoCluster dono;
    if (totalDeClusters_ != 0 && cluster >= totalDeClusters_) {
        dono.reservado = true;
        dono.estrutura = "LCN fora do volume";
        return dono;
    }

    // Primeiro os metadados, porque eles respondem com NOME e em tempo curto:
    // sao 16 registros. Mostrar que o cluster 0 pertence ao arquivo $Boot, e
    // nao a uma "area reservada", e a melhor demonstracao de que no NTFS tudo
    // e arquivo.
    const auto bpc = static_cast<std::uint64_t>(bytesPorCluster_);
    for (std::uint64_t n = 0; n < std::min<std::uint64_t>(16, totalDeRegistros_); ++n) {
        ntfs::Registro reg;
        try {
            reg = registro(n);
        } catch (const std::exception&) {
            continue;
        }
        if (!reg.cabecalho.assinaturaValida) continue;
        for (const auto& a : reg.atributos) {
            if (!a.naoResidente) continue;
            for (const auto& f : a.faixas) {
                if (f.esparsa) continue;
                if (cluster < f.primeiroCluster || cluster > f.ultimoCluster()) continue;
                dono.reservado = true;
                dono.estrutura = std::string(nomeDeMetadado(n)) +
                                 (a.nome.empty() ? "" : ":" + a.nome) + " (" +
                                 ntfs::nomeDoAtributo(a.tipo) + ", registro " + dec(n) +
                                 "): " + descricaoDeMetadado(n);
                dono.offsetNoArquivo =
                    f.offsetNoArquivo + (cluster - f.primeiroCluster) * bpc;
                return dono;
            }
        }
    }

    carregarBitmap();
    if (clusterLivre(cluster)) {
        dono.livre = true;
        return dono;
    }

    // Ocupado e nao e metadado: so a varredura da tabela de arquivos diz de
    // quem e. O $Bitmap responde SE esta ocupado em O(1), mas POR QUEM exige
    // percorrer tudo - a mesma assimetria do FAT32, e o motivo de esta busca
    // ser uma tarefa concorrente com progresso e cancelamento.
    const std::uint64_t totais = totalDeRegistros_;
    bool cancelado = false;
    std::uint64_t inspecionados = 0;
    percorrerTudo([&](const EntradaDeDiretorio& e) {
        ++inspecionados;
        for (const auto& f : faixasDe(e)) {
            if (f.esparsa) continue;
            if (cluster >= f.primeiroCluster && cluster <= f.ultimoCluster()) {
                dono.arquivo = e;
                dono.offsetNoArquivo =
                    f.offsetNoArquivo + (cluster - f.primeiroCluster) * bpc;
                return false;
            }
        }
        if (aoProgresso && !aoProgresso(std::min(inspecionados, totais), totais)) {
            cancelado = true;
            return false;
        }
        return true;
    });

    if (!dono.arquivo.has_value() && !cancelado) {
        dono.estrutura =
            "cluster marcado como ocupado no $Bitmap, sem dono encontrado na "
            "travessia dos diretorios (arquivo orfao, fluxo alternativo ou "
            "registro fora do indice)";
    }
    return dono;
}

void VolumeNTFS::percorrerTudo(
    const std::function<bool(const EntradaDeDiretorio&)>& visitar) {
    // Travessia iterativa com conjunto de visitados: um indice corrompido pode
    // ter um subdiretorio apontando um ancestral, fechando CICLO no grafo de
    // diretorios. A recursao nao terminaria.
    std::unordered_set<std::uint64_t> visitados;
    std::vector<std::pair<std::uint64_t, std::string>> pilha;
    pilha.emplace_back(kRegistroDaRaiz, "\\");
    visitados.insert(kRegistroDaRaiz);

    while (!pilha.empty()) {
        const auto [numero, caminho] = pilha.back();
        pilha.pop_back();

        ntfs::Registro reg;
        try {
            reg = registro(numero);
        } catch (const std::exception& erro) {
            anotar("diretorio no registro " + dec(numero) + " ilegivel: " +
                   erro.what());
            continue;
        }

        std::vector<ntfs::EntradaDeIndice> doIndice;
        percorrerIndice(reg, [&](const ntfs::EntradaDeIndice& e) {
            doIndice.push_back(e);
            return true;
        });

        std::set<std::uint64_t> vistosAqui;
        for (const auto& ie : doIndice) {
            if (ie.nome.espaco == ntfs::EspacoDeNomes::Dos) continue;
            if (!vistosAqui.insert(ie.arquivo.numeroDoRegistro).second) continue;
            auto entrada = entradaDoRegistro(ie.arquivo.numeroDoRegistro);
            if (!entrada.has_value()) continue;
            if (entrada->nome.empty()) entrada->nome = ie.nome.nome;
            entrada->idDoPai = numero;
            entrada->caminho = juntarCaminho(caminho, entrada->nome);
            const bool ehDir = entrada->ehDiretorio;
            const std::uint64_t id = entrada->idInterno;
            const std::string caminhoFilho = entrada->caminho;
            if (!visitar(*entrada)) return;
            if (ehDir && visitados.insert(id).second) {
                pilha.emplace_back(id, caminhoFilho);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Metadados e protecao
// ---------------------------------------------------------------------------

std::vector<EntradaDeDiretorio> VolumeNTFS::metadados() {
    std::vector<EntradaDeDiretorio> lista;
    // Os 16 primeiros registros da MFT. Lista-los lado a lado com os arquivos
    // comuns e o momento em que "tudo e arquivo" deixa de ser slogan: o setor
    // de boot e o conteudo do $Boot, o mapa de livres e o conteudo do $Bitmap,
    // o journal e o conteudo do $LogFile - todos com $STANDARD_INFORMATION,
    // $FILE_NAME e data runs como qualquer arquivo do usuario.
    const std::uint64_t quantos = std::min<std::uint64_t>(16, totalDeRegistros_);
    for (std::uint64_t n = 0; n < quantos; ++n) {
        auto entrada = entradaDoRegistro(n, true);
        if (!entrada.has_value()) {
            // Registro sem assinatura: aparece como espaco vazio da tabela, mas
            // precisa aparecer, porque o numero do registro e o que importa.
            EntradaDeDiretorio vazia;
            vazia.nome = nomeDeMetadado(n);
            vazia.idInterno = n;
            vazia.apagada = true;
            vazia.atributos.deSistema = true;
            vazia.atributos.oculto = true;
            try {
                vazia.origemLba = offsetDoRegistro(n) / bytesPorSetor_;
            } catch (const ErroDeEstrutura&) {
            }
            lista.push_back(std::move(vazia));
            continue;
        }
        if (entrada->nome.empty() || n == kRegistroDaRaiz) {
            entrada->nome = nomeDeMetadado(n);
        }
        entrada->caminho = juntarCaminho("\\", entrada->nome);
        entrada->atributos.deSistema = true;
        entrada->atributos.oculto = true;
        lista.push_back(std::move(*entrada));
    }
    return lista;
}

std::vector<FaixaProtegida> VolumeNTFS::faixasVitais() const {
    std::vector<FaixaProtegida> faixas;
    faixas.push_back({0, 1,
                      "setor de boot do NTFS: a unica estrutura de posicao fixa; "
                      "sem ela nada no volume e localizavel",
                      true, false});
    if (boot_.totalDeSetores > 0) {
        // O NTFS guarda uma copia do setor de boot no ULTIMO setor do volume, e
        // e por isso que `TotalSectors` costuma valer o total menos um.
        faixas.push_back({boot_.totalDeSetores, 1,
                          "copia do setor de boot (ultimo setor do volume)", true,
                          false});
    }

    const auto protegerFluxo = [&](const std::vector<FaixaDeClusters>& fs,
                                   const std::string& motivo) {
        for (const auto& f : fs) {
            if (f.esparsa) continue;
            faixas.push_back({f.primeiroCluster * setoresPorCluster_,
                              f.quantidadeDeClusters * setoresPorCluster_, motivo, true,
                              false});
        }
    };
    protegerFluxo(faixasDaMft_,
                  "$MFT (a tabela de arquivos: destrui-la perde todos os arquivos)");
    protegerFluxo(faixasDoMftMirr_, "$MFTMirr (copia dos primeiros registros da MFT)");
    protegerFluxo(faixasDoBitmap_, "$Bitmap (o mapa de clusters livres)");
    protegerFluxo(faixasDoLogFile_, "$LogFile (o journal do NTFS)");
    return faixas;
}

// ---------------------------------------------------------------------------
// A tela de informacao do volume
// ---------------------------------------------------------------------------

void VolumeNTFS::montarInfo() {
    info_.sistemaDeArquivos = "NTFS";
    info_.numeroDeSerie = boot_.numeroDeSerieTexto();
    info_.bytesPorSetor = bytesPorSetor_;
    info_.setoresPorCluster = setoresPorCluster_;
    info_.bytesPorCluster = bytesPorCluster_;
    info_.totalDeSetores = boot_.totalDeSetores;
    info_.totalDeClusters = totalDeClusters_;
    // No NTFS nao existe "primeiro cluster de dados": o LCN 0 e o primeiro
    // cluster do volume e pertence ao arquivo $Boot. Comparado com o FAT32,
    // onde a area de dados comeca depois das FAT e o cluster 2 e o primeiro
    // enderecavel, aqui os dois valores sao zero - e isso diz, em dois campos,
    // que o NTFS nao reserva area alguma fora do sistema de arquivos.
    info_.primeiroClusterDeDados = 0;
    info_.primeiroSetorDeDados = 0;
    info_.esquema = EsquemaDeAlocacao::Indexada;
    info_.camposDoSetorDeBoot = boot_.campos;

    // O rotulo e o $VOLUME_NAME do registro 3; a versao vem do
    // $VOLUME_INFORMATION do mesmo registro.
    try {
        const auto volume = registro(3);
        if (const auto* nome = volume.atributo(kTipoNomeDeVolume);
            nome != nullptr && !nome->naoResidente) {
            info_.rotulo = utf16ParaUtf8({nome->conteudo.data(), nome->conteudo.size()},
                                         0, nome->conteudo.size() / 2);
        }
        if (const auto* vi = volume.atributo(kTipoInfoDeVolume);
            vi != nullptr && !vi->naoResidente) {
            const auto info = ntfs::lerInformacaoDeVolume(
                {vi->conteudo.data(), vi->conteudo.size()});
            info_.sistemaDeArquivos = "NTFS " + std::to_string(info.versaoMaior) + "." +
                                      std::to_string(info.versaoMenor);
            if (info.precisaChkdsk()) {
                anotar("o volume esta marcado como sujo (precisa de chkdsk)");
            }
        }
    } catch (const std::exception& erro) {
        anotar(std::string("registro 3 ($Volume) ilegivel: ") + erro.what());
    }

    // As faixas dos metadados vitais, guardadas para `faixasVitais` e para o
    // mapa de ocupacao. Sao lidas uma vez na montagem porque exigem percorrer a
    // MFT, e `faixasVitais` e const.
    const auto fluxoDe = [&](std::uint64_t numero, std::uint32_t tipo,
                             const std::string& nome) {
        try {
            const auto reg = registro(numero);
            return faixasDoFluxo(reg, tipo, nome);
        } catch (const std::exception& erro) {
            anotar("registro " + dec(numero) + " ilegivel: " + erro.what());
            return std::vector<FaixaDeClusters>{};
        }
    };
    faixasDoMftMirr_ = fluxoDe(1, kTipoDados, {});
    faixasDoLogFile_ = fluxoDe(2, kTipoDados, {});
    faixasDoBitmap_ = fluxoDe(6, kTipoDados, {});
    const auto faixasDoBoot = fluxoDe(7, kTipoDados, {});
    const auto faixasDaRaiz = fluxoDe(kRegistroDaRaiz, kTipoAlocacaoDoIndice, "$I30");

    const auto estrutura = [&](const std::string& nome,
                               const std::vector<FaixaDeClusters>& fs, bool vital,
                               const std::string& descricao) {
        for (std::size_t i = 0; i < fs.size(); ++i) {
            if (fs[i].esparsa) continue;
            info_.estruturas.push_back(
                {fs.size() == 1 ? nome : nome + " (pedaco " + dec(i + 1) + ")",
                 fs[i].primeiroCluster * setoresPorCluster_,
                 fs[i].quantidadeDeClusters * setoresPorCluster_, vital,
                 descricao + " - LCN " + dec(fs[i].primeiroCluster) + ", " +
                     dec(fs[i].quantidadeDeClusters) + " cluster(s)"});
        }
    };

    info_.estruturas.push_back(
        {"setor de boot", 0, 1, true,
         "a unica estrutura de posicao fixa do volume; e tambem o primeiro setor "
         "do arquivo $Boot (registro 7)"});
    estrutura("$MFT", faixasDaMft_, true,
              "a tabela de arquivos, com " + dec(totalDeRegistros_) + " registros de " +
                  dec(bytesPorRegistro_) + " bytes");
    estrutura("$MFTMirr", faixasDoMftMirr_, true,
              "copia dos primeiros registros da MFT");
    estrutura("$LogFile", faixasDoLogFile_, true,
              "o journal: toda alteracao de metadado e anotada aqui ANTES de ser "
              "aplicada, e e isso que permite recuperar o volume depois de uma "
              "queda de energia");
    estrutura("$Bitmap", faixasDoBitmap_, true,
              "um bit por cluster do volume: o mapa de bits do controle de espaco "
              "livre");
    estrutura("$Boot", faixasDoBoot, true, "o setor de boot e o codigo de "
                                           "inicializacao, vistos como arquivo");
    estrutura("diretorio raiz ($I30)", faixasDaRaiz, false,
              "o indice em arvore B+ do diretorio raiz; quando o diretorio e "
              "pequeno, nem existe - a arvore cabe no proprio registro MFT");

    if (boot_.totalDeSetores > 0) {
        info_.estruturas.push_back(
            {"copia do setor de boot", boot_.totalDeSetores, 1, true,
             "no ultimo setor do volume: e por isso que TotalSectors costuma "
             "valer o total de setores menos um"});
    }
}

std::string VolumeNTFS::caminhoDoRegistro(std::uint64_t numero) {
    // Sobe a cadeia de pais pelo $FILE_NAME, que e onde o NTFS guarda a
    // referencia do diretorio pai - nao existe ".." como no FAT32.
    std::vector<std::string> partes;
    std::uint64_t atual = numero;
    std::set<std::uint64_t> visitados;
    while (atual != kRegistroDaRaiz && visitados.insert(atual).second &&
           partes.size() < 64) {
        ntfs::Registro reg;
        try {
            reg = registro(atual);
        } catch (const std::exception&) {
            break;
        }
        const auto* nome = reg.nomeLongo();
        if (nome == nullptr) break;
        partes.push_back(nome->nome);
        atual = nome->pai.numeroDoRegistro;
    }
    std::string caminho;
    for (auto it = partes.rbegin(); it != partes.rend(); ++it) {
        caminho = juntarCaminho(caminho, *it);
    }
    return caminho.empty() ? "\\" : caminho;
}

}  // namespace disco
