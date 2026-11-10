// ---------------------------------------------------------------------------
// src/arquivos/ntfs/indice.cpp  -  o indice $I30: diretorio como arvore B+
//
// No FAT32, um diretorio e um vetor de entradas de 32 bytes lido do inicio ao
// fim: achar um nome entre 10 mil arquivos custa 10 mil comparacoes. No NTFS,
// um diretorio e um INDICE ORDENADO em arvore B+, chamado $I30 porque a chave
// e o atributo de tipo 0x30 ($FILE_NAME). E a "organizacao indexada / acesso
// por chave" dos slides, implementada de verdade, com nos e apontadores.
//
// A arvore vive em dois atributos:
//
//   $INDEX_ROOT (0x90)        sempre RESIDENTE, dentro do registro MFT. Para um
//                             diretorio pequeno, a arvore inteira e so isto -
//                             e o diretorio nao ocupa cluster algum;
//   $INDEX_ALLOCATION (0xA0)  nao residente, com os blocos INDX, cada um um no
//                             da arvore. So existe quando o $INDEX_ROOT ficou
//                             com a flag "indice grande".
//
// Duas pegadinhas:
//
//  1. o bloco INDX precisa de FIXUP, igual ao registro MFT. Esquecer isso
//     corrompe os dois ultimos bytes de cada setor do no - e o que quebra sao
//     justamente os nomes que atravessam a fronteira do setor;
//  2. o VCN que uma entrada guarda para apontar o no filho e contado em
//     CLUSTERS quando o bloco de indice e maior ou igual ao cluster, mas em
//     SETORES quando o bloco e menor que o cluster. Com cluster de 64 KiB e
//     bloco de indice de 4 KiB - combinacao real - interpretar em clusters
//     erraria a posicao por um fator de 16.
// ---------------------------------------------------------------------------
#include "disco/arquivos/ntfs.hpp"

#include <cstdio>
#include <set>

