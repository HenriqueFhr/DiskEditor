# Conteúdo programático — slides 01 a 10

**Sistemas Operacionais (CMP.185.0.1) — FURB — Prof. Danton Cavalcanti Franco Junior**

Levantamento integral dos slides 01 a 10, com os termos exatos usados em aula,
as definições que a disciplina cobra e os pontos de ancoragem no software do
trabalho final (DiskEditor). A nomenclatura dos ganchos segue a arquitetura em
camadas já descrita em `PROJETO_DISKEDITOR.md` (Camada 1 dispositivo, Camada 2
particionamento, Camada 3 sistema de arquivos, Camada 4 apresentação).

---

## 01-ConceitosBasicos

- **Tópicos cobertos**: definição de sistema operacional como "conjunto de
  rotinas executadas pelo processador"; sinônimos históricos (monitor,
  executivo, supervisor, controlador); funções que o SO deve desempenhar
  (armazenar e obter informação; isolar os programas dos detalhes específicos de
  hardware; controlar o fluxo de dados entre componentes; executar programas sem
  interferência de outros; permitir que programas independentes cooperem e
  compartilhem informações; responder a erros e a solicitações dos usuários;
  impor um escalonamento entre programas que solicitam recursos; facilitar o
  acesso aos recursos do sistema); SO como interface entre usuário e recursos,
  tornando a comunicação transparente; conceito de **máquina virtual** (ambiente
  simulado); **máquina de níveis / camadas** (nível inferior hardware, nível
  superior software; pilha dispositivos físicos → microprogramação → linguagem
  de máquina → sistema operacional → utilitários → aplicativos; visão
  simplificada aplicativos/utilitários → kernel → hardware); histórico e fases:
  fase zero (1940, programação com fios, sem SO, acesso completo à linguagem de
  máquina); primeira fase (1950, processamento em **batch**, válvulas e painéis,
  ENIAC, EDVAC, IAS, UNIVAC); segunda fase (1956/65, transistores e memórias
  magnéticas, Assembly e Fortran, primeiros SOs, rotinas próprias de I/O,
  **independência de dispositivo**, conceito de **canal**); terceira fase
  (1966/80, circuitos integrados e **multiprogramação**, substituição das fitas
  por discos permitindo execução em sequência aleatória — **spooling**,
  interação on-line, **time-sharing**, UNIX baseado no MULTICS); quarta fase
  (1981/90, LSI e VLSI, PC 16 bits, DOS, **multitarefa** e
  **multiprocessamento**, sistemas operacionais de rede); quinta fase (1991–,
  arquiteturas paralelas, processamento distribuído, cliente/servidor,
  interfaces gráficas).

- **Definições/fórmulas que os slides cobram**: a lista de funções do SO; a
  definição de máquina virtual como visão modular e abstrata em que o usuário
  "enxerga a máquina como sendo apenas o sistema operacional"; a ordem correta
  dos níveis da máquina de camadas; a associação de cada fase ao seu avanço
  tecnológico e ao conceito que nasce nela (batch → multiprogramação →
  propósito geral/time-sharing → multiprocessamento → distribuído).

- **Ganchos para o DiskEditor**:
  1. A **arquitetura em 4 camadas** é a máquina de níveis dos slides realizada
     em código: a Camada 1 só entrega setores (papel do dispositivo físico), a
     Camada 2 interpreta MBR/GPT, a Camada 3 traduz nome de arquivo em clusters
     e a Camada 4 apresenta. Documentar e impor essa separação (nenhuma camada
     superior chama `CreateFile`/`open` do SO para dados) é o experimento.
  2. Comando `niveis` (ou `--explicar` em qualquer comando) que imprime, para
     uma operação concreta como `ls "\Users"`, a pilha de traduções percorrida:
     caminho → registro MFT → data runs → clusters → LBAs → setores. Mostra
     empiricamente o que cada nível abstrai.
  3. Modo `--dry-run`/leitura comparando o resultado do DiskEditor com o da API
     do Windows para o mesmo arquivo: demonstra que o SO é apenas uma camada de
     conveniência sobre os mesmos bytes, e que a "máquina virtual" apresentada
     ao programa é construída, não intrínseca.
  4. Módulo de spooling de saída: relatórios longos (mapa de ocupação do disco
     de 238 GB) gerados para arquivo em disco e só depois impressos/paginados —
     o `spooling` da terceira fase, de verdade, não como comentário.

---

## 02-RevisaoHardware

- **Tópicos cobertos**: hardware como conjunto de componentes interligados
  agrupados em 3 sistemas básicos (Unidade Central de Processamento, Memória
  Principal, Dispositivos de Entrada e Saída); UCP composta de **Unidade Lógica
  e Aritmética**, **Unidade de Controle** e **registradores**; **clock** (pulsos
  elétricos constantes/síncronos, frequência, período, **estado**; uma instrução
  demora vários estados); registradores específicos e de propósito geral (AX
  acumulador, BX base, CX contador, DX dados, CS segmento de código, DS segmento
  de dados, SS segmento de pilha, ES segmento extra, **IP contador de
  programa**, **SP ponteiro de pilha**, BP base de pilha, SI indexador de
  origem, DI indexador de destino, **Flags** de estado); memória principal
  (primária ou real), **endereço** como referência única (RAS, CAS), **células**
  de 8 bits (16, 32, 64), registradores **MAR** (memory address register) e
  **MBR** (memory buffer register); **ciclo de leitura** e **ciclo de gravação**;
  capacidade de armazenamento em função do tamanho do MAR (2ⁿ, de 0 a 2ⁿ−1);
  volatilidade da memória principal; **memória cache** (alta velocidade, tempo
  de acesso muito menor que a principal); **memória secundária** (permanente,
  acesso mais lento, fitas, discos e cartões, não volátil); **hierarquia de
  memória** (registradores → cache → principal → secundária, com maior
  capacidade para baixo e maior custo e velocidade para cima); dispositivos de
  E/S em duas categorias (memória secundária e interface homem-máquina);
  **barramento (bus)** de dados, controle e endereços; **pipelining** (linha de
  montagem, dividir a instrução em tarefas, técnica de paralelismo);
  ativação/desativação do sistema — **boot**, **MBR (master boot record)**,
  **shutdown** (encerramento dos processos); **RISC** (Reduced Instruction Set
  Computer, instruções simples no núcleo, geralmente sem acesso à memória,
  facilidade de pipeline); **CISC** (Complex Instruction Set Computer,
  microprogramas, qualquer instrução pode referenciar a memória principal,
  pequeno número de registradores).

- **Definições/fórmulas que os slides cobram**: os passos exatos do ciclo de
  leitura (endereço no MAR → sinal de controle de leitura → conteúdo da célula
  para o MBR) e do ciclo de gravação (endereço no MAR → dado no MBR → sinal de
  controle de gravação → MBR para a célula); capacidade de endereçamento = 2ⁿ,
  faixa 0 a 2ⁿ−1 para um MAR de n bits; ordenação completa da hierarquia de
  memória com os dois eixos (capacidade × custo/velocidade); distinção
  RISC × CISC; MBR do boot não confundir com MBR memory buffer register — o
  mesmo acrônimo aparece com dois sentidos nos slides.

- **Ganchos para o DiskEditor**:
  1. **Cache de setores na Camada 1** com política de substituição e contadores
     de acerto/erro, expostos por um comando `cache stats`. É a memória cache
     dos slides medida de fato: comparar tempo de `mapa` com e sem cache
     demonstra a disparidade de velocidade entre os níveis da hierarquia.
  2. Implementar `ler_setor`/`escrever_setor` espelhando literalmente o ciclo de
     leitura e o ciclo de gravação: um registro de LBA corrente (papel do MAR) e
     um buffer de setor (papel do MBR), com a regra "sempre lê o setor inteiro,
     altera os bytes e grava o setor inteiro de volta" já prevista na seção 8 do
     projeto. O endereço é referência única; a leitura desalinhada falha.
  3. Comando `discos` imprimindo setor lógico × setor físico (512/4096),
     capacidade total em função do número de LBAs endereçáveis (2ⁿ) e a
     verificação explícita de alinhamento — a aritmética de endereçamento da
     aula aplicada ao disco real.
  4. Decodificador do **MBR de boot** (setor 0) mostrando o código de boot, a
     tabela de partições e a assinatura `0x55AA`, incluindo o reconhecimento do
     MBR protetor (tipo `0xEE`) dos discos GPT: o slide "Boot / MBR / Shutdown"
     visto byte a byte.

