// ---------------------------------------------------------------------------
// src/arquivos/fat32/diretorio.cpp  -  entradas de 32 bytes, 0xE5, LFN
//
// Um diretorio da FAT e, literalmente, a TABELA DE SIMBOLOS do slide 15: um
// arquivo comum cujo conteudo e um vetor de registros de tamanho fixo, cada um
// amarrando um NOME a uma POSICAO (o primeiro cluster). Nao ha arvore, nao ha
// indice, nao ha ordenacao: a busca de um nome e varredura linear, e e por isso
// que um diretorio com dez mil arquivos e lento em FAT.
//
// Quatro detalhes da estrutura justificam o cuidado deste arquivo:
//
//  1. O FIM DO DIRETORIO e o primeiro byte igual a 0x00 - nao o fim do ultimo
//     cluster. Continuar a ler depois dele e ler lixo de entradas antigas.
//
//  2. APAGAR troca o primeiro byte do nome por 0xE5 e libera a cadeia na FAT.
//     So isso. O conteudo continua no disco (e por isso a recuperacao e
//     possivel) e o PRIMEIRO CARACTERE DO NOME esta perdido para sempre - o
//     programa o mostra como '?' porque inventa-lo seria mentir.
//
//  3. O NOME LONGO (VFAT) nao esta na entrada do arquivo: vem em entradas
//     extras de atributo 0x0F, em UTF-16, em ORDEM INVERSA, amarradas a entrada
//     curta por uma SOMA DE VERIFICACAO dos 11 bytes do nome 8.3. Sem conferir
//     essa soma, um nome longo ORFAO - restos de um arquivo apagado cuja
//     entrada curta ja foi reaproveitada por outro arquivo - seria atribuido ao
//     arquivo errado. Este modulo confere a soma e, quando ela nao fecha,
//     RELATA o orfao e usa o nome 8.3.
//
//  4. O numero do primeiro cluster e QUEBRADO em duas metades de 16 bits
//     (offsets 20 e 26), heranca da FAT16, que so tinha o campo de baixo.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "disco/arquivos/fat32.hpp"
#include "disco/nucleo/bytes.hpp"

