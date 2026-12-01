// ---------------------------------------------------------------------------
// src/cli/comandos_buscar.cpp  -  buscar
//
// Procura bytes nos setores do alvo:
//
//      disco-cli buscar demo.img 55 AA                     assinatura de boot
//      disco-cli buscar demo.img --texto="Linha 001"       texto ASCII
//      disco-cli buscar demo.img --texto=relatorio --ignorar-caixa
//      disco-cli buscar disco.img --texto=Notas --utf16    nome NTFS/FAT longo
//      disco-cli buscar demo.img --texto=Linha --particao=1 --max=5
//
// Com --particao=N a busca fica dentro da particao e, como o volume e
// montado, cada ocorrencia ganha a resposta da PERGUNTA INVERSA: de que
// arquivo e aquele setor (`donoDoCluster`), ou se ele esta livre - um dado
// achado em cluster livre e resto de arquivo apagado - ou numa estrutura do
// proprio sistema de arquivos (FAT, MFT, diretorio).
//
// Codigo de saida: 0 se achou alguma coisa, 1 se nao achou (como o grep), 2
// em erro.
// ---------------------------------------------------------------------------
#include <chrono>
#include <cstdio>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>

#include "disco/cli/comando.hpp"
#include "disco/dispositivo/busca.hpp"
#include "disco/nucleo/diario.hpp"
#include "disco/particao/tabela_particoes.hpp"