---

## 03-RevisaoSoftware

- **Tópicos cobertos**: software como interface entre as necessidades do usuário
  e as capacidades do hardware; **utilitário** (compiladores, linkers,
  depuradores) × **software aplicativo**; **tradutor** (converte representação
  simbólica do programa-fonte em código de máquina, gera o **módulo-objeto**,
  que em geral ainda não pode ser executado por causa de chamadas externas);
  **montador (assembler)** e linguagem de montagem como conjunto de símbolos
  (mnemônicos) associados às instruções do processador, específica do hardware;
  **compilador** (linguagem de alto nível, independente do hardware, gera objeto
  não executável); **interpretador** (tradutor que não gera código-objeto,
  traduz e executa cada instrução no momento da execução, gasta tempo com a
  tradução mas permite tipos de dados dinâmicos); **linker / linkage editor**
  (gera um único programa executável a partir de um ou mais módulos-objeto,
  resolve as referências a símbolos, determina a região de memória —
  **relocação**); **código absoluto** × **código relocável**; **linking loader**
  (resolve referências no momento da execução, alto overhead); **loader /
  carregador** absoluto (precisa do endereço inicial e do tamanho do módulo) e
  relocável (uso da **MMU — Memory Management Unit**: endereço lógico +
  registrador relocador = endereço físico); **depurador (debugger)**;
  **linguagem de controle / linguagem de comando**, com **interpretador de
  comandos ou shell**; **linguagem de máquina** (totalmente codificada em
  binário, executa direto na CPU, exclusiva do processador);
  **microprogramação** (em RISC o programa é executado diretamente pelo
  hardware, em CISC não; os microprogramas definem a linguagem de máquina).

- **Definições/fórmulas que os slides cobram**: a fórmula de tradução de
  endereço do loader relocável — **endereço lógico + registrador relocador =
  endereço físico**; a cadeia fonte → tradutor → objeto → linker → executável →
  loader → memória; a diferença entre compilador e interpretador quanto à
  geração de código-objeto; absoluto × relocável nos dois pontos (linker e
  loader).

- **Ganchos para o DiskEditor**:
  1. **Tradução de endereços como núcleo do programa**, em correspondência
     direta com a fórmula do loader relocável: um cluster é um *endereço
     lógico*; o início da partição (LBA inicial da entrada GPT) é o *registrador
     relocador*; `LBA = lba_inicial_da_particao + (cluster − 2) × setores_por_cluster`
     é o *endereço físico*. Expor isso no comando `clusters`, imprimindo as três
     colunas (cluster lógico, deslocamento, LBA físico) e no comando `dono`, que
     faz o caminho inverso.
  2. Separar o programa em **módulos-objeto independentes com uma interface que
     resolve referências em tempo de execução**: a interface `SistemaDeArquivos`
     (seção 7.4 do projeto) com `VolumeFAT32` e `VolumeNTFS` registrando-se num
     despachante escolhido pela assinatura lida do boot sector. É relocação e
     resolução de símbolos reais, não metáfora: o comando não sabe, em tempo de
     compilação, qual implementação será ligada.
  3. **Shell / linguagem de controle** no modo interativo (seção 7.6): um
     interpretador de comandos próprio (`ls`, `cd`, `hex`, `goto`, `editar`,
     `undo`) com estado de "diretório corrente" e de "setor corrente", em vez de
     só argumentos de linha de comando. É a linguagem de comando dos slides.
  4. O **hexdump com destaque de campos** é o depurador da aula aplicado a
     estruturas de dados em disco: mostrar byte cru, campo decodificado e offset
     lado a lado, mais a busca por sequência de bytes/assinaturas, é
     exatamente "controlar a execução para detectar erros na estrutura" —
     aqui, validar estruturas do sistema de arquivos (CRC32 do GPT, fixup da
     MFT) e apontar onde divergem.

---

## 04-TiposSistemasOperacionais

- **Tópicos cobertos**: evolução conjunta com o hardware; nomenclatura
  (**programa ou job**; **processo e subprocesso**; **tarefa e thread**);
  taxonomia em três grupos — **monoprogramáveis/monotarefa**,
  **multiprogramáveis/multitarefa** e **com múltiplos processadores**; sistemas
  monoprogramáveis (processador, memória e periféricos dedicados a um único
  programa; fácil implementação pois não se preocupam com proteção; sistema
  subutilizado — processador ocioso na digitação, memória subutilizada,
  periféricos e discos dedicados a um único usuário); sistemas
  multiprogramáveis (vários programas dividem os recursos, compartilhamento de
  memória e processador, SO controla todo o acesso concorrente, mais complexos
  mas aumentam a produtividade e reduzem custos; classificação
  **monousuário/multiusuário**); classificação dos multiprogramáveis pela forma
  de interação: **batch** (lote; programas submetidos ficam armazenados em disco
  ou fita esperando execução sequencial; jobs sem interação com o usuário;
  exemplos: compilações, linkedições, sorts), **tempo compartilhado**
  (time-sharing; interação on-line por terminal de vídeo e teclado; **fatia de
  tempo — time-slice**; compartilha processador, memória e periféricos; cria um
  ambiente de trabalho próprio para cada usuário) e **tempo real** (real-time;
  tempo de resposta é fundamental; não existe a ideia de fatia de tempo; o
  programa executa o tempo necessário ou até aparecer outro prioritário;
  refinarias, controle aéreo, usinas); sistemas com múltiplos processadores —
  **fortemente acoplados (tightly coupled)** × **fracamente acoplados**;
  fortemente acoplados: **assimétricos (mestre-escravo, master/slave** — só um
  processador executa serviços do SO, o mestre é responsável por toda I/O),
  **simétricos (SMP — Simmetric Multiprocessing**, todos realizam as mesmas
  funções, boot fica com apenas um processador) e **multiprocessamento**
  (**processamento vetorial** — dados escalares, alto custo, combina vetores de
  entrada com vetores de saída, útil com elevado grau de código vetorizável; e
  **processamento paralelo** — aplicação roda em mais de um processador ao mesmo
  tempo, útil quando pode ser dividida em partes independentes, paralelismo
  **explícito** pelo usuário ou determinado pelo SO); fracamente acoplados:
  **sistemas operacionais de rede** (cada nó com seu SO, compartilham recursos,
  se um nó falha o resto continua) e **sistemas operacionais distribuídos**
  (balanceamento de carga, relacionamento forte entre componentes, o usuário vê
  como uma única máquina, redundância); **tipos de barramento** — comum,
  cruzado e multiport.

- **Definições/fórmulas que os slides cobram**: a árvore completa de
  classificação (os três grupos, as três subclasses dos multiprogramáveis, as
  duas de acoplamento, assimétrico × simétrico, vetorial × paralelo, rede ×
  distribuído); a distinção central tempo compartilhado × tempo real (existência
  ou não de fatia de tempo); a diferença entre fortemente acoplado
  (memória compartilhada, um único SO) e fracamente acoplado (memória, dispositivos
  e SO próprios por nó, ligados por linha de comunicação).

