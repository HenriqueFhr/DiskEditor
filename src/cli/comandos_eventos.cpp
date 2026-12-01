// ---------------------------------------------------------------------------
// src/cli/comandos_eventos.cpp  -  o vetor de interrupcao, na linha de comando
//
//   eventos                          mostra o vetor (tipo -> rotina, classe,
//                                    mascaravel, prioridade)
//   eventos <alvo>                   varre o alvo e mostra o registro de
//                                    eventos, com os cinco passos de cada um
//   eventos <alvo> --escrever=LBA    escrita interrompivel: Ctrl-C espera ela
//                                    terminar; Ctrl-Break a desfaz
//   eventos --demonstrar             mascara, adiamento e prioridade ao vivo
//   eventos --fabricar=DEFEITO <saida.img>
//                                    cria um alvo corrompido de proposito
//
// Durante a varredura e a escrita o Ctrl-C do console NAO mata o processo: a
// rotina instalada por SetConsoleCtrlHandler o transforma em evento.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <cstdio>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "disco/arquivos/sondas_de_eventos.hpp"
#include "disco/cli/comando.hpp"
#include "disco/nucleo/diario.hpp"
#include "disco/dispositivo/dispositivo_observado.hpp"
#include "disco/nucleo/vetor_de_eventos.hpp"
#include "disco/particao/tabela_particoes.hpp"

