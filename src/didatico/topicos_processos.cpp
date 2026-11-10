// ---------------------------------------------------------------------------
// src/didatico/topicos_processos.cpp  -  unidades 7 a 10
//
// Processo I, II e III e escalonamento de processos.
//
// Este e o grupo em que o trabalho corre mais risco de virar simulacao, e por
// isso cada topico aponta para o lugar em que o conceito faz parte do caminho
// de execucao real: o pool que varre o volume, as travas que a edicao de um
// arquivo precisa, a fila de requisicoes que de fato vai ao disco.
// ---------------------------------------------------------------------------
#include "disco/didatico/didatico.hpp"

namespace disco::didatico {

std::vector<Topico> topicosDeProcessos() {
    return {
    // -- unidade 7: processo I ---------------------------------------------
    {
        .id = "pcb",
        .nome = "PCB - bloco de controle do processo",
        .unidade = 7,
        .slide = "07-ProcessoI",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O sistema operacional materializa o processo atraves do PCB (Process\n"
            "Control Block), tambem chamado descritor de processo. Os slides listam\n"
            "o conteudo: ponteiros, estado, nome, propriedade, registradores,\n"
            "limites de memoria e lista de arquivos abertos. O processo tem tres\n"
            "elementos: contexto de hardware, contexto de software (identificacao,\n"
            "quotas, privilegios) e espaco de enderecamento.",
        .ondeNoPrograma =
            "DescritorDeTarefa: id (papel do PID), nome, idDoPai, filhos, estado, "
            "prioridade estatica e dinamica, contabilidade de tempo, quotas de "
            "setores e de molduras. RetratoDaTarefa e a copia imutavel que a "
            "interface le sem travar o nucleo.",
        .comoObservar = "disco-cli tarefas demo.img --particao=1",
        .estruturasReais = {"DescritorDeTarefa", "RetratoDaTarefa"},
    },
    {
        .id = "estados-do-processo",
        .nome = "Estados do processo",
        .unidade = 7,
        .slide = "07-ProcessoI",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Execucao (running), Pronto (ready) e Espera (wait), com a espera\n"
            "subdividida em Espera - aguarda a conclusao de uma operacao - e\n"
            "Bloqueado - aguarda autorizacao para usar um recurso que pode nao\n"
            "estar disponivel. O ciclo e executa, espera, executa.",
        .ondeNoPrograma =
            "EstadoDaTarefa: Nova, Pronta, Execucao, Espera, Bloqueada, Suspensa, "
            "Terminada. A distincao dos slides fica visivel: Espera e usada ao pedir "
            "E/S (ContextoDeTarefa::EmEspera) e Bloqueada ao aguardar trava ou join.",
        .comoObservar = "disco-cli tarefas demo.img --particao=1",
        .estruturasReais = {"EstadoDaTarefa", "nomeDoEstado()"},
    },
    {
        .id = "transicoes-de-estado",
        .nome = "Transicoes nomeadas: dispatch, timerunout, wakeup",
        .unidade = 7,
        .slide = "07-ProcessoI",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Sao quatro as mudancas de estado: Pronto -> Execucao (dispatch),\n"
            "Execucao -> Espera (pedido de E/S), Espera -> Pronto (wakeup) e\n"
            "Execucao -> Pronto (timerunout, fim da fatia de tempo). O slide e\n"
            "explicito: NAO existe transicao Espera -> Execucao. Mudancas\n"
            "voluntarias vem do proprio programa; involuntarias, do sistema.",
        .ondeNoPrograma =
            "TransicaoDaTarefa e EventoDaTarefa: cada transicao e registrada com o "
            "nome do slide, o estado de origem, o de destino, o instante e um "
            "detalhe. Ao sair da espera o nucleo registra WakeUp (para Pronta) e so "
            "depois Dispatch (para Execucao) - nunca Espera -> Execucao.",
        .comoObservar = "disco-cli tarefas demo.img --particao=1 --didatico",
        .estruturasReais = {"EventoDaTarefa", "nomeDaTransicao()"},
    },
    {
        .id = "filas-de-prontos-e-espera",
        .nome = "Listas encadeadas de prontos e de espera",
        .unidade = 7,
        .slide = "07-ProcessoI",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Para controlar os processos o sistema operacional cria listas\n"
            "encadeadas: uma de processos prontos e uma de processos em espera. O\n"
            "escalonador retira da fila de prontos; a conclusao de uma operacao de\n"
            "E/S transfere da fila de espera para a de prontos.",
        .ondeNoPrograma =
            "GerenciadorDeTarefas::filaDeProntos() e filaDeEspera() devolvem as duas "
            "listas na ordem em que o nucleo as mantem.",
        .comoObservar = "disco-cli tarefas demo.img --particao=1",
        .estruturasReais = {"filaDeProntos()", "filaDeEspera()"},
    },
    {
        .id = "fork-join",
        .nome = "FORK e JOIN",
        .unidade = 7,
        .slide = "07-ProcessoI / 08-ProcessoII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "No Unix, FORK cria um processo concorrente e JOIN cria um processo em\n"
            "que o chamador aguarda o termino do chamado. No MS-DOS o processo pai\n"
            "sempre espera pelo filho. A criacao e hierarquica: se o pai deixa de\n"
            "existir, os filhos tambem.",
        .ondeNoPrograma =
            "ContextoDeTarefa::criarSubtarefa (FORK) e aguardar (JOIN). O filho herda "
            "a prioridade do pai e entra em DescritorDeTarefa::filhos. No join, se o "
            "filho ainda nao foi reivindicado por nenhuma thread, ele e executado na "
            "propria thread do pai - a solucao para o impasse de pool.",
        .comoObservar = "disco-cli tarefas demo.img --particao=1",
        .estruturasReais = {"DescritorDeTarefa::idDoPai", "DescritorDeTarefa::filhos"},
    },
    {
        .id = "arvore-de-processos",
        .nome = "Subprocesso e arvore de processos",
        .unidade = 7,
        .slide = "07-ProcessoI",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Subprocessos formam uma estrutura de arvore de pais e filhos. Dividir\n"
            "a aplicacao em partes concorrentes aumenta o throughput. Cada\n"
            "subprocesso tem contexto de hardware, contexto de software e espaco de\n"
            "enderecamento proprios; a thread, ao contrario, compartilha o espaco de\n"
            "enderecamento e so tem contexto proprio.",
        .ondeNoPrograma =
            "A varredura do volume e uma tarefa coordenadora que cria subtarefas, "
            "uma por faixa de arquivos. Como sao threads, compartilham o cache de "
            "setores e o volume aberto - e por isso a exclusao mutua e obrigatoria, "
            "nao decorativa.",
        .comoObservar = "disco-cli tarefas demo.img --particao=1",
        .estruturasReais = {"DescritorDeTarefa::filhos"},
    },
    {
        .id = "mudanca-de-contexto",
        .nome = "Mudanca de contexto (context switching)",
        .unidade = 7,
        .slide = "07-ProcessoI",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A troca de processos salva o conteudo dos registradores do processo que\n"
            "sai (PC, SP e bits de estado) e carrega o do processo que entra. O\n"
            "contexto de hardware existe para isso. A troca custa tempo, e esse\n"
            "custo e o overhead que o quantum pequeno multiplica.",
        .ondeNoPrograma =
            "DescritorDeTarefa::trocasDeContexto e EstatisticasDeTarefas::"
            "trocasDeContexto, contadas em cada dispatch e em cada preempcao. O "
            "escalonador de E/S conta as suas em "
            "EstatisticasDeEscalonamento::trocasDeContexto.",
        .comoObservar = "disco-cli tarefas demo.img --particao=1",
        .estruturasReais = {"EstatisticasDeTarefas::trocasDeContexto"},
    },
    {
        .id = "throughput",
        .nome = "Throughput",
        .unidade = 7,
        .slide = "07-ProcessoI / 10-EscalonamentoProcessos",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Throughput e a quantidade de trabalho processado em um determinado\n"
            "espaco de tempo. Maximizar o throughput e um dos objetivos do\n"
            "escalonamento, em equilibrio com o tempo de resposta.",
        .ondeNoPrograma =
            "EstatisticasDeEscalonamento::throughput() = requisicoes atendidas por "
            "segundo. O comando bench o imprime por politica, sobre a MESMA "
            "sequencia de requisicoes.",
        .comoObservar = "disco-cli bench demo.img --particao=1 --escalonador=todas",
        .estruturasReais = {"EstatisticasDeEscalonamento"},
    },
    {
        .id = "quotas",
        .nome = "Quotas do contexto de software",
        .unidade = 7,
        .slide = "07-ProcessoI",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O contexto de software divide-se em identificacao (PID, UID), quotas e\n"
            "privilegios. As quotas sao os limites de cada recurso que o processo\n"
            "pode alocar: tamanho maximo de arquivo, memoria maxima, numero maximo\n"
            "de subprocessos.",
        .ondeNoPrograma =
            "DescritorDeTarefa::quotaDeSetores e quotaDeMolduras; o controle de "
            "concessao fica no Banqueiro, com a tabela P/T/M sobre molduras de cache, "
            "buffers de leitura e descritores abertos.",
        .comoObservar = "disco-cli banqueiro",
        .estruturasReais = {"LinhaDoBanqueiro", "RecursoContavel"},
    },

    // -- unidade 8: processo II --------------------------------------------
    {
        .id = "cpu-bound-x-io-bound",
        .nome = "CPU-bound x I/O-bound",
        .unidade = 8,
        .slide = "08-ProcessoII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O processo CPU-bound passa a maior parte do tempo em estado de\n"
            "execucao e realiza poucas operacoes de entrada e saida. O I/O-bound\n"
            "passa a maior parte do tempo em estado de espera, porque realiza um\n"
            "numero muito grande de operacoes de E/S. A classificacao alimenta o\n"
            "escalonamento por prioridades da unidade 10.",
        .ondeNoPrograma =
            "PerfilDaTarefa e DescritorDeTarefa::perfil(), calculado pela razao "
            "medida entre tempoDeEsperaDeIoMs e tempoDeProcessamentoMs - "
            "classificacao MEDIDA, nao declarada. Percorrer a FAT e varrer o $Bitmap "
            "saem I/O-bound; calcular somas de verificacao sai CPU-bound. O comando "
            "cpu <imagem> --medir cronometra tres tarefas reais e as classifica; a "
            "medida e ruidosa (o CRC32 oscila entre os dois perfis numa imagem que o "
            "Windows mantem em cache).",
        .comoObservar = "disco-cli tarefas demo.img --particao=1",
        .estruturasReais = {"PerfilDaTarefa", "DescritorDeTarefa::perfil()"},
    },
    {
        .id = "exclusao-mutua",
        .nome = "Exclusao mutua",
        .unidade = 8,
        .slide = "08-ProcessoII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Exclusao mutua e a solucao mais simples para o compartilhamento de\n"
            "recursos: impedir que dois processos acessem o mesmo recurso ao mesmo\n"
            "tempo. As tres exigencias sao: nenhum processo pode bloquear outro que\n"
            "esteja fora da sua regiao critica; nenhum processo pode esperar\n"
            "indefinidamente para entrar na sua (starvation); e nunca dois podem\n"
            "estar na regiao critica ao mesmo tempo.",
        .ondeNoPrograma =
            "A tabela de molduras do CacheDeSetores e a regiao critica mais "
            "disputada do programa, protegida por mutex. A FAT em cache tem a sua "
            "trava propria (VolumeFAT32::travaDaFat_), e o GerenciadorDeTravas "
            "oferece travas nomeadas sobre os recursos do volume.",
        .comoObservar = "disco-cli travas",
        .estruturasReais = {"CacheDeSetores (tabela de molduras)", "travaDaFat_"},
    },
    {
        .id = "regiao-critica",
        .nome = "Regiao critica",
        .unidade = 8,
        .slide = "08-ProcessoII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Regiao critica e o trecho de codigo em que o recurso compartilhado e\n"
            "manipulado. O processo avisa que vai entrar e avisa que saiu. O exemplo\n"
            "dos slides e a conta bancaria: dois processos lendo, alterando e\n"
            "gravando o mesmo saldo produzem resultado errado.",
        .ondeNoPrograma =
            "A escrita de setor e um ler-modificar-gravar: Dispositivo::escreverFaixa "
            "le os setores que contem a faixa, altera os bytes e grava de volta. Sem "
            "exclusao mutua, duas edicoes concorrentes na mesma faixa perdem uma das "
            "duas alteracoes - a conta bancaria do slide, com consequencia fisica no "
            "sistema de arquivos.",
        .comoObservar = "disco-cli editar demo.img 4098 0 4C494E4841 --escrita --sim",
        .estruturasReais = {"Dispositivo::escreverFaixa", "AnotacaoDeEscrita"},
    },
    {
        .id = "produtor-consumidor",
        .nome = "Produtor / consumidor e sincronizacao condicional",
        .unidade = 8,
        .slide = "08-ProcessoII / 09-ProcessoIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Na sincronizacao condicional o processo e colocado em espera conforme o\n"
            "estado do recurso, e nao conforme a posse dele: o produtor espera com o\n"
            "buffer cheio, o consumidor espera com o buffer vazio. A solucao dos\n"
            "slides usa dois semaforos contadores, 'vazio' e 'cheio', mais um mutex.",
        .ondeNoPrograma =
            "FilaLimitada<T>: dois Semaforo (vazias_ e cheias_) e um mutex. Mede "
            "bloqueiosDeProdutor (consumidor lento) e bloqueiosDeConsumidor (produtor "
            "lento), alem da maior ocupacao observada - o gargalo em numero. "
            "Hoje so os testes a exercitam: nenhum comando nem painel a usa ainda.",
        .comoObservar = "build\\teste_tarefas.exe  (caso \"produtor/consumidor: a fila "
                        "limitada nao perde nem duplica item\")",
        .estruturasReais = {"FilaLimitada", "Semaforo::vezesQueBloqueou()"},
    },
    {
        .id = "starvation",
        .nome = "Starvation e envelhecimento",
        .unidade = 8,
        .slide = "08-ProcessoII / 10-EscalonamentoProcessos",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Starvation e o processo esperar indefinidamente para ser atendido. E\n"
            "uma das tres exigencias da exclusao mutua e um dos objetivos do\n"
            "escalonamento. O remedio dos slides e a prioridade dinamica: todo\n"
            "processo que sai do estado de espera recebe um acrescimo de prioridade.",
        .ondeNoPrograma =
            "No EscalonadorDeCpu, a carga 'starvation' tem um processo LOTE de baixa "
            "prioridade e uma corrente de processos de alta prioridade. Sem "
            "envelhecimento o LOTE espera 30 u.t. e so roda quando a corrente acaba; "
            "com ConfigDoEscalonadorDeCpu::envelhecimento a cada 3 u.t. na fila, roda "
            "no instante 9. MetricasDeProcesso::maiorEsperaContinua e o indicio. O "
            "EscalonadorDeIO tem o mesmo remedio para requisicoes de disco, e em "
            "tarefas prioridadeDinamica sobe a cada wakeup.",
        .comoObservar =
            "disco-cli cpu --carga=starvation --politica=prioridade --envelhecimento --intervalo=3",
        .estruturasReais = {"ConfigDoEscalonadorDeCpu::envelhecimento",
                            "MetricasDeProcesso::maiorEsperaContinua"},
    },
    {
        .id = "suspensao-x-bloqueio",
        .nome = "Operacoes sobre processos: suspensao x bloqueio",
        .unidade = 8,
        .slide = "08-ProcessoII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "As operacoes sobre processos sao criar, destruir, suspender, retornar,\n"
            "alterar prioridade, bloquear, desbloquear e despachar. Suspensao e\n"
            "administrativa, feita por breves periodos para atender um pico de\n"
            "carga; bloqueio e falta de condicao logica para prosseguir - o processo\n"
            "nao pode rodar nem com o processador livre.",
        .ondeNoPrograma =
            "GerenciadorDeTarefas::suspender e retomar (EstadoDaTarefa::Suspensa, "
            "transicoes Suspensao e Retomada) de um lado; EstadoDaTarefa::Bloqueada, "
            "usada ao esperar trava ou join, do outro.",
        .comoObservar = "disco-cli tarefas demo.img --particao=1",
        .estruturasReais = {"TransicaoDaTarefa::Suspensao", "TransicaoDaTarefa::Bloqueio"},
    },

    // -- unidade 9: processo III -------------------------------------------
    {
        .id = "semaforo",
        .nome = "Semaforo: Down e Up, P(S) e V(S)",
        .unidade = 9,
        .slide = "09-ProcessoIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Semaforo e uma variavel inteira nao negativa manipulavel apenas por\n"
            "duas instrucoes: Down (P, sleep) e Up (V, wakeup). P(S): se S = 0,\n"
            "bloqueia o processo; senao S := S - 1. V(S): S := S + 1 e a fila anda.\n"
            "Com valor inicial 1 e um mutex; com valor inicial n e um semaforo\n"
            "contador, usado para contar os recursos de um pool.",
        .ondeNoPrograma =
            "Semaforo, com down()/up() e os nomes dos slides, implementado sobre "
            "mutex e variavel de condicao - nao sobre espera ocupada. Guarda o valor "
            "minimo observado e quantas vezes alguem dormiu nele.",
        .comoObservar = "disco-cli tarefas demo.img --particao=1 --didatico",
        .estruturasReais = {"Semaforo", "FilaLimitada (vazias_ / cheias_)"},
    },
    {
        .id = "test-and-set",
        .nome = "Test-and-set e espera ocupada",
        .unidade = 9,
        .slide = "09-ProcessoIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Test-and-set e uma instrucao INDIVISIVEL que le uma variavel, guarda o\n"
            "conteudo em outra area e atribui o novo valor. As solucoes de software\n"
            "baseadas nela sofrem de espera ocupada: o processo queima processador\n"
            "num laco em vez de dormir. E por isso que os slides passam dela ao\n"
            "semaforo.",
        .ondeNoPrograma =
            "TravaDeGiro: std::atomic_flag com test_and_set em laco, com o contador "
            "giros() mostrando o processamento desperdicado. Existe para comparacao e "
            "NAO e usada no caminho normal do programa.",
        .comoObservar = "disco-cli didatico test-and-set",
        .estruturasReais = {"TravaDeGiro::giros()"},
    },
    {
        .id = "monitor",
        .nome = "Monitor",
        .unidade = 9,
        .slide = "09-ProcessoIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "No monitor os processos chamam os procedimentos do modulo mas nao\n"
            "acessam as estruturas de dados internas. Procedimentos e estruturas sao\n"
            "definidos dentro do modulo e a sincronizacao e feita por Wait e Signal\n"
            "sobre a fila de espera por evento. A implementacao fica a cargo do\n"
            "compilador, o que torna o esquema mais seguro que o semaforo solto.",
        .ondeNoPrograma =
            "GerenciadorDeTravas: ninguem de fora toca o grafo de alocacao; as unicas "
            "portas sao adquirir, tentarAdquirir e liberar, e a espera por recurso e "
            "uma condition_variable interna ('mudou') com notificacao - o wait e o "
            "signal do slide.",
        .comoObservar = "disco-cli travas --grafo",
        .estruturasReais = {"GerenciadorDeTravas::Impl::mudou"},
    },
    {
        .id = "deadlock",
        .nome = "Deadlock",
        .unidade = 9,
        .slide = "09-ProcessoIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Deadlock e a espera de um evento que nunca ocorrera. Duas tarefas que\n"
            "detem um recurso cada e pedem o recurso da outra ficam paradas para\n"
            "sempre, mesmo havendo processador disponivel. O problema dos filosofos e\n"
            "o caso canonico de referencia circular.",
        .ondeNoPrograma =
            "A edicao de um arquivo precisa, ao mesmo tempo, do volume, da tabela de "
            "arquivos, dos clusters de dados e do registro de desfazer. Duas edicoes "
            "concorrentes que pecam esses recursos em ordens opostas se bloqueiam - "
            "recursos que existem no programa, nao exemplo de brinquedo.",
        .comoObservar = "disco-cli travas",
        .estruturasReais = {"Recurso::Volume", "Recurso::TabelaDeArquivos",
                            "Recurso::AreaDeDados"},
    },
    {
        .id = "condicoes-de-coffman",
        .nome = "As quatro condicoes do deadlock (Coffman)",
        .unidade = 9,
        .slide = "09-ProcessoIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Na ordem dos slides: (1) cada recurso so pode estar alocado a um unico\n"
            "processo (exclusao mutua); (2) um processo espera por outros recursos\n"
            "alem dos que ja detem (posse e espera); (3) um recurso nao pode ser\n"
            "liberado so porque outros o querem (nao-preempcao); (4) um processo\n"
            "espera pelo outro (espera circular). As quatro precisam valer ao mesmo\n"
            "tempo.",
        .ondeNoPrograma =
            "DiagnosticoDeImpasse traz os quatro campos booleanos conferidos UM A UM "
            "no estado atual das travas (conferirCoffman). E normal as tres primeiras "
            "serem verdadeiras sem impasse: o que falta e a quarta.",
        .comoObservar = "disco-cli travas",
        .estruturasReais = {"DiagnosticoDeImpasse::esperaCircular"},
    },
    {
        .id = "prevencao-de-deadlock",
        .nome = "Prevencao do deadlock",
        .unidade = 9,
        .slide = "09-ProcessoIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Previne-se o deadlock atacando qualquer uma das quatro condicoes, e\n"
            "cada ataque tem efeito colateral: problemas de sincronismo; longo tempo\n"
            "de posse, starvation e dificuldade de declarar os recursos de\n"
            "antemao; perda do processamento ja realizado; ou obrigar o uso de um\n"
            "recurso por vez.",
        .ondeNoPrograma =
            "GerenciadorDeTravas::definirPrevencao liga a ORDEM TOTAL de aquisicao - "
            "a quarta via, atacar a espera circular. O enum Recurso E a ordem: pedir "
            "um recurso de ordem menor ou igual a de outro ja detido lanca "
            "OrdemDeTravasViolada na hora, em vez de esperar o impasse acontecer.",
        .comoObservar = "disco-cli travas --prevencao",
        .estruturasReais = {"ordemDoRecurso()", "OrdemDeTravasViolada"},
    },
    {
        .id = "deteccao-de-deadlock",
        .nome = "Deteccao do deadlock",
        .unidade = 9,
        .slide = "09-ProcessoIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Detectar exige estruturas de dados que identifiquem os recursos e os\n"
            "processos que os alocam e liberam, com atualizacao das listas a cada\n"
            "operacao. Os slides advertem que percorrer toda a estrutura custa, e que\n"
            "esse custo pode comprometer um sistema de tempo real.",
        .ondeNoPrograma =
            "GerenciadorDeTravas::detectar() monta o grafo e procura ciclo por busca "
            "em profundidade. A deteccao periodica roda numa thread propria, e a "
            "correcao automatica so entra quando a espera passa de "
            "Config::limiteDeEsperaMs - exatamente para nao pagar o custo a cada "
            "operacao.",
        .comoObservar = "disco-cli travas",
        .estruturasReais = {"grafoDeAlocacao()", "Config::intervaloDeDeteccaoMs"},
    },
    {
        .id = "reducao-de-grafo",
        .nome = "Reducao de grafo",
        .unidade = 9,
        .slide = "09-ProcessoIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "No grafo de alocacao, a seta que CHEGA ao recurso e um pedido e a seta\n"
            "que SAI do recurso e uma alocacao. Reduz-se o grafo eliminando\n"
            "sucessivamente os nos satisfaziveis - aqueles cujos pedidos podem ser\n"
            "atendidos. Se sobrar um ciclo irredutivel, ha deadlock; se o grafo\n"
            "reduzir por completo, nao ha.",
        .ondeNoPrograma =
            "DiagnosticoDeImpasse::passosDaReducao guarda os passos na ordem em que "
            "foram aplicados, e tarefasEmImpasse lista as que sobraram no grafo "
            "irredutivel. grafoEmDot() emite o grafo em DOT para anexar ao relatorio.",
        .comoObservar = "disco-cli travas --grafo",
        .estruturasReais = {"ArestaDoGrafo::alocado", "passosDaReducao"},
    },
    {
        .id = "correcao-de-deadlock",
        .nome = "Correcao do deadlock",
        .unidade = 9,
        .slide = "09-ProcessoIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Corrige-se eliminando um processo - problematico quando ele e critico,\n"
            "por exemplo no meio de uma atualizacao de arquivo - ou liberando apenas\n"
            "alguns recursos, sem comprometer o processamento ja realizado, ao custo\n"
            "de grande overhead.",
        .ondeNoPrograma =
            "GerenciadorDeTravas::corrigirImpasse escolhe a VITIMA DE MENOR CUSTO: "
            "menos recursos detidos e menos tempo de posse, isto e, menos trabalho "
            "investido. A vitima acorda com ImpasseDetectado e suas guardas liberam os "
            "recursos no destrutor.",
        .comoObservar = "disco-cli travas",
        .estruturasReais = {"ImpasseDetectado", "corrigirImpasse()"},
    },
    {
        .id = "algoritmo-do-banqueiro",
        .nome = "Algoritmo do banqueiro",
        .unidade = 9,
        .slide = "09-ProcessoIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Todos os processos declaram o maximo de recursos que vao usar. Supoe-se\n"
            "o atendimento do pedido e supoe-se que todos os processos nao\n"
            "bloqueados requisitem o maximo que ainda podem; se nessa situacao - a\n"
            "pior possivel - ainda ha uma ordem em que todos terminam, o estado e\n"
            "seguro (safe). Senao o processo espera, MESMO havendo recurso livre: e o\n"
            "carater conservativo que os slides criticam. A tabela e P (processo),\n"
            "T (tem) e M (maximo), com o saldo.",
        .ondeNoPrograma =
            "Banqueiro, com LinhaDoBanqueiro (possui, totalMaximo, aindaPodePedir) e "
            "VereditoDoBanqueiro, que devolve a SEQUENCIA SEGURA como prova do "
            "veredito - a mesma ordem de termino que o exercicio do slide pede.",
        .comoObservar = "disco-cli banqueiro",
        .estruturasReais = {"LinhaDoBanqueiro", "VereditoDoBanqueiro::sequenciaSegura"},
    },

    // -- unidade 10: escalonamento ----------------------------------------
    //
    // O objeto do slide 10 sao PROCESSOS disputando a CPU. Esses topicos
    // apontam para o EscalonadorDeCpu (camada 0) e o comando `cpu`, que
    // resolvem os exercicios de forma deterministica. O EscalonadorDeIO aplica
    // as mesmas politicas a requisicoes de disco; ele aparece como segunda
    // aplicacao, e os topicos de disco (SSTF, SCAN, seek) continuam nele.
    {
        .id = "escalonamento-fifo",
        .nome = "FIFO (First-In-First-Out)",
        .unidade = 10,
        .slide = "10-EscalonamentoProcessos",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O primeiro que chega e o primeiro a ser selecionado; os prontos vao\n"
            "para o fim de uma unica lista e cada um executa ate concluir. E\n"
            "nao-preemptivo, simples de implementar, e tem o defeito de nao permitir\n"
            "prever quando um processo sera executado.",
        .ondeNoPrograma =
            "PoliticaDeCpu::Fifo em escalonarCpu (include/disco/nucleo/"
            "escalonador_cpu.hpp): a fila de prontos e a de processos, com chegada e "
            "rajadas de CPU e E/S. Na carga 'exemplo' o FIFO da a maior espera maxima "
            "(22 u.t.). A mesma politica sobre requisicoes de disco e "
            "PoliticaDeEscalonamento::Fcfs do EscalonadorDeIO.",
        .comoObservar = "disco-cli cpu --politica=fifo",
        .estruturasReais = {"PoliticaDeCpu::Fifo", "MetricasDeProcesso::espera"},
    },
    {
        .id = "escalonamento-sjf",
        .nome = "SJF (Shortest-Job-First) e SRTF",
        .unidade = 10,
        .slide = "10-EscalonamentoProcessos",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Executa primeiro a tarefa de menor tempo de utilizacao do processador,\n"
            "para livrar-se do maior numero de processos o quanto antes. Tambem e\n"
            "nao-preemptivo. A dificuldade apontada nos slides e estimar quanto tempo\n"
            "a tarefa vai usar a CPU. A versao preemptiva (SRTF) toma a CPU quando\n"
            "chega um processo com rajada menor que o RESTANTE do atual.",
        .ondeNoPrograma =
            "PoliticaDeCpu::Sjf e PoliticaDeCpu::Srtf. Na simulacao a rajada e "
            "conhecida porque esta na carga - e a estimativa que o slide diz ser "
            "dificil, aqui suposta perfeita. Na carga 'exemplo' o SRTF da o menor "
            "turnaround medio (12,2 u.t.). Em disco (EscalonadorDeIO, Sjf) a "
            "estimativa e exata: o tamanho do pedido em setores e conhecido.",
        .comoObservar = "disco-cli cpu --politica=srtf",
        .estruturasReais = {"PoliticaDeCpu::Sjf", "PoliticaDeCpu::Srtf"},
    },
    {
        .id = "escalonamento-circular",
        .nome = "Circular (Round Robin)",
        .unidade = 10,
        .slide = "10-EscalonamentoProcessos",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Cada processo recebe um intervalo de tempo, o quantum ou time-slice.\n"
            "Esgotado o quantum, ele perde o processador e volta ao fim da fila de\n"
            "prontos. E preemptivo, e nenhum processo consegue monopolizar a CPU.",
        .ondeNoPrograma =
            "PoliticaDeCpu::Circular com ConfigDoEscalonadorDeCpu::quantum. O fim do "
            "quantum e a transicao timerunout do slide 07, registrada em "
            "EventoDeCpu. Na carga 'exemplo' o circular tem a pior media de "
            "turnaround, mas a MENOR espera maxima (14 u.t. contra 22 do FIFO): "
            "justica em troca de mudancas de contexto.",
        .comoObservar = "disco-cli cpu --politica=circular --quantum=4",
        .estruturasReais = {"ConfigDoEscalonadorDeCpu::quantum", "MetricasDeProcesso::preempcoes"},
    },
    {
        .id = "escalonamento-por-prioridades",
        .nome = "Por prioridades, estaticas e dinamicas",
        .unidade = 10,
        .slide = "10-EscalonamentoProcessos",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Processos de maior prioridade sao escalonados antes. A prioridade pode\n"
            "ser estatica ou dinamica, e a regra dos slides e que todo processo, ao\n"
            "sair do estado de espera, recebe um acrescimo em sua prioridade: assim\n"
            "os I/O-bound, que esperam muito, ganham mais chances de ser escalonados,\n"
            "sem prejudicar os CPU-bound, que executam enquanto os outros esperam.",
        .ondeNoPrograma =
            "PoliticaDeCpu::PrioridadeNaoPreemptiva e PrioridadePreemptiva. A "
            "prioridade dinamica tem as duas formas: acrescimoAoSairDaEspera (o "
            "acrescimo do slide, opcao --acrescimo=N) e envelhecimento (opcao "
            "--envelhecimento). Convencao fixada no cabecalho: menor numero = maior "
            "prioridade; --maior-primeiro inverte.",
        .comoObservar = "disco-cli cpu --politica=prioridade-preemptiva",
        .estruturasReais = {"ConfigDoEscalonadorDeCpu::acrescimoAoSairDaEspera",
                            "MetricasDeProcesso::prioridadeDinamicaMinima"},
    },
    {
        .id = "multiplas-filas",
        .nome = "Multiplas filas, com e sem realimentacao",
        .unidade = 10,
        .slide = "10-EscalonamentoProcessos",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Os processos sao classificados pelo tipo de processamento em filas com\n"
            "prioridade propria, e uma fila so executa quando as de prioridade maior\n"
            "estao vazias (sistema, interativos, lote). Com realimentacao o esquema\n"
            "se adapta: maior prioridade recebe menor quantum e menor prioridade\n"
            "recebe maior quantum, e o processo migra de fila conforme se comporta.",
        .ondeNoPrograma =
            "PoliticaDeCpu::MultiplasFilas (filas fixas pela classe do processo, "
            "padrao q/q/FIFO) e MultiplasFilasRealimentadas (padrao q/2q/4q): quem "
            "esgota o quantum desce, quem sai para E/S antes do fim sobe. "
            "MetricasDeProcesso::promocoes e rebaixamentos contam as migracoes; na "
            "carga 'cpu-io' o CPU-bound desce e os I/O-bound ficam no alto.",
        .comoObservar = "disco-cli cpu --carga=cpu-io --politica=realimentacao --eventos",
        .estruturasReais = {"ConfigDoEscalonadorDeCpu::niveis", "MetricasDeProcesso::rebaixamentos"},
    },
    {
        .id = "turnaround-e-espera",
        .nome = "Tempo de turnaround e tempo de espera",
        .unidade = 10,
        .slide = "10-EscalonamentoProcessos",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Turnaround e o tempo desde a admissao do processo ate o seu termino.\n"
            "Nos exercicios, o tempo de espera e o turnaround menos o tempo de\n"
            "execucao, e pede-se a media sobre o conjunto de processos. Sao as duas\n"
            "medidas com que se comparam as politicas.",
        .ondeNoPrograma =
            "MetricasDeProcesso::turnaround = termino - chegada; espera = turnaround "
            "- CPU - E/S (com uma rajada so, o 'turnaround - execucao' do slide); "
            "resposta = primeiro dispatch - chegada. As medias, a utilizacao e o "
            "throughput estao em ResultadoDeEscalonamento, e --comparar recalcula "
            "tudo para as oito politicas sobre a MESMA carga.",
        .comoObservar = "disco-cli cpu --comparar",
        .estruturasReais = {"MetricasDeProcesso", "ResultadoDeEscalonamento::esperaMedia"},
    },
    {
        .id = "quantum",
        .nome = "Tamanho do quantum e seu compromisso",
        .unidade = 10,
        .slide = "10-EscalonamentoProcessos",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O quantum muito pequeno causa sucessivas trocas de contexto e derruba a\n"
            "eficiencia por overhead; o quantum muito grande leva a tempo de resposta\n"
            "inaceitavel. Nas filas com realimentacao a relacao com a prioridade e\n"
            "invertida: mais prioridade, menos quantum.",
        .ondeNoPrograma =
            "ConfigDoEscalonadorDeCpu::quantum e custoDaTrocaDeContexto (--troca=N). "
            "Na carga 'exemplo', com troca de 1 u.t.: quantum 1 da 25 trocas e 52,8% "
            "de utilizacao, com resposta media 3,6; quantum 8 da 5 trocas e 84,8%, "
            "com resposta media 13,0. E o compromisso do slide, em numero.",
        .comoObservar = "disco-cli cpu --politica=circular --quantum=1 --troca=1",
        .estruturasReais = {"ResultadoDeEscalonamento::trocasDeContexto",
                            "ResultadoDeEscalonamento::tempoEmTroca"},
    },
    {
        .id = "preemptivo-x-nao-preemptivo",
        .nome = "Escalonamento preemptivo x nao preemptivo",
        .unidade = 10,
        .slide = "10-EscalonamentoProcessos",
        .procedencia = Procedencia::Slide,
        .conceito =
            "No nao preemptivo o processo so larga a CPU quando termina ou pede E/S;\n"
            "o escalonador decide apenas quando ela vaga. No preemptivo o sistema\n"
            "pode TOMAR a CPU - no fim do quantum ou quando chega alguem mais\n"
            "prioritario -, o que melhora o tempo de resposta e permite tratar\n"
            "processos interativos, ao custo de mais mudancas de contexto.",
        .ondeNoPrograma =
            "politicaDeCpuEhPreemptiva(): FIFO, SJF e prioridade nao preemptiva de um "
            "lado; SRTF, circular, prioridade preemptiva e as multiplas filas do "
            "outro. A coluna 'preem.' de --comparar separa os dois grupos, e "
            "MetricasDeProcesso::preempcoes conta as perdas involuntarias da CPU. "
            "Na carga 'cpu-io' as preemptivas sobem a utilizacao de 71,4% (FIFO) "
            "para 88-100%.",
        .comoObservar = "disco-cli cpu --carga=cpu-io --comparar",
        .estruturasReais = {"politicaDeCpuEhPreemptiva()", "ResultadoDeEscalonamento::preempcoes"},
    },
    {
        .id = "escalonamento-de-disco",
        .nome = "Escalonamento de disco: SSTF, SCAN e C-SCAN",
        .unidade = 10,
        .slide = "10-EscalonamentoProcessos (extensao)",
        .procedencia = Procedencia::Extensao,
        .conceito =
            "EXTENSAO: nao esta nos slides da disciplina, que tratam escalonamento\n"
            "apenas do processador. Aplicado ao disco, o criterio de escolha deixa de\n"
            "ser tempo e passa a ser posicao do cabecote: SSTF atende primeiro o\n"
            "pedido mais proximo da posicao atual; SCAN varre num sentido e volta,\n"
            "como um elevador; C-SCAN sempre no mesmo sentido. A metrica que separa\n"
            "as politicas e o deslocamento total do cabecote.",
        .ondeNoPrograma =
            "PoliticaDeEscalonamento::Sstf, Scan e CScan no mesmo EscalonadorDeIO, "
            "sobre EscalonadorDeIO::posicaoDoCabecote(). "
            "EstatisticasDeEscalonamento::deslocamentoTotalDoCabecote e "
            "deslocamentoMedio() medem o efeito.",
        .comoObservar = "disco-cli bench demo.img --particao=1 --escalonador=todas",
        .estruturasReais = {"RequisicaoAtendida::deslocamentoDoCabecote"},
    },
    {
        .id = "seek-e-latencia",
        .nome = "Tempo de seek e latencia rotacional",
        .unidade = 10,
        .slide = "nao consta dos slides",
        .procedencia = Procedencia::Extensao,
        .conceito =
            "EXTENSAO: nenhum dos dezessete conjuntos de slides trata tempo de seek\n"
            "nem latencia rotacional. Sao os dois componentes mecanicos do tempo de\n"
            "acesso de um disco magnetico, e sao a razao fisica pela qual o\n"
            "deslocamento do cabecote importa. O trabalho os cita apenas para\n"
            "justificar as politicas SSTF e SCAN, sem alegar que estao na ementa.",
        .ondeNoPrograma =
            "Nao ha medicao de seek: o alvo de teste e uma imagem em memoria "
            "secundaria de estado solido, onde o deslocamento do cabecote e uma "
            "abstracao. O que o programa mede de fato e o deslocamento de LBA, que e "
            "o substituto honesto.",
        .comoObservar = "disco-cli bench demo.img --particao=1 --escalonador=todas",
        .estruturasReais = {"deslocamentoTotalDoCabecote (em LBA, nao em milissegundos)"},
    },
    {
        .id = "raid",
        .nome = "RAID",
        .unidade = 10,
        .slide = "nao consta dos slides",
        .procedencia = Procedencia::Extensao,
        .conceito =
            "EXTENSAO: RAID nao aparece em nenhum dos dezessete conjuntos de slides.\n"
            "E o arranjo de varios discos em um unico volume logico, com\n"
            "espelhamento ou paridade. Se entrar no relatorio, entra declaradamente\n"
            "como aprofundamento.",
        .ondeNoPrograma =
            "NAO IMPLEMENTADO. O programa trata um dispositivo por vez; reconhecer "
            "metadados de RAID exigiria interpretar o superbloco do controlador, o que "
            "esta fora do escopo.",
        .comoObservar = "(sem comando: topico declarado como nao implementado)",
        .estruturasReais = {},
    },
    };
}

}  // namespace disco::didatico