- **Ganchos para o DiskEditor**:
  1. Dois **modos de execução comparáveis e medidos** no comando `mapa`:
     `--monotarefa` (varredura sequencial de um único fluxo, com o programa
     ocioso durante cada espera de I/O) e `--multitarefa` (pool de trabalhadores
     com fila de requisições). Imprimir, nos dois, tempo total e percentual de
     ocupação de CPU: reproduz numericamente o argumento dos slides de que o
     monoprogramável subutiliza os recursos.
  2. Modo **batch** real: comando `lote script.txt` que lê uma fila de jobs
     (hexdumps, buscas por assinatura, mapas de várias partições) submetidos de
     uma vez, sem interação, executados sequencialmente, com relatório no fim.
     Contrasta diretamente com o modo interativo (**tempo compartilhado**) da
     seção 7.6, que atende o usuário por fatias.
  3. Arquitetura **mestre-escravo** na varredura paralela: uma thread mestre que
     é a única a tocar o descritor do dispositivo e a serializar todo o I/O, e
     threads escravas que apenas decodificam os bytes recebidos. Isso espelha o
     slide "somente um processador executa serviços do SO; o mestre é
     responsável por toda I/O" e resolve, de forma honesta, a restrição real de
     que o `handle` do disco físico não é seguro para acesso concorrente.
  4. Flag `--tempo-real` no modo interativo: um orçamento de tempo por operação
     (por exemplo, rolagem de setor no editor hex não pode passar de N ms),
     abortando ou degradando a varredura do mapa para resumo por faixas quando o
     prazo é ultrapassado. É o critério "o tempo de resposta é fundamental" com
     consequência observável, e o risco de mapa lento em disco de 238 GB já está
     identificado na seção 11 do projeto.

---

## 05-SistemasMultiprogramaveis

- **Tópicos cobertos**: **concorrência** como princípio básico dos sistemas
  multiprogramáveis (periféricos e dispositivos funcionando simultaneamente
  entre si e com a CPU); motivação quantitativa — uso da CPU de cerca de **30%**
  em monoprogramáveis e cerca de **90%** em multiprogramáveis, com os gráficos
  comparativos de ocupação CPU/E/S no tempo; **interrupção (assíncrono)** ×
  **exceção (síncrono)**; eventos responsáveis pelas interrupções (resultado da
  execução do programa; gerado pelo sistema operacional; gerado por dispositivo
  de hardware); interrupção **interna** (resultado direto da execução do próprio
  programa, também chamada **traps ou exceções**, pode ser tratada pelo próprio
  programa; exemplos: divisão por zero, **overflow** da representação numérica)
  × **externa ou do sistema** (gerada pelo SO ou por dispositivo, independe do
  programa em execução; exemplo: periférico avisa que está pronto para
  transmitir); classificação em **mascaráveis** (podem ser desabilitadas pelo
  processador) e **não-mascaráveis** (tratamento obrigatório); importância das
  **prioridades**; **vetor de interrupção** (contém o endereço da rotina de
  tratamento; o SO conhece a posição de cada endereço e faz o desvio); passos
  para executar uma interrupção; **operações de I/O** — instruções de
  entrada/saída específicas do hardware nos sistemas primitivos; **controlador
  de interface** (a CPU deixa de conversar diretamente com os periféricos);
  evolução do mecanismo de espera: CPU esperando → **pooling** (a CPU pergunta
  ao processador de I/O se a transferência acabou; gera muita interrupção com
  muitos dispositivos) → hardware passa a interromper → **DMA** (a CPU participa
  apenas do processo inicial e final da transferência); **buffering** (área de
  memória para transferência de dados entre periféricos e memória principal;
  diminui a disparidade entre a velocidade do processador e do dispositivo);
  **spooling** (Simultaneous Peripheral Operation On-Line; final da década de
  50; gerar os arquivos de impressora para o disco e posteriormente imprimir);
  **reentrância** (código do programa compartilhado por diversos usuários;
  apenas uma cópia na memória; cada usuário em um ponto diferente do código;
  cada usuário com sua área de dados); **proteção do sistema** (memória
  compartilhada; acesso a arquivos por vários usuários com **controle de lock**;
  loops infinitos tratados por **timer**).

- **Definições/fórmulas que os slides cobram**: os **passos do tratamento de
  interrupção na ordem** — salva registradores; identifica a origem da
  interrupção; obtém o endereço de tratamento (via vetor de interrupção);
  executa a rotina de tratamento; restaura os registradores. A oposição
  interrupção = assíncrona/externa × exceção = síncrona/interna (trap). Os
  números 30% × 90% de utilização de CPU. A diferença pooling × interrupção ×
  DMA quanto ao envolvimento da CPU. Buffering × spooling (memória × disco).

- **Ganchos para o DiskEditor**:
  1. **Buffering explícito e medido** na Camada 1: leitura em blocos grandes
     (por exemplo 1 MiB) para um buffer, recortado em setores em memória, em vez
     de uma chamada por setor. Comando `bench` comparando setor a setor ×
     buffer grande no mesmo intervalo de LBAs, imprimindo chamadas ao SO e tempo
     — a "disparidade entre a velocidade do processador e do dispositivo" dos
     slides, quantificada.
  2. Três estratégias selecionáveis de conclusão de I/O no mesmo comando,
     equivalentes às três etapas do slide: `--io=sincrono` (a thread bloqueia e
     espera), `--io=pooling` (laço de verificação do estado da requisição) e
     `--io=assincrono` (I/O sobreposta do Windows com `OVERLAPPED`/callback, o
     mais próximo honesto de DMA em espaço de usuário: a aplicação participa
     apenas do início e do fim da transferência). Relatar, para cada modo,
     número de verificações e tempo de CPU gasto em espera.
  3. **Exceção × interrupção no tratamento de erros**: setor ilegível
     (`ERROR_CRC`), CRC32 de GPT inválido, assinatura de boot sector ausente ou
     registro MFT com fixup incorreto tratados por um despachante com **vetor de
     tratadores** indexado por tipo de evento — um mapa tipo→rotina percorrido
     exatamente como o vetor de interrupção, com classificação de cada evento em
     síncrono (erro de decodificação causado pela própria operação, recuperável
     pelo próprio chamador) ou assíncrono (falha do dispositivo, Ctrl-C do
     usuário, remoção do pendrive), e eventos **não-mascaráveis** que sempre
     abortam a escrita.
  4. **Timer e lock** da seção de proteção: temporizador que interrompe
     varreduras longas do mapa (evita o "loop infinito" numa cadeia de clusters
     circular corrompida — e detectar ciclo na FAT é requisito real da
     Camada 3), e **lock de volume** (`FSCTL_LOCK_VOLUME`) antes de qualquer
     escrita, mais um arquivo de lock impedindo duas instâncias do DiskEditor de
     gravar no mesmo dispositivo. Reentrância aparece no fato de os decodificadores
     de FAT32/NTFS serem funções puras sem estado global, uma cópia do código
     servindo a todas as threads, cada uma com sua própria área de dados.

---

## 06-EstruturaSistemaOperacional