namespace disco {
namespace {

// --- deslocamentos dentro da entrada de 32 bytes, com os nomes oficiais ----
constexpr std::size_t kDirName       = 0;    ///< DIR_Name, 11 bytes (8 + 3)
constexpr std::size_t kDirAttr       = 11;   ///< DIR_Attr
constexpr std::size_t kDirNtRes      = 12;   ///< DIR_NTRes: bits de minuscula
constexpr std::size_t kDirCrtTime    = 14;   ///< DIR_CrtTime
constexpr std::size_t kDirCrtDate    = 16;   ///< DIR_CrtDate
constexpr std::size_t kDirLstAccDate = 18;   ///< DIR_LstAccDate (sem hora)
constexpr std::size_t kDirFstClusHi  = 20;   ///< DIR_FstClusHI
constexpr std::size_t kDirWrtTime    = 22;   ///< DIR_WrtTime
constexpr std::size_t kDirWrtDate    = 24;   ///< DIR_WrtDate
constexpr std::size_t kDirFstClusLo  = 26;   ///< DIR_FstClusLO
constexpr std::size_t kDirFileSize   = 28;   ///< DIR_FileSize

/// DIR_NTRes guarda dois bits que o Windows NT usa para dizer "este nome 8.3 e
/// todo em minusculas". Nao e parte da FAT original: e extensao, e por isso os
/// bits sao justamente os que o MS-DOS ignorava.
constexpr std::uint8_t kNtResBaseMinuscula = 0x08;
constexpr std::uint8_t kNtResExtMinuscula  = 0x10;

std::uint8_t byteEm(std::span<const std::byte> buf, std::size_t offset) {
    exigeFaixa(buf, offset, 1, "entrada de diretorio");
    return std::to_integer<std::uint8_t>(buf[offset]);
}

/// A SOMA DE VERIFICACAO do nome curto, exatamente como a especificacao a
/// define: uma rotacao de um bit a direita somada ao byte seguinte, sobre os 11
/// bytes de DIR_Name. E o unico vinculo entre as entradas de nome longo e a
/// entrada do arquivo - elas nao guardam ponteiro nenhum uma para a outra.
std::uint8_t somaDoNomeCurto(std::span<const std::byte> buf, std::size_t offset) {
    std::uint8_t soma = 0;
    for (std::size_t i = 0; i < 11; ++i) {
        const auto b = byteEm(buf, offset + i);
        soma = static_cast<std::uint8_t>(((soma & 0x01u) != 0 ? 0x80u : 0x00u) +
                                         static_cast<std::uint8_t>(soma >> 1) + b);
    }
    return soma;
}

/// Monta o nome 8.3 legivel. Os 11 bytes sao preenchidos com espacos a direita
/// e NAO tem terminador nem ponto: o ponto e implicito entre o oitavo e o nono
/// byte.
std::string nomeCurtoLegivel(std::span<const std::byte> buf, std::size_t offset,
                             bool apagada, bool rotuloDeVolume) {
    std::array<char, 11> cru{};
    for (std::size_t i = 0; i < 11; ++i) {
        const auto b = byteEm(buf, offset + i);
        cru[i] = (b >= 0x20 && b != 0x7F) ? static_cast<char>(b) : '?';
    }
    // 0x05 no primeiro byte representa o caractere 0xE5 de verdade (usado no
    // japones), que nao pode ser gravado porque colidiria com a marca de
    // apagado. A traducao e obrigatoria, nao cosmetica.
    if (byteEm(buf, offset) == kNomeComecaCom0xE5) cru[0] = static_cast<char>(0xE5);
    // O primeiro caractere do nome de um arquivo apagado foi SOBRESCRITO pela
    // marca 0xE5 e nao existe mais em lugar algum do disco. Mostrar '?' e a
    // unica resposta honesta.
    if (apagada) cru[0] = '?';

    const auto ntRes = byteEm(buf, offset + (kDirNtRes - kDirName));
    auto recortar = [](const char* p, std::size_t n, bool minuscula) {
        std::string s(p, n);
        while (!s.empty() && s.back() == ' ') s.pop_back();
        if (minuscula) {
            for (char& c : s) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
        }
        return s;
    };

    // O rotulo de volume e o unico caso em que os 11 bytes formam UM nome so:
    // nao ha extensao nem ponto implicito.
    if (rotuloDeVolume) return recortar(cru.data(), 11, false);

    const auto base = recortar(cru.data(), 8, (ntRes & kNtResBaseMinuscula) != 0);
    const auto ext  = recortar(cru.data() + 8, 3, (ntRes & kNtResExtMinuscula) != 0);
    if (ext.empty()) return base;
    return base + "." + ext;
}

/// Os 13 caracteres UTF-16 de uma entrada LFN estao espalhados em TRES faixas
/// do registro de 32 bytes (1..10, 14..25, 28..31), porque os bytes do meio
/// precisavam manter os campos de atributo e de soma de verificacao nas mesmas
/// posicoes da entrada curta - era o preco de nao quebrar o MS-DOS.
std::string pedacoDeNomeLongo(std::span<const std::byte> buf, std::size_t offset) {
    std::array<std::byte, kCaracteresPorEntradaLfn * 2> unidades{};
    std::size_t escritos = 0;
    const std::size_t faixas[3][2] = {{1, 5}, {14, 6}, {28, 2}};
    for (const auto& faixa : faixas) {
        for (std::size_t i = 0; i < faixa[1]; ++i) {
            const auto u = leLe<std::uint16_t>(buf, offset + faixa[0] + i * 2);
            // 0x0000 termina o nome; 0xFFFF e o enchimento depois dele. Os dois
            // precisam parar a leitura: 0xFFFF nao e caractere.
            if (u == 0x0000u || u == 0xFFFFu) {
                return utf16ParaUtf8(unidades, 0, escritos);
            }
            unidades[escritos * 2]     = static_cast<std::byte>(u & 0xFFu);
            unidades[escritos * 2 + 1] = static_cast<std::byte>((u >> 8) & 0xFFu);
            ++escritos;
        }
    }
    return utf16ParaUtf8(unidades, 0, escritos);
}

/// Comparacao SEM DIFERENCIAR MAIUSCULAS, como todo sistema de arquivos da
/// familia FAT/Windows faz. O dobramento e so de ASCII: dobrar UTF-8 de verdade
/// exigiria tabela Unicode, e a FAT nunca teve uma.
bool mesmoNome(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const auto ca = std::tolower(static_cast<unsigned char>(a[i]));
        const auto cb = std::tolower(static_cast<unsigned char>(b[i]));
        if (ca != cb) return false;
    }
    return true;
}

/// Quebra o caminho em componentes, aceitando "\" e "/" como separador. O
/// programa recebe caminho digitado por gente, e exigir uma barra especifica
/// seria rigor sem proposito.
std::vector<std::string> partesDoCaminho(const std::string& caminho) {
    std::vector<std::string> partes;
    std::string atual;
    for (const char c : caminho) {
        if (c == '\\' || c == '/') {
            if (!atual.empty()) partes.push_back(atual);
            atual.clear();
        } else {
            atual.push_back(c);
        }
    }
    if (!atual.empty()) partes.push_back(atual);
    return partes;
}

std::string juntar(const std::string& diretorio, const std::string& nome) {
    if (diretorio.empty() || diretorio == "\\") return "\\" + nome;
    return diretorio + "\\" + nome;
}

/// Um pedaco de nome longo ainda pendente, na ordem em que apareceu no disco.
struct PedacoPendente {
    std::uint8_t ordem{0};     ///< LDIR_Ord sem o bit 0x40
    bool ultima{false};        ///< bit 0x40: ultima do nome, primeira no disco
    std::uint8_t soma{0};      ///< LDIR_Chksum
    bool apagada{false};
    std::string texto;
};

}  // namespace