namespace disco::cli {
namespace {

/// O contexto da ocorrencia em hexdump, com ^^ sob os bytes encontrados.
void imprimirContexto(const OcorrenciaDaBusca& o, std::size_t tamanhoDoPadrao) {
    constexpr std::size_t kLargura = 16;
    const auto texto = formatarHexdump(o.contexto, o.inicioDoContexto, kLargura);
    const std::size_t primeiro = static_cast<std::size_t>(o.offsetAbsoluto - o.inicioDoContexto);
    std::size_t linhaInicio = 0;
    std::size_t indiceDaLinha = 0;
    while (linhaInicio < texto.size()) {
        const auto fim = texto.find('\n', linhaInicio);
        const auto linha = texto.substr(linhaInicio, fim - linhaInicio);
        std::printf("    %s\n", linha.c_str());
        // Marca sob os bytes da ocorrencia nesta linha (mesma geometria do
        // `editar`: 12 colunas de deslocamento, 3 por byte, um espaco no meio).
        std::string marca(12 + kLargura * 3 + 1, ' ');
        bool marcou = false;
        for (std::size_t j = 0; j < kLargura; ++j) {
            const std::size_t i = indiceDaLinha * kLargura + j;
            if (i >= primeiro && i < primeiro + tamanhoDoPadrao && i < o.contexto.size()) {
                const auto col = 12 + j * 3 + (j >= kLargura / 2 ? 1 : 0);
                marca[col] = '^';
                marca[col + 1] = '^';
                marcou = true;
            }
        }
        if (marcou) {
            while (!marca.empty() && marca.back() == ' ') marca.pop_back();
            std::printf("    %s\n", marca.c_str());
        }
        if (fim == std::string::npos) break;
        linhaInicio = fim + 1;
        ++indiceDaLinha;
    }
}

/// De quem e o byte achado, dentro do volume montado. `cache` evita varrer o
/// sistema de arquivos de novo para o mesmo cluster.
std::string donoDoSetor(SistemaDeArquivos& fs, Lba lbaNoVolume, std::size_t offsetNoSetor,
                        std::map<Cluster, DonoDoCluster>& cache) {
    const auto& info = fs.info();
    if (lbaNoVolume < info.primeiroSetorDeDados) {
        for (const auto& e : info.estruturas) {
            if (lbaNoVolume >= e.primeiroSetor &&
                lbaNoVolume < e.primeiroSetor + e.quantidadeDeSetores) {
                return "area do sistema de arquivos: " + e.nome;
            }
        }
        return "area do sistema de arquivos (antes da area de dados)";
    }
    const Cluster cluster = fs.clusterDoLba(lbaNoVolume);
    auto it = cache.find(cluster);
    if (it == cache.end()) it = cache.emplace(cluster, fs.donoDoCluster(cluster)).first;
    const DonoDoCluster& dono = it->second;

    std::string texto = "cluster " + std::to_string(cluster) + ": ";
    if (dono.livre) {
        texto += "LIVRE - o dado esta num cluster que o sistema de arquivos nao usa "
                 "(resto de arquivo apagado?)";
    } else if (dono.reservado) {
        texto += "estrutura " + dono.estrutura;
    } else if (dono.arquivo) {
        // O byte achado, contado desde o inicio do ARQUIVO: inicio do cluster
        // no arquivo + setores dentro do cluster + byte dentro do setor.
        const std::uint64_t noCluster =
            (lbaNoVolume - fs.lbaDoCluster(cluster)) * info.bytesPorSetor + offsetNoSetor;
        const std::uint64_t noArquivo = dono.offsetNoArquivo + noCluster;
        texto += dono.arquivo->caminho + (dono.arquivo->apagada ? " (APAGADO)" : "") +
                 ", byte " + std::to_string(noArquivo) + " do arquivo";
        if (noArquivo >= dono.arquivo->tamanhoEmBytes) {
            texto += " - ALEM do tamanho (" + std::to_string(dono.arquivo->tamanhoEmBytes) +
                     " bytes): SLACK do ultimo cluster, invisivel ao ler o arquivo";
        }
    } else {
        texto += "ocupado, sem dono encontrado";
    }
    return texto;
}

int comandoBuscar(const Argumentos& argsOriginais) {
    if (argsOriginais.posicionais.empty()) {
        throw std::invalid_argument(
            "uso: buscar <alvo> <bytes em hex> | --texto=TEXTO [--utf16] [--ignorar-caixa] "
            "[--particao=N] [--lba=N] [-n setores] [--max=N] [--sem-dono]");
    }
    Argumentos args = argsOriginais;
    args.opcoes.erase("escrita");   // buscar nunca grava

    // O padrao: bytes em hexadecimal (posicionais depois do alvo) ou texto.
    std::vector<std::byte> padrao;
    std::string descricaoDoPadrao;
    if (args.temOpcao("texto")) {
        const std::string texto = args.opcao("texto");
        // So "--texto" sem valor e erro; "--texto=1" procura o texto "1".
        if (args.opcaoSemValor("texto") || texto.empty()) {
            throw std::invalid_argument("--texto precisa de um valor: --texto=\"Linha 001\"");
        }
        if (args.temOpcao("utf16")) {
            padrao = textoEmUtf16(texto);
            descricaoDoPadrao = "texto \"" + texto + "\" em UTF-16LE";
        } else {
            padrao.assign(reinterpret_cast<const std::byte*>(texto.data()),
                          reinterpret_cast<const std::byte*>(texto.data()) + texto.size());
            descricaoDoPadrao = "texto \"" + texto + "\"";
        }
    } else {
        if (args.posicionais.size() < 2) {
            throw std::invalid_argument("informe os bytes (\"55 AA\") ou --texto=TEXTO");
        }
        std::string hex;
        for (std::size_t i = 1; i < args.posicionais.size(); ++i) hex += args.posicionais[i] + " ";
        padrao = bytesDoHexadecimal(hex);
        descricaoDoPadrao = "bytes " + hex;
        while (!descricaoDoPadrao.empty() && descricaoDoPadrao.back() == ' ') {
            descricaoDoPadrao.pop_back();
        }
    }
    const bool ignorarCaixa = args.temOpcao("ignorar-caixa");
    if (ignorarCaixa) descricaoDoPadrao += ", sem distinguir maiusculas";

    const auto pilha = abrirAlvo(args);
    Dispositivo& meio = *pilha.meio;

    // A faixa: o alvo inteiro ou a particao; --lba e -n dentro dela.
    OpcoesDaBusca opcoes;
    opcoes.ignorarCaixa = ignorarCaixa;
    opcoes.maximoDeOcorrencias = static_cast<std::size_t>(args.opcaoNumero("max", 20));
    Lba inicio = 0;
    std::uint64_t quantidade = meio.totalDeSetores();
    std::string faixa = "alvo inteiro";
    std::optional<Particao> particao;
    VolumeAberto volume;
    const auto numero = args.opcaoNumero("particao", args.opcaoNumero("p", 0));
    if (numero != 0) {
        particao = lerTabelaDeParticoes(*pilha.topo).particaoNumero(static_cast<int>(numero));
        if (!particao) {
            throw ErroDeEstrutura("a particao " + std::to_string(numero) +
                                  " nao existe neste alvo (veja 'particoes')");
        }
        inicio = particao->primeiroSetor;
        quantidade = particao->quantidadeDeSetores;
        faixa = "particao " + std::to_string(numero) + " (" + particao->tipoLegivel + ")";
        if (!args.temOpcao("sem-dono")) {
            try {
                volume = montarDaLinhaDeComando(args, pilha);
            } catch (const ErroDeEstrutura& e) {
                faixa += "; volume nao montado, sem o dono de cada setor: " +
                         std::string(e.what());
            }
        }
    }
    if (args.temOpcao("lba")) {
        const auto deslocamento = static_cast<std::uint64_t>(args.opcaoNumero("lba", 0));
        if (deslocamento >= quantidade) {
            throw std::out_of_range("--lba=" + std::to_string(deslocamento) +
                                    " passa do fim da faixa (" + std::to_string(quantidade) +
                                    " setores)");
        }
        inicio += deslocamento;
        quantidade -= deslocamento;
        faixa += ", a partir do setor " + std::to_string(deslocamento);
    }
    if (args.temOpcao("n")) {
        const auto pedidos = static_cast<std::uint64_t>(args.opcaoNumero("n", 1));
        if (pedidos == 0 || pedidos > quantidade) {
            throw std::out_of_range("-n " + std::to_string(pedidos) +
                                    " setores nao cabe na faixa (" + std::to_string(quantidade) +
                                    " setores)");
        }
        quantidade = pedidos;
    }
    opcoes.primeiroSetor = inicio;
    opcoes.setores = quantidade;

    std::printf("BUSCAR - %s\n", descricaoDoPadrao.c_str());
    std::printf("  alvo ..................... %s\n", args.posicionais[0].c_str());
    std::printf("  faixa .................... %s\n", faixa.c_str());
    std::printf("  setores .................. %llu a %llu (%llu)\n",
                static_cast<unsigned long long>(inicio),
                static_cast<unsigned long long>(inicio + quantidade - 1),
                static_cast<unsigned long long>(quantidade));

    const auto comeco = std::chrono::steady_clock::now();
    const auto resultado = buscarBytes(meio, padrao, opcoes);
    const double segundos =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - comeco).count();