- **Tópicos cobertos**: o SO não é um programa sequencial com início, meio e
  fim; chamadas aos **eventos assíncronos** relacionadas ao hardware ou ao
  próprio SO; conjunto de rotinas que oferecem serviços = **Núcleo do Sistema ou
  Kernel**; principais funções do núcleo (tratamento de interrupções; criação ou
  eliminação de processos; sincronização e comunicação entre processos;
  escalonamento e controle dos processos; gerência de memória; gerência do
  sistema de arquivos; operações de entrada e saída; contabilização e segurança
  do sistema); **System Calls** como "porta de entrada entre o núcleo e a
  aplicação", com nomes, parâmetros e formas de ativação (os parâmetros também
  devolvem o retorno), uma por serviço; divisão das system calls em gerência de
  processo, gerência de memória e gerência de entrada e saída; **modos de
  acesso** — **instruções privilegiadas** (violam o sistema; operações de I/O só
  podem ser feitas pelo SO; atualização de arquivo/disco compartilhado) ×
  **instruções não-privilegiadas**; **modo usuário** × **modo kernel**;
  conjunto de bits em registrador especial da CPU determinando se a instrução
  pode ser executada; procedimento de execução (requisita operação via system
  call → muda para modo kernel → processa → retorna para modo usuário); a
  **tabela dispatch** e o procedimento do serviço; abordagens no desenvolvimento
  dos SO — **monolítica** (a mais comum; conjunto de rotinas que interagem
  livremente umas com as outras), **em camadas** (código em vários níveis,
  comunicação somente na sua hierarquia, isolamento das funções facilitando
  alteração e depuração, proteção das camadas mais internas; exemplos MULTICS
  com 6 níveis — 0 microprogramação, 1 gerência de memória, 2 comunicação,
  3 entrada/saída, 4 programas do usuário, 5 operador — e VMS com kernel,
  executivo, supervisor, usuário) e **cliente-servidor** (núcleo o menor e mais
  simples possível; SO dividido em processos, cada um responsável por um
  conjunto de serviços; cliente solicita, servidor responde; solicitação e
  resposta por **troca de mensagens**; o núcleo realiza a comunicação; o
  servidor executa em modo usuário, podendo parar sem comprometer o sistema;
  fácil manutenção; pode ser distribuído, fortemente ou fracamente acoplado;
  difícil implementação pois o SO faz acesso direto ao hardware; geralmente
  usa-se a combinação cliente-servidor/camadas); **máquinas virtuais**
  (virtualização do hardware, abordagem mais moderna).

- **Definições/fórmulas que os slides cobram**: a lista das funções do núcleo; a
  definição de system call como porta de entrada única para o núcleo; a sequência
  do procedimento de execução com as duas trocas de modo; a classificação de
  instruções em privilegiadas e não-privilegiadas e a razão (I/O só pelo SO); as
  três abordagens de estrutura com vantagens e desvantagens de cada uma; os
  níveis do MULTICS e do VMS na ordem.

- **Ganchos para o DiskEditor**:
  1. O DiskEditor **é** o estudo de caso de instrução privilegiada: abrir
     `\\.\PhysicalDrive0` exige executar como administrador, e o acesso bruto ao
     dispositivo é precisamente "operações de I/O somente podem ser feitas pelo
     SO". Implementar a detecção de privilégio na inicialização, com mensagem
     explicando a transição modo usuário → modo kernel que cada `ReadFile` do
     setor provoca, e um comando `privilegios` que reporta token de
     administrador, modo somente leitura e quais dispositivos estão acessíveis.
  2. Instrumentar a fronteira de system call: a Camada 1 concentra **todas** as
     chamadas ao SO (`CreateFile`, `ReadFile`, `WriteFile`, `DeviceIoControl`,
     `SetFilePointerEx`) num único módulo, com contador por chamada exibido em
     `cache stats`/`bench`. O número de travessias da fronteira núcleo↔aplicação
     passa a ser uma métrica do programa, e é exatamente o que o buffering e o
     cache reduzem.
  3. Estrutura **cliente-servidor com troca de mensagens** na varredura
     paralela: um processo/thread servidor de disco é o único dono do descritor
     e atende pedidos `{ler LBA, n}` recebidos por uma fila de mensagens; os
     clientes (decodificadores de FAT32/NTFS, mapa, busca) nunca tocam o
     dispositivo. Se um decodificador falhar, o servidor continua — o argumento
     do slide "se houver erro no servidor, este pode parar sem comprometer o
     sistema", invertido e verificável.
  4. **Tabela dispatch** real: o despachante de comandos da Camada 4 e o
     despachante de atributos NTFS (`$STANDARD_INFORMATION`, `$FILE_NAME`,
     `$DATA`, `$INDEX_ROOT`, `$INDEX_ALLOCATION`) implementados como tabelas
     tipo→rotina, e o leitor de estrutura em camadas estritas, com teste
     automatizado que falha se uma camada superior importar algo de duas camadas
     abaixo (o "comunicam-se somente na sua hierarquia" do MULTICS, imposto pela
     suíte de testes).

---

## 07-ProcessoI

- **Tópicos cobertos**: **processo** é um programa em execução (é uma tarefa);
  altera seu estado à medida que executa; é a estrutura responsável pela
  manutenção de todas as informações necessárias à execução de um programa
  (registradores e espaço em memória); o mesmo programa executado por dois
  usuários são dois processos; o SO materializa o processo através do **PCB
  (Process Control Block)**, também chamado **descritor de processo**, contendo
  ponteiros, estado do processo, nome do processo, propriedade do processo,
  registradores, limites de memória e lista de arquivos abertos; três elementos
  básicos do processo — **contexto de hardware** (conteúdo dos registradores:
  **PC — Program Counter**, **SP — Stack Pointer** e bits de estado; fundamental
  para a troca de processos — **context switching, mudança de contexto**),
  **contexto de software** (características que influenciam a execução: número
  máximo de arquivos, tamanho do buffer; divide-se em **identificação** —
  **PID** Process Identification, número único, e **UID** User Identification
  para modelos de segurança; **quotas** — limites de cada recurso: tamanho
  máximo de arquivos, memória máxima, máximo de subprocessos; **privilégios** —
  o que o processo pode ou não fazer) e **espaço de endereçamento** (área de
  memória alocada ao programa, que deve ser protegida dos demais processos); a
  sequência da mudança de contexto (salva registradores do processo A, carrega
  registradores do processo B, e vice-versa); **estados do processo** —
  **Execução (Running)**, **Pronto (Ready)** e **Espera (wait)**, com a
  subdivisão da espera em **Espera** (aguarda a conclusão de uma operação) e
  **Bloqueado (Blocked)** (espera a autorização para utilizar um recurso que
  pode não estar disponível); ciclo de CPU (executa… espera… executa…); processo
  pronto ou em espera pode estar armazenado na memória secundária; o SO cria o
  mecanismo de **lista encadeada** para implementar o controle dos processos,
  com lista para processos prontos e lista para processos em espera; mudanças de
  estado **voluntárias** (uma operação de I/O) × **involuntárias** (intervenção
  do SO em um programa em looping); as **4 mudanças de estado** — Pronto →
  Execução (**Dispatch**), Execução → Espera, Espera → Pronto (**WakeUp**),
  Execução → Pronto (**TimeRunOut**, fim da fatia de tempo); **subprocesso**
  (criação hierárquica, **processo pai** e **processo filho**, estrutura de
  árvore; se um processo deixa de existir, os filhos também; permite dividir a
  aplicação em partes para trabalhar de forma concorrente; aumento do
  **throughput** da aplicação — quantidade de dados processados em um
  determinado espaço de tempo; cada subprocesso tem seu contexto de hardware,
  contexto de software e espaço de endereçamento; no UNIX criados pela chamada de
  sistema **FORK**, rodando em paralelo; no MS-DOS o processo-pai espera pelo
  filho); **threads** (compartilham o processador da mesma forma que o processo;
  têm seu contexto; compartilham o mesmo espaço de endereçamento, permitindo que
  uma thread altere dados de outra; trabalham de forma cooperativa);
  **processos do sistema** (tornam o núcleo mais simples e seguro; auditoria e
  segurança, serviços de rede, contabilização e uso dos recursos, contabilização
  de erros, gerência de impressão, gerência de jobs e batch, temporização,
  comunicação de eventos, interface de comandos — shell).

- **Definições/fórmulas que os slides cobram**: o conteúdo do PCB; os três
  elementos do processo e o que cai em cada um; o diagrama de estados com as
  quatro transições nomeadas (Dispatch, TimeRunOut, WakeUp, Execução→Espera) e a
  observação de que **não existe transição Espera → Execução**; a diferença
  essencial entre subprocesso e thread (espaço de endereçamento próprio ×
  compartilhado); a definição de throughput.