// ---------------------------------------------------------------------------
// Leitura de um diretorio
// ---------------------------------------------------------------------------

std::vector<EntradaDeDiretorio> VolumeFAT32::lerDiretorio(
    Cluster clusterDoDiretorio, const std::string& caminhoDoDiretorio,
    bool incluirApagados) {
    std::vector<EntradaDeDiretorio> saida;
    if (clusterDoDiretorio < kPrimeiroClusterDeDados) return saida;

    const auto cadeia = cadeiaDe(clusterDoDiretorio);
    if (cadeia.circular) {
        anotar("o diretorio " + caminhoDoDiretorio +
               " tem cadeia de clusters CIRCULAR na FAT: a leitura parou no "
               "cluster repetido para nao girar para sempre");
    }
    if (cadeia.foraDeFaixa) {
        anotar("o diretorio " + caminhoDoDiretorio +
               " tem ponteiro para cluster inexistente na FAT: leitura truncada");
    }

    // COMPRIMENTO DAS CADEIAS, COM MEMORIA. O tamanho alocado de cada entrada e
    // o comprimento da cadeia dela na FAT. Percorre-la do zero para cada
    // entrada custava O(entradas x comprimento): um diretorio forjado de N
    // clusters cujas 16N entradas apontam para a propria cadeia levava minutos
    // para listar. Aqui cada cluster tem o comprimento calculado UMA vez por
    // listagem: o "resto da cadeia" a partir de cada no visitado fica guardado.
    // Mesmo resultado que cadeiaDe(c).clusters.size(), inclusive com ciclo
    // (de um no dentro do ciclo, conta-se o ciclo; antes dele, prefixo + ciclo).
    std::unordered_map<Cluster, std::uint64_t> restoDaCadeia;
    const auto clustersNaCadeia = [&](Cluster c) -> std::uint64_t {
        if (c == 0 || !clusterValido(c)) return 0;
        std::vector<Cluster> caminho;
        std::unordered_map<Cluster, std::size_t> posicao;
        std::uint64_t base = 0;
        Cluster no = c;
        while (true) {
            if (const auto it = restoDaCadeia.find(no); it != restoDaCadeia.end()) {
                base = it->second;
                break;
            }
            if (const auto it = posicao.find(no); it != posicao.end()) {
                // Ciclo a partir de caminho[k]: todos os nos dele valem o ciclo.
                const std::size_t k = it->second;
                const std::uint64_t ciclo = caminho.size() - k;
                for (std::size_t i = k; i < caminho.size(); ++i) {
                    restoDaCadeia[caminho[i]] = ciclo;
                }
                caminho.resize(k);
                base = ciclo;
                break;
            }
            posicao.emplace(no, caminho.size());
            caminho.push_back(no);
            std::uint32_t proximo = 0;
            try {
                proximo = entradaDaFat(no);
            } catch (const ErroDeEstrutura&) {
                break;
            }
            if (proximo >= kFatFimDeCadeia || proximo == kFatClusterDefeituoso ||
                !clusterValido(proximo)) {
                break;
            }
            no = proximo;
        }
        for (std::size_t i = caminho.size(); i > 0; --i) {
            restoDaCadeia[caminho[i - 1]] = base + (caminho.size() - (i - 1));
        }
        const auto it = restoDaCadeia.find(c);
        return it == restoDaCadeia.end() ? 0 : it->second;
    };

    const auto bytesPorSetor = static_cast<std::uint64_t>(bpb_.bytesPorSetor);
    std::vector<PedacoPendente> pendentes;
    std::uint64_t indice = 0;          // indice da entrada dentro do diretorio
    bool fimDoDiretorio = false;

    for (const Cluster c : cadeia.clusters) {
        std::vector<std::byte> dados;
        const Lba baseLba = lbaDoCluster(c);
        try {
            dados = volume_->ler(baseLba, bpb_.setoresPorCluster,
                                 Prioridade::Interativa);
        } catch (const ErroDeDispositivo& erro) {
            anotar("cluster " + std::to_string(c) + " do diretorio " +
                   caminhoDoDiretorio + " ilegivel: " + erro.what());
            break;
        }

        for (std::size_t off = 0; off + kTamanhoDaEntrada <= dados.size();
             off += kTamanhoDaEntrada, ++indice) {
            const auto primeiroByte = byteEm(dados, off + kDirName);

            // FIM DO DIRETORIO. Depois do primeiro 0x00 nao ha mais entradas
            // validas - o que vier depois e lixo de entradas antigas. Parar
            // aqui e o que a especificacao manda, e e tambem o que evita
            // "ressuscitar" nomes que o sistema de arquivos ja considera fora
            // da tabela.
            if (primeiroByte == kFimDoDiretorio) {
                fimDoDiretorio = true;
                break;
            }

            const auto atributos =
                static_cast<std::uint8_t>(byteEm(dados, off + kDirAttr) &
                                          kMascaraDeAtributos);
            const bool apagada = primeiroByte == kMarcaDeApagado;

            // -- entrada de NOME LONGO ------------------------------------
            if (atributos == kAtrNomeLongo) {
                PedacoPendente p;
                p.apagada = apagada;
                p.ordem = static_cast<std::uint8_t>(primeiroByte & 0x3Fu);
                p.ultima = (primeiroByte & kLfnUltimaEntrada) != 0;
                p.soma = byteEm(dados, off + 13);
                p.texto = pedacoDeNomeLongo(dados, off);
                pendentes.push_back(std::move(p));
                continue;
            }

            // -- rotulo de volume -----------------------------------------
            // Tem atributo 0x08 e nao e nome longo. Nao e arquivo: nao tem
            // cluster nem conteudo. O valor dele e o rotulo AUTORITATIVO do
            // volume, e por isso sai por `info().rotulo`, nao na listagem.
            const bool rotuloDeVolume = (atributos & kAtrRotuloDeVolume) != 0;
            if (rotuloDeVolume) {
                pendentes.clear();
                continue;
            }

            if (apagada && !incluirApagados) {
                pendentes.clear();
                continue;
            }

            EntradaDeDiretorio e;
            e.nomeCurto = nomeCurtoLegivel(dados, off + kDirName, apagada, false);

            // -- reconstrucao do nome longo -------------------------------
            if (!pendentes.empty()) {
                const auto somaEsperada = somaDoNomeCurto(dados, off + kDirName);
                bool coerente = pendentes.front().ultima;
                for (std::size_t i = 0; i < pendentes.size() && coerente; ++i) {
                    // As entradas aparecem em ordem DECRESCENTE no disco: a
                    // ultima parte do nome vem primeiro, com o bit 0x40.
                    if (pendentes[i].ordem != pendentes.size() - i) coerente = false;
                }
                // A SOMA DE VERIFICACAO. Nao se confere a soma de um arquivo
                // apagado: o primeiro byte de DIR_Name foi trocado por 0xE5, a
                // soma dos 11 bytes mudou com ele, e nenhuma comparacao poderia
                // fechar. Para o apagado resta a coerencia da sequencia, e o
                // nome vai marcado como presumido no aviso.
                bool somaConfere = true;
                for (const auto& p : pendentes) {
                    if (p.soma != somaEsperada) somaConfere = false;
                }
                if (coerente && (somaConfere || apagada)) {
                    std::string nomeLongo;
                    for (std::size_t i = pendentes.size(); i > 0; --i) {
                        nomeLongo += pendentes[i - 1].texto;
                    }
                    e.nome = nomeLongo;
                    if (apagada && !somaConfere) {
                        anotar("nome longo de \"" + nomeLongo +
                               "\" aceito por PRESUNCAO: a entrada esta apagada, e "
                               "a soma de verificacao do nome 8.3 nao pode mais "
                               "fechar porque o primeiro byte do nome foi trocado "
                               "por 0xE5");
                    }
                } else {
                    // LFN ORFAO: entradas de nome longo que nao pertencem a
                    // esta entrada curta. Acontece quando um arquivo e apagado e
                    // a entrada curta dele e reaproveitada por outro, mais
                    // curto, deixando as entradas LFN antigas para tras.
                    // Confiar nelas daria o nome de um arquivo a outro.
                    anotar("nome longo ORFAO antes de \"" + e.nomeCurto +
                           "\" em " + caminhoDoDiretorio +
                           (coerente ? ": a soma de verificacao do nome 8.3 nao "
                                       "confere"
                                     : ": a sequencia de entradas LFN esta "
                                       "incompleta") +
                           " - descartado, usando o nome 8.3");
                }
            }
            pendentes.clear();

            if (e.nome.empty()) e.nome = e.nomeCurto;

            // "." e ".." sao ALIASES: o primeiro aponta para os clusters do
            // proprio diretorio, o segundo para os do pai. Nao sao conteudo
            // novo, e inclui-los faria o mapa de ocupacao contar os mesmos
            // clusters duas vezes e o grafo de diretorios ter ciclo. A
            // navegacao por ".." e resolvida em `clusterDoCaminho`, que e o
            // lugar honesto para ela.
            if (e.nomeCurto == "." || e.nomeCurto == "..") continue;

            const auto clusterAlto = leLe<std::uint16_t>(dados, off + kDirFstClusHi);
            const auto clusterBaixo = leLe<std::uint16_t>(dados, off + kDirFstClusLo);
            // O numero do cluster vem QUEBRADO em duas metades: o campo baixo e
            // o da FAT16, e o alto foi acrescentado no espaco que a FAT16 usava
            // para outra coisa.
            e.primeiroCluster = (static_cast<Cluster>(clusterAlto) << 16) |
                                static_cast<Cluster>(clusterBaixo);

            e.caminho = juntar(caminhoDoDiretorio, e.nome);
            e.ehDiretorio = (atributos & kAtrDiretorio) != 0;
            e.atributos.somenteLeitura = (atributos & kAtrSomenteLeitura) != 0;
            e.atributos.oculto = (atributos & kAtrOculto) != 0;
            e.atributos.deSistema = (atributos & kAtrSistema) != 0;
            e.atributos.diretorio = e.ehDiretorio;
            e.atributos.arquivado = (atributos & kAtrArquivo) != 0;
            // Compressao, esparsidade, cifragem e reanalise sao do NTFS: a FAT
            // nao tem onde registrar nada disso.

            e.criacao = dataHoraFat(leLe<std::uint16_t>(dados, off + kDirCrtDate),
                                    leLe<std::uint16_t>(dados, off + kDirCrtTime));
            e.ultimaModificacao =
                dataHoraFat(leLe<std::uint16_t>(dados, off + kDirWrtDate),
                            leLe<std::uint16_t>(dados, off + kDirWrtTime));
            // DIR_LstAccDate e so DATA: a FAT nao guarda a hora do ultimo
            // acesso, para nao obrigar a escrever no disco a cada leitura.
            e.ultimoAcesso =
                dataHoraFat(leLe<std::uint16_t>(dados, off + kDirLstAccDate), 0);
            // Nao existe equivalente do $STANDARD_INFORMATION do NTFS: a FAT
            // nao data a alteracao da propria entrada.
            e.modificacaoDoRegistro = "-";

            e.tamanhoEmBytes = leLe<std::uint32_t>(dados, off + kDirFileSize);
            const std::uint64_t naCadeia = clustersNaCadeia(e.primeiroCluster);
            e.tamanhoAlocadoEmBytes =
                naCadeia != 0 ? naCadeia * bpb_.bytesPorCluster()
                              : tamanhoAlocadoDe(e.primeiroCluster, e.tamanhoEmBytes);
            if (e.ehDiretorio) {
                // A especificacao exige DIR_FileSize igual a zero em diretorio:
                // o tamanho dele e o que a cadeia de clusters diz. Igualar os
                // dois deixa `slack()` em zero, que e a resposta certa - um
                // diretorio nao tem fragmentacao interna, ele usa o cluster
                // inteiro como tabela.
                e.tamanhoEmBytes = e.tamanhoAlocadoEmBytes;
            }

            e.apagada = apagada;
            e.residente = false;        // na FAT nada e residente na entrada
            // Identidade de uma entrada da FAT: o par (cluster do diretorio
            // pai, indice da entrada). Diferente do NTFS, a FAT nao tem numero
            // de registro - a entrada E a sua posicao.
            e.idDoPai = clusterDoDiretorio;
            e.idInterno = (static_cast<std::uint64_t>(clusterDoDiretorio) << 32) |
                          indice;

            // ORIGEM NO DISCO CRU: e isto que permite ao editor hexadecimal
            // pular para os 32 bytes que descrevem o arquivo. Aponta para a
            // entrada CURTA, que e a autoritativa; as entradas LFN, quando ha,
            // ficam imediatamente antes dela.
            e.origemLba = baseLba + static_cast<Lba>(static_cast<std::uint64_t>(off) /
                                                     bytesPorSetor);
            e.origemOffset = static_cast<std::uint32_t>(
                static_cast<std::uint64_t>(off) % bytesPorSetor);
            e.tamanhoDaEntrada = static_cast<std::uint32_t>(kTamanhoDaEntrada);

            saida.push_back(std::move(e));
        }
        if (fimDoDiretorio) break;
    }
    return saida;
}

