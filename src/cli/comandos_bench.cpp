// ---------------------------------------------------------------------------
// src/cli/comandos_bench.cpp  -  o experimento comparativo
//
// Um unico comando, tres experimentos, todos sobre referencias REAIS ao disco:
//
//      --substituicao=todas   cada politica de substituicao do cache sobre a
//                             MESMA sequencia de referencias: taxa de acerto,
//                             faltas de pagina e substituicoes
//      --escalonador=todas    cada politica de escalonamento sobre a MESMA
//                             sequencia de requisicoes, por
//                             EscalonadorDeIO::compararPoliticas()
//      --cache=N1,N2,...      taxa de acerto por numero de molduras: a curva
//                             de faltas de pagina contra memoria disponivel
//
// A palavra que importa e MESMA. Uma comparacao em que cada politica ve um
// trabalho diferente nao prova nada; por isso a sequencia e capturada uma vez,
// do escalonador de uma pilha sem cache (que enxerga todas as leituras), e
// depois reaplicada a caches novos, um por politica, sobre o meio fisico.
//
// A saida e texto de largura fixa, sem cor, pensada para ser colada no
// relatorio do trabalho.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <atomic>
#include <map>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "disco/cli/comando.hpp"

namespace disco::cli {
namespace {

constexpr PoliticaDeSubstituicao kTodasAsSubstituicoes[] = {
    PoliticaDeSubstituicao::Fifo,
    PoliticaDeSubstituicao::SegundaChance,
    PoliticaDeSubstituicao::Lru,
    PoliticaDeSubstituicao::Nru,
    PoliticaDeSubstituicao::Lfu,
    PoliticaDeSubstituicao::Aleatoria,
};

/// Copia dos argumentos sem as opcoes que este comando reinterpreta. O
/// `abrirAlvo` entende `--cache=N` como numero e `--substituicao=NOME` como uma
/// politica so; aqui elas sao listas, e passa-las adiante faria a abertura
/// recusar "todas" como nome de politica.
[[nodiscard]] Argumentos argumentosParaAbrir(const Argumentos& args, std::size_t molduras) {
    Argumentos limpos = args;
    limpos.opcoes.erase("substituicao");
    limpos.opcoes.erase("escalonador");
    limpos.opcoes.erase("escrita");     // o experimento nunca grava
    limpos.opcoes["cache"] = std::to_string(molduras);
    return limpos;
}

[[nodiscard]] std::vector<std::size_t> listaDeNumeros(const std::string& texto) {
    std::vector<std::size_t> saida;
    std::size_t inicio = 0;
    while (inicio <= texto.size()) {
        const auto virgula = texto.find(',', inicio);
        const auto pedaco = texto.substr(inicio, virgula == std::string::npos
                                                     ? std::string::npos
                                                     : virgula - inicio);
        if (!pedaco.empty()) {
            const long long v = Argumentos::numero(pedaco);
            if (v <= 0) throw std::invalid_argument("numero de molduras deve ser positivo");
            saida.push_back(static_cast<std::size_t>(v));
        }
        if (virgula == std::string::npos) break;
        inicio = virgula + 1;
    }
    if (saida.empty()) throw std::invalid_argument("--cache= espera uma lista como 4,16,64");
    std::sort(saida.begin(), saida.end());
    saida.erase(std::unique(saida.begin(), saida.end()), saida.end());
    return saida;
}

[[nodiscard]] std::string barra(double fracao, std::size_t largura) {
    const auto cheios = static_cast<std::size_t>(fracao * static_cast<double>(largura) + 0.5);
    return std::string(std::min(cheios, largura), '#') +
           std::string(largura - std::min(cheios, largura), '.');
}

// ===========================================================================
// Captura da sequencia de referencias
// ===========================================================================

/// A sequencia de leituras que um trabalho de navegacao produz no volume, como
/// o escalonador de uma pilha SEM cache a registrou - isto e, cada referencia
/// que chegaria ao cache, na ordem em que chegaria.
struct SequenciaCapturada {
    std::vector<RequisicaoAtendida> leituras;
    std::uint64_t requisicoesTotais{0};     ///< para detectar historico truncado
    std::size_t arquivosLidos{0};
    std::size_t passagens{0};
    std::string descricaoDoVolume;
    DispositivoPtr meio;
    std::size_t bytesPorSetor{512};
    bool mostrar{false};                    ///< --sequencia: imprime a cadeia
    std::size_t setoresPorCluster{1};
};

/// O que a sequencia tem de reutilizacao. Um bloco referenciado uma vez so
/// (a FAT inteira lida na montagem, por exemplo) gera uma falta compulsoria
/// sob qualquer politica e nunca e reaproveitado: nao e ele que a politica de
/// substituicao disputa. O que ela disputa sao os blocos REUTILIZADOS.
struct PerfilDaSequencia {
    std::size_t distintos{0};       ///< medido pelo proprio cache
    std::size_t reutilizados{0};    ///< blocos referenciados mais de uma vez
};

[[nodiscard]] SequenciaCapturada capturarSequencia(const Argumentos& args,
                                                   std::size_t passagens) {
    const auto pilha = abrirAlvo(argumentosParaAbrir(args, 0));
    if (pilha.escalonador == nullptr) {
        throw std::runtime_error("a pilha montada nao tem escalonador de E/S para registrar "
                                 "a sequencia de referencias");
    }
    auto volume = montarDaLinhaDeComando(args, pilha);

    SequenciaCapturada s;
    s.passagens = passagens;
    s.mostrar = args.temOpcao("sequencia");
    s.meio = pilha.meio;
    s.bytesPorSetor = pilha.meio->bytesPorSetor();
    s.setoresPorCluster = std::max<std::size_t>(1, volume.sistema->info().setoresPorCluster);
    s.descricaoDoVolume = volume.sistema->info().sistemaDeArquivos + ", cluster de " +
                          std::to_string(volume.sistema->info().bytesPorCluster) + " B";

    // O trabalho: percorrer a arvore inteira e ler cada arquivo do comeco ao
    // fim, `passagens` vezes - o usuario que abre de novo o que acabou de ver.
    // A travessia e refeita a cada passagem, de modo que diretorios e FAT sao
    // referenciados de novo; e essa reutilizacao que da ao cache o que acertar.
    for (std::size_t p = 0; p < passagens; ++p) {
        std::vector<EntradaDeDiretorio> arquivos;
        volume.sistema->percorrerTudo([&](const EntradaDeDiretorio& e) {
            if (!e.ehDiretorio && e.tamanhoEmBytes > 0) arquivos.push_back(e);
            return true;
        });
        for (const auto& e : arquivos) {
            (void)volume.sistema->ler(e);
        }
        s.arquivosLidos = arquivos.size();
    }

    s.requisicoesTotais = pilha.escalonador->estatisticas().requisicoes;
    for (auto& r : pilha.escalonador->historico()) {
        if (!r.escrita) s.leituras.push_back(std::move(r));
    }
    std::sort(s.leituras.begin(), s.leituras.end(),
              [](const RequisicaoAtendida& a, const RequisicaoAtendida& b) {
                  return a.id < b.id;
              });
    return s;
}

/// Reaplica a sequencia a um cache NOVO, com a politica e o numero de molduras
/// dados, sobre o meio fisico. Os bytes sao lidos de verdade.
[[nodiscard]] EstatisticasDeCache reaplicar(const SequenciaCapturada& s,
                                            PoliticaDeSubstituicao politica,
                                            std::size_t molduras,
                                            std::size_t setoresPorBloco) {
    CacheDeSetores::Config cfg;
    cfg.molduras = molduras;
    cfg.substituicao = politica;
    cfg.setoresPorBloco = setoresPorBloco;
    CacheDeSetores cache(s.meio, cfg);

    std::vector<std::byte> buffer;
    for (const auto& r : s.leituras) {
        buffer.resize(r.quantidadeDeSetores * s.bytesPorSetor);
        cache.lerSetores(r.inicio, r.quantidadeDeSetores, buffer, Prioridade::Normal);
    }
    return cache.estatisticas();
}

[[nodiscard]] PerfilDaSequencia perfilDe(const SequenciaCapturada& s,
                                        std::size_t setoresPorBloco) {
    PerfilDaSequencia p;
    // Os distintos vem do proprio cache: com uma moldura por setor referenciado
    // ele nunca substitui, e a sua contagem e a fonte de verdade.
    std::size_t setores = 16;
    for (const auto& r : s.leituras) setores += r.quantidadeDeSetores;
    p.distintos = reaplicar(s, PoliticaDeSubstituicao::Lru, setores, setoresPorBloco)
                      .blocosDistintosReferenciados;

    // A reutilizacao e contada aqui, bloco a bloco, com o mesmo recorte do
    // cache: bloco = LBA / setores por bloco.
    std::map<Lba, std::size_t> vezes;
    for (const auto& r : s.leituras) {
        const auto n = std::max<std::size_t>(1, r.quantidadeDeSetores);
        for (Lba b = r.inicio / setoresPorBloco; b <= (r.inicio + n - 1) / setoresPorBloco; ++b) {
            ++vezes[b];
        }
    }
    for (const auto& [bloco, n] : vezes) {
        if (n > 1) ++p.reutilizados;
    }
    return p;
}

void imprimirCabecalhoDaSequencia(const SequenciaCapturada& s, const PerfilDaSequencia& perfil,
                                  std::size_t setoresPorBloco) {
    std::printf("sequencia de referencias\n");
    std::printf("  volume ................... %s\n", s.descricaoDoVolume.c_str());
    std::printf("  trabalho ................. percorrer a arvore e ler %zu arquivo(s), "
                "%zu passagem(ns)\n",
                s.arquivosLidos, s.passagens);
    std::printf("  leituras registradas ..... %zu\n", s.leituras.size());
    std::printf("  bloco do cache (pagina) .. %zu setores (%zu B)\n", setoresPorBloco,
                setoresPorBloco * s.bytesPorSetor);
    std::printf("  blocos distintos ......... %zu (faltas compulsorias de qualquer politica)\n",
                perfil.distintos);
    std::printf("  blocos reutilizados ...... %zu (os que a politica de substituicao disputa)\n",
                perfil.reutilizados);
    if (s.mostrar) {
        // A cadeia de referencias propriamente dita, no formato do exercicio
        // do slide: LBA inicial e, se maior que um, o numero de setores.
        std::printf("  cadeia (LBA[+setores]) ..");
        std::size_t coluna = 0;
        for (const auto& r : s.leituras) {
            char item[48];
            if (r.quantidadeDeSetores > 1) {
                std::snprintf(item, sizeof item, " %llu+%zu",
                              static_cast<unsigned long long>(r.inicio), r.quantidadeDeSetores);
            } else {
                std::snprintf(item, sizeof item, " %llu",
                              static_cast<unsigned long long>(r.inicio));
            }
            const std::string texto = item;
            if (coluna + texto.size() > 62) {
                std::printf("\n                           ");
                coluna = 0;
            }
            std::printf("%s", texto.c_str());
            coluna += texto.size();
        }
        std::printf("\n");
    }
    if (s.requisicoesTotais > s.leituras.size()) {
        std::printf("  AVISO: o historico do escalonador guardou %zu de %llu requisicoes;\n"
                    "         a sequencia reaplicada e o trecho final do trabalho.\n",
                    s.leituras.size(), static_cast<unsigned long long>(s.requisicoesTotais));
    }
}

// ===========================================================================
// --substituicao=todas
// ===========================================================================

void experimentoDeSubstituicao(const Argumentos& args, const SequenciaCapturada& s,
                               const PerfilDaSequencia& perfil, std::size_t setoresPorBloco) {
    std::vector<PoliticaDeSubstituicao> politicas;
    const std::string pedido = args.opcao("substituicao", "todas");
    if (pedido == "todas" || pedido == "1") {
        politicas.assign(std::begin(kTodasAsSubstituicoes), std::end(kTodasAsSubstituicoes));
    } else {
        std::size_t inicio = 0;
        while (true) {
            const auto virgula = pedido.find(',', inicio);
            politicas.push_back(politicaPorNome(pedido.substr(
                inicio, virgula == std::string::npos ? std::string::npos : virgula - inicio)));
            if (virgula == std::string::npos) break;
            inicio = virgula + 1;
        }
    }

    // Com molduras de sobra toda politica empata: so ha faltas compulsorias e
    // nenhuma vitima a escolher. O padrao, por isso, e METADE dos blocos
    // reutilizados - memoria insuficiente, que e quando a escolha da vitima pesa.
    const auto molduras = static_cast<std::size_t>(args.opcaoNumero(
        "molduras", static_cast<long long>(std::max<std::size_t>(2, perfil.reutilizados / 2))));

    std::printf("\nSUBSTITUICAO DE PAGINA - %zu molduras, %zu blocos reutilizados\n",
                molduras, perfil.reutilizados);
    std::printf("  %-16s %9s %9s %9s %9s %12s  %s\n", "politica", "consultas", "acertos",
                "faltas", "substit.", "taxa acerto", "");
    std::printf("  %s\n", std::string(92, '-').c_str());

    std::uint64_t menorFalta = 0;
    std::string melhor;
    for (const auto p : politicas) {
        const auto e = reaplicar(s, p, molduras, setoresPorBloco);
        std::printf("  %-16s %9llu %9llu %9llu %9llu %11.2f%%  %s\n", nomeDaPolitica(p).c_str(),
                    static_cast<unsigned long long>(e.consultas),
                    static_cast<unsigned long long>(e.acertos),
                    static_cast<unsigned long long>(e.faltas),
                    static_cast<unsigned long long>(e.substituicoes),
                    100.0 * e.taxaDeAcerto(), barra(e.taxaDeAcerto(), 24).c_str());
        if (melhor.empty() || e.faltas < menorFalta) {
            menorFalta = e.faltas;
            melhor = nomeDaPolitica(p);
        }
    }
    std::printf("  %s\n", std::string(92, '-').c_str());
    std::printf("  faltas compulsorias (piso de qualquer politica) .. %zu\n", perfil.distintos);
    std::printf("  menor numero de faltas ........................... %s (%llu)\n",
                melhor.c_str(), static_cast<unsigned long long>(menorFalta));

    std::printf(
        "\nO que o numero significa. Cada consulta e uma referencia a uma pagina\n"
        "(um bloco de setores); cada falta e um PAGE FAULT, uma ida ao meio\n"
        "fisico. As faltas compulsorias - a primeira referencia a cada bloco -\n"
        "acontecem sob qualquer politica; o que separa uma politica da outra e o\n"
        "excedente, causado pela escolha da VITIMA quando nao ha moldura livre.\n"
        "Uma sequencia que percorre os mesmos blocos em ciclo, maior que a\n"
        "memoria, e o pior caso do LRU e do FIFO: a vitima escolhida e sempre a\n"
        "proxima a ser pedida. (slide 12, algoritmos de substituicao)\n");
}

// ===========================================================================
// --cache=N1,N2,...
// ===========================================================================

void experimentoDeCurva(const Argumentos& args, const SequenciaCapturada& s,
                        const PerfilDaSequencia& perfil, std::size_t setoresPorBloco) {
    const std::size_t conjunto = perfil.distintos;
    std::vector<std::size_t> tamanhos;
    const std::string pedido = args.opcao("cache");
    // "--cache" sem valor chega como "1": vale a lista padrao, em potencias de
    // dois ate passar do conjunto de trabalho.
    if (pedido.empty() || pedido == "1") {
        for (std::size_t n = 1; n < conjunto * 2; n *= 2) tamanhos.push_back(n);
        if (tamanhos.empty() || tamanhos.back() < conjunto) tamanhos.push_back(conjunto);
    } else {
        tamanhos = listaDeNumeros(pedido);
    }

    const auto politica = politicaPorNome(args.opcao("politica", "lru"));

    std::printf("\nFALTAS DE PAGINA x MEMORIA DISPONIVEL - politica %s\n",
                nomeDaPolitica(politica).c_str());
    std::printf("  %9s %9s %9s %12s %10s  %s\n", "molduras", "faltas", "substit.",
                "taxa acerto", "fifo:falt.", "");
    std::printf("  %s\n", std::string(86, '-').c_str());

    std::uint64_t faltaFifoAnterior = 0;
    std::vector<std::string> anomalias;
    for (std::size_t i = 0; i < tamanhos.size(); ++i) {
        const auto n = tamanhos[i];
        const auto e = reaplicar(s, politica, n, setoresPorBloco);
        const auto f = reaplicar(s, PoliticaDeSubstituicao::Fifo, n, setoresPorBloco);
        std::printf("  %9zu %9llu %9llu %11.2f%% %10llu  %s\n", n,
                    static_cast<unsigned long long>(e.faltas),
                    static_cast<unsigned long long>(e.substituicoes), 100.0 * e.taxaDeAcerto(),
                    static_cast<unsigned long long>(f.faltas),
                    barra(e.taxaDeAcerto(), 30).c_str());
        if (i > 0 && f.faltas > faltaFifoAnterior) {
            anomalias.push_back(std::to_string(tamanhos[i - 1]) + " -> " + std::to_string(n) +
                                " molduras: " + std::to_string(faltaFifoAnterior) + " -> " +
                                std::to_string(f.faltas) + " faltas");
        }
        faltaFifoAnterior = f.faltas;
    }
    std::printf("  %s\n", std::string(86, '-').c_str());
    std::printf("  blocos distintos ......... %zu (com tantas molduras, so faltas compulsorias)\n",
                conjunto);
    std::printf("  blocos reutilizados ...... %zu (a partir dai a curva achata)\n",
                perfil.reutilizados);
    if (anomalias.empty()) {
        std::printf("  anomalia de Belady (FIFO)  nao observada nesta sequencia\n");
    } else {
        for (const auto& a : anomalias) {
            std::printf("  anomalia de Belady (FIFO)  %s\n", a.c_str());
        }
    }

    std::printf(
        "\nO que o numero significa. A curva e a relacao entre o numero de\n"
        "molduras de memoria real e a taxa de faltas de pagina. Abaixo do\n"
        "conjunto de trabalho, quase toda referencia falta e o sistema passa o\n"
        "tempo trocando paginas - e o THRASHING. Ao alcancar o conjunto de\n"
        "trabalho a curva achata: dali em diante sobram so as faltas\n"
        "compulsorias, e mais memoria nao melhora nada. A coluna fifo:falt.\n"
        "existe para procurar a anomalia de Belady: no FIFO, e so nele entre os\n"
        "classicos, mais molduras podem produzir MAIS faltas. (slides 12 e 13)\n");
}

// ===========================================================================
// --escalonador=todas
// ===========================================================================

struct LeituraDeArquivo {
    Lba lba{0};
    std::size_t setores{0};
};

void imprimirComparacao(const std::vector<EscalonadorDeIO::Comparacao>& resultados,
                        const std::string& filtro) {
    std::printf("  %-26s %-5s %12s %10s %13s %12s %12s\n", "politica", "preem", "desloc. tot",
                "desloc/req", "turnaround ms", "espera ms", "espera max");
    std::printf("  %s\n", std::string(98, '-').c_str());
    for (const auto& c : resultados) {
        if (!filtro.empty() && nomeDoEscalonamento(c.politica) != filtro) continue;
        const auto n = c.ordemDeAtendimento.empty() ? std::size_t{1} : c.ordemDeAtendimento.size();
        std::printf("  %-26s %-5s %12llu %10.1f %13.3f %12.3f %12.3f\n",
                    nomeDoEscalonamento(c.politica).c_str(),
                    escalonamentoEhPreemptivo(c.politica) ? "sim" : "nao",
                    static_cast<unsigned long long>(c.deslocamentoTotal),
                    static_cast<double>(c.deslocamentoTotal) / static_cast<double>(n),
                    c.turnaroundMedio, c.esperaMedia, c.esperaMaxima);
    }
    std::printf("  %s\n", std::string(98, '-').c_str());
}

void imprimirOrdem(const std::vector<EscalonadorDeIO::Comparacao>& resultados,
                   PoliticaDeEscalonamento politica, std::size_t limite) {
    for (const auto& c : resultados) {
        if (c.politica != politica) continue;
        std::printf("  %-8s", nomeDoEscalonamento(politica).c_str());
        for (std::size_t i = 0; i < c.ordemDeAtendimento.size() && i < limite; ++i) {
            std::printf(" %llu", static_cast<unsigned long long>(c.ordemDeAtendimento[i]));
        }
        if (c.ordemDeAtendimento.size() > limite) std::printf(" ...");
        std::printf("\n");
    }
}

void experimentoDeEscalonamento(const Argumentos& args, std::size_t passagens) {
    // Pilha SEM cache: toda leitura chega ao escalonador e vira requisicao.
    const auto pilha = abrirAlvo(argumentosParaAbrir(args, 0));
    if (pilha.escalonador == nullptr) {
        throw std::runtime_error("a pilha montada nao tem escalonador de E/S");
    }
    auto volume = montarDaLinhaDeComando(args, pilha);

    // As leituras sao montadas antes da parte concorrente, porque a travessia
    // da tabela de arquivos nao e reentrante; o que se paraleliza e a leitura,
    // que desce pela pilha e essa sim e segura para varias threads.
    std::vector<LeituraDeArquivo> leituras;
    const auto spc = std::max<std::size_t>(1, volume.sistema->info().setoresPorCluster);
    volume.sistema->percorrerTudo([&](const EntradaDeDiretorio& e) {
        if (e.ehDiretorio || e.residente || e.primeiroCluster == 0 ||
            e.tamanhoAlocadoEmBytes == 0) {
            return true;
        }
        for (const auto& f : volume.sistema->faixasDe(e)) {
            if (f.esparsa) continue;
            leituras.push_back({volume.sistema->lbaDoCluster(f.primeiroCluster),
                                std::min<std::size_t>(
                                    256, static_cast<std::size_t>(f.quantidadeDeClusters) * spc)});
        }
        return true;
    });
    if (leituras.empty()) {
        std::printf("\nnenhum arquivo com dados no volume: nao ha requisicoes a escalonar.\n");
        return;
    }

    // Ultimo id ja usado pela montagem: o experimento considera so o que vem
    // depois dele.
    std::uint64_t ultimoIdDaMontagem = 0;
    for (const auto& r : pilha.escalonador->historico()) {
        ultimoIdDaMontagem = std::max(ultimoIdDaMontagem, r.id);
    }

    // A tarefa de LOTE faz o que o comando mapa faz: varre a maior estrutura
    // interna do volume (a FAT1, no FAT32) em pedacos grandes. Sao requisicoes
    // longas e numa regiao distante dos dados - sem elas, todas as requisicoes
    // teriam o mesmo tamanho e o SJF nao teria o que escolher.
    constexpr std::size_t kPedacoDaVarredura = 64;
    std::vector<LeituraDeArquivo> varredura;
    std::string estruturaVarrida;
    {
        const InfoVolume::Estrutura* maior = nullptr;
        for (const auto& e : volume.sistema->info().estruturas) {
            if (e.nome == "area de dados") continue;
            if (maior == nullptr || e.quantidadeDeSetores > maior->quantidadeDeSetores) {
                maior = &e;
            }
        }
        if (maior != nullptr) {
            estruturaVarrida = maior->nome;
            for (std::uint64_t s = 0; s < maior->quantidadeDeSetores && varredura.size() < 16;
                 s += kPedacoDaVarredura) {
                varredura.push_back(
                    {maior->primeiroSetor + s,
                     static_cast<std::size_t>(std::min<std::uint64_t>(
                         kPedacoDaVarredura, maior->quantidadeDeSetores - s))});
            }
        }
    }

    // A posicao do cabecote depois da montagem e o ponto de partida real do
    // experimento: e onde o "braco" estava quando as tarefas comecaram.
    const Lba cabecote = pilha.escalonador->posicaoDoCabecote();

    // Tres tarefas concorrentes, uma por nivel de prioridade. A interativa e a
    // normal repartem as faixas dos arquivos (o usuario abrindo arquivos); a
    // de lote varre a estrutura interna. Partem juntas, para que a fila de
    // prontos tenha de fato mais de uma requisicao a escolher.
    std::vector<LeituraDeArquivo> porTarefa[3];
    for (std::size_t i = 0; i < leituras.size(); ++i) porTarefa[i % 2].push_back(leituras[i]);
    porTarefa[2] = varredura;

    constexpr Prioridade kPrioridades[] = {Prioridade::Interativa, Prioridade::Normal,
                                           Prioridade::Lote};
    std::atomic<bool> largada{false};
    std::vector<std::thread> tarefas;
    for (std::size_t t = 0; t < 3; ++t) {
        tarefas.emplace_back([&, t] {
            while (!largada.load()) std::this_thread::yield();
            for (std::size_t p = 0; p < passagens; ++p) {
                for (const auto& l : porTarefa[t]) {
                    (void)volume.dispositivo->ler(l.lba, l.setores, kPrioridades[t]);
                }
            }
        });
    }
    largada.store(true);
    for (auto& t : tarefas) t.join();

    std::vector<RequisicaoAtendida> sequencia;
    for (auto& r : pilha.escalonador->historico()) {
        if (r.id > ultimoIdDaMontagem && !r.escrita) sequencia.push_back(std::move(r));
    }
    std::sort(sequencia.begin(), sequencia.end(),
              [](const RequisicaoAtendida& a, const RequisicaoAtendida& b) {
                  return a.chegadaMs < b.chegadaMs ||
                         (a.chegadaMs == b.chegadaMs && a.id < b.id);
              });
    const auto est = pilha.escalonador->estatisticas();

    // A mesma sequencia vista como LOTE: todas presentes na fila no instante
    // zero. E o enunciado do exercicio de escalonamento - "a fila contem os
    // pedidos 98, 183, 37..." - e e quando a politica mais pesa.
    auto lote = sequencia;
    for (auto& r : lote) r.chegadaMs = 0.0;

    const auto medida = pilha.escalonador->compararPoliticas(sequencia, cabecote);
    const auto emLote = pilha.escalonador->compararPoliticas(lote, cabecote);

    std::string filtro = args.opcao("escalonador", "todas");
    if (filtro == "todas" || filtro == "1") filtro.clear();
    else filtro = nomeDoEscalonamento(escalonamentoPorNome(filtro));

    std::size_t longas = 0;
    for (const auto& r : sequencia) {
        if (r.quantidadeDeSetores >= kPedacoDaVarredura) ++longas;
    }

    std::printf("\nESCALONAMENTO DE E/S - %zu requisicoes de 3 tarefas concorrentes\n",
                sequencia.size());
    std::printf("  interativa e normal ...... faixas de clusters dos arquivos (%zu)\n",
                leituras.size());
    std::printf("  lote ..................... varredura de %s em pedacos de %zu setores (%zu)\n",
                estruturaVarrida.empty() ? "-" : estruturaVarrida.c_str(), kPedacoDaVarredura,
                varredura.size());
    std::printf("  passagens ................ %zu\n", passagens);
    std::printf("  requisicoes longas ....... %zu de %zu\n", longas, sequencia.size());
    std::printf("  maior fila observada ..... %zu requisicoes\n", est.maiorFilaObservada);
    std::printf("  quantum .................. %zu setores\n",
                pilha.escalonador->config().quantumEmSetores);
    std::printf("  cabecote inicial ......... LBA %llu (posicao real ao fim da montagem)\n",
                static_cast<unsigned long long>(cabecote));
    std::printf("  tempos ................... modelo de custo declarado do simulador,\n"
                "                             nao cronometro\n");

    std::printf("\nA) com os instantes de chegada MEDIDOS durante a execucao\n");
    imprimirComparacao(medida, filtro);
    std::printf("\nB) a mesma sequencia como LOTE - todas na fila no instante zero\n");
    imprimirComparacao(emLote, filtro);

    if (filtro.empty() && !emLote.empty()) {
        const auto* menorEspera = &emLote.front();
        const auto* menorDesloc = &emLote.front();
        const auto* maiorEsperaMax = &emLote.front();
        for (const auto& c : emLote) {
            if (c.esperaMedia < menorEspera->esperaMedia) menorEspera = &c;
            if (c.deslocamentoTotal < menorDesloc->deslocamentoTotal) menorDesloc = &c;
            if (c.esperaMaxima > maiorEsperaMax->esperaMaxima) maiorEsperaMax = &c;
        }
        std::printf("  no lote: menor espera media ... %s (%.3f ms)\n",
                    nomeDoEscalonamento(menorEspera->politica).c_str(), menorEspera->esperaMedia);
        std::printf("           menor deslocamento ... %s (%llu LBA)\n",
                    nomeDoEscalonamento(menorDesloc->politica).c_str(),
                    static_cast<unsigned long long>(menorDesloc->deslocamentoTotal));
        std::printf("           maior espera maxima .. %s (%.3f ms)\n",
                    nomeDoEscalonamento(maiorEsperaMax->politica).c_str(),
                    maiorEsperaMax->esperaMaxima);
    }

    std::printf("\nordem de atendimento no lote (LBA do disco, primeiras 14)\n");
    imprimirOrdem(emLote, PoliticaDeEscalonamento::Fcfs, 14);
    imprimirOrdem(emLote, PoliticaDeEscalonamento::Sjf, 14);
    imprimirOrdem(emLote, PoliticaDeEscalonamento::Sstf, 14);
    imprimirOrdem(emLote, PoliticaDeEscalonamento::Scan, 14);

    std::printf(
        "\nO que o numero significa. Turnaround e o tempo da chegada ao termino de\n"
        "cada requisicao; espera e a parte dele passada na fila de prontos. Uma\n"
        "politica so tem efeito quando ha mais de um pedido para escolher. Na\n"
        "tabela A os pedidos entram nos instantes medidos, mas o servico simulado\n"
        "e mais lento que a imagem, que esta na memoria do hospedeiro: a fila se\n"
        "acumula e as politicas ja se separam. A tabela B e o enunciado do\n"
        "exercicio, com todos os pedidos na fila desde o inicio. Nas duas aparece\n"
        "o resultado do slide: atender primeiro os pedidos curtos (SJF) reduz a\n"
        "espera MEDIA, porque os longos deixam de atrasar todos os outros, e a\n"
        "espera MAXIMA mostra quem paga: os pedidos longos da tarefa de lote. O\n"
        "circular so difere do FCFS se o quantum for menor que os pedidos (tente\n"
        "--quantum=8). O deslocamento do cabecote e a metrica de SSTF, SCAN e\n"
        "C-SCAN, que sao extensao do tema ao recurso disco e nao estao nos\n"
        "slides. (slide 10)\n");
}

// ===========================================================================
// O comando
// ===========================================================================

int comandoBench(const Argumentos& args) {
    if (args.posicionais.empty()) {
        throw std::invalid_argument(
            "uso: bench <alvo> [--particao=N] [--substituicao=todas] "
            "[--escalonador=todas] [--cache=N1,N2,...]");
    }

    const bool querSubstituicao = args.temOpcao("substituicao");
    const bool querEscalonador = args.temOpcao("escalonador");
    const bool querCurva = args.temOpcao("cache");
    const bool tudo = !querSubstituicao && !querEscalonador && !querCurva;

    const auto passagens =
        static_cast<std::size_t>(std::max<long long>(1, args.opcaoNumero("passagens", 2)));
    std::printf("BENCH - experimento comparativo sobre referencias reais ao disco\n");
    std::printf("alvo ....................... %s\n", args.posicionais[0].c_str());

    if (tudo || querSubstituicao || querCurva) {
        const auto s = capturarSequencia(args, passagens);
        if (s.leituras.empty()) {
            std::printf("\nnenhuma leitura registrada: nao ha sequencia a comparar.\n");
            return 1;
        }
        // A pagina do experimento e, por padrao, o CLUSTER do volume: a unidade
        // de alocacao e a unidade natural de reutilizacao. --bloco=N a troca.
        const auto setoresPorBloco = static_cast<std::size_t>(std::max<long long>(
            1, args.opcaoNumero("bloco", static_cast<long long>(s.setoresPorCluster))));
        const auto perfil = perfilDe(s, setoresPorBloco);
        std::printf("\n");
        imprimirCabecalhoDaSequencia(s, perfil, setoresPorBloco);
        if (tudo || querSubstituicao) experimentoDeSubstituicao(args, s, perfil, setoresPorBloco);
        if (tudo || querCurva) experimentoDeCurva(args, s, perfil, setoresPorBloco);
    }

    if (tudo || querEscalonador) experimentoDeEscalonamento(args, passagens);

    if (args.temOpcao("didatico")) {
        std::printf(
            "\n--- modo didatico -----------------------------------------------\n"
            "O cache de setores e uma tabela de paginas: cada moldura guarda um\n"
            "bloco, com bit de validade, bit de modificacao e bit de referencia, e\n"
            "um bloco ausente provoca a falta de pagina. Por isso o experimento de\n"
            "substituicao do slide 12 pode ser feito aqui com numeros medidos, e nao\n"
            "com a cadeia de referencias inventada do exercicio.\n"
            "\n"
            "O escalonador de E/S e a fila de prontos do slide 10 aplicada ao disco:\n"
            "cada leitura de uma tarefa leva a tarefa de EXECUCAO a ESPERA, e a\n"
            "politica decide qual pedido a servidora atende. A tabela compara as\n"
            "politicas sobre a mesma sequencia, que e a unica comparacao justa.\n"
            "\n"
            "Topicos relacionados: disco-cli didatico substituicao-de-pagina,\n"
            "falta-de-pagina, conjunto-de-trabalho, thrashing, turnaround-e-espera,\n"
            "escalonamento-sjf, escalonamento-de-disco.\n");
    }
    return 0;
}

const RegistraComando regBench{{
    "bench",
    "compara politicas de cache e de escalonamento sobre a mesma sequencia",
    "bench <alvo> [--particao=N] [--substituicao=todas|a,b] [--molduras=N] "
    "[--cache=N1,N2,...] [--politica=lru] [--escalonador=todas] [--passagens=N]",
    comandoBench,
}};

}  // namespace
}  // namespace disco::cli