- **Ganchos para o DiskEditor**:
  1. **Descritor de tarefa (PCB) explícito** no pool de varredura: cada
     trabalhador do comando `mapa --multitarefa`/`buscar` carrega um registro com
     id (papel do PID), estado, prioridade, faixa de LBAs atribuída (papel dos
     limites de memória), descritores em uso (lista de arquivos abertos), quotas
     (máximo de setores que pode ler, teto de memória do seu buffer) e contadores
     de tempo em execução e em espera. Comando `tarefas` (um `ps` interno)
     imprimindo a tabela viva.
  2. Implementar as filas de tarefas como **listas encadeadas de prontos e de
     espera**, com as quatro transições registradas por nome no log — `dispatch`
     ao entregar uma faixa a um trabalhador, `execução→espera` ao submeter uma
     leitura de setor, `wakeup` na conclusão da leitura, `timerunout` ao esgotar
     o quantum — e um relatório final de quantas transições de cada tipo
     ocorreram, mais a verificação de que Espera→Execução nunca acontece. A
     distinção **Espera** (aguarda conclusão de I/O) × **Bloqueado** (aguarda
     autorização para usar um recurso, por exemplo o lock do dispositivo ou um
     slot do pool) fica visível na saída.
  3. **Processo pai/filho com FORK** na etapa de edição: antes de qualquer
     escrita, o processo pai cria um filho que executa a verificação (releitura
     e comparação do setor gravado, prevista na seção 8) e o pai aguarda o
     término — o `JOIN`/espera do MS-DOS no slide. Em Windows, `CreateProcess` +
     espera; em Linux, `fork`/`waitpid`. Isso demonstra árvore de processos,
     espaço de endereçamento separado e isolamento do passo crítico.
  4. Medir **throughput** (setores decodificados por segundo, arquivos listados
     por segundo) e **mudança de contexto**: contar as trocas de contexto
     voluntárias e involuntárias das threads do pool e mostrar como o throughput
     do mapa cai quando o número de trabalhadores cresce muito — o custo da
     mudança de contexto, obtido experimentalmente, não afirmado.

---

## 08-ProcessoII

- **Tópicos cobertos**: **tipos de processos** quanto ao processamento que
  realizam — **CPU-bound** ("CPU-bond" nos slides: passa a maior parte do tempo
  em estado de execução, realiza poucas operações de I/O, aplicações
  matemáticas e científicas com muitos cálculos) × **I/O-bound** ("I/O-bond":
  passa a maior parte do tempo em estado de espera, realiza número muito grande
  de I/O, aplicações comerciais de leitura/processamento/gravação, processos
  interativos que esperam o usuário), com os diagramas comparativos de ocupação;
  **operações básicas sobre processos** — criar, destruir, suspender, retornar
  (reativar), alterar a prioridade, bloquear, desbloquear (**wakeup**) e
  despachar (**dispatch**); detalhamento de cada operação: **criação** (nomear o
  processo; inserir na lista de processos conhecidos; determinar a prioridade
  inicial; criar o descritor do processo; alocar os recursos iniciais);
  **destruição** (remover do sistema; retornar o controle dos recursos ao SO;
  apagar os conteúdos das listas e tabelas; apagar o descritor); **suspensão**
  (realizada por breves períodos, para atender um momento de pico, pode liberar
  ou não os recursos); **retorno/ativação** (reiniciar a partir do ponto em que
  havia sido suspenso; salvamento do contexto); **alteração de prioridade**
  (alterar o conteúdo de prioridades no descritor); **bloqueio** (impedido de
  rodar até que ocorra um evento externo; não pode rodar mesmo que o processador
  esteja disponível; sem condições lógicas de prosseguir); **desbloqueio** (vai
  para pronto, ou roda em seguida se nenhum processo estiver rodando);
  **despacho** (função do escalonador de processos; o processo é tirado de pronto
  e colocado para rodar); **comunicação entre processos** (processos
  concorrentes compartilham recursos, podendo gerar situações indesejáveis que
  corrompem o sistema; troca de informações através de um **buffer**, um processo
  lê e outro grava, exigindo **sincronização**; threads e subprocessos também
  são concorrentes); especificação de concorrência no Unix — **FORK** (cria um
  processo concorrente) e **JOIN** (cria um novo processo em que o processo
  chamador aguarda o término do processo chamado); **problemas de
  compartilhamento de recursos** (alteração de arquivos/registros
  compartilhados; alteração de variáveis em memória; **exemplo da conta
  bancária**); **exclusão mútua** como solução mais simples, impedindo que
  processos acessem o mesmo recurso ao mesmo tempo; **região crítica** protegida,
  com o processo avisando que vai entrar e que saiu; **problemas da exclusão
  mútua** (nenhum processo pode bloquear outro se este estiver rodando fora de
  sua região crítica; nenhum processo pode ser obrigado a esperar
  indefinidamente para entrar na sua região crítica — **starvation**; evitar que
  mais de um processo esteja processando suas regiões críticas ao mesmo tempo);
  **sincronização condicional** (colocar o processo em estado de espera,
  verificando o tamanho do buffer: **produtor e consumidor**).

- **Definições/fórmulas que os slides cobram**: os passos enumerados da criação
  e da destruição de processo; a diferença entre **suspensão** (administrativa,
  por breve período, para pico de carga) e **bloqueio** (falta de condição
  lógica para prosseguir, mesmo com processador disponível); CPU-bound ×
  I/O-bound e em qual estado cada um passa a maior parte do tempo; o enunciado
  das três exigências da exclusão mútua e a definição de starvation; o
  significado de FORK × JOIN; o problema do produtor/consumidor como caso de
  sincronização condicional.

- **Ganchos para o DiskEditor**:
  1. **Produtor/consumidor com buffer limitado e sincronização condicional** no
     núcleo da varredura: o produtor é o leitor de setores da Camada 1, que
     enfileira blocos lidos num buffer de capacidade fixa; os consumidores são os
     decodificadores de FAT32/NTFS. Com buffer cheio o produtor espera; vazio, os
     consumidores esperam. Expor o tamanho do buffer (`--buffer=N`) e medir como
     ele desloca o gargalo — é literalmente o slide "verifica o tamanho do buffer"
     com resultado numérico.
  2. **Região crítica e exclusão mútua** com alvo real: o descritor do
     dispositivo, o cache de setores, o **undo log** e o contador de estatísticas
     são recursos compartilhados; a escrita de setor (ler-modificar-gravar) é uma
     região crítica cuja violação corrompe o disco — é o exemplo da conta
     bancária dos slides, com consequência física. Implementar com mutex,
     documentar a entrada/saída da região crítica e incluir um **teste de
     corrida** que, sem o mutex, reproduza a corrupção (em `.img` de teste), e com
     ele não.
  3. **Classificar e rotular as tarefas do programa em CPU-bound e I/O-bound**:
     decodificar registros MFT, calcular CRC32 do GPT e buscar assinaturas em
     memória são CPU-bound; percorrer a cadeia da FAT e varrer o `$Bitmap` são
     I/O-bound. O comando `tarefas` mostra, para cada trabalhador, o percentual
     de tempo em execução × em espera, confirmando a classificação com os
     próprios gráficos dos slides reproduzidos em texto. Esse rótulo alimenta
     depois o escalonador por prioridades do item 10.
  4. Implementar o **conjunto completo de operações sobre tarefas** no modo
     interativo: `tarefa criar`, `suspender`, `retomar`, `prioridade`,
     `bloquear`, `matar`, com os passos dos slides realmente executados (nomear,
     inserir na lista, prioridade inicial, criar descritor, alocar recursos
     iniciais / devolver recursos e apagar o descritor na destruição), e
     **detecção de starvation** por um contador de tempo na fila de prontos que
     emite aviso quando uma tarefa espera além de um limite.

---

## 09-ProcessoIII