// ---------------------------------------------------------------------------
// A raiz e o rotulo
// ---------------------------------------------------------------------------

EntradaDeDiretorio VolumeFAT32::entradaDaRaiz() const {
    // O diretorio raiz da FAT32 nao tem entrada de diretorio em lugar algum:
    // ele e apontado pelo campo BPB_RootClus do setor de boot. Esta entrada e
    // SINTETICA, montada para que a camada 4 trate a raiz com o mesmo codigo
    // dos demais diretorios. Por isso `origemLba` aponta para o setor de boot:
    // e ali, e nao numa entrada de 32 bytes, que a raiz esta descrita.
    EntradaDeDiretorio e;
    e.nome = "\\";
    e.nomeCurto = "\\";
    e.caminho = "\\";
    e.ehDiretorio = true;
    e.atributos.diretorio = true;
    e.atributos.deSistema = true;
    e.criacao = "-";
    e.ultimaModificacao = "-";
    e.ultimoAcesso = "-";
    e.modificacaoDoRegistro = "-";
    e.primeiroCluster = bpb_.clusterDaRaiz;
    e.idInterno = bpb_.clusterDaRaiz;
    e.idDoPai = bpb_.clusterDaRaiz;   // a raiz e pai de si mesma
    e.origemLba = 0;
    e.origemOffset = 44;              // BPB_RootClus
    e.tamanhoDaEntrada = 4;
    return e;
}

