// ---------------------------------------------------------------------------
// src/cli/comandos_editar.cpp  -  editar, desfazer e registro
//
// A edicao hexadecimal do disco cru, e o journal que a torna reversivel:
//
//      editar     grava bytes num setor, mostrando antes e depois e pedindo
//                 confirmacao; a escrita passa pelo RegistroDeDesfazer, que
//                 guarda o conteudo anterior, rele o setor e confere
//      desfazer   devolve ao disco o conteudo anterior de uma escrita (a
//                 ultima, uma pelo id, ou todas), e confere byte a byte
//      registro   lista as anotacoes do journal e o estado atual de cada uma
//
// O registro fica, por padrao, ao lado da imagem: "<alvo>.desfazer.txt". Um
// journal e de UM volume; um arquivo unico para todos os alvos permitiria
// desfazer numa imagem a escrita feita em outra.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "disco/cli/comando.hpp"

namespace disco::cli {
namespace {

/// Os argumentos com o arquivo do registro decidido: o que o usuario deu em
/// --registro, ou o padrao ao lado do alvo.
[[nodiscard]] Argumentos comRegistro(const Argumentos& args) {
    Argumentos a = args;
    if (!a.temOpcao("registro") && !a.posicionais.empty()) {
        a.opcoes["registro"] = caminhoPadraoDoRegistro(a.posicionais[0]);
    }
    return a;
}

[[nodiscard]] bool registroExiste(const Argumentos& a) {
    std::error_code erro;
    return std::filesystem::exists(a.opcao("registro"), erro);
}

void exigirEscrita(const Argumentos& args, const char* comando) {
    if (args.temOpcao("escrita")) return;
    throw EscritaNegada(
        std::string(comando) +
        " grava no alvo e exige --escrita. Sem ela o alvo e aberto somente para "
        "leitura, e nenhuma camada do programa chega a tentar a gravacao.");
}

[[nodiscard]] std::vector<std::byte> bytesDoTexto(const std::vector<std::string>& pedacos) {
    std::string hex;
    for (const auto& p : pedacos) {
        for (std::size_t i = 0; i < p.size(); ++i) {
            const char c = p[i];
            if (c == ' ' || c == ',' || c == ':') continue;
            if (c == '0' && i + 1 < p.size() && (p[i + 1] == 'x' || p[i + 1] == 'X')) {
                ++i;
                continue;
            }
            if (!std::isxdigit(static_cast<unsigned char>(c))) {
                throw std::invalid_argument(std::string("caractere '") + c +
                                            "' nao e hexadecimal");
            }
            hex += c;
        }
    }
    if (hex.empty()) throw std::invalid_argument("nenhum byte informado");
    if (hex.size() % 2 != 0) {
        throw std::invalid_argument("numero impar de digitos hexadecimais: cada byte tem dois");
    }
    std::vector<std::byte> saida;
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        saida.push_back(static_cast<std::byte>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    }
    return saida;
}

/// Imprime so as linhas de 16 bytes que contem alguma diferenca entre `antes`
/// e `depois`, nas duas versoes, com marcas sob os bytes alterados. Um setor
/// inteiro tem 32 linhas; a edicao de 4 bytes mexe em uma.
void imprimirDiferenca(const std::vector<std::byte>& antes, const std::vector<std::byte>& depois,
                       std::uint64_t offsetBase, const char* rotuloAntes = "antes",
                       const char* rotuloDepois = "depois") {
    constexpr std::size_t kLargura = 16;
    constexpr std::size_t kMaximoDeLinhas = 16;

    std::set<std::size_t> linhas;
    const auto n = std::min(antes.size(), depois.size());
    for (std::size_t i = 0; i < n; ++i) {
        if (antes[i] != depois[i]) linhas.insert(i / kLargura);
    }
    if (linhas.empty()) {
        std::printf("  (nenhum byte difere)\n");
        return;
    }

    const auto fatia = [&](const std::vector<std::byte>& v, std::size_t linha) {
        const auto inicio = linha * kLargura;
        const auto fim = std::min(v.size(), inicio + kLargura);
        return std::vector<std::byte>(v.begin() + static_cast<std::ptrdiff_t>(inicio),
                                      v.begin() + static_cast<std::ptrdiff_t>(fim));
    };

    for (const bool ehDepois : {false, true}) {
        const char* rotulo = ehDepois ? rotuloDepois : rotuloAntes;
        std::printf("  %s\n", rotulo);
        std::size_t impressas = 0;
        std::size_t anterior = 0;
        for (const auto linha : linhas) {
            if (impressas == kMaximoDeLinhas) {
                std::printf("  ... mais %zu linha(s) alterada(s)\n", linhas.size() - impressas);
                break;
            }
            if (impressas > 0 && linha != anterior + 1) std::printf("  ...\n");
            const auto texto = formatarHexdump(fatia(ehDepois ? depois : antes, linha),
                                               offsetBase + linha * kLargura, kLargura);
            std::printf("  %s", texto.c_str());
            if (ehDepois) {
                // Marca sob cada byte alterado: 12 colunas de deslocamento, 3
                // por byte e o espaco extra do meio da linha.
                std::string marca(12 + kLargura * 3 + 1, ' ');
                for (std::size_t j = 0; j < kLargura; ++j) {
                    const auto i = linha * kLargura + j;
                    if (i < n && antes[i] != depois[i]) {
                        const auto col = 12 + j * 3 + (j >= kLargura / 2 ? 1 : 0);
                        marca[col] = '^';
                        marca[col + 1] = '^';
                    }
                }
                while (!marca.empty() && marca.back() == ' ') marca.pop_back();
                std::printf("  %s\n", marca.c_str());
            }
            anterior = linha;
            ++impressas;
        }
    }
}

[[nodiscard]] std::size_t contarDiferencas(const std::vector<std::byte>& a,
                                           const std::vector<std::byte>& b) {
    std::size_t d = a.size() > b.size() ? a.size() - b.size() : b.size() - a.size();
    for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
        if (a[i] != b[i]) ++d;
    }
    return d;
}

[[nodiscard]] bool confirmar(const Argumentos& args, const char* pergunta) {
    if (args.temOpcao("sim")) {
        std::printf("%s [s/N] s (--sim)\n", pergunta);
        return true;
    }
    std::printf("%s [s/N] ", pergunta);
    std::fflush(stdout);
    std::string resposta;
    if (!std::getline(std::cin, resposta)) {
        std::printf("\n");
        return false;
    }
    // O console do Windows e o pipe do PowerShell entregam "s\r"; um pipe
    // pode ainda trazer a marca de ordem de bytes do UTF-8 no inicio.
    while (!resposta.empty() && std::isspace(static_cast<unsigned char>(resposta.back()))) {
        resposta.pop_back();
    }
    if (resposta.rfind("\xEF\xBB\xBF", 0) == 0) resposta.erase(0, 3);
    while (!resposta.empty() && std::isspace(static_cast<unsigned char>(resposta.front()))) {
        resposta.erase(0, 1);
    }
    return resposta == "s" || resposta == "S" || resposta == "sim";
}

// ===========================================================================
// editar
// ===========================================================================

int comandoEditar(const Argumentos& argsOriginais) {
    if (argsOriginais.posicionais.size() < 4) {
        throw std::invalid_argument(
            "uso: editar <alvo> <lba> <offset> <bytes em hex> --escrita [--sim] [--particao=N]");
    }
    exigirEscrita(argsOriginais, "editar");
    const auto args = comRegistro(argsOriginais);

    const auto lba = static_cast<Lba>(Argumentos::numero(args.posicionais[1]));
    const auto offset = static_cast<std::uint64_t>(Argumentos::numero(args.posicionais[2]));
    const auto novos = bytesDoTexto(
        std::vector<std::string>(args.posicionais.begin() + 3, args.posicionais.end()));

    const auto pilha = abrirAlvo(args);
    if (pilha.desfazer == nullptr) {
        throw std::runtime_error("a pilha montada nao tem registro de desfazer: a escrita nao "
                                 "seria reversivel, e por isso nao e feita");
    }
    // A tabela de particoes e protegida SEMPRE, com ou sem --particao: sem
    // isto, `editar disco.img 0 ...` gravava no MBR sem recusa nenhuma, embora
    // a GUI ja o protegesse. A lista de faixas e a mesma da GUI (camada 2).
    for (auto& faixa : faixasDoParticionamento(lerTabelaDeParticoes(*pilha.topo),
                                               pilha.topo->totalDeSetores())) {
        pilha.desfazer->protegerFaixa(std::move(faixa));
    }
    // Com --particao, o sistema de arquivos e montado so para que as suas
    // estruturas vitais entrem na tabela de protecao da camada 1.
    if (args.temOpcao("particao") || args.temOpcao("p")) {
        (void)montarDaLinhaDeComando(args, pilha);
    }
    if (registroExiste(args)) pilha.desfazer->carregarRegistro();

    const auto bps = pilha.topo->bytesPorSetor();
    const std::uint64_t inicioEmBytes = lba * bps + offset;
    const Lba primeiro = inicioEmBytes / bps;
    const Lba ultimo = (inicioEmBytes + novos.size() - 1) / bps;
    const auto quantidade = static_cast<std::size_t>(ultimo - primeiro + 1);
    if (ultimo >= pilha.topo->totalDeSetores()) {
        throw std::out_of_range("a edicao passa do fim do alvo (" +
                                std::to_string(pilha.topo->totalDeSetores()) + " setores)");
    }

    const auto antes = pilha.topo->ler(primeiro, quantidade, Prioridade::Interativa);
    auto depois = antes;
    const auto deslocNoBloco = static_cast<std::size_t>(inicioEmBytes - primeiro * bps);
    std::copy(novos.begin(), novos.end(),
              depois.begin() + static_cast<std::ptrdiff_t>(deslocNoBloco));

    std::printf("EDITAR - %zu byte(s) a partir do LBA %llu, offset %llu\n", novos.size(),
                static_cast<unsigned long long>(lba), static_cast<unsigned long long>(offset));
    std::printf("  setores afetados ......... %llu a %llu (%zu)\n",
                static_cast<unsigned long long>(primeiro), static_cast<unsigned long long>(ultimo),
                quantidade);
    std::printf("  offset absoluto .......... %llu (0x%llX)\n",
                static_cast<unsigned long long>(inicioEmBytes),
                static_cast<unsigned long long>(inicioEmBytes));
    std::printf("  bytes que mudam .......... %zu\n", contarDiferencas(antes, depois));
    std::printf("  registro de desfazer ..... %s\n", args.opcao("registro").c_str());

    // A protecao e conferida ANTES de perguntar: nao faz sentido pedir
    // confirmacao de uma escrita que a camada 1 vai recusar.
    if (const auto faixa = pilha.desfazer->protecaoQueImpede(primeiro, quantidade)) {
        std::printf(
            "\nRECUSADO: os setores %llu a %llu sobrepoem a faixa protegida [%llu, %llu)\n"
            "  motivo ................... %s\n"
            "Os bits de protecao da faixa negam a escrita, como o bit W de uma\n"
            "pagina somente leitura: a tentativa e recusada pela camada 1, nao\n"
            "apenas desaconselhada na tela. Nada foi gravado.\n",
            static_cast<unsigned long long>(primeiro), static_cast<unsigned long long>(ultimo),
            static_cast<unsigned long long>(faixa->primeiroSetor),
            static_cast<unsigned long long>(faixa->primeiroSetor + faixa->quantidadeDeSetores),
            faixa->motivo.c_str());
        return 3;
    }

    if (contarDiferencas(antes, depois) == 0) {
        std::printf("\nOs bytes informados ja sao os que estao no disco: nada a gravar, e\n"
                    "nenhuma anotacao e criada.\n");
        return 0;
    }

    std::printf("\n");
    imprimirDiferenca(antes, depois, primeiro * bps);
    std::printf("\n");

    if (!confirmar(args, "confirma a gravacao?")) {
        std::printf("cancelado: nada foi gravado.\n");
        return 1;
    }

    // A gravacao desce pela pilha inteira: o registro de desfazer le o
    // conteudo anterior, grava, rele e compara; o cache e o escalonador vem
    // depois. E a unica porta de escrita do programa.
    pilha.topo->escreverFaixa(inicioEmBytes, novos, Prioridade::Interativa);
    pilha.topo->sincronizar();

    // A conferencia final vai direto ao meio fisico, por baixo do cache: o
    // que se quer provar e que o byte chegou a imagem, nao a uma moldura.
    const auto noMeio = pilha.meio->ler(primeiro, quantidade, Prioridade::Interativa);
    const auto divergentes = contarDiferencas(noMeio, depois);

    const auto anotacoes = pilha.desfazer->anotacoes();
    if (anotacoes.empty()) {
        throw std::runtime_error("a escrita foi feita mas nao ha anotacao no registro");
    }
    const auto& a = anotacoes.back();
    pilha.desfazer->salvarRegistro();

    std::printf("\ngravado.\n");
    std::printf("  anotacao ................. %llu, %s\n", static_cast<unsigned long long>(a.id),
                a.instante.c_str());
    std::printf("  verificada pelo registro . %s\n", a.verificada ? "sim (releitura confere)" : "nao");
    std::printf("  releitura do meio fisico . %zu bytes, %zu divergente(s)\n", noMeio.size(),
                divergentes);
    std::printf("  bytes alterados anotados . %zu\n", a.bytesAlterados().size());
    std::printf("  para desfazer ............ disco-cli desfazer %s --escrita --id=%llu\n",
                args.posicionais[0].c_str(), static_cast<unsigned long long>(a.id));

    std::printf(
        "\nO que o numero significa. Antes de gravar, o setor inteiro foi lido e\n"
        "guardado no registro, com o conteudo novo ao lado: e um JOURNAL, a mesma\n"
        "tecnica que o NTFS usa no $LogFile. A gravacao e seguida de releitura e\n"
        "comparacao; zero divergentes significa que o meio tem exatamente o que\n"
        "foi pedido. A edicao de poucos bytes custou %zu setor(es) inteiro(s),\n"
        "porque o setor e a menor unidade que o disco transfere (slide 14).\n",
        quantidade);
    return divergentes == 0 ? 0 : 2;
}

// ===========================================================================
// desfazer
// ===========================================================================

int comandoDesfazer(const Argumentos& argsOriginais) {
    if (argsOriginais.posicionais.empty()) {
        throw std::invalid_argument("uso: desfazer <alvo> --escrita [--tudo | --id=N] [--forcar]");
    }
    exigirEscrita(argsOriginais, "desfazer");
    const auto args = comRegistro(argsOriginais);
    if (!registroExiste(args)) {
        throw std::runtime_error("nao ha registro de desfazer em '" + args.opcao("registro") +
                                 "': nenhuma escrita deste alvo foi anotada");
    }

    const auto pilha = abrirAlvo(args);
    if (pilha.desfazer == nullptr) {
        throw std::runtime_error("a pilha montada nao tem registro de desfazer");
    }
    pilha.desfazer->carregarRegistro();
    const auto anotacoes = pilha.desfazer->anotacoes();

    // Quais desfazer, da mais recente para a mais antiga. Se duas escritas
    // tocaram o mesmo setor, so essa ordem reconstroi o conteudo inicial.
    std::vector<AnotacaoDeEscrita> alvo;
    if (args.temOpcao("id")) {
        const auto id = static_cast<std::uint64_t>(args.opcaoNumero("id", 0));
        const auto it = std::find_if(anotacoes.begin(), anotacoes.end(),
                                     [id](const AnotacaoDeEscrita& a) { return a.id == id; });
        if (it == anotacoes.end()) {
            throw std::invalid_argument("nao ha anotacao " + std::to_string(id) +
                                        " (veja 'registro')");
        }
        if (it->desfeita) {
            std::printf("a anotacao %llu ja foi desfeita.\n", static_cast<unsigned long long>(id));
            return 0;
        }
        alvo.push_back(*it);
    } else {
        for (auto it = anotacoes.rbegin(); it != anotacoes.rend(); ++it) {
            if (it->desfeita) continue;
            alvo.push_back(*it);
            if (!args.temOpcao("tudo")) break;
        }
    }
    if (alvo.empty()) {
        std::printf("nenhuma escrita pendente de desfazer em %s.\n", args.opcao("registro").c_str());
        return 0;
    }

    std::printf("DESFAZER - %zu escrita(s), da mais recente para a mais antiga\n", alvo.size());
    std::printf("  registro ................. %s\n", args.opcao("registro").c_str());

    const auto bps = pilha.topo->bytesPorSetor();
    std::size_t feitas = 0;
    std::size_t bytesConferidos = 0;
    std::size_t divergentesTotais = 0;
    for (const auto& a : alvo) {
        std::printf("\nanotacao %llu - %s - LBA %llu, %zu setor(es), %zu byte(s) alterado(s)\n",
                    static_cast<unsigned long long>(a.id), a.instante.c_str(),
                    static_cast<unsigned long long>(a.primeiroSetor), a.quantidadeDeSetores,
                    a.bytesAlterados().size());

        // O disco ainda esta como a escrita o deixou? Se nao, alguem gravou
        // por cima depois, e restaurar o "antes" apagaria essa outra escrita.
        const auto estado = pilha.desfazer->verificar(a.id);
        if (!estado.confere && !args.temOpcao("forcar")) {
            std::printf(
                "  RECUSADO: %s.\n"
                "  O conteudo atual nao e o que esta escrita deixou; restaura-lo agora\n"
                "  desfaria tambem o que foi gravado depois. Use --forcar para insistir.\n",
                estado.mensagem.c_str());
            continue;
        }

        const auto atual = pilha.meio->ler(a.primeiroSetor, a.quantidadeDeSetores,
                                           Prioridade::Interativa);
        imprimirDiferenca(atual, a.antes, a.primeiroSetor * bps, "no disco agora",
                          "restaurado do registro");

        if (!pilha.desfazer->desfazer(a.id, args.temOpcao("forcar"))) {
            std::printf("  o registro nao desfez a anotacao %llu\n",
                        static_cast<unsigned long long>(a.id));
            continue;
        }
        ++feitas;

        // Conferencia byte a byte, no meio fisico, contra o conteudo anterior
        // guardado no journal.
        const auto restaurado = pilha.meio->ler(a.primeiroSetor, a.quantidadeDeSetores,
                                                Prioridade::Interativa);
        const auto divergentes = contarDiferencas(restaurado, a.antes);
        bytesConferidos += restaurado.size();
        divergentesTotais += divergentes;
        const auto depois = pilha.desfazer->verificar(a.id);
        std::printf("  restaurado: %zu bytes conferidos no meio fisico, %zu divergente(s)\n",
                    restaurado.size(), divergentes);
        std::printf("  registro: %s\n", depois.mensagem.c_str());
    }
    pilha.desfazer->salvarRegistro();

    std::printf("\nresumo: %zu de %zu desfeita(s); %zu bytes conferidos, %zu divergente(s)\n",
                feitas, alvo.size(), bytesConferidos, divergentesTotais);
    std::printf(
        "\nO que o numero significa. Desfazer e o ROLLBACK do journal: o conteudo\n"
        "anterior de cada setor, guardado antes da gravacao, volta ao disco, da\n"
        "escrita mais recente para a mais antiga. Zero divergentes significa que\n"
        "o setor voltou a ser, byte a byte, o que era antes da edicao. A recusa\n"
        "quando o disco mudou por fora e a mesma cautela de um journal real, que\n"
        "so reaplica ou desfaz transacoes cujo estado ele reconhece.\n");
    return divergentesTotais == 0 && feitas == alvo.size() ? 0 : 2;
}

// ===========================================================================
// registro
// ===========================================================================

int comandoRegistro(const Argumentos& argsOriginais) {
    if (argsOriginais.posicionais.empty()) {
        throw std::invalid_argument("uso: registro <alvo> [--registro=arquivo] [--id=N]");
    }
    auto args = comRegistro(argsOriginais);
    args.opcoes.erase("escrita");   // listar nunca grava
    if (!registroExiste(args)) {
        std::printf("nao ha registro de desfazer em '%s': nenhuma escrita deste alvo foi "
                    "anotada.\n",
                    args.opcao("registro").c_str());
        return 0;
    }

    const auto pilha = abrirAlvo(args);
    if (pilha.desfazer == nullptr) {
        throw std::runtime_error("a pilha montada nao tem registro de desfazer");
    }
    pilha.desfazer->carregarRegistro();
    const auto anotacoes = pilha.desfazer->anotacoes();

    std::printf("REGISTRO DE DESFAZER - %s\n", args.opcao("registro").c_str());
    std::printf("  %4s  %-19s %10s %4s %6s %4s %4s  %s\n", "id", "instante", "LBA", "set.",
                "bytes", "ver.", "desf", "estado atual do disco");
    std::printf("  %s\n", std::string(96, '-').c_str());
    std::size_t pendentes = 0;
    for (const auto& a : anotacoes) {
        const auto estado = pilha.desfazer->verificar(a.id);
        if (!a.desfeita) ++pendentes;
        std::printf("  %4llu  %-19.19s %10llu %4zu %6zu %4s %4s  %s\n",
                    static_cast<unsigned long long>(a.id), a.instante.c_str(),
                    static_cast<unsigned long long>(a.primeiroSetor), a.quantidadeDeSetores,
                    a.bytesAlterados().size(), a.verificada ? "sim" : "nao",
                    a.desfeita ? "sim" : "nao", estado.mensagem.c_str());
    }
    std::printf("  %s\n", std::string(96, '-').c_str());
    std::printf("  %zu anotacao(oes), %zu pendente(s) de desfazer\n", anotacoes.size(), pendentes);

    if (args.temOpcao("id")) {
        const auto id = static_cast<std::uint64_t>(args.opcaoNumero("id", 0));
        for (const auto& a : anotacoes) {
            if (a.id != id) continue;
            std::printf("\nanotacao %llu, origem '%s'\n", static_cast<unsigned long long>(id),
                        a.origem.c_str());
            imprimirDiferenca(a.antes, a.depois,
                              a.primeiroSetor * pilha.topo->bytesPorSetor());
        }
    }

    std::printf(
        "\nO que o numero significa. Cada linha e uma transacao do journal: onde\n"
        "foi gravado, quantos bytes mudaram, se a releitura confirmou a gravacao\n"
        "e se ja foi desfeita. A ultima coluna e conferida agora, relendo o disco:\n"
        "e a diferenca entre o que o registro afirma e o que o meio contem.\n");
    return 0;
}

const RegistraComando regEditar{{
    "editar",
    "edicao hexadecimal de setor, com confirmacao e registro de desfazer",
    "editar <alvo> <lba> <offset> <bytes em hex> --escrita [--sim] [--particao=N]",
    comandoEditar,
}};

const RegistraComando regDesfazer{{
    "desfazer",
    "devolve ao disco o conteudo anterior de uma escrita registrada",
    "desfazer <alvo> --escrita [--tudo | --id=N] [--forcar]",
    comandoDesfazer,
}};

const RegistraComando regRegistro{{
    "registro",
    "lista as anotacoes do registro de desfazer e o estado atual de cada uma",
    "registro <alvo> [--registro=arquivo] [--id=N]",
    comandoRegistro,
}};

}  // namespace
}  // namespace disco::cli