- **Tópicos cobertos**: **soluções de hardware** para exclusão mútua —
  **inibição das interrupções** (entra na região crítica e inibe as interrupções,
  habilita ao sair; risco de o processo não voltar a habilitar, comprometendo o
  sistema; útil para compartilhar listas e estruturas de dados) e instrução
  **Test-and-set** (lê uma variável, armazena seu conteúdo em outra área e
  atribui o novo valor; **instrução indivisível**; usa variável lógica; sintaxe
  `Test-and-set(Pode, Bloqueio)`); **soluções de software** — limitações das
  primeiras soluções (alto tempo de espera, **espera ocupada**, starvation, baixo
  número de processos); **semáforos** (variável inteira e não negativa
  manipulável apenas por duas instruções, **Down** e **Up**, também chamadas
  **P (Sleep)** e **V (WakeUp)**; quando aplicados ao problema da exclusão mútua
  são chamados **mutex**; dinâmica: inicia com 1, processo faz Down e vai a 0; se
  já é 0, o Down coloca o processo na fila de espera; ao terminar faz Up e a fila
  anda; **semáforos contadores**, do tipo "vazio e cheio", usados em **pool**,
  determinando a quantidade de recursos disponíveis, sempre decrementando 1);
  **monitores** (os processos chamam os procedimentos do monitor mas não acessam
  as estruturas de dados e variáveis internas; procedimentos e estrutura de dados
  definidos dentro do módulo; implementação realizada pelo compilador, não pelo
  programador, o que garante mais segurança; sincronização por **Wait** e
  **Signal** sobre a fila de espera por evento); **troca de mensagens**
  (primitivas **Send** e **Receive**; problema de perda de mensagem, com o
  receptor enviando mensagem de aceite — **ACK**; transmissão direta informando o
  nome do processo; buffer chamado **mailbox**; **síncrono** — transmissor espera
  o receptor — × **assíncrono** — nem transmissor nem receptor aguardam a
  confirmação); **deadlock** como "a espera de um evento que nunca ocorrerá", com
  as **quatro condições** para ocorrer; **prevenção** atacando cada uma das
  quatro condições, com os respectivos efeitos colaterais (problemas de
  sincronismo; grande tempo de uso dos recursos, starvation e dificuldade de
  determinar os recursos antecipadamente; perda do processamento já realizado;
  forçar o uso de apenas um recurso por vez); **problema dos filósofos**
  (referência circular; cinco filósofos e cinco garfos; estados **PENSANDO**,
  **FAMINTO** e **COMENDO**; cada filósofo precisa de dois garfos para comer);
  **algoritmo do banqueiro** (todos os processos declaram o máximo de recursos
  que vão usar; a execução é permitida se a soma dos recursos requisitados é
  menor que os disponíveis; problemas: número fixo de processos e recursos,
  difícil de prever, e caráter conservativo, podendo recusar processos que não
  causariam deadlock; estados **safe / not safe**; exercícios com 1 recurso de 10
  unidades e 3 ou 5 processos, nas colunas **P (processo), T (tem), M
  (máximo)** e saldo); **detecção do deadlock** (estruturas de dados que
  identifiquem os recursos, processos alocando e liberando, com atualização das
  listas; percorrer toda a estrutura pode comprometer o desempenho em sistemas de
  tempo real); **correção do deadlock** (eliminação de um processo, com problema
  quando são processos críticos de atualização de arquivo ou impressão; liberação
  de apenas alguns recursos, sem comprometer o processamento já realizado, com
  grande overhead); **estratégia de correção por redução de grafo** (seta que
  chega = pedido de recurso; seta que sai = recurso alocado); estratégia de
  prevenção pelo banqueiro (supõe o atendimento da requisição; supõe que todos os
  processos não bloqueados, inclusive o pedinte, requisitem o máximo que ainda
  possam; aplica o algoritmo de detecção sobre essa situação, a pior possível; se
  não há deadlock entrega o recurso, senão bloqueia o processo mesmo que o recurso
  esteja disponível).

- **Definições/fórmulas que os slides cobram**:
  - **Semáforo**: `P(S)`: se `S = 0` então bloqueia o processo, senão
    `S := S − 1`. `V(S)`: `S := S + 1`.
  - **As quatro condições do deadlock** (condições de Coffman, na ordem dos
    slides): (1) cada recurso só pode estar alocado a um único processo
    (**exclusão mútua**); (2) um processo espera por outros recursos além dos já
    alocados (**posse e espera**); (3) um recurso não pode ser liberado só porque
    outros querem (**não-preempção**); (4) um processo espera pelo outro
    (**espera circular**).
  - **Algoritmo do banqueiro**: recursos requisitados = recursos declarados por
    todos os processos já executando + recursos declarados pelo novo processo; a
    execução é permitida se essa soma é menor que os recursos disponíveis;
    determinação de estado **safe/not safe** pela tabela P/T/M com o saldo.
  - **Redução de grafo**: convenção das setas (chega = pedido, sai = alocado) e o
    procedimento de reduzir sucessivamente os nós satisfazíveis até sobrar, ou
    não, ciclo irredutível.
  - Test-and-set como operação **indivisível** (atômica); a diferença entre
    semáforo binário/mutex e semáforo contador; Wait/Signal do monitor;
    Send/Receive síncrono × assíncrono com ACK.

- **Ganchos para o DiskEditor**:
  1. **Pool de trabalhadores governado por semáforos contadores** ("vazio" e
     "cheio", exatamente os do slide sobre pool), com um **mutex** protegendo o
     descritor do dispositivo e o cache, e um `compare_and_swap`/`InterlockedExchange`
     (o **test-and-set** indivisível) no contador de estatísticas e no flag de
     cancelamento. Implementar as operações como `down`/`up` nomeadas assim no
     código, com log opcional `--trace-sync` mostrando valor do semáforo e fila de
     espera a cada operação — a dinâmica "inicia com 1, Down, fila, Up, fila anda"
     observável.
  2. **Deadlock de verdade, com as quatro condições documentadas e um detector**:
     a edição de um arquivo envolve travar vários recursos (lock do volume, lock
     do registro MFT ou da entrada de diretório, lock do intervalo de clusters,
     lock do undo log). Duas edições concorrentes que adquiram esses locks em
     ordens opostas satisfazem as quatro condições. Implementar: (a) um **grafo de
     alocação de recursos** mantido pelo gerenciador de locks, com as setas do
     slide; (b) o comando `locks --grafo`, que imprime o grafo e roda a **redução
     de grafo** para dizer se o sistema está em deadlock; (c) **prevenção pela
     quebra da espera circular**, impondo uma ordem total de aquisição dos locks
     (volume → MFT → clusters → undo log) e abortando com erro claro qualquer
     tentativa fora de ordem. Um teste reproduz o deadlock com a prevenção
     desligada e comprova a ausência com ela ligada.
  3. **Algoritmo do banqueiro aplicado às quotas de memória e de descritores**:
     cada tarefa de varredura declara o máximo que vai usar (buffers de bloco,
     entradas de cache, descritores abertos) e o alocador só concede se o estado
     resultante for **safe**, usando a tabela P/T/M dos exercícios. Comando
     `quotas` mostrando tem/máximo/saldo por tarefa e a decisão safe/not safe de
     cada requisição; ao recusar, registrar o caráter conservativo criticado nos
     slides. Isso cobre, com o mesmo código, os exercícios 1 e 2 do slide 09 se os
     cenários forem alimentados por arquivo.
  4. **Troca de mensagens com mailbox e ACK** entre a Camada 4 e o servidor de
     disco da Camada 1: fila de pedidos (`{ler, LBA, n}`, `{gravar, LBA, bytes}`)
     e fila de respostas com confirmação explícita, nas duas variantes do slide —
     `--msg=sincrono` (o solicitante espera a resposta) e `--msg=assincrono`
     (resposta por callback, com reenvio na ausência de ACK dentro do prazo). O
     encapsulamento do gerenciador de locks, cujos procedimentos são os únicos
     que tocam as estruturas internas de alocação, é o **monitor** com `wait` e
     `signal` sobre a fila de espera por evento.

