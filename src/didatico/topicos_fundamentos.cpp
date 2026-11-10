// ---------------------------------------------------------------------------
// src/didatico/topicos_fundamentos.cpp  -  unidades 1 a 6
//
// Conceitos basicos, revisao de hardware, revisao de software, tipos de
// sistema operacional, sistemas multiprogramaveis e estrutura do sistema
// operacional.
//
// Estes sao os topicos em que o DiskEditor nao SIMULA nada: a pilha de
// decoradores da camada 1 e a maquina de niveis, o cache e a hierarquia de
// memoria, e abrir \\.\PhysicalDrive0 e literalmente uma instrucao
// privilegiada. O texto de cada `conceito` traz a definicao na forma em que a
// disciplina a cobra.
// ---------------------------------------------------------------------------
#include "disco/didatico/didatico.hpp"

namespace disco::didatico {

std::vector<Topico> topicosDeFundamentos() {
    return {
    {
        .id = "maquina-de-niveis",
        .nome = "Maquina de niveis (camadas)",
        .unidade = 1,
        .slide = "01-ConceitosBasicos",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O sistema operacional e visto como uma maquina de niveis: cada nivel\n"
            "oferece a mesma interface do nivel de baixo, com mais servico, e o\n"
            "nivel superior nao precisa saber como o inferior funciona. A pilha\n"
            "dos slides vai de dispositivos fisicos a aplicativos, passando por\n"
            "microprogramacao, linguagem de maquina, sistema operacional e\n"
            "utilitarios. O usuario 'enxerga a maquina como sendo apenas o\n"
            "sistema operacional' - essa e a maquina virtual do slide.",
        .ondeNoPrograma =
            "A pilha de dispositivos da camada 1: RegistroDeDesfazer -> "
            "CacheDeSetores -> EscalonadorDeIO -> meio fisico. Cada decorador E "
            "um Dispositivo e ENVOLVE um Dispositivo (montarPilha, em "
            "src/dispositivo/pilha.cpp).",
        .comoObservar = "disco-cli bench demo.img --particao=1",
        .estruturasReais = {"a interface Dispositivo", "montarPilha()"},
    },
    {
        .id = "independencia-de-dispositivo",
        .nome = "Independencia de dispositivo",
        .unidade = 1,
        .slide = "01-ConceitosBasicos",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Uma das funcoes do sistema operacional e isolar os programas dos\n"
            "detalhes especificos de hardware. O conceito nasce na segunda fase\n"
            "(1956/65), junto com a ideia de canal: o programa pede 'leia o bloco\n"
            "N' e nao sabe que dispositivo atende o pedido.",
        .ondeNoPrograma =
            "A mesma classe Dispositivo serve para um arquivo .img "
            "(DispositivoImagem), para \\\\.\\PhysicalDriveN (DiscoFisicoWindows) e "
            "para um recorte de particao (recortarVolume). Nenhuma camada acima da 1 "
            "sabe qual e.",
        .comoObservar = "disco-cli info demo.img",
        .estruturasReais = {"InfoDispositivo", "lerSetores / escreverSetores"},
    },
    {
        .id = "hierarquia-de-memoria",
        .nome = "Hierarquia de memoria",
        .unidade = 2,
        .slide = "02-RevisaoHardware",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Registradores -> cache -> memoria principal -> memoria secundaria.\n"
            "Descendo, cresce a capacidade; subindo, crescem o custo por byte e a\n"
            "velocidade. A memoria cache existe porque o tempo de acesso dela e\n"
            "muito menor que o da principal; o mesmo argumento, um nivel abaixo,\n"
            "justifica o buffer cache de disco da unidade 15.",
        .ondeNoPrograma =
            "CacheDeSetores: molduras em memoria principal guardando blocos da "
            "memoria secundaria. EstatisticasDeCache::bytesServidosDoCache mede "
            "quanto trafego o nivel de cima evitou no nivel de baixo.",
        .comoObservar = "disco-cli bench demo.img --particao=1 --cache=8,32,128,1024",
        .estruturasReais = {"MolduraDeCache", "setor logico 512 / fisico 4096"},
    },
    {
        .id = "ciclo-de-leitura",
        .nome = "Ciclo de leitura e de gravacao (MAR e MBR)",
        .unidade = 2,
        .slide = "02-RevisaoHardware",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Ciclo de leitura: o endereco vai para o MAR, um sinal de controle de\n"
            "leitura e emitido e o conteudo da celula vai para o MBR. Ciclo de\n"
            "gravacao: endereco no MAR, dado no MBR, sinal de gravacao, MBR para a\n"
            "celula. O endereco e referencia unica e a celula e indivisivel: nao se\n"
            "le meia celula.",
        .ondeNoPrograma =
            "A transferencia e sempre de SETORES INTEIROS e alinhada. O LBA faz o "
            "papel do MAR e o buffer de setor o papel do MBR. Um pedido desalinhado "
            "e resolvido em UM lugar so - Dispositivo::lerFaixa e escreverFaixa -, "
            "lendo os setores que contem a faixa e recortando em memoria.",
        .comoObservar = "disco-cli hex demo.img 2048 -n 1",
        .estruturasReais = {"setor de 512 bytes", "Dispositivo::lerFaixa"},
    },
    {
        .id = "boot-e-mbr",
        .nome = "Boot e MBR (master boot record)",
        .unidade = 2,
        .slide = "02-RevisaoHardware",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Na ativacao do sistema o firmware le o primeiro setor do disco - o\n"
            "MBR, master boot record - e passa o controle ao codigo de\n"
            "inicializacao gravado nele. Os slides advertem, de passagem, que o\n"
            "mesmo acronimo MBR aparece com dois sentidos: o registro de boot do\n"
            "disco e o memory buffer register do ciclo de leitura.",
        .ondeNoPrograma =
            "src/particao/mbr.cpp decodifica os 440 bytes de codigo de "
            "inicializacao, as quatro entradas de 16 bytes e a assinatura 0x55AA, "
            "inclusive o caso do MBR protetor (tipo 0xEE) de um disco GPT.",
        .comoObservar = "disco-cli particoes demo.img",
        .estruturasReais = {"setor 0", "assinatura 0x55AA", "tipo 0xEE (MBR protetor)"},
    },
    {
        .id = "relocacao",
        .nome = "Relocacao: endereco logico + relocador = fisico",
        .unidade = 3,
        .slide = "03-RevisaoSoftware",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O loader relocavel calcula o endereco final do modulo em tempo de\n"
            "carga, com o auxilio da MMU: endereco logico + registrador relocador\n"
            "= endereco fisico. O codigo absoluto, ao contrario, so roda na regiao\n"
            "para a qual foi montado.",
        .ondeNoPrograma =
            "SistemaDeArquivos::lbaDoCluster faz exatamente essa conta: "
            "LBA = primeiroSetorDeDados + (cluster - primeiroClusterDeDados) * "
            "setoresPorCluster. O cluster e o endereco logico; o inicio da area de "
            "dados e o relocador; o LBA e o endereco fisico. clusterDoLba e o "
            "caminho inverso.",
        .comoObservar = "disco-cli volume demo.img --particao=1",
        .estruturasReais = {"BPB_RsvdSecCnt", "BPB_SecPerClus", "LBA inicial da particao"},
    },
    {
        .id = "resolucao-de-simbolos",
        .nome = "Linker, resolucao de simbolos e codigo relocavel",
        .unidade = 3,
        .slide = "03-RevisaoSoftware",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O linker gera um unico executavel a partir de modulos-objeto\n"
            "resolvendo as referencias a simbolos externos e determinando a regiao\n"
            "de memoria. O linking loader faz a mesma resolucao, mas no momento da\n"
            "execucao, ao custo de overhead.",
        .ondeNoPrograma =
            "montar() escolhe VolumeFAT32 ou VolumeNTFS pela assinatura lida do "
            "setor de boot: o comando nao sabe, em tempo de compilacao, qual "
            "implementacao sera ligada. O registro de comandos "
            "(RegistraComando) e o de topicos didaticos fazem o mesmo com "
            "inicializacao estatica.",
        .comoObservar = "disco-cli volume demo.img --particao=1",
        .estruturasReais = {"assinatura do setor de boot", "BS_FilSysType (declaratorio)"},
    },
    {
        .id = "interpretador-de-comandos",
        .nome = "Linguagem de controle e interpretador de comandos (shell)",
        .unidade = 3,
        .slide = "03-RevisaoSoftware",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A linguagem de controle, ou linguagem de comando, e interpretada por\n"
            "um programa de fora do nucleo: o interpretador de comandos, ou shell.\n"
            "Os slides o listam entre os processos do sistema, nao entre as rotinas\n"
            "do kernel.",
        .ondeNoPrograma =
            "disco-cli: RegistroDeComandos, com um Comando por verbo e separacao "
            "propria de argumentos e opcoes (src/cli/main.cpp). Cada arquivo de "
            "comandos se registra sozinho.",
        .comoObservar = "disco-cli ajuda",
        .estruturasReais = {"RegistroDeComandos", "Argumentos"},
    },
    {
        .id = "depurador",
        .nome = "Depurador aplicado a estrutura de disco",
        .unidade = 3,
        .slide = "03-RevisaoSoftware",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O depurador e o utilitario que permite acompanhar a execucao para\n"
            "detectar erros. Transposto para estruturas em disco, o equivalente e\n"
            "ver o byte cru, o campo decodificado e o deslocamento lado a lado, e\n"
            "apontar onde a estrutura divergiu do que a especificacao manda.",
        .ondeNoPrograma =
            "formatarHexdump, os campos do setor de boot em "
            "InfoVolume::camposDoSetorDeBoot (nome, offset, tamanho, valor, "
            "observacao) e o campo `achados` das estruturas: estrutura invalida nao "
            "lanca excecao, ela relata.",
        .comoObservar = "disco-cli hex demo.img 2048 -n 1",
        .estruturasReais = {"CRC32 do cabecalho GPT", "fixup do registro MFT"},
    },
    {
        .id = "monotarefa-x-multitarefa",
        .nome = "Monoprogramavel x multiprogramavel",
        .unidade = 4,
        .slide = "04-TiposSistemasOperacionais",
        .procedencia = Procedencia::Slide,
        .conceito =
            "No sistema monoprogramavel processador, memoria e perifericos ficam\n"
            "dedicados a um unico programa, e o sistema fica subutilizado: o\n"
            "processador esta ocioso durante cada espera de entrada e saida. O\n"
            "multiprogramavel divide os recursos entre varios programas, e cabe ao\n"
            "sistema operacional controlar o acesso concorrente.",
        .ondeNoPrograma =
            "GerenciadorDeTarefas::definirModoMonotarefa: o MESMO corpo de tarefa e "
            "o MESMO trabalho, mudando so o paralelismo. Em modo monotarefa a tarefa "
            "roda na thread que submeteu, uma depois da outra.",
        .comoObservar = "disco-cli tarefas demo.img --particao=1 --comparar",
        .estruturasReais = {"EstatisticasDeTarefas::ocupacaoDoPool"},
    },
    {
        .id = "concorrencia-30-90",
        .nome = "Concorrencia e a ocupacao de 30% x 90%",
        .unidade = 5,
        .slide = "05-SistemasMultiprogramaveis",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A concorrencia e o principio basico dos sistemas multiprogramaveis:\n"
            "perifericos e processador funcionam simultaneamente. O slide quantifica\n"
            "o ganho: a utilizacao da CPU fica em torno de 30% no monoprogramavel e\n"
            "em torno de 90% no multiprogramavel, porque enquanto um programa espera\n"
            "a entrada e saida outro ocupa o processador.",
        .ondeNoPrograma =
            "EstatisticasDeTarefas::ocupacaoDoPool = tempo em EXECUCAO sobre tempo "
            "de parede. Em modo monotarefa a unica thread para em cada espera de "
            "E/S; com o pool, outra tarefa calcula enquanto a primeira espera.",
        .comoObservar = "disco-cli tarefas demo.img --particao=1 --comparar",
        .estruturasReais = {"ContextoDeTarefa::EmEspera", "DescritorDeTarefa::tempoDeEsperaDeIoMs"},
    },
    {
        .id = "buffering",
        .nome = "Buffering",
        .unidade = 5,
        .slide = "05-SistemasMultiprogramaveis",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Buffering e a area de memoria usada na transferencia entre periferico\n"
            "e memoria principal. Serve para diminuir a disparidade entre a\n"
            "velocidade do processador e a do dispositivo: em vez de uma operacao\n"
            "por unidade minima, transfere-se um bloco e consome-se da memoria.\n"
            "Buffering e em memoria; spooling e em disco.",
        .ondeNoPrograma =
            "CacheDeSetores::Config::setoresPorBloco: a leitura de um setor traz o "
            "bloco inteiro (8 setores = 4 KiB por padrao). Os setores vizinhos saem "
            "do bloco ja em memoria, sem nova ida ao meio.",
        .comoObservar = "disco-cli bench demo.img --particao=1",
        .estruturasReais = {"EstatisticasDeCache::blocosLidosDoMeio"},
    },
    {
        .id = "interrupcao-x-excecao",
        .nome = "Interrupcao (assincrona) x excecao (sincrona)",
        .unidade = 5,
        .slide = "05-SistemasMultiprogramaveis",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A excecao (interrupcao interna, trap) e resultado direto da execucao do\n"
            "proprio programa - divisao por zero, overflow - e e sincrona: acontece\n"
            "sempre no mesmo ponto. A interrupcao externa e gerada pelo sistema ou\n"
            "por um dispositivo, independe do programa em execucao e e assincrona:\n"
            "pode chegar a qualquer momento.",
        .ondeNoPrograma =
            "ClasseDeEvento no vetor de eventos (include/disco/nucleo/"
            "vetor_de_eventos.hpp). Sincronos: falha de leitura e de escrita, violacao "
            "de protecao, CRC32 da GPT invalido, fixup incorreto, assinatura de boot "
            "ausente - tratados no ponto em que a operacao os causa. Assincronos: "
            "remocao do dispositivo, Ctrl-Break, Ctrl-C, temporizador - ficam "
            "pendentes ate a proxima fronteira. Em modo usuario e uma analogia: nada "
            "toca a IDT, e o Ctrl-C chega por uma thread criada pelo Windows.",
        .comoObservar = "disco-cli eventos ruim.img  (criada antes com: disco-cli eventos "
                        "--fabricar=crc-gpt ruim.img)",
        .estruturasReais = {"ClasseDeEvento::Sincrono", "ClasseDeEvento::Assincrono"},
    },
    {
        .id = "vetor-de-interrupcao",
        .nome = "Vetor de interrupcao",
        .unidade = 5,
        .slide = "05-SistemasMultiprogramaveis",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O vetor de interrupcao contem o endereco da rotina de tratamento de\n"
            "cada tipo de evento. O sistema conhece a posicao de cada endereco: o\n"
            "numero do evento indexa o vetor, e o processador desvia para a rotina\n"
            "que esta naquela posicao.",
        .ondeNoPrograma =
            "DespachanteDeEventos: um vetor de kTamanhoDoVetor = 10 entradas indexado "
            "por TipoDeEvento, em que cada posicao guarda a rotina (um objeto funcao). "
            "Trocar a rotina e gravar na posicao do vetor. O comando 'eventos' "
            "imprime a tabela numero -> rotina, com classe, mascara e prioridade.",
        .comoObservar = "disco-cli eventos",
        .estruturasReais = {"TipoDeEvento", "kTamanhoDoVetor"},
    },
    {
        .id = "mascara-de-interrupcao",
        .nome = "Interrupcoes mascaraveis e nao mascaraveis",
        .unidade = 5,
        .slide = "05-SistemasMultiprogramaveis",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Interrupcoes mascaraveis podem ser desabilitadas pelo processador; as\n"
            "nao mascaraveis tem tratamento obrigatorio. A excecao nao se mascara:\n"
            "ela e consequencia da propria instrucao.",
        .ondeNoPrograma =
            "ModoDeMascara (Habilitado, Adiar, Descartar) por tipo de evento. "
            "SecaoSemInterrupcoes e o CLI ... STI do x86: adia os mascaraveis e "
            "restaura a mascara ao sair. Ctrl-C e temporizador sao mascaraveis; "
            "remocao do dispositivo e Ctrl-Break nao. Na escrita interrompivel, o "
            "Ctrl-Break aborta e DESFAZ as unidades gravadas, e o Ctrl-C espera a "
            "escrita terminar.",
        .comoObservar = "disco-cli eventos demo.img --escrita --escrever=6000 -n 8 --byte=0x55 "
                        "--injetar=ctrl-break@3",
        .estruturasReais = {"ModoDeMascara", "SecaoSemInterrupcoes"},
    },
    {
        .id = "prioridade-de-interrupcao",
        .nome = "Prioridade das interrupcoes",
        .unidade = 5,
        .slide = "05-SistemasMultiprogramaveis",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Quando varias interrupcoes estao pendentes, a ordem de atendimento e\n"
            "dada pela prioridade de cada uma, e nao pela ordem de chegada. E por\n"
            "isso que os slides ressaltam a importancia das prioridades.",
        .ondeNoPrograma =
            "Cada entrada do vetor tem prioridade (maior = mais urgente: remocao 15, "
            "Ctrl-Break 14, Ctrl-C 8, temporizador 4). Na fronteira, "
            "DespachanteDeEventos atende os pendentes do mais prioritario ao menos; "
            "empate se resolve pela chegada. Em --demonstrar o temporizador chega "
            "primeiro e e atendido por ultimo.",
        .comoObservar = "disco-cli eventos --demonstrar",
        .estruturasReais = {"prioridade de cada entrada do vetor"},
    },
    {
        .id = "passos-da-interrupcao",
        .nome = "Passos do tratamento de uma interrupcao",
        .unidade = 5,
        .slide = "05-SistemasMultiprogramaveis",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Os passos, na ordem do slide: salva os registradores; identifica a\n"
            "origem da interrupcao; obtem o endereco da rotina de tratamento no\n"
            "vetor; executa a rotina; restaura os registradores e volta ao programa.",
        .ondeNoPrograma =
            "Cada despacho do DespachanteDeEventos registra os cinco passos com o que "
            "de fato aconteceu: o contexto salvo e o nome da operacao, a unidade "
            "corrente e o registrador de mascara (nao ha registradores de CPU em modo "
            "usuario); a origem e o numero do evento; o endereco e vetor[n]. A "
            "'fronteira de instrucao' e um ponto que a operacao chama explicitamente: "
            "no hardware a verificacao e automatica.",
        .comoObservar = "disco-cli eventos demo.img --escrita --escrever=6000 -n 8 --byte=0x55 "
                        "--injetar=ctrl-c@3",
        .estruturasReais = {"DespachanteDeEventos", "registro de eventos (5 passos)"},
    },
    {
        .id = "instrucao-privilegiada",
        .nome = "Instrucao privilegiada",
        .unidade = 6,
        .slide = "06-EstruturaSistemaOperacional",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Instrucoes privilegiadas sao as que podem violar o sistema e por isso\n"
            "so o nucleo executa. Os slides dao como exemplo exatamente as\n"
            "operacoes de entrada e saida e a atualizacao de arquivo ou disco\n"
            "compartilhado. Um conjunto de bits em registrador especial da CPU\n"
            "determina se a instrucao corrente pode ser executada.",
        .ondeNoPrograma =
            "abrirDiscoFisico sobre \\\\.\\PhysicalDriveN exige token de "
            "administrador; sem ele o Windows devolve ERROR_ACCESS_DENIED. "
            "processoElevado() reporta o estado, e o programa explica a recusa em vez "
            "de apenas falhar.",
        .comoObservar = "disco-cli discos",
        .estruturasReais = {"\\\\.\\PhysicalDrive0", "ERROR_ACCESS_DENIED"},
    },
    {
        .id = "modo-usuario-x-nucleo",
        .nome = "Modo usuario x modo nucleo e a system call",
        .unidade = 6,
        .slide = "06-EstruturaSistemaOperacional",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A system call e a porta de entrada unica entre a aplicacao e o nucleo.\n"
            "O procedimento tem duas trocas de modo: a aplicacao requisita o\n"
            "servico, a CPU passa a modo kernel, o nucleo processa e devolve o\n"
            "controle em modo usuario. Reduzir o numero de travessias dessa\n"
            "fronteira e o que o buffering e o cache fazem.",
        .ondeNoPrograma =
            "Todas as chamadas ao sistema do hospedeiro (CreateFileW, ReadFile, "
            "WriteFile, SetFilePointerEx, DeviceIoControl) estao confinadas em "
            "src/dispositivo/. Acima da camada 1 existem apenas lerSetores e "
            "escreverSetores.",
        .comoObservar = "disco-cli bench demo.img --particao=1",
        .estruturasReais = {"EstatisticasDeCache::blocosLidosDoMeio (idas ao nucleo)"},
    },
    {
        .id = "tabela-dispatch",
        .nome = "Tabela dispatch",
        .unidade = 6,
        .slide = "06-EstruturaSistemaOperacional",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O nucleo encontra a rotina que atende cada servico por uma tabela\n"
            "dispatch: um indice de tipo de pedido para o procedimento que o\n"
            "executa. E o mesmo arranjo do vetor de interrupcao da unidade 5, que\n"
            "guarda o endereco da rotina de tratamento de cada evento.",
        .ondeNoPrograma =
            "O despachante de comandos da CLI (RegistroDeComandos) e o despachante "
            "de atributos do NTFS: $STANDARD_INFORMATION, $FILE_NAME, $DATA, "
            "$INDEX_ROOT, $INDEX_ALLOCATION decodificados por tabela tipo -> rotina "
            "em src/arquivos/ntfs/atributos.cpp.",
        .comoObservar = "disco-cli didatico --ementa",
        .estruturasReais = {"codigos de tipo de atributo do NTFS (0x10, 0x30, 0x80, 0x90, 0xA0)"},
    },
    {
        .id = "estrutura-em-camadas",
        .nome = "Estrutura do sistema operacional em camadas",
        .unidade = 6,
        .slide = "06-EstruturaSistemaOperacional",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Na abordagem em camadas o codigo e dividido em niveis que se comunicam\n"
            "somente na sua hierarquia. O isolamento facilita alteracao e depuracao\n"
            "e protege as camadas mais internas. O MULTICS tinha seis niveis; o VMS,\n"
            "quatro. A alternativa monolitica deixa as rotinas interagirem\n"
            "livremente; a cliente-servidor reduz o nucleo ao minimo.",
        .ondeNoPrograma =
            "As cinco camadas do projeto (0 a 4), com a regra explicita de que nenhuma "
            "camada superior conhece a inferior pelo tipo concreto: a camada 3 recebe "
            "um DispositivoPtr, a camada 4 recebe um SistemaDeArquivos*.",
        .comoObservar = "disco-cli didatico estrutura-em-camadas",
        .estruturasReais = {"include/disco/dispositivo", "include/disco/arquivos"},
    },
    };
}

}  // namespace disco::didatico