    // Sem --particao, diz ao menos em que particao cada ocorrencia caiu.
    std::optional<TabelaDeParticoes> tabela;
    if (!particao) {
        try {
            tabela = lerTabelaDeParticoes(*pilha.topo);
        } catch (const std::exception&) {
        }
    }

    std::map<Cluster, DonoDoCluster> donos;
    std::size_t indice = 0;
    for (const auto& o : resultado.ocorrencias) {
        ++indice;
        std::printf("\n#%zu  LBA %llu, byte %zu do setor  (offset absoluto %llu = 0x%llX)\n",
                    indice, static_cast<unsigned long long>(o.setor), o.offsetNoSetor,
                    static_cast<unsigned long long>(o.offsetAbsoluto),
                    static_cast<unsigned long long>(o.offsetAbsoluto));
        if (volume.sistema && particao) {
            std::printf("    %s\n",
                        donoDoSetor(*volume.sistema, o.setor - particao->primeiroSetor,
                                    o.offsetNoSetor, donos)
                            .c_str());
        } else if (tabela) {
            for (const auto& p : tabela->particoes) {
                if (!p.estendida && o.setor >= p.primeiroSetor &&
                    o.setor < p.primeiroSetor + p.quantidadeDeSetores) {
                    std::printf("    particao %d (%s), setor %llu dela\n", p.numero,
                                p.tipoLegivel.c_str(),
                                static_cast<unsigned long long>(o.setor - p.primeiroSetor));
                }
            }
        }
        imprimirContexto(o, padrao.size());
    }

    const double bytes =
        static_cast<double>(resultado.setoresExaminados) * static_cast<double>(meio.bytesPorSetor());
    std::printf("\nresumo: %zu ocorrencia(s)%s em %llu setores (%.1f MiB) em %.2f s\n",
                resultado.ocorrencias.size(),
                resultado.chegouAoLimite ? " - LIMITE atingido, ha mais (use --max=N)" : "",
                static_cast<unsigned long long>(resultado.setoresExaminados),
                bytes / (1024.0 * 1024.0), segundos);
    std::printf(
        "\nO que o numero significa. A busca le SETORES, sem montar nada: acha o\n"
        "que o sistema de arquivos mostra e tambem o que ele nao mostra - texto de\n"
        "arquivo apagado em cluster livre, o resto de um arquivo antigo no slack\n"
        "do ultimo cluster. Com --particao, cada achado responde a pergunta\n"
        "inversa (de quem e este setor?), a mesma do mapa de clusters.\n");

    // No diario vai o tamanho do padrao, nao o padrao: o que se procura pode
    // ser justamente o dado sensivel.
    diario::info("busca", args.posicionais[0] + ", " + faixa + ": padrao de " +
                              std::to_string(padrao.size()) + " byte(s), " +
                              std::to_string(resultado.ocorrencias.size()) + " ocorrencia(s)");
    return resultado.ocorrencias.empty() ? 1 : 0;
}

const RegistraComando regBuscar{{
    "buscar",
    "procura bytes ou texto nos setores do alvo; com --particao, diz de quem e cada achado",
    "buscar <alvo> <bytes em hex> | --texto=TEXTO [--utf16] [--ignorar-caixa] "
    "[--particao=N] [--lba=N] [-n setores] [--max=N] [--sem-dono]",
    comandoBuscar,
}};

}  // namespace
}  // namespace disco::cli