---

## 10-EscalonamentoProcessos

- **Tópicos cobertos**: **escalonamento (scheduling)** é a tarefa de decidir qual
  processo irá ocupar o processador quando este ficar livre, a parte do SO
  encarregada de tomar as decisões de escolha; o **escalonador** retirando
  processos da fila de pronto; **objetivos** (manter a CPU ocupada; balancear a
  utilização do processador; maximizar o **throughput** e oferecer tempos de
  resposta razoáveis para usuários interativos; tratar todos os processos
  igualmente, evitando **starvation**; **menor overhead** — tempo de gerência,
  troca dos processos; equilíbrio entre resposta e utilização; garantia de
  prioridades; **tempo de turnaround**, que determina o tempo desde a admissão
  até o término do processo); o escalonador decide com base em uma **política de
  escolha** usando os **algoritmos de escalonamento**, considerando o
  comportamento de cada processo (muita I/O ou muita utilização do processador);
  **escalonamento não-preemptivo** (rodar o processo até o fim, típico de batch;
  após ganhar a CPU ninguém pode interrompê-lo) × **preemptivo** (permite a
  suspensão temporária dos processos); algoritmos não-preemptivos —
  **First-In-First-Out (FIFO)** (o que chega primeiro é o primeiro a ser
  selecionado; algoritmo simples com apenas uma lista; processos prontos passam
  para o fim da lista; executado até a conclusão; não se pode prever quando o
  processo será executado), **Shortest-Job-First (SJF)** (tarefas com menor tempo
  de utilização executadas primeiro; objetivo de livrar-se do maior número de
  processos o quanto antes; dificuldade em calcular quanto tempo a tarefa usará a
  CPU, mais fácil em produção que em desenvolvimento) e **escalonamento
  cooperativo** (o processo em execução entrega o processador voluntariamente sem
  intervenção do SO; processos podem entrar em looping e monopolizar a CPU; usado
  no Windows 3.1; processos ficam "escutando" a fila de mensagens); algoritmos
  preemptivos — **Circular (Round Robin)** (a cada processo se atribui um
  intervalo de tempo, **quantum ou time-slice**; esgotado o quantum, perde o
  processador e volta ao fim da fila; manter uma lista de processos prontos;
  nenhum processo pode monopolizar a CPU; **determinação do tamanho do quantum**:
  muito pequeno causa sucessivas trocas de contexto, baixando a eficiência —
  **overhead**; muito grande leva a tempo de resposta não aceitável),
  **por Prioridades** (processos de maior prioridade escalonados antes; sistemas
  de tempo compartilhado implementam algum tipo de prioridade; processos
  **I/O-bound devem ganhar mais tempo que CPU-bound** por esperarem muito;
  prioridade **estática** × **dinâmica**; todo processo ao sair do estado de
  espera recebe um **acréscimo em sua prioridade**, de modo que os I/O-bound
  tenham mais chances de serem escalonados, compensando o tempo esperando, sem
  prejudicar os CPU-bound, que executam enquanto os I/O-bound esperam),
  **por Múltiplas Filas (multi-level queues)** (processos classificados em função
  do tipo de processamento, com mecanismos de escalonamento distintos por grupo;
  cada fila com prioridade associada, só executando quando as de prioridade maior
  estão vazias; exemplo: fila de processos do sistema → interativos → batch),
  **Múltiplas Filas com Realimentação (multi-level feedback queues)** (têm
  prioridade de execução mas não necessariamente permanecem até o final;
  mecanismo adaptativo que ajusta os processos em função do comportamento do
  sistema; maior prioridade com menor quantum, menor prioridade com maior
  quantum; filas 1 e 2 FIFO, fila 3 circular), **de Sistemas de Tempo Real** (o
  fator tempo é crítico; não existe o conceito de quantum; prioridade associada à
  importância do processo; prioridade **estática**) e **com Múltiplos
  Processadores** (em sistemas fracamente acoplados cada processador faz seu
  próprio escalonamento local; nos fortemente acoplados é possível uma **única
  fila de pronto** para todos os processadores, com os processos escalonados no
  primeiro processador disponível; deve ser implementada a **exclusão mútua** do
  escalonador, obtida por mecanismos como **semáforos e monitores**).

- **Definições/fórmulas que os slides cobram**: **tempo de turnaround** = tempo
  desde a admissão até o término do processo (daí, nos exercícios, tempo de espera
  = turnaround − tempo de execução, e as médias sobre o conjunto de processos); a
  lista dos objetivos do escalonamento, com throughput, tempo de resposta,
  overhead e ausência de starvation; a classificação preemptivo ×
  não-preemptivo e em qual lado cada algoritmo cai (FIFO, SJF e cooperativo
  não-preemptivos; Round Robin, prioridades, múltiplas filas, múltiplas filas com
  realimentação, tempo real e múltiplos processadores preemptivos); o trade-off do
  quantum nas duas direções; a regra de **envelhecimento/acréscimo de prioridade
  ao sair da espera** e por que ela favorece I/O-bound; a relação invertida
  prioridade × quantum nas filas com realimentação; a necessidade de exclusão
  mútua na fila única de prontos em sistemas fortemente acoplados.

- **Ganchos para o DiskEditor**:
  1. **Fila de requisições de I/O com política de escalonamento selecionável**,
     o gancho mais forte do trabalho inteiro: `--escalonador=fifo|sjf|rr|prioridade|multifilas`
     na Camada 1, aplicado ao conjunto de pedidos de setor gerados por um mapa ou
     uma busca. FIFO atende na ordem de chegada; SJF atende primeiro o pedido de
     menor número de setores (o "menor tempo de utilização", estimável aqui, ao
     contrário da dificuldade apontada no slide); RR atende por quantum, medido em
     setores ou em milissegundos, devolvendo o pedido ao fim da fila quando
     esgota; prioridade e múltiplas filas separam pedidos interativos (rolagem do
     editor hex), de sistema (leitura de metadados: GPT, boot sector, MFT) e de
     lote (varredura do mapa). O comando imprime a tabela de métricas por
     requisição — admissão, início, término, **turnaround**, **tempo de espera** —
     e as médias, exatamente como os exercícios da disciplina. Como o
     escalonamento é de I/O, cabe acrescentar **SSTF** e **SCAN/elevador** sobre o
     LBA na mesma moldura, mostrando que a política de escolha depende da
     geometria do recurso.
  2. **Múltiplas filas com realimentação, adaptativas por comportamento**: os
     trabalhadores do pool são classificados dinamicamente em I/O-bound e
     CPU-bound pelos contadores de tempo em espera × em execução do comando
     `tarefas` (item 08), e aplicam a regra dos slides — **acréscimo de prioridade
     ao sair da espera** — de modo que a varredura da cadeia da FAT e do `$Bitmap`
     (I/O-bound) suba de fila, enquanto a decodificação da MFT e o CRC32
     (CPU-bound) desçam para filas de menor prioridade e **maior quantum**. Expor
     as três filas (sistema/interativo/lote), a migração entre elas e um
     relatório de quantas promoções e rebaixamentos ocorreram.
  3. **Experimento do quantum**: varrer o mesmo intervalo de disco com
     `--quantum` em uma faixa de valores e publicar uma tabela de quantum ×
     throughput × tempo de resposta máximo × número de trocas de contexto,
     reproduzindo com dados próprios o trade-off "muito pequeno gera overhead,
     muito grande piora o tempo de resposta". O modo interativo usa o resultado
     para escolher o quantum que mantém a rolagem do editor hex responsiva
     durante um mapa em andamento.
  4. **Fila única de prontos com exclusão mútua** (caso fortemente acoplado dos
     slides): uma só fila de requisições servida por N trabalhadores, protegida por
     mutex/semáforo, com medição da contenção (tempo gasto esperando o lock da
     fila) em função de N — a justificativa do slide "deve ser implementada a
     exclusão mútua, obtida por semáforos e monitores" medida na prática.
     Comparar com a alternativa de **escalonamento local por trabalhador** (fila
     por thread, caso fracamente acoplado) e com **detecção de starvation** por
     envelhecimento, para mostrar o custo e o benefício de cada arranjo.