std::optional<std::string> VolumeFAT32::rotuloDoDiretorioRaiz() {
    // O rotulo autoritativo e a entrada de atributo 0x08 do diretorio raiz, nao
    // o BS_VolLab do setor de boot: o Windows atualiza a entrada e, em varias
    // versoes, esquece de atualizar a copia do BPB. Quando os dois discordam, o
    // que o usuario ve no Explorer e este.
    const auto cadeia = cadeiaDe(bpb_.clusterDaRaiz);
    for (const Cluster c : cadeia.clusters) {
        const auto dados = volume_->ler(lbaDoCluster(c), bpb_.setoresPorCluster,
                                        Prioridade::Interativa);
        for (std::size_t off = 0; off + kTamanhoDaEntrada <= dados.size();
             off += kTamanhoDaEntrada) {
            const auto primeiroByte = byteEm(dados, off);
            if (primeiroByte == kFimDoDiretorio) return std::nullopt;
            if (primeiroByte == kMarcaDeApagado) continue;
            const auto atributos = static_cast<std::uint8_t>(
                byteEm(dados, off + kDirAttr) & kMascaraDeAtributos);
            if (atributos == kAtrNomeLongo) continue;
            if ((atributos & kAtrRotuloDeVolume) == 0) continue;
            auto texto = nomeCurtoLegivel(dados, off + kDirName, false, true);
            if (texto.empty()) return std::nullopt;
            return texto;
        }
    }
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// Resolucao de caminho: nome -> posicao, lendo o disco em cada passo
// ---------------------------------------------------------------------------

std::optional<Cluster> VolumeFAT32::clusterDoCaminho(const std::string& caminho) {
    // A traducao de NOME para POSICAO e feita um nivel por vez, lendo o
    // diretorio de cada passo do disco. Nao ha atalho possivel: a FAT nao tem
    // indice de caminho completo, so a tabela de simbolos de cada diretorio.
    // E a razao de a resolucao de "\a\b\c" custar tres leituras de diretorio.
    std::vector<Cluster> pilha{bpb_.clusterDaRaiz};
    for (const auto& parte : partesDoCaminho(caminho)) {
        if (parte == ".") continue;
        if (parte == "..") {
            // ".." nao e lido da entrada de diretorio de proposito: a entrada
            // ".." de um subdiretorio da raiz guarda cluster ZERO, nao o numero
            // do cluster da raiz, e seguir o campo cru levaria a lugar nenhum.
            if (pilha.size() > 1) pilha.pop_back();
            continue;
        }
        const auto entradas = lerDiretorio(pilha.back(), "", false);
        bool achou = false;
        for (const auto& e : entradas) {
            if (!e.ehDiretorio) continue;
            if (mesmoNome(e.nome, parte) || mesmoNome(e.nomeCurto, parte)) {
                if (e.primeiroCluster < kPrimeiroClusterDeDados) return std::nullopt;
                pilha.push_back(e.primeiroCluster);
                achou = true;
                break;
            }
        }
        if (!achou) return std::nullopt;
    }
    return pilha.back();
}

std::vector<EntradaDeDiretorio> VolumeFAT32::listar(const std::string& caminho,
                                                    bool incluirApagados) {
    const auto cluster = clusterDoCaminho(caminho);
    if (!cluster) return {};

    // O caminho que vai em cada entrada e NORMALIZADO para a forma com "\",
    // independente de como o chamador escreveu, para que o caminho devolvido
    // possa ser realimentado em `localizar` sem surpresa.
    std::string normalizado = "\\";
    for (const auto& parte : partesDoCaminho(caminho)) {
        if (parte == ".") continue;
        if (parte == "..") {
            const auto barra = normalizado.rfind('\\');
            normalizado = barra == 0 ? "\\" : normalizado.substr(0, barra);
            continue;
        }
        normalizado = juntar(normalizado, parte);
    }
    return lerDiretorio(*cluster, normalizado, incluirApagados);
}

std::optional<EntradaDeDiretorio> VolumeFAT32::localizar(const std::string& caminho) {
    const auto partes = partesDoCaminho(caminho);
    if (partes.empty()) return entradaDaRaiz();          // "\" ou "/"

    // O ultimo componente pode ser arquivo, e arquivo nao se abre como
    // diretorio: a busca dele e feita na listagem do PAI. E o mesmo que a
    // chamada OPEN faz num nucleo real - resolve o caminho ate o diretorio e
    // procura o nome na tabela de simbolos dele.
    std::string caminhoDoPai;
    for (std::size_t i = 0; i + 1 < partes.size(); ++i) {
        caminhoDoPai += "\\" + partes[i];
    }
    if (caminhoDoPai.empty()) caminhoDoPai = "\\";

    const auto& alvo = partes.back();
    if (alvo == ".") return localizar(caminhoDoPai);
    if (alvo == "..") {
        const auto barra = caminhoDoPai.rfind('\\');
        return localizar(barra == 0 ? "\\" : caminhoDoPai.substr(0, barra));
    }

    const auto cluster = clusterDoCaminho(caminhoDoPai);
    if (!cluster) return std::nullopt;

    // Inclui os apagados na busca: `localizar` de um caminho apagado e
    // justamente o que a demonstracao de recuperacao precisa. Quem nao quer o
    // apagado confere o campo `apagada`.
    for (auto& e : lerDiretorio(*cluster, caminhoDoPai, true)) {
        if (mesmoNome(e.nome, alvo) || mesmoNome(e.nomeCurto, alvo)) {
            return e;
        }
    }
    return std::nullopt;
}

}  // namespace disco