namespace disco {
namespace ntfs {
namespace {

std::string dec(std::uint64_t v) {
    char s[32];
    std::snprintf(s, sizeof s, "%llu", static_cast<unsigned long long>(v));
    return s;
}

}  // namespace

CabecalhoDeIndice lerCabecalhoDeIndice(std::span<const std::byte> buf,
                                       std::size_t base) {
    CabecalhoDeIndice c;
    exigeFaixa(buf, base, 16, "cabecalho de indice");
    // Todos os tres deslocamentos sao RELATIVOS ao inicio deste cabecalho, nao
    // ao inicio do atributo nem do bloco. Tomar como absolutos e o erro classico.
    c.offsetDaPrimeiraEntrada = leLe<std::uint32_t>(buf, base + 0x00);
    c.tamanhoDasEntradas = leLe<std::uint32_t>(buf, base + 0x04);
    c.tamanhoAlocado = leLe<std::uint32_t>(buf, base + 0x08);
    c.flags = leLe<std::uint8_t>(buf, base + 0x0C);
    return c;
}

std::vector<EntradaDeIndice> lerEntradasDeIndice(std::span<const std::byte> buf,
                                                 std::size_t base,
                                                 const CabecalhoDeIndice& cabecalho,
                                                 std::vector<std::string>& achados) {
    std::vector<EntradaDeIndice> entradas;

    if (cabecalho.offsetDaPrimeiraEntrada < 16 ||
        cabecalho.tamanhoDasEntradas < cabecalho.offsetDaPrimeiraEntrada) {
        achados.push_back("cabecalho de indice incoerente (primeira entrada em " +
                          dec(cabecalho.offsetDaPrimeiraEntrada) + ", entradas ate " +
                          dec(cabecalho.tamanhoDasEntradas) + ")");
        return entradas;
    }

    std::size_t p = base + cabecalho.offsetDaPrimeiraEntrada;
    std::size_t fim = base + cabecalho.tamanhoDasEntradas;
    if (fim > buf.size()) {
        achados.push_back("as entradas de indice passam do fim do bloco: truncando");
        fim = buf.size();
    }

    while (p + 16 <= fim) {
        EntradaDeIndice e;
        e.offsetNoBloco = p;
        e.arquivo = ReferenciaDeArquivo::de(leLe<std::uint64_t>(buf, p + 0x00));
        e.tamanho = leLe<std::uint16_t>(buf, p + 0x08);
        e.tamanhoDaChave = leLe<std::uint16_t>(buf, p + 0x0A);
        e.flags = leLe<std::uint16_t>(buf, p + 0x0C);
        e.temFilho = (e.flags & 0x01) != 0;
        e.ultima = (e.flags & 0x02) != 0;

        if (e.tamanho < 16 || e.tamanho % 8 != 0 || p + e.tamanho > fim) {
            achados.push_back("entrada de indice com tamanho invalido (" +
                              dec(e.tamanho) + ") no deslocamento " + dec(p));
            break;
        }
        if (e.temFilho) {
            // O VCN do no filho fica nos ULTIMOS 8 bytes da entrada, depois da
            // chave - nao num campo de posicao fixa.
            e.vcnDoFilho = leLe<std::uint64_t>(buf, p + e.tamanho - 8);
        }
        // A ultima entrada de cada no NAO tem chave: ela so existe para
        // carregar o apontador do filho mais a direita, como o ponteiro extra
        // de uma arvore B+.
        if (!e.ultima && e.tamanhoDaChave >= 0x42 &&
            static_cast<std::size_t>(0x10) + e.tamanhoDaChave <= e.tamanho) {
            e.temNome = true;
            e.nome = lerNomeDeArquivo({buf.data() + p + 0x10, e.tamanhoDaChave});
        }

        entradas.push_back(std::move(e));
        p += entradas.back().tamanho;
        if (entradas.back().ultima) break;
        if (entradas.size() > 4096) {
            achados.push_back("mais de 4096 entradas num no de indice: "
                              "interrompido por seguranca");
            break;
        }
    }
    return entradas;
}

BlocoDeIndice lerBlocoDeIndice(std::span<std::byte> bloco, std::size_t bytesPorSetor) {
    BlocoDeIndice b;
    if (bloco.size() < 0x28) {
        b.achados.push_back("bloco de indice menor que o cabecalho");
        return b;
    }
    const std::span<const std::byte> cru{bloco.data(), bloco.size()};
    std::string assinatura(4, ' ');
    for (std::size_t i = 0; i < 4; ++i) {
        assinatura[i] = static_cast<char>(std::to_integer<std::uint8_t>(bloco[i]));
    }
    b.assinaturaValida = assinatura == "INDX";
    if (!b.assinaturaValida) {
        b.achados.push_back("bloco de indice sem assinatura 'INDX' (tem '" +
                            assinatura + "'): no nunca usado ou corrompido");
        return b;
    }

    // O fixup do bloco de indice e o MESMO do registro MFT, e tem de ser
    // desfeito antes de ler qualquer entrada.
    b.fixup = aplicarFixup(bloco, bytesPorSetor);
    for (auto& a : b.fixup.achados) b.achados.push_back("INDX: " + a);

    b.vcn = leLe<std::uint64_t>(cru, 0x10);
    b.cabecalho = lerCabecalhoDeIndice(cru, 0x18);
    b.entradas = lerEntradasDeIndice(cru, 0x18, b.cabecalho, b.achados);
    return b;
}

}  // namespace ntfs

// ---------------------------------------------------------------------------
// Travessia da arvore, como metodo do volume
// ---------------------------------------------------------------------------

void VolumeNTFS::percorrerIndice(
    const ntfs::Registro& diretorio,
    const std::function<bool(const ntfs::EntradaDeIndice&)>& visitar) {
    const auto* raiz = diretorio.atributo(
        static_cast<std::uint32_t>(ntfs::TipoDeAtributo::IndexRoot), "$I30");
    if (raiz == nullptr || raiz->naoResidente) {
        // O $INDEX_ROOT e sempre residente por definicao do formato.
        if (raiz != nullptr) {
            achados_.push_back("$INDEX_ROOT nao residente no registro " +
                               std::to_string(diretorio.numero) +
                               ": impossivel pelo formato");
        }
        return;
    }

    std::vector<std::string> achadosLocais;
    const std::span<const std::byte> conteudo{raiz->conteudo.data(),
                                              raiz->conteudo.size()};
    if (conteudo.size() < 0x20) {
        achados_.push_back("$INDEX_ROOT truncado");
        return;
    }
    const auto tipoIndexado = leLe<std::uint32_t>(conteudo, 0x00);
    if (tipoIndexado != static_cast<std::uint32_t>(ntfs::TipoDeAtributo::FileName)) {
        achados_.push_back("$INDEX_ROOT indexa o atributo 0x" +
                           std::to_string(tipoIndexado) +
                           ", nao $FILE_NAME: nao e um indice de diretorio");
    }

    // O cabecalho do indice comeca depois dos 16 bytes de descricao do indice.
    const auto cabecalhoDaRaiz = ntfs::lerCabecalhoDeIndice(conteudo, 0x10);
    auto entradasDaRaiz =
        ntfs::lerEntradasDeIndice(conteudo, 0x10, cabecalhoDaRaiz, achadosLocais);

    // Os blocos dos nos nao raiz vivem no $INDEX_ALLOCATION.
    const auto faixasDoIndice = faixasDoFluxo(
        diretorio, static_cast<std::uint32_t>(ntfs::TipoDeAtributo::IndexAllocation),
        "$I30");

    // VCN do indice: em clusters se o bloco for maior ou igual ao cluster, em
    // setores se for menor. Ver o comentario de cabecalho deste arquivo.
    const std::uint64_t bytesPorVcn =
        bytesPorRegistroDeIndice_ >= bytesPorCluster_
            ? bytesPorCluster_
            : static_cast<std::uint64_t>(bytesPorSetor_);
    std::uint64_t bytesDoIndice = 0;
    for (const auto& f : faixasDoIndice) {
        bytesDoIndice += f.quantidadeDeClusters * bytesPorCluster_;
    }

    // Protecao contra ciclo: um bloco INDX que aponte para si mesmo, ou dois
    // que se apontem, travariam a travessia. Guardam-se os VCN ja visitados e
    // limita-se a profundidade - a arvore B+ do NTFS nunca passa de poucos
    // niveis mesmo com milhoes de arquivos.
    const bool blocoDeIndiceValido =
        bytesPorRegistroDeIndice_ >= bytesPorSetor_ && bytesPorRegistroDeIndice_ != 0 &&
        bytesPorRegistroDeIndice_ <= 64u * 1024 &&
        (bytesPorRegistroDeIndice_ & (bytesPorRegistroDeIndice_ - 1)) == 0;

    std::set<std::uint64_t> visitados;
    constexpr int kProfundidadeMaxima = 32;
    bool continuar = true;

    // Travessia em ordem, iterativa com pilha explicita: cada quadro guarda as
    // entradas de um no e em qual delas se parou.
    struct Quadro {
        std::vector<ntfs::EntradaDeIndice> entradas;
        std::size_t proxima{0};
        int profundidade{0};
    };
    std::vector<Quadro> pilha;
    pilha.push_back(Quadro{std::move(entradasDaRaiz), 0, 0});

    while (!pilha.empty() && continuar) {
        Quadro& q = pilha.back();
        if (q.proxima >= q.entradas.size()) {
            pilha.pop_back();
            continue;
        }
        const ntfs::EntradaDeIndice entrada = q.entradas[q.proxima++];

        // Arvore B+: primeiro o subarvore a esquerda da chave, depois a chave.
        if (entrada.temFilho) {
            if (q.profundidade + 1 >= kProfundidadeMaxima) {
                achados_.push_back("indice com mais de " +
                                   std::to_string(kProfundidadeMaxima) +
                                   " niveis: travessia interrompida");
            } else if (visitados.count(entrada.vcnDoFilho) != 0) {
                achados_.push_back("CICLO no indice: o no VCN " +
                                   std::to_string(entrada.vcnDoFilho) +
                                   " ja foi visitado; travessia interrompida "
                                   "neste ramo");
            } else if (!blocoDeIndiceValido) {
                // Tamanho de bloco zero pediria `lerDoFluxo(..., 0)`, e zero ali
                // quer dizer "ate o fim do fluxo": um run esparso forjado de
                // terabytes viraria uma alocacao de terabytes.
                achados_.push_back("tamanho de bloco de indice invalido (" +
                                   std::to_string(bytesPorRegistroDeIndice_) +
                                   " bytes): os nos filhos do indice nao sao lidos");
            } else if (faixasDoIndice.empty()) {
                achados_.push_back(
                    "entrada de indice aponta um no filho, mas o diretorio nao "
                    "tem $INDEX_ALLOCATION");
            } else {
                const std::uint64_t offset = entrada.vcnDoFilho * bytesPorVcn;
                if (offset + bytesPorRegistroDeIndice_ > bytesDoIndice) {
                    achados_.push_back("VCN de no de indice fora da faixa alocada (" +
                                       std::to_string(entrada.vcnDoFilho) + ")");
                } else {
                    visitados.insert(entrada.vcnDoFilho);
                    auto bytes = lerDoFluxo(faixasDoIndice, offset,
                                            bytesPorRegistroDeIndice_,
                                            Prioridade::Interativa);
                    auto bloco = ntfs::lerBlocoDeIndice(
                        {bytes.data(), bytes.size()}, bytesPorSetor_);
                    for (auto& a : bloco.achados) achados_.push_back(a);
                    if (bloco.assinaturaValida && bloco.vcn != entrada.vcnDoFilho) {
                        achados_.push_back(
                            "o bloco INDX lido diz ser o VCN " +
                            std::to_string(bloco.vcn) + ", mas foi buscado como " +
                            std::to_string(entrada.vcnDoFilho));
                    }
                    pilha.push_back(
                        Quadro{std::move(bloco.entradas), 0, q.profundidade + 1});
                    // `q` pode ter sido invalidado pelo push_back; nao se usa
                    // mais depois daqui dentro desta iteracao.
                    continue;
                }
            }
        }

        if (entrada.temNome) {
            continuar = visitar(entrada);
        }
    }

    for (auto& a : achadosLocais) achados_.push_back(a);
}

std::optional<EntradaDeDiretorio> VolumeNTFS::localizarEm(
    std::uint64_t registroDoDiretorio, const std::string& nome,
    const std::string& caminhoAcumulado) {
    const auto dir = registro(registroDoDiretorio);
    if (!dir.cabecalho.ehDiretorio) return std::nullopt;

    // Comparacao SEM diferenciar maiusculas: o NTFS PRESERVA a caixa do nome,
    // mas nao a diferencia. A regra correta usaria a tabela $UpCase do volume,
    // que mapeia caixa para todo o Unicode; aqui basta ASCII, e a diferenca
    // esta registrada em `achados`.
    const auto dobrar = [](std::string s) {
        for (char& c : s) {
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        }
        return s;
    };
    const std::string procurado = dobrar(nome);

    std::optional<EntradaDeDiretorio> achada;
    percorrerIndice(dir, [&](const ntfs::EntradaDeIndice& e) {
        if (dobrar(e.nome.nome) != procurado) return true;
        // O espaco DOS e um APELIDO do mesmo registro; aceita-se, mas o nome
        // mostrado vem do registro, nao da entrada de indice.
        auto entrada = entradaDoRegistro(e.arquivo.numeroDoRegistro);
        if (!entrada) return true;
        entrada->caminho = caminhoAcumulado;
        entrada->idDoPai = registroDoDiretorio;
        achada = std::move(entrada);
        return false;   // para a travessia: ja achou
    });
    return achada;
}

}  // namespace disco