---

## Resumo: checklist de tópicos

| Tópico | Unidade/slide | Prioridade (essencial/desejável) |
|---|---|---|
| Funções do sistema operacional | 01 | essencial |
| Máquina virtual e máquina de níveis/camadas | 01 | essencial |
| Fases históricas: batch, multiprogramação, time-sharing, multiprocessamento, distribuído | 01 | desejável |
| Independência de dispositivo e conceito de canal | 01 | desejável |
| UCP: ULA, unidade de controle, registradores | 02 | desejável |
| Clock, estado e execução de instrução em vários estados | 02 | desejável |
| Registradores específicos (PC/IP, SP, Flags) e de propósito geral | 02 | desejável |
| Memória principal, endereço como referência única, células | 02 | essencial |
| MAR e MBR; ciclo de leitura e ciclo de gravação | 02 | essencial |
| Capacidade de endereçamento 2ⁿ (0 a 2ⁿ−1) | 02 | essencial |
| Memória cache e tempo de acesso | 02 | essencial |
| Memória secundária e volatilidade | 02 | essencial |
| Hierarquia de memória (registradores/cache/principal/secundária) | 02 | essencial |
| Dispositivos de E/S e suas duas categorias | 02 | essencial |
| Barramento: dados, endereços e controle | 02 | desejável |
| Pipelining | 02 | desejável |
| Boot, MBR (master boot record) e shutdown | 02 | essencial |
| RISC × CISC e microprogramação | 02, 03 | desejável |
| Utilitário × aplicativo | 03 | desejável |
| Tradutor, montador, compilador, interpretador | 03 | desejável |
| Linker, resolução de símbolos e relocação | 03 | essencial |
| Código absoluto × relocável; linking loader | 03 | desejável |
| Loader absoluto × relocável; MMU: endereço lógico + relocador = físico | 03 | essencial |
| Depurador | 03 | essencial |
| Linguagem de controle, interpretador de comandos (shell) | 03 | essencial |
| Linguagem de máquina | 03 | desejável |
| Nomenclatura: job, processo, subprocesso, tarefa, thread | 04 | essencial |
| Monoprogramáveis × multiprogramáveis × múltiplos processadores | 04 | essencial |
| Subutilização de recursos no monoprogramável | 04, 05 | essencial |
| Monousuário × multiusuário | 04 | desejável |
| Batch, tempo compartilhado (time-slice) e tempo real | 04 | essencial |
| Fortemente × fracamente acoplados | 04 | desejável |
| Assimétrico (mestre-escravo) × simétrico (SMP) | 04 | essencial |
| Processamento vetorial × paralelo; paralelismo explícito | 04 | desejável |
| SO de rede × SO distribuído; balanceamento de carga; redundância | 04 | desejável |
| Tipos de barramento: comum, cruzado, multiport | 04 | desejável |
| Concorrência; utilização de CPU 30% × 90% | 05 | essencial |
| Interrupção (assíncrona) × exceção/trap (síncrona) | 05 | essencial |
| Interrupção interna × externa; mascarável × não-mascarável; prioridades | 05 | essencial |
| Vetor de interrupção | 05 | essencial |
| Passos do tratamento de interrupção (salva, identifica, obtém endereço, trata, restaura) | 05 | essencial |
| Controlador de interface; pooling; DMA | 05 | essencial |
| Buffering | 05 | essencial |
| Spooling | 05 | desejável |
| Reentrância | 05 | desejável |
| Proteção: lock de arquivos e timer contra loop infinito | 05 | essencial |
| Núcleo/kernel e suas funções | 06 | essencial |
| System calls e suas três divisões | 06 | essencial |
| Instruções privilegiadas × não-privilegiadas | 06 | essencial |
| Modo usuário × modo kernel; registrador de modo | 06 | essencial |
| Tabela dispatch | 06 | desejável |
| Estruturas monolítica, em camadas e cliente-servidor | 06 | essencial |
| Camadas do MULTICS e do VMS | 06 | desejável |
| Máquinas virtuais / virtualização do hardware | 06 | desejável |
| Processo como programa em execução | 07 | essencial |
| PCB / descritor de processo e seu conteúdo | 07 | essencial |
| Contexto de hardware; mudança de contexto (context switching) | 07 | essencial |
| Contexto de software: identificação (PID/UID), quotas, privilégios | 07 | essencial |
| Espaço de endereçamento e sua proteção | 07 | essencial |
| Estados: execução, pronto, espera, bloqueado | 07 | essencial |
| Transições: dispatch, timerunout, wakeup, execução→espera | 07 | essencial |
| Listas encadeadas de prontos e de espera | 07 | essencial |
| Mudanças voluntárias × involuntárias | 07 | desejável |
| Subprocesso, processo pai/filho, árvore de processos | 07 | essencial |
| FORK e JOIN | 07, 08 | essencial |
| Throughput | 07, 10 | essencial |
| Threads: contexto próprio, espaço de endereçamento compartilhado | 07 | essencial |
| Processos do sistema | 07 | desejável |
| CPU-bound × I/O-bound | 08 | essencial |
| Operações sobre processos (criar, destruir, suspender, retornar, prioridade, bloquear, desbloquear, despachar) | 08 | essencial |
| Suspensão × bloqueio | 08 | essencial |
| Comunicação entre processos por buffer com sincronização | 08 | essencial |
| Problemas de compartilhamento (exemplo da conta bancária) | 08 | essencial |
| Exclusão mútua e região crítica | 08 | essencial |
| Problemas da exclusão mútua; starvation | 08 | essencial |
| Sincronização condicional; produtor/consumidor | 08 | essencial |
| Inibição de interrupções | 09 | desejável |
| Instrução test-and-set (indivisível) | 09 | essencial |
| Espera ocupada | 09 | desejável |
| Semáforos: Down/Up, P(S)/V(S); mutex | 09 | essencial |
| Semáforos contadores (vazio/cheio) em pool | 09 | essencial |
| Monitores; wait e signal | 09 | essencial |
| Troca de mensagens: send/receive, ACK, mailbox, síncrono × assíncrono | 09 | essencial |
| Deadlock e as quatro condições (Coffman) | 09 | essencial |
| Prevenção do deadlock pelas quatro vias e seus efeitos | 09 | essencial |
| Problema dos filósofos | 09 | desejável |
| Algoritmo do banqueiro; estados safe/not safe; tabela P/T/M | 09 | essencial |
| Detecção do deadlock | 09 | essencial |
| Correção do deadlock; redução de grafo (seta que chega × que sai) | 09 | essencial |
| Escalonamento: definição e escalonador | 10 | essencial |
| Objetivos do escalonamento; overhead | 10 | essencial |
| Tempo de turnaround e tempo de espera | 10 | essencial |
| Preemptivo × não-preemptivo | 10 | essencial |
| FIFO | 10 | essencial |
| SJF (Shortest-Job-First) | 10 | essencial |
| Escalonamento cooperativo | 10 | desejável |
| Circular (Round Robin) e quantum/time-slice | 10 | essencial |
| Trade-off do tamanho do quantum | 10 | essencial |
| Por prioridades; estática × dinâmica; acréscimo ao sair da espera | 10 | essencial |
| Múltiplas filas (multi-level queues) | 10 | essencial |
| Múltiplas filas com realimentação (feedback) | 10 | essencial |
| Escalonamento de tempo real (sem quantum, prioridade estática) | 10 | desejável |
| Escalonamento com múltiplos processadores; fila única e exclusão mútua | 10 | desejável |
| Escalonamento de disco (SSTF, SCAN) como extensão do tema ao recurso disco | 10 (extensão) | desejável |