namespace disco::cli {
namespace {

std::vector<std::string> separarPorVirgula(const std::string& s) {
    std::vector<std::string> partes;
    std::stringstream ss(s);
    std::string p;
    while (std::getline(ss, p, ',')) {
        if (!p.empty()) partes.push_back(p);
    }
    return partes;
}

TipoDeEvento exigirTipo(const std::string& nome) {
    const auto t = tipoPorNome(nome);
    if (!t) {
        throw std::invalid_argument(
            "evento desconhecido: '" + nome +
            "' (use leitura, escrita, protecao, crc-gpt, fixup, assinatura, remocao, "
            "ctrl-break, ctrl-c ou temporizador)");
    }
    return *t;
}

void imprimirVetor(const DespachanteDeEventos& d) {
    std::printf("vetor de tratadores de eventos\n\n");
    std::printf("  %-3s %-27s %-24s %-11s %-4s %s\n", "n", "evento", "classe", "mascaravel",
                "prio", "rotina -> mascara atual");
    for (const auto& e : d.vetor()) {
        std::printf("  %-3zu %-27s %-24s %-11s %-4d %s -> %s\n",
                    static_cast<std::size_t>(e.tipo), nomeDoTipo(e.tipo),
                    nomeDaClasse(e.classe), e.mascaravel ? "sim"
                    : (e.classe == ClasseDeEvento::Sincrono ? "NAO (exc.)" : "NAO (NMI)"),
                    e.prioridade, e.rotina.c_str(), nomeDoModo(d.mascara(e.tipo)));
    }
    std::printf(
        "\n  prioridade: maior = mais urgente; ordena os PENDENTES. Um evento\n"
        "  sincrono nao espera na fila: e tratado no ponto em que a operacao o causa.\n");
}

void imprimirRegistro(const DespachanteDeEventos& d, bool resumido) {
    const auto reg = d.registro();
    std::printf("\nregistro de eventos (%zu linha%s)\n", reg.size(), reg.size() == 1 ? "" : "s");
    if (reg.empty()) {
        std::printf("  nenhum evento\n");
        return;
    }
    for (const auto& r : reg) {
        const std::string recuo(static_cast<std::size_t>(r.profundidade) * 4, ' ');
        std::printf("\n%s  #%llu  %s  [%s]", recuo.c_str(),
                    static_cast<unsigned long long>(r.sequencia), nomeDoTipo(r.evento.tipo),
                    nomeDoDesfecho(r.desfecho));
        if (r.ordemDeAtendimento != 0) {
            std::printf("  atendido em %llu.o",
                        static_cast<unsigned long long>(r.ordemDeAtendimento));
        }
        if (r.evento.setor) {
            std::printf("  LBA %llu", static_cast<unsigned long long>(*r.evento.setor));
        }
        std::printf("\n");
        // O registro de eventos tambem vai para o diario: impresso, ele some
        // quando o console fecha.
        diario::info("eventos",
                     "#" + std::to_string(r.sequencia) + " " + nomeDoTipo(r.evento.tipo) +
                         " [" + nomeDoDesfecho(r.desfecho) + "]" +
                         (r.evento.setor ? " LBA " + std::to_string(*r.evento.setor) : "") +
                         (r.evento.origem.empty() && r.evento.detalhe.empty()
                              ? ""
                              : " - " + r.evento.origem + ": " + r.evento.detalhe));
        if (!r.evento.origem.empty() || !r.evento.detalhe.empty()) {
            std::printf("%s      %s: %s\n", recuo.c_str(), r.evento.origem.c_str(),
                        r.evento.detalhe.c_str());
        }
        if (resumido) continue;
        for (const auto& p : r.passos) std::printf("%s      %s\n", recuo.c_str(), p.c_str());
    }
}

void imprimirContadores(const DespachanteDeEventos& d) {
    std::printf("\ncontadores\n");
    std::printf("  %-27s %10s %8s %8s %11s\n", "evento", "sinalizados", "tratados",
                "adiados", "descartados");
    for (const auto& e : d.vetor()) {
        const auto c = d.contadores(e.tipo);
        if (c.sinalizados == 0) continue;
        std::printf("  %-27s %10llu %8llu %8llu %11llu\n", nomeDoTipo(e.tipo),
                    static_cast<unsigned long long>(c.sinalizados),
                    static_cast<unsigned long long>(c.tratados),
                    static_cast<unsigned long long>(c.adiados),
                    static_cast<unsigned long long>(c.descartados));
    }
    if (d.pendentes() != 0) {
        std::printf("  ainda pendentes (mascarados): %zu\n", d.pendentes());
    }
}

/// --mascarar=ctrl-c,temporizador:descartar
void aplicarMascaras(DespachanteDeEventos& d, const Argumentos& args) {
    for (const auto& item : separarPorVirgula(args.opcao("mascarar"))) {
        const auto doisPontos = item.find(':');
        const std::string nome = item.substr(0, doisPontos);
        ModoDeMascara modo = ModoDeMascara::Adiar;
        if (doisPontos != std::string::npos) {
            const std::string m = item.substr(doisPontos + 1);
            if (m == "descartar") {
                modo = ModoDeMascara::Descartar;
            } else if (m != "adiar") {
                throw std::invalid_argument("modo de mascara '" + m +
                                            "': use adiar ou descartar");
            }
        }
        const auto t = exigirTipo(nome);
        if (!d.mascarar(t, modo)) {
            std::printf("mascara recusada: '%s' nao e mascaravel\n", nomeDoTipo(t));
        }
    }
}

/// --injetar=ctrl-c@2,remocao@5  ->  pares (unidade, tipo)
std::vector<std::pair<std::size_t, TipoDeEvento>> lerInjecoes(const Argumentos& args) {
    std::vector<std::pair<std::size_t, TipoDeEvento>> v;
    for (const auto& item : separarPorVirgula(args.opcao("injetar"))) {
        const auto arroba = item.find('@');
        if (arroba == std::string::npos) {
            throw std::invalid_argument("--injetar espera EVENTO@N, por exemplo ctrl-c@2");
        }
        v.emplace_back(static_cast<std::size_t>(Argumentos::numero(item.substr(arroba + 1))),
                       exigirTipo(item.substr(0, arroba)));
    }
    return v;
}

void injetar(DespachanteDeEventos& d,
             const std::vector<std::pair<std::size_t, TipoDeEvento>>& injecoes,
             std::size_t ponto) {
    for (const auto& [quando, tipo] : injecoes) {
        if (quando == ponto) {
            d.sinalizar(Evento{tipo, "--injetar", "injetado antes do ponto " +
                                                      std::to_string(ponto),
                               std::nullopt});
        }
    }
}

int demonstrar() {
    DespachanteDeEventos d;
    // Duas instrucoes separadas de proposito: como argumentos do mesmo printf,
    // a ordem de avaliacao nao e especificada e a contagem sairia errada.
    const auto fronteira = [&] {
        const std::size_t atendidos = d.atenderPendentes();
        std::printf("   fronteira de instrucao: %zu atendido(s), %zu pendente(s)\n",
                    atendidos, d.pendentes());
    };
    const auto chega = [&](TipoDeEvento t) {
        d.sinalizar(Evento{t, "demonstracao", "sinalizado pela demonstracao", std::nullopt});
    };
    std::printf("demonstracao: mascara, adiamento e prioridade\n\n");
    std::printf("1. secao sem interrupcoes (CLI): os mascaraveis passam a ser adiados\n");
    {
        SecaoSemInterrupcoes sem(d);
        std::printf("2. chegam, nesta ordem: temporizador, Ctrl-C, Ctrl-C\n");
        chega(TipoDeEvento::Temporizador);
        chega(TipoDeEvento::InterrupcaoDoUsuario);
        chega(TipoDeEvento::InterrupcaoDoUsuario);
        fronteira();
        std::printf("3. chega Ctrl-Break (NAO mascaravel)\n");
        chega(TipoDeEvento::InterrupcaoForcada);
        fronteira();
        std::printf("4. chega a remocao do dispositivo, ainda dentro da secao\n");
        chega(TipoDeEvento::RemocaoDoDispositivo);
    }
    std::printf("5. fim da secao (STI): a mascara anterior volta\n");
    fronteira();
    std::printf("\nordem de atendimento esperada: Ctrl-Break (na secao, porque e NMI);\n"
                "depois remocao (15), Ctrl-C (8), Ctrl-C (8, empate por chegada) e\n"
                "temporizador (4), embora o temporizador tenha chegado primeiro.\n");
    imprimirRegistro(d, true);
    imprimirContadores(d);
    return 0;
}

int fabricar(const Argumentos& args) {
    const auto defeito = defeitoPorNome(args.opcao("fabricar"));
    if (!defeito) {
        throw std::invalid_argument(
            "--fabricar: use nenhum, crc-gpt, assinatura-mbr, assinatura-volume, "
            "fixup-mft ou fixup-indx");
    }
    if (args.posicionais.empty()) {
        throw std::invalid_argument("informe o arquivo de saida");
    }
    std::string onde;
    const auto bytes = fabricarAlvoComDefeito(*defeito, &onde);
    auto destino = criarImagem(args.posicionais[0], bytes.size(), 512,
                               args.temOpcao("sobrescrever"));
    destino->escreverSetores(0, bytes.size() / 512, bytes);
    destino->sincronizar();
    std::printf("alvo criado: %s (%s)\n  defeito: %s\n", args.posicionais[0].c_str(),
                tamanhoLegivel(bytes.size()).c_str(), onde.c_str());
    std::printf("\nexperimente: disco-cli eventos %s\n", args.posicionais[0].c_str());
    return 0;
}

int escrever(const Argumentos& args, DespachanteDeEventos& d, DispositivoPtr alvo,
             const PilhaDeDispositivos& pilha) {
    const auto inicio = static_cast<Lba>(Argumentos::numero(args.opcao("escrever")));
    const auto setores = static_cast<std::size_t>(args.opcaoNumero("n", 8));
    const auto pausa = args.opcaoNumero("pausa", 0);
    const auto injecoes = lerInjecoes(args);

    // Sem registro de desfazer a escrita nao seria reversivel: recusa, como
    // `editar`.
    if (pilha.desfazer == nullptr) {
        throw std::runtime_error("a pilha montada nao tem registro de desfazer: a escrita nao "
                                 "seria reversivel, e por isso nao e feita");
    }
    // As mesmas faixas que `editar` protege: o setor 0 e a GPT.
    for (auto& faixa : faixasDoParticionamento(lerTabelaDeParticoes(*pilha.topo),
                                               pilha.topo->totalDeSetores())) {
        pilha.desfazer->protegerFaixa(std::move(faixa));
    }
    // O MESMO arquivo de registro de `editar`, `desfazer` e `registro`: as
    // anotacoes anteriores sao carregadas para que esta escrita se some a
    // elas, e nao as apague ao salvar.
    const std::string arquivo = pilha.desfazer->arquivoDoRegistro();
    {
        std::error_code erro;
        if (std::filesystem::exists(arquivo, erro)) pilha.desfazer->carregarRegistro();
    }

    // Sem --byte, regrava o proprio conteudo: uma escrita real que nao muda o
    // meio. Com --byte, preenche com o valor dado (e o desfazer tem o que
    // restaurar de verdade).
    std::vector<std::byte> dados = alvo->ler(inicio, setores);
    if (args.temOpcao("byte")) {
        const auto b = static_cast<std::uint8_t>(Argumentos::numero(args.opcao("byte")));
        std::fill(dados.begin(), dados.end(), static_cast<std::byte>(b));
    }

    OpcoesDaEscritaInterrompivel o;
    o.setoresPorUnidade = static_cast<std::size_t>(args.opcaoNumero("unidade", 1));
    o.antesDaUnidade = [&](std::size_t u) {
        std::printf("  unidade %zu ...\n", u);
        std::fflush(stdout);
        if (pausa > 0) std::this_thread::sleep_for(std::chrono::milliseconds(pausa));
        injetar(d, injecoes, u);
    };

    std::printf("escrita interrompivel: %zu setores a partir do LBA %llu, %zu por unidade\n",
                setores, static_cast<unsigned long long>(inicio), o.setoresPorUnidade);
    if (pausa > 0) {
        std::printf("(pausa de %lld ms por unidade: aperte Ctrl-C ou Ctrl-Break agora)\n",
                    pausa);
    }
    const auto r = escreverComInterrupcoes(*alvo, d, inicio, dados, o);
    // O registro ja e gravado antes de cada setor (write-ahead); salvar aqui
    // garante o estado final, inclusive as anotacoes do desfazer interno.
    pilha.desfazer->salvarRegistro();

    using D = ResultadoDaEscritaInterrompivel::Desfecho;
    std::printf("\ndesfecho: %s  (%zu de %zu unidades gravadas, %zu desfeitas)\n",
                nomeDoDesfecho(r.desfecho), r.unidadesGravadas, r.unidadesPlanejadas,
                r.unidadesDesfeitas);
    if (!r.motivo.empty()) std::printf("motivo: %s\n", r.motivo.c_str());
    if (!r.setoresNaoRestaurados.empty()) {
        std::printf("setores NAO restaurados: %zu (as anotacoes estao no registro de "
                    "desfazer: veja 'registro')\n",
                    r.setoresNaoRestaurados.size());
    }
    std::printf("registro de desfazer: %s\n", arquivo.c_str());
    if (r.desfecho == D::Concluida) {
        // Uma anotacao por unidade: desfazer so a ultima devolveria um setor.
        std::printf("para desfazer (%zu anotacoes, uma por unidade): "
                    "disco-cli desfazer %s --escrita --tudo\n",
                    r.unidadesGravadas, args.posicionais[0].c_str());
    }
    if (r.encerramentoPedido) {
        std::printf(r.desfecho == D::Concluida
                        ? "uma rotina pediu o encerramento: atendida DEPOIS da escrita\n"
                        : "uma rotina pediu o encerramento da operacao\n");
    }
    imprimirRegistro(d, args.temOpcao("resumo"));
    imprimirContadores(d);
    return r.desfecho == D::Concluida ? 0 : (r.desfecho == D::Inconsistente ? 4 : 3);
}

int comandoEventos(const Argumentos& args) {
    if (args.temOpcao("demonstrar")) return demonstrar();
    if (args.temOpcao("fabricar")) return fabricar(args);

    DespachanteDeEventos d;
    aplicarMascaras(d, args);
    imprimirVetor(d);
    if (args.posicionais.empty()) return 0;

    // A escrita usa o registro de desfazer padrao do alvo (o mesmo de
    // `editar`), salvo --registro explicito. Sem isto, abrirAlvo gravaria num
    // arquivo da pasta atual que `desfazer` e `registro` nao procuram.
    Argumentos a = args;
    if (a.temOpcao("escrever") && !a.temOpcao("registro")) {
        a.opcoes["registro"] = caminhoPadraoDoRegistro(a.posicionais[0]);
    }
    const auto pilha = abrirAlvo(a);
    // O decorador fica POR CIMA da pilha: ve as falhas que sobem dela, sem
    // mudar nada embaixo.
    auto alvo = observarDispositivo(pilha.topo, d);
    LigacaoDoConsole console(d);

    if (a.temOpcao("escrever")) return escrever(a, d, alvo, pilha);

    const auto injecoes = lerInjecoes(args);
    OpcoesDaVarredura o;
    o.limiteDeRegistrosMft = static_cast<std::size_t>(args.opcaoNumero("registros", 256));
    o.antesDaEstrutura = [&](std::size_t e) { injetar(d, injecoes, e); };

    std::printf("\nvarredura de %s\n", alvo->info().descricao.c_str());
    const auto relato = varrerComEventos(alvo, d, o);
    for (const auto& p : relato.passos) std::printf("  %s\n", p.c_str());
    std::printf("  %zu estrutura(s) examinada(s)%s\n", relato.estruturasExaminadas,
                relato.interrompida ? ", varredura INTERROMPIDA" : "");
    imprimirRegistro(d, args.temOpcao("resumo"));
    imprimirContadores(d);

    if (args.temOpcao("didatico")) {
        std::printf(
            "\nO vetor de interrupcao (slide 05) guarda, para cada numero de evento,\n"
            "o endereco da rotina que o trata. Aqui o numero e o TipoDeEvento e o\n"
            "endereco e a rotina instalada. Excecoes (sincronas) nascem da propria\n"
            "operacao - um CRC que nao confere, um fixup que nao bate - e sao\n"
            "tratadas na hora. Interrupcoes (assincronas) vem de fora - Ctrl-C,\n"
            "remocao do meio - e esperam a proxima fronteira. Analogia em modo\n"
            "usuario: nao ha IDT nem desvio da CPU; a fronteira e um ponto de\n"
            "atendimento chamado pela operacao entre uma estrutura e a seguinte.\n");
    }
    return relato.interrompida ? 3 : 0;
}

const RegistraComando regEventos{{
    "eventos",
    "vetor de tratadores de eventos: excecao x interrupcao, mascara, prioridade",
    "eventos [<alvo>] [--mascarar=EV[:adiar|:descartar],...] [--injetar=EV@N,...]\n"
    "        [--escrever=LBA -n N [--byte=0xNN] [--unidade=S] [--pausa=ms] --escrita]\n"
    "        [--resumo] [--registros=N] | --demonstrar | --fabricar=DEFEITO <saida.img>",
    comandoEventos,
}};

}  // namespace
}  // namespace disco::cli
