// ---------------------------------------------------------------------------
// src/cli/comandos_arquivos.cpp  -  comandos da camada 3
//
// Todos estes comandos sao escritos contra a interface `SistemaDeArquivos` e
// NAO sabem se o volume e FAT32 ou NTFS. Isso nao e elegancia gratuita: e a
// demonstracao de que as perguntas da unidade de gerencia de arquivos vem do
// CONCEITO de sistema de arquivos, e nao da estrutura de disco de um deles.
//
// O mesmo `clusters` imprime a cadeia encadeada da FAT e os data runs do NTFS;
// o mesmo `livres` imprime o bitmap do NTFS e a FAT, convertidos para as tres
// representacoes que os slides apresentam.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "disco/cli/comando.hpp"

namespace disco::cli {
namespace {

/// Abre o alvo e monta o volume, operacao comum a todos os comandos daqui.
struct Contexto {
    PilhaDeDispositivos pilha;
    VolumeAberto volume;
};

[[nodiscard]] Contexto abrirEMontar(const Argumentos& args) {
    Contexto c;
    c.pilha = abrirAlvo(args);
    c.volume = montarDaLinhaDeComando(args, c.pilha);
    return c;
}

[[nodiscard]] std::string caminhoPedido(const Argumentos& args, std::size_t indice,
                                        const std::string& padrao) {
    return args.posicionais.size() > indice ? args.posicionais[indice] : padrao;
}

// ---------------------------------------------------------------------------
// info: resumo do volume e o setor de boot campo a campo
// ---------------------------------------------------------------------------
int comandoVolume(const Argumentos& args) {
    auto c = abrirEMontar(args);
    const auto& v = c.volume.sistema->info();

    std::printf("sistema de arquivos ........ %s\n", v.sistemaDeArquivos.c_str());
    std::printf("rotulo ..................... %s\n",
                v.rotulo.empty() ? "(sem rotulo)" : v.rotulo.c_str());
    std::printf("numero de serie ............ %s\n", v.numeroDeSerie.c_str());
    std::printf("bytes por setor ............ %zu\n", v.bytesPorSetor);
    std::printf("setores por cluster ........ %u\n", v.setoresPorCluster);
    std::printf("bytes por cluster .......... %u (%s)\n", v.bytesPorCluster,
                tamanhoLegivel(v.bytesPorCluster).c_str());
    std::printf("total de setores ........... %llu\n",
                static_cast<unsigned long long>(v.totalDeSetores));
    std::printf("total de clusters .......... %llu\n",
                static_cast<unsigned long long>(v.totalDeClusters));
    std::printf("primeiro cluster de dados .. %llu (LBA %llu)\n",
                static_cast<unsigned long long>(v.primeiroClusterDeDados),
                static_cast<unsigned long long>(v.primeiroSetorDeDados));
    std::printf("esquema de alocacao ........ %s\n", nomeDoEsquema(v.esquema));

    // A conta que traduz endereco logico em fisico. E o relocador da MMU da
    // unidade de gerencia de memoria, aplicado ao disco.
    std::printf(
        "\ntraducao de endereco (logico -> fisico)\n"
        "  LBA = %llu + (cluster - %llu) x %u\n",
        static_cast<unsigned long long>(v.primeiroSetorDeDados),
        static_cast<unsigned long long>(v.primeiroClusterDeDados),
        v.setoresPorCluster);

    if (!v.estruturas.empty()) {
        std::printf("\nestruturas internas do volume\n");
        std::printf("  %-22s %14s %14s %-6s %s\n", "nome", "primeiro LBA", "setores",
                    "vital", "descricao");
        for (const auto& e : v.estruturas) {
            std::printf("  %-22s %14llu %14llu %-6s %s\n", e.nome.c_str(),
                        static_cast<unsigned long long>(e.primeiroSetor),
                        static_cast<unsigned long long>(e.quantidadeDeSetores),
                        e.vital ? "sim" : "nao", e.descricao.c_str());
        }
        std::printf("\n  As faixas marcadas como vitais sao recusadas pela camada 1\n"
                    "  quando se tenta escrever nelas.\n");
    }

    if (!v.camposDoSetorDeBoot.empty()) {
        std::printf("\nsetor de boot, campo a campo\n");
        std::printf("  %-24s %8s %6s %-22s %s\n", "campo", "offset", "bytes", "valor",
                    "observacao");
        for (const auto& campo : v.camposDoSetorDeBoot) {
            std::printf("  %-24s %8u %6u %-22s %s\n", campo.nome.c_str(), campo.offset,
                        campo.tamanho, campo.valor.c_str(), campo.observacao.c_str());
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// ls: o diretorio como tabela de simbolos nome -> posicao
// ---------------------------------------------------------------------------
int comandoLs(const Argumentos& args) {
    auto c = abrirEMontar(args);
    const std::string caminho = caminhoPedido(args, 1, "\\");
    const bool apagados = args.temOpcao("apagados") || args.temOpcao("a");

    const auto entradas = c.volume.sistema->listar(caminho, apagados);
    std::printf("%s  (%zu entrada%s)\n\n", caminho.c_str(), entradas.size(),
                entradas.size() == 1 ? "" : "s");

    std::printf("%-10s %14s %12s %10s %-20s %14s %s\n", "atributos", "tamanho",
                "cluster", "registro", "modificacao", "origem (LBA)", "nome");

    for (const auto& e : entradas) {
        char marca[4] = "   ";
        if (e.apagada) marca[0] = 'x';         // entrada marcada como apagada
        if (e.residente) marca[1] = 'r';       // conteudo dentro do registro MFT

        std::printf("%-10s %14llu %12llu %10llu %-20.20s %14llu %s%s%s\n",
                    e.atributos.texto().c_str(),
                    static_cast<unsigned long long>(e.tamanhoEmBytes),
                    static_cast<unsigned long long>(e.primeiroCluster),
                    static_cast<unsigned long long>(e.idInterno),
                    e.ultimaModificacao.c_str(),
                    static_cast<unsigned long long>(e.origemLba), marca,
                    e.nome.c_str(), e.ehDiretorio ? "\\" : "");
    }

    if (args.temOpcao("mostrar-passos")) {
        std::printf(
            "\nCada entrada acima foi lida do setor indicado na coluna 'origem',\n"
            "no deslocamento registrado internamente. Nenhuma chamada ao sistema\n"
            "de arquivos do Windows foi usada: o nome foi traduzido em posicao\n"
            "pelo proprio programa, que e a definicao de diretorio como tabela\n"
            "de simbolos.\n");
    }
    std::printf("\nlegenda: x = entrada apagada, r = conteudo residente\n");
    return 0;
}

// ---------------------------------------------------------------------------
// clusters: a lista de clusters de um arquivo, e a fragmentacao
// ---------------------------------------------------------------------------
int comandoClusters(const Argumentos& args) {
    if (args.posicionais.size() < 2) {
        throw std::invalid_argument("uso: clusters <alvo> <caminho> [--particao=N]");
    }
    auto c = abrirEMontar(args);
    const std::string caminho = args.posicionais[1];

    const auto entrada = c.volume.sistema->localizar(caminho);
    if (!entrada) throw ErroDeEstrutura("nao encontrado: " + caminho);

    const auto& v = c.volume.sistema->info();
    const auto faixas = c.volume.sistema->faixasDe(*entrada);
    const auto fragmentos = c.volume.sistema->quantidadeDeFragmentos(*entrada);

    std::printf("%s\n", entrada->caminho.c_str());
    std::printf("  tamanho .................. %llu bytes (%s)\n",
                static_cast<unsigned long long>(entrada->tamanhoEmBytes),
                tamanhoLegivel(entrada->tamanhoEmBytes).c_str());
    std::printf("  alocado .................. %llu bytes (%s)\n",
                static_cast<unsigned long long>(entrada->tamanhoAlocadoEmBytes),
                tamanhoLegivel(entrada->tamanhoAlocadoEmBytes).c_str());
    std::printf("  esquema de alocacao ...... %s\n", nomeDoEsquema(v.esquema));
    std::printf("  faixas ................... %zu\n", faixas.size());
    std::printf("  fragmentos ............... %zu%s\n", fragmentos,
                fragmentos > 1 ? "  (arquivo FRAGMENTADO)" : "  (contiguo)");
    if (entrada->residente) {
        std::printf("  conteudo ................. RESIDENTE no registro MFT - o\n"
                    "                             arquivo e pequeno demais para\n"
                    "                             valer um cluster proprio\n");
    }

    // As tres colunas pedidas: cluster logico, LBA fisico e deslocamento no
    // arquivo. E a traducao de endereco feita explicita, linha por linha.
    std::printf("\n%-14s %-14s %16s %14s %s\n", "cluster", "LBA", "offset no arq.",
                "bytes", "observacao");
    std::uint64_t offset = 0;
    for (std::size_t i = 0; i < faixas.size(); ++i) {
        const auto& f = faixas[i];
        const std::uint64_t bytes = f.quantidadeDeClusters * v.bytesPorCluster;

        std::string observacao;
        if (f.esparsa) {
            observacao = "buraco esparso (nao ocupa disco)";
        } else if (i > 0 && !faixas[i - 1].esparsa &&
                   f.primeiroCluster != faixas[i - 1].ultimoCluster() + 1) {
            observacao = "descontinuidade: salto no disco";
        }

        if (f.quantidadeDeClusters == 1) {
            std::printf("%-14llu %-14llu %16llu %14llu %s\n",
                        static_cast<unsigned long long>(f.primeiroCluster),
                        static_cast<unsigned long long>(
                            f.esparsa ? 0 : c.volume.sistema->lbaDoCluster(f.primeiroCluster)),
                        static_cast<unsigned long long>(offset),
                        static_cast<unsigned long long>(bytes), observacao.c_str());
        } else {
            char faixaCluster[40];
            char faixaLba[40];
            std::snprintf(faixaCluster, sizeof faixaCluster, "%llu-%llu",
                          static_cast<unsigned long long>(f.primeiroCluster),
                          static_cast<unsigned long long>(f.ultimoCluster()));
            if (f.esparsa) {
                std::snprintf(faixaLba, sizeof faixaLba, "%s", "-");
            } else {
                std::snprintf(faixaLba, sizeof faixaLba, "%llu-%llu",
                              static_cast<unsigned long long>(
                                  c.volume.sistema->lbaDoCluster(f.primeiroCluster)),
                              static_cast<unsigned long long>(
                                  c.volume.sistema->lbaDoCluster(f.ultimoCluster()) +
                                  v.setoresPorCluster - 1));
            }
            std::printf("%-14s %-14s %16llu %14llu %s\n", faixaCluster, faixaLba,
                        static_cast<unsigned long long>(offset),
                        static_cast<unsigned long long>(bytes), observacao.c_str());
        }
        offset += bytes;
    }

    // Fragmentacao interna: o desperdicio do ultimo cluster.
    const auto slack = entrada->slack();
    if (entrada->tamanhoAlocadoEmBytes > 0) {
        std::printf(
            "\nfragmentacao interna (slack space)\n"
            "  alocado - usado = %llu - %llu = %llu bytes (%s)\n"
            "  Esse espaco esta reservado ao arquivo e nao pode ser usado por\n"
            "  outro: um cluster nunca pertence a dois arquivos. Com cluster de\n"
            "  %s, o desperdicio medio por arquivo e de meio cluster.\n",
            static_cast<unsigned long long>(entrada->tamanhoAlocadoEmBytes),
            static_cast<unsigned long long>(entrada->tamanhoEmBytes),
            static_cast<unsigned long long>(slack), tamanhoLegivel(slack).c_str(),
            tamanhoLegivel(v.bytesPorCluster).c_str());
    }
    return 0;
}

// ---------------------------------------------------------------------------
// cat: o conteudo, lido seguindo a alocacao
// ---------------------------------------------------------------------------
int comandoCat(const Argumentos& args) {
    if (args.posicionais.size() < 2) {
        throw std::invalid_argument("uso: cat <alvo> <caminho> [--hex] [-n bytes]");
    }
    auto c = abrirEMontar(args);
    const auto entrada = c.volume.sistema->localizar(args.posicionais[1]);
    if (!entrada) throw ErroDeEstrutura("nao encontrado: " + args.posicionais[1]);

    const auto limite = static_cast<std::uint64_t>(args.opcaoNumero("n", 0));
    const auto dados = c.volume.sistema->ler(*entrada, 0, limite);

    if (args.temOpcao("hex")) {
        std::fputs(formatarHexdump(dados).c_str(), stdout);
    } else {
        std::fwrite(dados.data(), 1, dados.size(), stdout);
    }
    return 0;
}

// ---------------------------------------------------------------------------
// dono: a pergunta inversa - de quem e este cluster?
// ---------------------------------------------------------------------------
int comandoDono(const Argumentos& args) {
    if (args.posicionais.size() < 2) {
        throw std::invalid_argument("uso: dono <alvo> <cluster> [--particao=N]");
    }
    auto c = abrirEMontar(args);
    const auto cluster = static_cast<Cluster>(Argumentos::numero(args.posicionais[1]));

    std::printf("varrendo a tabela de arquivos do volume...\n");
    std::uint64_t ultimo = 0;
    const auto dono = c.volume.sistema->donoDoCluster(
        cluster, [&ultimo](std::uint64_t feitos, std::uint64_t totais) {
            // Progresso a cada 5%: a varredura percorre a tabela inteira, e num
            // volume grande isso leva tempo. E o trabalho que justifica a
            // execucao concorrente na interface grafica.
            if (totais > 0 && feitos * 20 / totais != ultimo) {
                ultimo = feitos * 20 / totais;
                std::printf("\r  %3llu%%", 100 * feitos / totais);
                std::fflush(stdout);
            }
            return true;
        });
    std::printf("\r        \r");

    const auto& v = c.volume.sistema->info();
    std::printf("cluster %llu  ->  LBA %llu\n",
                static_cast<unsigned long long>(cluster),
                static_cast<unsigned long long>(c.volume.sistema->lbaDoCluster(cluster)));

    if (dono.livre) {
        std::printf("  estado ................... LIVRE\n");
    } else if (dono.reservado) {
        std::printf("  estado ................... reservado pelo proprio sistema de arquivos\n");
        std::printf("  estrutura ................ %s\n", dono.estrutura.c_str());
    } else if (dono.arquivo) {
        std::printf("  estado ................... em uso\n");
        std::printf("  arquivo .................. %s\n", dono.arquivo->caminho.c_str());
        std::printf("  registro / entrada ....... %llu\n",
                    static_cast<unsigned long long>(dono.arquivo->idInterno));
        std::printf("  offset no arquivo ........ %llu de %llu bytes\n",
                    static_cast<unsigned long long>(dono.offsetNoArquivo),
                    static_cast<unsigned long long>(dono.arquivo->tamanhoEmBytes));
    } else {
        std::printf("  estado ................... em uso, dono nao identificado\n");
    }
    (void)v;
    return 0;
}

// ---------------------------------------------------------------------------
// livres: o espaco livre nas TRES representacoes dos slides
// ---------------------------------------------------------------------------
int comandoLivres(const Argumentos& args) {
    auto c = abrirEMontar(args);
    const auto& v = c.volume.sistema->info();
    const auto livre = c.volume.sistema->espacoLivre();

    const char* nativa = "?";
    switch (livre.nativa) {
        case EspacoLivre::Representacao::Bitmap:            nativa = "bitmap"; break;
        case EspacoLivre::Representacao::ListaEncadeada:    nativa = "lista encadeada"; break;
        case EspacoLivre::Representacao::TabelaDeSegmentos: nativa = "tabela de segmentos"; break;
    }

    std::printf("volume ..................... %s\n", v.sistemaDeArquivos.c_str());
    std::printf("total de clusters .......... %llu (%s)\n",
                static_cast<unsigned long long>(livre.totalDeClusters),
                tamanhoLegivel(livre.totalDeClusters * v.bytesPorCluster).c_str());
    std::printf("ocupados ................... %llu (%s)\n",
                static_cast<unsigned long long>(livre.clustersOcupados),
                tamanhoLegivel(livre.clustersOcupados * v.bytesPorCluster).c_str());
    std::printf("livres ..................... %llu (%s, %.2f%%)\n",
                static_cast<unsigned long long>(livre.clustersLivres),
                tamanhoLegivel(livre.clustersLivres * v.bytesPorCluster).c_str(),
                100.0 * livre.fracaoLivre());
    if (livre.clustersDefeituosos > 0) {
        std::printf("defeituosos ................ %llu\n",
                    static_cast<unsigned long long>(livre.clustersDefeituosos));
    }
    if (livre.clustersReservados > 0) {
        std::printf("reservados ................. %llu\n",
                    static_cast<unsigned long long>(livre.clustersReservados));
    }

    std::printf(
        "\nOs slides apresentam tres formas de anotar o espaco livre. Este\n"
        "volume usa nativamente a forma '%s' (%s). As tres\n"
        "formas abaixo descrevem exatamente o MESMO espaco: a conversao entre\n"
        "elas e o que mostra que sao representacoes, nao informacoes distintas.\n",
        nativa, livre.onde.c_str());

    // 1. Bitmap
    std::printf("\n1. BITMAP - um bit por cluster (0 livre, 1 ocupado)\n");
    std::printf("   tamanho da estrutura .... %llu bits = %s\n",
                static_cast<unsigned long long>(livre.totalDeClusters),
                tamanhoLegivel((livre.totalDeClusters + 7) / 8).c_str());
    std::printf("   custo ................... constante, independe da ocupacao\n");

    // 2. Lista encadeada
    std::printf("\n2. LISTA ENCADEADA - cada bloco livre aponta o proximo\n");
    std::printf("   elos .................... %llu\n",
                static_cast<unsigned long long>(livre.clustersLivres));
    std::printf("   custo ................... cresce com o espaco LIVRE; achar N\n");
    std::printf("                             blocos exige percorrer N elos\n");

    // 3. Tabela de segmentos
    std::printf("\n3. TABELA DE SEGMENTOS - (primeiro cluster, quantidade)\n");
    std::printf("   segmentos ............... %zu\n", livre.segmentosLivres.size());
    std::printf("   maior segmento .......... %llu clusters (%s)\n",
                static_cast<unsigned long long>(livre.maiorSegmentoLivre()),
                tamanhoLegivel(livre.maiorSegmentoLivre() * v.bytesPorCluster).c_str());
    std::printf("   custo ................... cresce com a FRAGMENTACAO do espaco\n");
    std::printf("                             livre, nao com o tamanho dele\n");

    // O numero que importa de verdade para quem vai gravar.
    std::printf(
        "\nConsequencia pratica: ha %s livres, mas o maior arquivo CONTIGUO que\n"
        "ainda cabe e de %s. Com alocacao contigua, e esse o limite - nao o\n"
        "espaco livre total. E a fragmentacao externa dos slides.\n",
        tamanhoLegivel(livre.clustersLivres * v.bytesPorCluster).c_str(),
        tamanhoLegivel(livre.maiorSegmentoLivre() * v.bytesPorCluster).c_str());

    if (args.temOpcao("segmentos")) {
        std::printf("\n%-16s %-16s %s\n", "primeiro cluster", "quantidade", "tamanho");
        for (const auto& s : livre.segmentosLivres) {
            std::printf("%-16llu %-16llu %s\n",
                        static_cast<unsigned long long>(s.primeiroCluster),
                        static_cast<unsigned long long>(s.quantidadeDeClusters),
                        tamanhoLegivel(s.quantidadeDeClusters * v.bytesPorCluster).c_str());
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// metadados: os arquivos do proprio sistema de arquivos
// ---------------------------------------------------------------------------
int comandoMetadados(const Argumentos& args) {
    auto c = abrirEMontar(args);
    const auto itens = c.volume.sistema->metadados();

    std::printf("metadados de %s\n\n", c.volume.sistema->info().sistemaDeArquivos.c_str());
    std::printf("%10s %14s %14s %s\n", "registro", "tamanho", "cluster", "nome");
    for (const auto& m : itens) {
        std::printf("%10llu %14llu %14llu %s\n",
                    static_cast<unsigned long long>(m.idInterno),
                    static_cast<unsigned long long>(m.tamanhoEmBytes),
                    static_cast<unsigned long long>(m.primeiroCluster), m.nome.c_str());
    }
    std::printf(
        "\nNo NTFS tudo e arquivo, inclusive a propria tabela de arquivos: a MFT\n"
        "se descreve no registro 0. O $LogFile e o journal da unidade de\n"
        "gerencia de arquivos, e o $Bitmap e o mapa de ocupacao.\n");
    return 0;
}

// ---------------------------------------------------------------------------
// Registro
// ---------------------------------------------------------------------------
const RegistraComando regVolume{{
    "volume",
    "resumo do volume montado e o setor de boot campo a campo",
    "volume <alvo> [--particao=N]",
    comandoVolume,
}};

const RegistraComando regLs{{
    "ls",
    "lista um diretorio lendo as estruturas direto do disco",
    "ls <alvo> [caminho] [--particao=N] [--apagados] [--mostrar-passos]",
    comandoLs,
}};

const RegistraComando regClusters{{
    "clusters",
    "clusters de um arquivo, com LBA, fragmentacao e slack",
    "clusters <alvo> <caminho> [--particao=N]",
    comandoClusters,
}};

const RegistraComando regCat{{
    "cat",
    "conteudo de um arquivo, seguindo a alocacao",
    "cat <alvo> <caminho> [--hex] [-n bytes] [--particao=N]",
    comandoCat,
}};

const RegistraComando regDono{{
    "dono",
    "de qual arquivo e um cluster (a pergunta inversa)",
    "dono <alvo> <cluster> [--particao=N]",
    comandoDono,
}};

const RegistraComando regLivres{{
    "livres",
    "espaco livre nas tres representacoes dos slides",
    "livres <alvo> [--particao=N] [--segmentos]",
    comandoLivres,
}};

const RegistraComando regMetadados{{
    "metadados",
    "os arquivos de metadados do proprio sistema de arquivos",
    "metadados <alvo> [--particao=N]",
    comandoMetadados,
}};

}  // namespace
}  // namespace disco::cli
