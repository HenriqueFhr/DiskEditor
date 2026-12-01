# DiskEditor — Relatório Final (rascunho)

**Trabalho Final — Sistemas Operacionais (CMP.185.0.1) — FURB — 2026/2**
Autor: Henrique Fuhrmann · Prof. Danton Cavalcanti Franco Junior

> **Estado deste rascunho.** Redigido em 10/11/2026 sobre o `master` no commit
> `7dc4fee`, que vem depois do merge do vetor de eventos (`70c348b`), da
> revisão de segurança (`b2ba751`) e dos merges do cartão SD do Raspberry Pi
> (`dfee2ae`) e do escalonamento de CPU (`1a18149`). Toda contagem citada aqui
> foi conferida em `7dc4fee`: o código foi compilado numa
> *worktree* separada, sem alterações não commitadas, e as saídas citadas foram
> obtidas rodando o `disco-cli.exe` compilado. As saídas de `cpu`, `tarefas`,
> `banqueiro` e `bench` foram tiradas no build de `1a18149`; nenhum commit
> posterior altera esses módulos. As recusas de escrita, o ciclo
> editar → desfazer, `travas`, `ls`, `clusters`, `particoes` e os comandos do
> Raspberry Pi foram **repetidos** no build de `b2ba751`, com o mesmo
> resultado; as saídas de `eventos` são do build de `7dc4fee`. Os blocos marcados **PENDENTE** descrevem o que ainda vai entrar e
> **não** estão no `master`.
>
> **Atualizado em 01/12/2026** com as pendências P1 a P4 (`docs/PENDENCIAS.md`), os
> comandos `hash`, `buscar` e `gravar`, o painel do vetor de eventos e o teste em
> hardware real: pendrive em seis formatos, VHD, disco do sistema e a GUI
> escrevendo no pendrive (seções 4.7 e 5.4). As saídas desses testes estão em
> `docs/evidencias/`.

---

## 1. Introdução e objetivo

O DiskEditor é um editor de disco que trabalha **abaixo do sistema de
arquivos**. Em vez de pedir ao Windows "abra `C:\x.txt`", o programa pede "me
dê o setor N" e interpreta os bytes por conta própria: MBR, GPT, FAT32 e NTFS.
Ele também edita setores com proteções (faixas vitais, journal de desfazer,
releitura após gravar).

O objetivo do trabalho não é só ter um editor de disco. É mostrar que os
conceitos da disciplina **são a infraestrutura de que o programa precisa**, e
não exercícios colados ao lado dele:

- o cache de setores **é** a memória virtual: molduras, tabela de páginas,
  falta de página e substituição (slide 12);
- o escalonador de E/S **é** uma fila de prontos, com FIFO, SJF, circular,
  prioridade e múltiplas filas (slide 10);
- o recorte de partição **é** o par de registradores base e limite (slides 11
  e 13);
- o registro de desfazer **é** um journal com escrita antecipada (slide 16);
- o gerenciador de travas reproduz um impasse real, detecta, previne e corrige
  (slide 09).

Cada comando de medida termina com um parágrafo que liga o número medido ao
conceito do slide, e o **modo didático** (`disco-cli didatico`) liga cada
tópico da ementa ao código e ao comando que o demonstra.

**Números do projeto** (conferidos no commit `7dc4fee`):

| Item | Valor | Como foi conferido |
|---|---|---|
| Linguagem e interface | C++20; interface gráfica de painéis sobre Win32 + OpenGL 3; ligação estática | `docs/ARQUITETURA.md` §1, `CMakeLists.txt` |
| Executáveis | `disco-cli.exe` (30 comandos) e `diskeditor.exe` (14 painéis) | lista de comandos impressa por `disco-cli` sem argumentos; 14 arquivos `src/ui/painel_*.cpp` |
| Testes | **435 casos em 22 executáveis**, todos passando; um deles (o fuzzer) executa 3000 imagens mutadas, e outro (`teste_cli`) roda o próprio `disco-cli` | `ctest` (22/22) e a linha `OK  N casos` de cada executável |
| Base didática | 117 tópicos em 17 unidades: 106 dos slides e 11 de extensão declarada | última linha de `disco-cli didatico --ementa` (com a religação dos slides 05, 10 e 17 descrita abaixo) |
| Avisos de compilação | nenhum aviso do compilador (só um aviso do CMake na configuração) | log da compilação |
| Dependência externa | só a biblioteca de interface; FAT32 e NTFS são fabricados byte a byte para os testes | `docs/ARQUITETURA.md` §1 |

**Critérios de avaliação do plano de ensino.** O plano avalia o trabalho por
"grau de atendimento ao enunciado", "estruturação e eficiência da solução" e
"organização e clareza na apresentação". Este relatório se organiza para
responder a cada um: a seção 3 percorre as seis unidades do plano (o
atendimento ao enunciado), a seção 2 descreve a estrutura, e as seções 5 e 6
dizem o que foi verificado e o que não foi.

---

## 2. Arquitetura em cinco camadas

```
Camada 4  APRESENTAÇÃO      src/cli (30 comandos) · src/ui (14 painéis) · src/didatico
Camada 3  SISTEMA DE ARQ.   SistemaDeArquivos ← VolumeFAT32 · VolumeNTFS
                            + superbloco ext2/3/4 (só leitura do superbloco)
                            + fábrica do cartão SD do Raspberry Pi
Camada 2  PARTICIONAMENTO   MBR (com cadeia estendida) · GPT (2 CRC32 + cópia)
Camada 1  DISPOSITIVO       imagem · disco físico · recorte de volume
                            + decoradores: RegistroDeDesfazer → CacheDeSetores → EscalonadorDeIO
Camada 0  NÚCLEO DE APOIO   bytes · GerenciadorDeTarefas · GerenciadorDeTravas ·
                            Banqueiro · EscalonadorDeCpu · DespachanteDeEventos
```

As regras que sustentam essa divisão estão em `docs/ARQUITETURA.md` §3. As
principais:

1. **Só a camada 1 toca o alvo.** Acima dela só existem `lerSetores` e
   `escreverSetores`. FAT32 e NTFS não sabem se a origem é um `.img` ou o
   `\\.\PhysicalDrive0`: é a **independência de dispositivo** da unidade 5.
2. **Transferência de setores inteiros.** Um pedido desalinhado é resolvido só
   em `Dispositivo::lerFaixa` e `escreverFaixa`, com leitura-modificação-escrita.
3. **Nenhuma camada conhece a de baixo pelo tipo concreto.** Por isso
   navegação, mapa e editor hexadecimal funcionam igual em FAT32 e NTFS.
4. **Estrutura inválida não lança, relata** (campos `achados`): um disco
   corrompido também precisa ser inspecionável.
5. **Nada de trabalho ilimitado no desenho de um painel.** Trabalho
   proporcional ao tamanho do disco vai para o `GerenciadorDeTarefas`. Essa regra
   é o motivo de o programa **precisar** de concorrência.

### 2.1 Relação com as estruturas do slide 06

O slide 06 apresenta três abordagens de estrutura de um sistema operacional:
monolítica, em camadas e cliente-servidor. O DiskEditor é um programa em modo
usuário, e não um núcleo, mas reproduz as três em escala reduzida:

| Abordagem (slide 06) | Definição do slide | Onde aparece no DiskEditor |
|---|---|---|
| **Monolítica** | conjunto de rotinas que interagem livremente | O **executável** é monolítico: um `.exe` estático único, em um processo, com todas as camadas ligadas juntas. Não há módulos carregáveis nem plugins. |
| **Em camadas** | cada nível só fala com a sua hierarquia; protege as camadas internas e facilita a depuração | A **organização do código**: cinco camadas, cada uma chamando só as de baixo. Dentro da camada 1, a pilha de decoradores é a "máquina de níveis" do slide 01: cada decorador é um `Dispositivo` que envolve outro `Dispositivo` (`src/dispositivo/pilha.cpp`). A montagem entrega às camadas de cima só o `topo` da pilha, e por isso nenhuma escrita escapa do journal. |
| **Cliente-servidor** | o cliente solicita, o servidor responde; o núcleo faz a comunicação | O `EscalonadorDeIO`: `lerSetores` **não lê**; cria uma `Requisicao`, põe na fila e dorme numa variável de condição própria. Uma **thread servidora** tira a requisição da fila pela política escolhida, faz a E/S e acorda o cliente (`src/dispositivo/escalonador_io.cpp`). |

Ressalva sobre o cliente-servidor: no slide, cliente e servidor são processos
separados que trocam **mensagens** por intermédio do núcleo. Aqui são threads
do mesmo processo, que compartilham uma fila protegida por mutex. A forma é a
do slide (pedido, fila, servidor único dono do meio, resposta); o isolamento
de falhas entre processos, que é a vantagem principal do modelo, **não** existe.

---

## 3. As seis unidades do plano de ensino

Cada subseção segue o mesmo roteiro: **conceitos da ementa → onde estão no
código → o que se mede ou demonstra → comando para demonstrar.** Os números de
slide seguem o padrão `NN p.X` dos documentos do projeto. Os comandos supõem a
imagem de demonstração criada por:

```
disco-cli criar-imagem demo.img
```

Essa imagem tem 64 MiB, MBR, uma partição FAT32 no LBA 2048 e, de propósito,
um arquivo fragmentado em 12 faixas, um nome longo de 38 caracteres, um
arquivo apagado (`SEGREDO.TXT`) e dois níveis de subdiretório.

### 3.1 Unidade 1 — Introdução, arquitetura, gerência de processos e interrupções

**Conceitos da ementa.** Princípios e funções do SO, tipos de sistema,
arquitetura (monolítica, em camadas, cliente-servidor), estados dos processos
e PCB, operações sobre processos, interrupções. Slides 01 a 08.

**Onde estão no código.**

| Conceito | Código |
|---|---|
| Máquina de níveis (01 p.11-16) | pilha de decoradores, `src/dispositivo/pilha.cpp` |
| Hierarquia de memória, cache (02 p.16-18) | `CacheDeSetores` |
| Boot e MBR (02 p.25) | os 440 bytes de código de boot, isolados em `TabelaDeParticoes::codigoDeInicializacao` e **exibidos, não desmontados** |
| Monoprogramação × multiprogramação, 30% × 90% (05 p.4) | `GerenciadorDeTarefas` em modo monotarefa e multitarefa, com a ocupação medida |
| Instrução privilegiada, modo usuário × kernel, system call (06 p.7-10) | `CreateFileW` sobre `\\.\PhysicalDriveN` devolve `ERROR_ACCESS_DENIED` sem elevação; `processoElevado()` consulta o token |
| Estruturas do SO (06) | seção 2.1 acima |
| PCB (07 p.4) | `DescritorDeTarefa`: identificação, pai e filhos, estado, prioridades estática e dinâmica, quantums, preempções, tempos |
| Estados e transições (07 p.21) | Nova, Pronta, Execução, Espera, Bloqueada, Suspensa, Terminada; transições com os nomes do slide: `dispatch`, `timerunout`, `wakeup` etc. |
| Operações: FORK/JOIN (08 p.6, 17) | `criarSubtarefa` / `aguardar`; se o filho ainda não foi despachado, o pai o executa na própria thread, para o pool não travar |
| Região crítica, semáforos, test-and-set (08 p.21; 09 p.3-7) | `Semaforo` (dorme numa variável de condição, sem espera ocupada); `TravaDeGiro` (test-and-set com `std::atomic_flag`, só para comparação); `FilaLimitada` (produtor/consumidor) |

**O que se mede.**

- A **ocupação do pool** em monotarefa × multitarefa, sobre o mesmo trabalho.
  Medido em 10/11 sobre a imagem de 64 MiB: **16,6% × 41,4%**. O trabalho
  nessa imagem dura microssegundos e o número oscila muito entre execuções
  (em 03/11 deu 4,7% × 90,5%). O teste `teste_tarefas` mede sobre uma carga
  controlada e registrou ~31% × 85-100% nas execuções anteriores. A ordem de
  grandeza é a do slide; o valor exato não deve ser citado como constante.
- O **perfil CPU-bound × I/O-bound é medido, não declarado**: a tarefa é
  I/O-bound se a espera de E/S for pelo menos 50% do seu tempo.
- O custo da **espera ocupada**: o contador de giros da `TravaDeGiro`. Em
  03/11 foram 84 067 giros; o número varia com a máquina.

**Comandos.**

```
disco-cli tarefas demo.img --particao=1 --comparar     PCB, estados, mono x multi
disco-cli hex \\.\PhysicalDrive0 0 -n 1                 instrução privilegiada (recusa)
disco-cli discos                                        enumeração sem privilégio
```

Saída real de 10/11, sem elevação:

```
erro: nao foi possivel abrir '\\.\PhysicalDrive0': Access is denied. (erro 5)
  O acesso bruto ao disco e uma operacao privilegiada: execute o programa como administrador.
```

Perguntar **quais** discos existem não é privilegiado (o disco é aberto com
acesso zero); **ler** é. `discos` mostrou o SSD de 238,47 GiB, setor lógico 512
e físico 4096, marcado "disco do sistema (somente leitura)".

**Limitações declaradas no próprio código.** Suspensão, cancelamento e
preempção das tarefas são **cooperativos**: em modo usuário não há como salvar
o contexto de uma função C++ em execução. A preempção por quantum faz um
`yield` real, mas a tarefa volta na mesma thread. `FilaLimitada` e
`TravaDeGiro` são exercitadas só nos testes; nenhum comando as usa.

#### Interrupções e exceções: o vetor de tratadores de eventos

**Onde está.** `include/disco/nucleo/vetor_de_eventos.hpp` (camada 0, o
`DespachanteDeEventos`), o comando `eventos` (`src/cli/comandos_eventos.cpp`)
e o teste `tests/teste_eventos.cpp` (40 casos). Entrou no `master` pelo merge
`70c348b`; o commit `7dc4fee` ajustou o teste depois da revisão de segurança.

**O que reproduz do slide 05.** No hardware, cada evento que desvia a CPU tem
um número, que indexa o **vetor de interrupção**, onde está o endereço da
rotina de tratamento. O DiskEditor tem um vetor de 10 entradas para os eventos
que ele de fato encontra, separados pela **causa**:

- **síncronos (exceção, trap)**, nascidos da própria operação e tratados no
  ponto em que ocorrem: falha de leitura, falha de escrita, violação de
  proteção, CRC32 da GPT inválido, fixup incorreto, assinatura de boot ausente;
- **assíncronos (interrupção)**, vindos de fora, que ficam **pendentes** até a
  próxima "fronteira de instrução": remoção do dispositivo e Ctrl-Break (não
  mascaráveis), Ctrl-C e temporizador (mascaráveis).

As regras são as do hardware: exceção não se mascara; um evento mascarável
pode ser **adiado** (fica pendente e é contado) ou **descartado**; o não
mascarável sempre passa e **aborta** a escrita em curso; com vários pendentes,
atende-se primeiro o de **maior prioridade**; durante a rotina os mascaráveis
ficam mascarados, e a máscara anterior volta no fim. A seção crítica com
interrupções mascaradas é a classe `SecaoSemInterrupcoes`, o `CLI ... STI` do
x86. Cada despacho registra os **cinco passos** do slide: salva o contexto,
identifica a origem, obtém o endereço no vetor, trata, restaura o contexto.

**O que se demonstra.** Saídas reais de 10/11, no build de `7dc4fee`:

```
disco-cli eventos
  n   evento                      classe                   mascaravel  prio rotina
  0   falha de leitura            sincrono (excecao)       NAO (exc.)  12   tratarFalhaDeLeitura
  ...
  6   remocao do dispositivo      assincrono (interrupcao) NAO (NMI)   15   tratarRemocao
  7   Ctrl-Break                  assincrono (interrupcao) NAO (NMI)   14   tratarCtrlBreak
  8   Ctrl-C                      assincrono (interrupcao) sim         8    tratarCtrlC
  9   temporizador                assincrono (interrupcao) sim         4    tratarTemporizador
```

`eventos --demonstrar` abre uma seção sem interrupções e faz chegar, nesta
ordem, temporizador, Ctrl-C, Ctrl-C, Ctrl-Break e remoção do dispositivo. O
Ctrl-Break é atendido **dentro** da seção, porque é não mascarável; ao fechar
a seção, os pendentes saem por prioridade: remoção (15), Ctrl-C (8), Ctrl-C (8,
empate resolvido pela chegada) e por último o temporizador (4), embora ele
tenha chegado primeiro.

A **escrita interrompível** liga o conceito a uma operação real do programa.
Sobre uma imagem `t.img` criada por `criar-imagem` (SHA-256 original
`8316af1d…`):

```
disco-cli eventos t.img --escrita --escrever=6000 -n 8 --byte=0x55 --injetar=ctrl-break@3
desfecho: desfeita  (3 de 8 unidades gravadas, 3 desfeitas)
motivo: evento nao mascaravel antes da unidade 3
  #1  Ctrl-Break  [tratado]  atendido em 1.o
      1 salva contexto: operacao 'escrita de 8 setores a partir do LBA 6000' na unidade 3 (LBA 6003 + 1); registrador de mascara guardado
      2 identifica a origem: evento 7 (Ctrl-Break), assincrono (interrupcao), NAO mascaravel, vindo de '--injetar'
      3 obtem o endereco no vetor: vetor[7] -> tratarCtrlBreak
      4 trata: Ctrl-Break: a escrita em curso e abortada e desfeita; a operacao termina [escrita em curso ABORTADA]
      5 restaura contexto: volta a operacao '...' na unidade 3 (LBA 6003 + 1); mascara restaurada
SHA-256 depois: 8316af1d...   (o original)
```

Com `--injetar=ctrl-c@3`, o Ctrl-C mascarável fica **adiado** e é atendido só
**depois** da escrita: `desfecho: concluida (8 de 8 unidades gravadas)`. O
SHA-256 muda (`a7438966…`), e as oito unidades ficam no registro de desfazer
do alvo. `disco-cli desfazer t.img --escrita --tudo` devolveu o SHA-256 original
`8316af1d…`. É a diferença entre não mascarável (aborta e desfaz) e mascarável
(espera a operação chegar a um ponto seguro).

**Comandos.**

```
disco-cli eventos                       o vetor
disco-cli eventos --demonstrar          máscara, adiamento e prioridade
disco-cli eventos t.img --escrita --escrever=6000 -n 8 --byte=0x55 --injetar=ctrl-break@3
disco-cli eventos t.img --escrita --escrever=6000 -n 8 --byte=0x55 --injetar=ctrl-c@3
disco-cli desfazer t.img --escrita --tudo
disco-cli eventos --fabricar=crc-gpt ruim.img      alvo corrompido de propósito (também
                                                   assinatura-mbr, assinatura-volume,
                                                   fixup-mft, fixup-indx)
disco-cli eventos ruim.img                         varredura com o registro das exceções
```

Numa imagem íntegra, `eventos demo.img` termina com o registro vazio (conferido
em 10/11: "registro de eventos (0 linhas)"); as exceções de estrutura aparecem
sobre os alvos fabricados com defeito.

**Modo didático.** O slide 05 ganhou cinco tópicos ligados ao comando
`eventos`: `interrupcao-x-excecao`, `vetor-de-interrupcao`,
`mascara-de-interrupcao`, `prioridade-de-interrupcao` e
`passos-da-interrupcao` (`disco-cli didatico --unidade=5`).

**Ressalvas.**

- **Ctrl-C e Ctrl-Break reais foram verificados em 10/11.** Um programa
  auxiliar se ligou ao console de um `disco-cli eventos --escrever` e gerou o
  evento com `GenerateConsoleCtrlEvent`, o mesmo que o console produz quando a
  tecla é apertada. O registro mostrou `CTRL_C_EVENT entregue pelo Windows`
  (adiado, escrita concluída, 8 de 8) e `CTRL_BREAK_EVENT entregue pelo
  Windows` (escrita abortada na unidade 2, 2 unidades desfeitas, SHA-256
  original). Os testes automáticos seguem usando
  `LigacaoDoConsole::simularSinal`, porque um Ctrl-C real atingiria também o
  `ctest`.
- **A remoção física do dispositivo só foi simulada**, por injeção; nenhum
  pendrive foi arrancado durante uma operação.
- **Não há painel na GUI** para o vetor de eventos; a demonstração é só pela
  CLI.

**Limites da analogia**, resumidos do fim de `vetor_de_eventos.hpp`. Vale: o
vetor indexado pelo número do evento, com a rotina em cada posição; os cinco
passos na ordem do slide; síncrono × assíncrono pela causa; máscara por tipo,
adiamento, não mascaráveis, prioridade e máscara restaurada no fim. Não vale:

- nada roda em modo núcleo nem toca o vetor real (a IDT); o Ctrl-C chega por
  uma thread que o Windows cria para chamar a rotina de
  `SetConsoleCtrlHandler`, e não por desvio da CPU;
- a "fronteira de instrução" é um ponto que a operação chama explicitamente
  entre unidades de trabalho; uma operação que nunca o chama nunca é
  interrompida, enquanto no hardware a verificação é automática;
- "salvar o contexto" é copiar o nome da operação, a unidade corrente e a
  máscara; não há registradores de CPU envolvidos;
- as exceções de estrutura (CRC, fixup, assinatura) são achados que o
  chamador já recupera (regra 4 da arquitetura): sinalizá-las é observar, e não
  desviar o fluxo;
- a remoção do dispositivo só é percebida quando uma E/S falha com o código
  correspondente; o modo usuário não recebe a interrupção do controlador.

Continua valendo que a leitura do disco físico é síncrona (`ReadFile` sem
`OVERLAPPED`), e que não há DMA nem E/S assíncrona no programa.

### 3.2 Unidade 2 — Escalonamento de processos e controle de deadlock

**Conceitos da ementa.** Objetivos e critérios de escalonamento; escalonamento
preemptivo e não preemptivo; técnicas (FIFO, SJF, circular, prioridades,
múltiplas filas com e sem realimentação); turnaround e espera; starvation;
deadlock. Slides 09 e 10.

#### 3.2.1 Escalonamento de CPU de processos

**Onde está.** `include/disco/nucleo/escalonador_cpu.hpp` e
`src/nucleo/escalonador_cpu.cpp` (camada 0), comando `cpu`
(`src/cli/comandos_cpu.cpp`) e o painel "Escalonador de CPU"
(`src/ui/painel_escalonador_cpu.cpp`).

O escalonador recebe uma carga de **processos** (nome, chegada, rajadas de CPU
intercaladas com rajadas de E/S, prioridade, fila) e decide quem ocupa **um**
processador. Oito políticas:

| Não preemptivas | Preemptivas |
|---|---|
| FIFO, SJF, prioridade não preemptiva | SRTF (SJF preemptivo), circular com quantum, prioridade preemptiva, múltiplas filas, múltiplas filas com realimentação |

**O que é simulado.** O escalonador é uma simulação em tempo discreto
("unidades de tempo", u.t.), e nenhum processo do Windows é escalonado por
ele. A escolha é deliberada: é o único modo de o resultado ser determinístico
e conferível contra a conta feita à mão nos exercícios. As convenções que
mudam o resultado de um exercício estão fixadas no cabeçalho (ordem de entrada
na fila num mesmo instante, critério de desempate, "menor número = maior
prioridade", custo da troca de contexto zero por padrão). Os estados e as
transições são os do slide 07, com os mesmos nomes do `GerenciadorDeTarefas`.

**O que se mede.** Para cada política: diagrama de Gantt, turnaround, espera e
resposta por processo e em média, maior espera **contínua** na fila de prontos
(o indício de starvation), mudanças de contexto, preempções, utilização da CPU
e throughput.

Saída real de `disco-cli cpu --comparar` (carga `exemplo`, cinco processos de
rajada única), em 10/11:

```
  politica               preem. turnaround   espera  resposta espera max trocas  preemp   util. throughput
  fifo                   nao         17.00    11.40     11.40        22      4       0  100.0%     0.1786
  sjf                    nao         13.80     8.20      8.20        17      4       0  100.0%     0.1786
  srtf                   sim         12.20     6.60      4.40        17      5       1  100.0%     0.1786
  circular               sim         18.60    13.00      6.00        14      8       4  100.0%     0.1786
  prioridade             nao         14.60     9.00      9.00        20      4       0  100.0%     0.1786
  prioridade-preemptiva  sim         14.00     8.40      5.00        20      6       2  100.0%     0.1786
  multiplas-filas        sim         13.20     7.60      4.00        17      7       3  100.0%     0.1786
  realimentacao          sim         18.60    13.00      6.00        14      7       3  100.0%     0.1786
```

O que a tabela mostra, e que o slide cobra: o SRTF dá o menor turnaround e a
menor espera médios; o circular dá a pior média mas a **menor espera máxima**
(14 contra 22 do FIFO), que é o compromisso do quantum: justiça e resposta em
troca de mais mudanças de contexto (8 contra 4).

**Starvation e envelhecimento.** A carga `starvation` tem um processo `LOTE`
de prioridade baixa e uma corrente de processos de prioridade alta chegando a
cada 3 u.t. Saída real, em 10/11:

```
cpu --carga=starvation --politica=prioridade
  |H1 |H2 |H3 |H4 |H5 |H6 |H7 |H8 |H9 |H10 |LOTE |        LOTE: espera 30 u.t. (só roda quando a corrente acaba)

cpu --carga=starvation --politica=prioridade --envelhecimento --intervalo=3
  |H1 |H2 |H3 |LOTE |H4 |H5 |H6 |H7 |H8 |H9 |H10 |        LOTE: espera  9 u.t.
```

(Diagramas abreviados; a saída completa tem a escala de tempo e a tabela por
processo.) Com envelhecimento, a prioridade dinâmica do `LOTE` melhora um ponto
a cada 3 u.t. na fila, e ele roda no instante 9 em vez de 30. É a prioridade
dinâmica do slide 10 como remédio para a starvation.

**CPU-bound × I/O-bound.** A carga `cpu-io` tem um processo `CPU` de rajada
única de 18 u.t. e dois I/O-bound com rajadas curtas de CPU entre esperas de
E/S. Saída real de `cpu --carga=cpu-io --comparar`, em 10/11 (recorte):

```
  politica               preem. turnaround   espera  resposta espera max trocas  preemp   util. throughput
  fifo                   nao         33.33    12.33     12.33        19      8       0   71.4%     0.0714
  srtf                   sim         25.33     4.33      1.33         3     11       3  100.0%     0.1000
  circular               sim         30.00     9.00      3.00         5     12       4   88.2%     0.0882
  realimentacao          sim         28.00     7.00      3.00         5     12       4  100.0%     0.1000
```

No FIFO o CPU-bound segura a CPU enquanto os I/O-bound poderiam estar fazendo
E/S, e a utilização cai para 71,4%. As preemptivas deixam o I/O-bound voltar
logo à E/S e sobrepõem E/S e CPU, levando a utilização a 88-100%. Esse é o
argumento do slide para favorecer processos I/O-bound.

**Ligação com o programa real: `cpu --medir`.** Com uma imagem, o comando
executa três tarefas reais do DiskEditor (percorrer a tabela de arquivos, ler
o primeiro cluster de cada arquivo, calcular o CRC32 de blocos do volume),
cronometra as rajadas de CPU e de E/S de cada uma com um decorador de
dispositivo que anota o início e o fim de cada leitura, converte as rajadas em
u.t. e as reproduz no simulador. O que é medido e o que é simulado é dito na
saída.

> **Ressalva: a medição é ruidosa.** A tarefa CRC32 foi escrita para ser a
> CPU-bound, mas nesta máquina não saiu claramente CPU-bound. Em quatro
> execuções seguidas de `cpu demo.img --medir --particao=1`, em 10/11, a
> fração de E/S do CRC32 foi 46,9%, 54,5%, 73,3% e 60,1%: classificada como
> CPU-bound uma vez e como I/O-bound três vezes. A imagem é um arquivo que o
> Windows mantém no seu próprio cache, e as leituras de 4 MiB custam o mesmo
> que o cálculo. Há ainda uma distorção de conversão, que a própria saída
> mostra: uma rajada abaixo de 1 u.t. vira 1 u.t. (a tarefa TABELA mediu 0,09
> u.t. de CPU e foi simulada com 4). Por isso a demonstração do conceito usa
> as cargas determinísticas; o `--medir` mostra a ponte com o programa real,
> não um número estável.

**Testes.** `tests/teste_escalonador_cpu.cpp`, **28 casos**: um ou mais por
política, as convenções de empate e de chegada simultânea, quantum maior que
qualquer rajada degenerando em FIFO, starvation sem envelhecimento e o fim
dela com envelhecimento, custo de troca de contexto, CPU ociosa no Gantt,
invariantes em todas as políticas e cargas, leitura de carga em texto com erro
por linha.

**GUI.** O painel "Escalonador de CPU" foi conferido na tela em 10/11: o Gantt
(P1 a P5 nos instantes 0, 8, 12, 21, 26 e 28) e as médias (turnaround 17,00,
espera 11,40) batem com o comando `cpu`. A primeira abertura revelou um
defeito, corrigido: o painel abria com uns 30 pixels de largura por não estar
no arranjo padrão de painéis.

**Modo didático.** Os tópicos do slide 10 (FIFO, SJF e SRTF, circular,
prioridades, múltiplas filas, turnaround e espera, quantum) apontam para o
comando `cpu` e para `escalonador_cpu.hpp`, e não mais para o escalonador de
E/S, que aparece neles como segunda aplicação. Entraram o tópico
`preemptivo-x-nao-preemptivo` (`cpu --carga=cpu-io --comparar`) e a religação
de `starvation` (`cpu --carga=starvation --politica=prioridade --envelhecimento
--intervalo=3`). O tópico `quantum` traz o compromisso em número, conferido
em 10/11 na carga `exemplo` com troca de contexto de 1 u.t.: quantum 1 dá 25
trocas e 52,8% de utilização, com resposta média 3,6 u.t.; quantum 8 dá 5
trocas e 84,8%, com resposta média 13,0. Os tópicos de disco (SSTF, SCAN,
seek, RAID) continuam no `bench`.

#### 3.2.2 Escalonamento de E/S (as mesmas técnicas, sobre requisições de disco)

**Onde está.** `EscalonadorDeIO`, `src/dispositivo/escalonador_io.cpp`
(camada 1). Aplica FIFO, SJF, circular, prioridade e múltiplas filas com e sem
realimentação a **requisições de disco**, e acrescenta SSTF, SCAN e C-SCAN,
que **não estão nos slides** (extensão declarada). Em E/S o SJF é exato, porque
o tamanho do pedido em setores é conhecido de antemão.

**O que se mede.** `bench --escalonador=todas` compara as políticas sobre a
mesma sequência de requisições: deslocamento do cabeçote, turnaround e
espera. Ressalva que a própria saída faz: os tempos dessa tabela vêm de um
**modelo de custo declarado** (busca proporcional ao deslocamento,
transferência proporcional aos setores), e não de cronômetro.

```
disco-cli bench demo.img --particao=1 --escalonador=todas
```

#### 3.2.3 Deadlock

**Onde está.** `GerenciadorDeTravas` (`src/nucleo/gerenciador_travas.cpp`) e
`Banqueiro` (`src/nucleo/banqueiro.cpp`), slide 09 p.11-29.

- **Recursos reais** da edição de um arquivo (volume, tabela de arquivos,
  índice de diretório, mapa de ocupação, área de dados, registro de desfazer,
  cache), com o valor do enum servindo de ordem total.
- **Grafo de alocação** bipartido, com a convenção do slide (seta que sai do
  recurso = alocado; que chega = pedido). O pedido é registrado **antes** de a
  tarefa dormir, e por isso o impasse é visível enquanto acontece.
- **Detecção** em três passos: busca de ciclo em profundidade, **redução de
  grafo** como no slide e as **quatro condições de Coffman conferidas no
  estado atual**, não afirmadas.
- **Prevenção** por ordem total de aquisição: pedir um recurso de ordem menor
  ou igual à de um já detido lança `OrdemDeTravasViolada` antes de haver
  espera. Ressalva: o slide 09 p.13 descreve a quarta via como "forçar o uso de
  um recurso por vez"; a ordem total é **outra técnica** contra a mesma
  condição (a espera circular), e a saída do comando diz isso.
- **Correção**: vítima de menor custo, cujas posses são retiradas à força.
- **Banqueiro**: tabela P/T/M dos exercícios, algoritmo de segurança e
  sequência segura como prova do veredito.

Saídas reais de 10/11:

```
disco-cli travas
  ha impasse ............... SIM
    1. exclusao mutua ...... SIM
    2. posse e espera ...... SIM
    3. nao-preempcao ....... SIM
    4. espera circular ..... SIM
  vitima escolhida ......... tarefa 102
  estado final ............. sem impasse, recursos liberados

disco-cli banqueiro
  P    recurso              pede   veredito   estado   sequencia segura
  1    moldura-de-cache     5      CONCEDIDO  seguro   1 -> 2 -> 3
  2    moldura-de-cache     2      CONCEDIDO  seguro   1 -> 2 -> 3
  3    moldura-de-cache     2      recusado   NAO SEG. (nenhuma)
```

O terceiro pedido é recusado com o recurso disponível: é o "caráter
conservativo" do banqueiro, criticado no slide 09 p.16.

**Comandos.** `disco-cli travas`, `disco-cli travas --prevencao`,
`disco-cli banqueiro`.

**Testes.** `teste_travas.cpp` (37 casos) e `teste_banqueiro.cpp` (17 casos).

### 3.3 Unidade 3 — Gerenciamento de memória

**Conceitos da ementa.** Memória principal e secundária; alocação contígua;
paginação, segmentação, memória virtual e swapping; endereço lógico e físico.
Slides 11 a 13.

**Onde estão no código.**

| Conceito | Código |
|---|---|
| Registradores base e limite (11 p.18; 13 p.8-10) | `DispositivoDeVolume` (`src/dispositivo/imagem.cpp`): `exigeSetoresValidos` confere o **limite**, a leitura soma a **base**. É por isso que FAT32 e NTFS podem supor que o volume começa no LBA 0. |
| Endereço lógico → físico (relocação) | `lbaDoCluster`: `LBA = primeiroSetorDeDados + (cluster − 2) × setoresPorCluster` na FAT32 |
| Fragmentação externa, áreas livres, first/best/worst-fit (11) | lacunas da tabela de partições (setores fora de qualquer partição); `EspacoLivre::segmentosLivres` |
| Memória virtual (12 p.16-30) | `CacheDeSetores` (`src/dispositivo/cache_setores.cpp`) |
| Proteção leitura/gravação (13 p.10) | `FaixaProtegida` no `RegistroDeDesfazer` |

**A correspondência do cache com a memória virtual:**

| Slide 12 | Código |
|---|---|
| página | bloco de 8 setores (4 KiB) |
| moldura | `Quadro` |
| entrada da tabela de páginas | `MolduraDeCache`, com os bits de validade, modificação e referência |
| falta de página | `faltas` |
| page in / page out | leitura do bloco / `escritasDeVolta` |
| working set | `blocosDistintosReferenciados` |

Políticas de substituição: aleatória (semente fixa, para o experimento ser
repetível), FIFO, LRU, NRU, LFU e segunda chance. A segunda chance **não está
no slide 12**, que traz aleatória, FIFO, LRU, NRU e LFU.

**O que se mede.** Faltas, acertos e substituições por política sobre a
mesma sequência de blocos, a curva de faltas por número de molduras e a
procura da anomalia de Belady no FIFO. Saída real de 10/11 (recorte):

```
disco-cli bench demo.img --particao=1 --substituicao=todas
SUBSTITUICAO DE PAGINA - 15 molduras, 31 blocos reutilizados
  politica         consultas   acertos    faltas  substit.  taxa acerto
  fifo                   130        11       119       104        8.46%
  lru                    130        11       119       104        8.46%
  lfu                    130        12       118       103        9.23%
  aleatoria              130        15       115       100       11.54%
  faltas compulsorias (piso de qualquer politica) .. 96
```

FIFO e LRU empatam porque a sequência percorre os mesmos blocos em ciclo,
maior que a memória: é o pior caso dos dois, e a aleatória escapa dele. A
saída do comando explica isso. O teste `teste_cache` (14 casos) tem um caso em
que FIFO e LRU escolhem vítimas diferentes na mesma sequência.

**Comandos.**

```
disco-cli bench demo.img --particao=1 --substituicao=todas
disco-cli bench demo.img --particao=1 --cache=2,4,8,16      curva de faltas, Belady
disco-cli particoes demo.img                                lacuna = fragmentação externa
disco-cli mapa demo.img --particao=1
```

`particoes demo.img`, em 10/11, mostrou a lacuna de 1,00 MiB antes da primeira
partição, como "espaco fora de qualquer particao (fragmentacao externa do
meio)".

**O que não está.** Segmentação real, swapping de processos, overlay e
partições estáticas/dinâmicas de memória não têm contrapartida num programa em
modo usuário que lê setores; a correspondência é com o cache e o recorte de
volume, como acima.

### 3.4 Unidade 4 — Gerência de arquivos

**Conceitos da ementa.** Organização de diretórios e arquivos; métodos de
alocação; espaço livre; armazenamento; proteção e segurança. Slides 14 a 16.

**Onde estão no código.**

| Conceito | Código |
|---|---|
| Partição, volume (14 p.23) | camada 2: MBR com cadeia estendida, GPT com dois CRC32 e cópia de segurança |
| Diretório como tabela de símbolos (14 p.26) | `SistemaDeArquivos::listar` / `localizar`, resolvendo o caminho passo a passo |
| Alocação contígua, encadeada, indexada (15 p.3-14) | `faixasDe`: a cadeia da FAT (encadeada) × os *data runs* do NTFS (indexada por extents) |
| Espaço livre: bitmap, lista encadeada, tabela de segmentos (15) | `EspacoLivre`, as três representações sobre os mesmos dados |
| Cache de disco, write-through (15 p.23-24) | `PoliticaDeEscrita` do `CacheDeSetores` |
| Cluster, slack, FAT12/16/32, FAT1/FAT2, VFAT (16 p.6-20) | `src/arquivos/fat32/`; o tipo de FAT vem da **contagem de clusters**, não da string `BS_FilSysType` |
| NTFS, journaling, compressão (16 p.21-22) | `src/arquivos/ntfs/`; `RegistroDeDesfazer` como journal do próprio programa |

Detalhes que valem ser explicados na banca:

- **Arquivo apagado na FAT32**: o primeiro byte do nome vira `0xE5`, e o
  primeiro caractere está perdido; o programa mostra `?EGREDO.TXT`.
- **Nome longo (VFAT)**: entradas extras com atributo `0x0F`, em UTF-16 e
  ordem inversa, amarradas à entrada curta por uma soma de verificação.
- **Cadeia circular**: `cadeiaDe` percorre a FAT com um conjunto de
  visitados, para um volume corrompido não travar o programa.
- **NTFS**: o *fixup* dos registros de 1024 bytes (o disco só garante
  atomicidade de um setor), atributos residentes, *data runs* com
  deslocamento relativo e com sinal, buracos esparsos, índice `$I30` em árvore
  B+. MFT, fixup e data runs **não aparecem nos slides**: são o aprofundamento
  necessário para ler um volume NTFS.
- **Compressão LZNT1**: um arquivo comprimido é **reconhecido e a leitura
  recusada**, para nunca devolver bytes errados sem aviso. A descompressão não
  foi implementada.

**O que se mede.** Faixas de clusters e fragmentação de um arquivo real, o
desperdício por slack, as três representações do espaço livre, o dono de um
cluster (a pergunta inversa, que exige varrer a árvore inteira).

**Comandos.**

```
disco-cli ls demo.img \ --particao=1 --apagados
disco-cli clusters demo.img "\RELATORI.TXT" --particao=1     12 faixas
disco-cli alocacao demo.img "\RELATORI.TXT" --particao=1
disco-cli slack demo.img "\LEIAME.TXT" --particao=1
disco-cli livres demo.img --particao=1
disco-cli dono demo.img 49 --particao=1
disco-cli volume demo.img --particao=1
```

**Testes.** `teste_mbr` (18), `teste_gpt` (24), `teste_fat32` (27),
`teste_ntfs` (44), `teste_desfazer` (38), `teste_busca` (12).

**Busca e gravação pelo caminho (01/12).** `buscar` procura bytes ou texto
(ASCII ou UTF-16LE) **nos setores**, sem montar nada. Assim acha também o que
o sistema de arquivos não mostra: texto de arquivo apagado em cluster livre, ou
o resto de um arquivo antigo no slack. Com `--particao`, cada achado responde à
pergunta inversa: de qual arquivo é o setor, se ele está livre ou se pertence a
uma estrutura (FAT, MFT, diretório). `gravar` escreve num arquivo pelo caminho
(`\PASTA\NOTAS.TXT`), no lugar. O sistema de arquivos traduz o offset do
arquivo em clusters e LBAs, e a escrita desce pela mesma pilha e pelo mesmo
journal do `editar`.

```
disco-cli buscar \\.\PhysicalDrive1 --texto=CONFIDENCIAL --particao=1 --max=1
#1  LBA 16560, byte 8 do setor
    cluster 8: LIVRE - o dado esta num cluster que o sistema de arquivos nao usa (resto de arquivo apagado?)
```

(pendrive formatado pelo Windows em FAT32, com o `SEGREDO.TXT` gravado e
apagado; 01/12/2026)

**Ressalva.** Até 10/11, NTFS e GPT só tinham sido lidos sobre estruturas
**fabricadas pelo próprio projeto** (seção 5.2). Desde 01/12/2026 foram lidos
também volumes criados pelo Windows: o pendrive em NTFS e FAT32, sobre MBR e
GPT, e o disco do sistema (GPT, EFI e `C:`).

### 3.5 Unidade 5 — Gerência de dispositivos

**Conceitos da ementa.** Device drivers; dispositivos de E/S; independência de
dispositivo; buffering; escalonamento de disco.

**Onde estão no código.**

| Conceito | Código |
|---|---|
| Independência de dispositivo | a interface `Dispositivo` (`include/disco/dispositivo/dispositivo.hpp`): acima da camada 1 só há `lerSetores` e `escreverSetores` |
| Driver e acesso ao dispositivo | `src/dispositivo/disco_fisico_windows.cpp`: `CreateFileW` sobre `\\.\PhysicalDriveN`, geometria por `DeviceIoControl` (`IOCTL_DISK_GET_DRIVE_GEOMETRY_EX`, `IOCTL_STORAGE_QUERY_PROPERTY`, que dá o setor físico de 4096 bytes) |
| Transferência alinhada ao setor | `Dispositivo::lerFaixa` / `escreverFaixa`, o único lugar que trata alinhamento |
| Buffering (05 p.20) | leitura em blocos de vários setores e o cache de setores como buffer |
| Escalonamento de disco (extensão) | `EscalonadorDeIO` com SSTF, SCAN e C-SCAN sobre a posição do cabeçote |

O programa não é um driver: roda inteiramente em modo usuário e faz em espaço
de usuário o trabalho que o driver de sistema de arquivos faz no núcleo. O
acesso ao disco continua passando pelo driver do Windows; o programa só pula a
camada de sistema de arquivos.

**O que se mede.** Em `tarefas --comparar`, o cache e o escalonador de E/S
relatam o que aconteceu durante uma varredura real. Saída de 10/11 (recorte):

```
  taxa de acerto ........... 55.17%
  conjunto de trabalho ..... 13 blocos distintos (1024 molduras)
ESCALONADOR DE E/S durante o trabalho
  requisicoes .............. 13
  deslocamento do cabecote . 4064 LBA (312.6 por requisicao)
```

**Comandos.**

```
disco-cli info demo.img
disco-cli hex demo.img 2048 -n 1            setor de boot da FAT32, pela pilha
disco-cli discos
disco-cli bench demo.img --particao=1 --escalonador=todas
```

**O que não está.** A leitura do disco físico é **síncrona**: `ReadFile` sem
`OVERLAPPED`, num laço que insiste até completar. Não há E/S assíncrona nem
DMA no programa. Desde 01/12/2026 a leitura e a escrita no disco físico foram
feitas com elevação, num pendrive e num VHD, e o disco do sistema foi lido
(seção 5.4).

### 3.6 Unidade 6 — Sistemas embarcados

**Conceitos da ementa.** Características de sistemas embarcados; firmware;
restrição de recursos; armazenamento em cartão SD e flash. Slide 17.

**Onde estão no código.**

| Conceito | Código |
|---|---|
| Cartão SD de um sistema embarcado (slide 17) | fábrica da imagem do Raspberry Pi OS: `include/disco/arquivos/raspberry.hpp`, `src/arquivos/raspberry/fabrica_rpi.cpp`; comando `imagem-rpi` (`src/cli/comandos_rpi.cpp`) |
| Sistema de arquivos do rootfs | superbloco ext2/3/4: `include/disco/arquivos/ext4.hpp`, `src/arquivos/ext4/superbloco.cpp`; comando `superbloco` |
| Alinhamento de partição em flash | `Particao::alinhadaEm`; o relatório de alinhamento de `particoes`; o `--alinhamento` da fábrica |
| Firmware, UEFI (extensão) | a GPT e a partição EFI System; a do próprio PC exige administrador e **não foi lida** |
| Restrição de recursos | `mapa` com cache reduzido (`--cache=4`), na base didática |
| Bare metal, acesso direto ao dispositivo | `hex` sobre setores crus |
| Wear leveling | **sem comando**: é feito pelo controlador do cartão (FTL), invisível para quem lê setores; explicado na saída de `imagem-rpi` |

**O cartão SD sem hardware.** O projeto não tem um Raspberry Pi. Em vez de
ler um cartão, `imagem-rpi` **gera**, byte a byte e pela camada 1, uma imagem
com o *layout* que o gerador oficial das imagens, o **pi-gen**, grava no
cartão, e o programa a lê com os mesmos leitores que usaria no cartão de
verdade. O layout foi conferido no código do pi-gen (comentário de
`raspberry.hpp`):

- **Tabela MBR**, com os 4 primeiros bytes do setor 0 sendo o stub
  `fa f4 eb fd` (`cli; hlt; jmp $-1`) que o pi-gen grava;
- **partição 1, `bootfs`**: FAT32 com cluster de 1 setor, tipo `0x0C`;
- **partição 2, `rootfs`**: ext4 sem as características `64bit` e
  `huge_file`, tipo `0x83`, como no `mke2fs` do pi-gen.

**Alinhamento: 8 MiB, e não mais 4 MiB.** O início e o tamanho das partições
são múltiplos do `ALIGN` do pi-gen, que vale **8 MiB desde o commit `f621f9e`
do pi-gen, de 12/03/2025** ("Align partition start boundaries to 8M": cartões
maiores têm bloco de apagamento de 8 MiB). Antes disso valia 4 MiB, e a
`bootfs` começava no LBA 8192, o valor que a documentação do curso cita. A
fábrica usa 8 MiB por padrão e aceita `--alinhamento=4` para reproduzir as
imagens anteriores a 2025. Conferido em 10/11:

```
disco-cli imagem-rpi rpi.img
particao 1: LBA 16384, 48.00 MiB, tipo 0x0C, FAT32 'bootfs', PARTUUID 5c3a91e4-01
particao 2: LBA 114688, 16.00 MiB, tipo 0x83, ext4 'rootfs', PARTUUID 5c3a91e4-02

disco-cli imagem-rpi rpi4.img --alinhamento=4
particao 1: LBA 8192, 48.00 MiB, tipo 0x0C, FAT32 'bootfs', PARTUUID 5c3a91e4-01
particao 2: LBA 106496, 16.00 MiB, tipo 0x83, ext4 'rootfs', PARTUUID 5c3a91e4-02
```

`particoes rpi.img` mostra a lacuna de 8,00 MiB (LBA 0 a 16383) antes da
primeira partição: espaço que existe só para o alinhamento.

**PARTUUID.** O Linux encontra a raiz por `root=PARTUUID=...` no
`cmdline.txt`. Num disco MBR, o PARTUUID é a **assinatura de disco** do MBR (4
bytes no offset 440, lidos como inteiro little-endian) em hexadecimal, seguida
de `-01` ou `-02`; é o mesmo texto que o núcleo do Linux monta ao ler o MBR.
Na imagem gerada, os bytes no offset 440 são `e4 91 3a 5c` (conferido com
`od`), a assinatura é `0x5C3A91E4`, e o `cmdline.txt` gravado na `bootfs` é
coerente com ela:

```
disco-cli cat rpi.img \cmdline.txt --particao=1
console=serial0,115200 console=tty1 root=PARTUUID=5c3a91e4-02 rootfstype=ext4 fsck.repair=yes rootwait
```

**O superbloco ext4.** O ext4 é lido **só no superbloco**: o programa
identifica o sistema de arquivos, decodifica os campos e confere a soma
crc32c, mas não percorre diretórios, não lê i-nodes e não segue extents. Por
isso o ext4 **não** implementa `SistemaDeArquivos`, e `ls` numa partição ext
recusa com uma mensagem que aponta o comando `superbloco`. Três
particularidades da estrutura, que a saída explica campo a campo:

- o superbloco fica no **byte 1024** do volume, qualquer que seja o bloco;
- o tamanho do bloco não é gravado, grava-se o **expoente**:
  `bloco = 2^(10 + s_log_block_size)`;
- as características vêm em **três máscaras** com semânticas diferentes:
  `compat` (pode ignorar), `incompat` (quem não conhece não pode montar) e
  `ro_compat` (quem não conhece só monta para leitura). É assim que o formato
  evolui sem quebrar leitores antigos, e é o que separa ext2, ext3 e ext4, que
  têm o mesmo número mágico `0xEF53`.

Saída real de 10/11 (recorte):

```
disco-cli superbloco rpi.img --particao=2
sistema de arquivos ........ ext4 (pelas caracteristicas; 0xEF53 e comum a ext2/3/4)
rotulo ..................... rootfs
tamanho .................... 16.00 MiB em 4096 blocos de 4096 bytes
soma de verificacao ........ confere (crc32c)
s_log_block_size       0x0018    4  2            bloco = 2^(10 + 2) = 4096 bytes; grava-se o expoente, nao o tamanho
s_feature_compat       0x005C    4  0x0000003C   compat: pode ser ignorada por quem nao conhece
s_feature_incompat     0x0060    4  0x00000242   incompat: quem nao conhece NAO pode montar
s_feature_ro_compat    0x0064    4  0x00000463   ro_compat: quem nao conhece so monta para leitura
```

**Ligação com o slide 17**, que a saída de `imagem-rpi` também faz:

- **Firmware e boot:** no Pi 4 quem lê o cartão primeiro é a **GPU**, e não a
  CPU: o carregador da EEPROM acha a partição FAT32, a GPU executa o
  `start4.elf`, lê o `config.txt`, carrega o `.dtb` e o `kernel8.img` e só
  então libera a CPU ARM. Por isso a partição de boot é FAT32: é simples o
  bastante para caber num firmware.
- **Alinhamento em flash e write amplification:** a flash apaga em blocos
  grandes. Numa partição desalinhada, blocos do sistema de arquivos
  atravessam a fronteira entre dois blocos de apagamento, e uma escrita neles
  obriga o controlador a regravar os dois.
- **Wear leveling:** o LBA que o programa lê não é a célula física. O
  controlador do cartão (FTL) remapeia blocos lógicos em físicos para
  espalhar o desgaste, sem que o sistema operacional veja essa tradução: é a
  indireção endereço lógico → físico da memória virtual, dentro do
  dispositivo.

**O que é real e o que é fictício**, como a própria saída declara:

- **Real**, conferido no pi-gen: MBR, `bootfs` FAT32 de cluster de 1 setor,
  `rootfs` ext4 sem `64bit` e sem `huge_file`, alinhamento, PARTUUID.
- **Fictício**: `start4.elf`, `fixup4.dat`, `kernel8.img` e
  `bcm2711-rpi-4-b.dtb` são **stubs de texto** que se declaram como tal; os
  originais são firmware proprietário e não foram copiados. `config.txt` e
  `cmdline.txt` são plausíveis e coerentes com a imagem.
- Da partição ext4 **só existe o superbloco**; o resto está zerado. Por isso
  **a imagem não monta no Linux**.

**Como foi conferido de fora.** O leitor de superbloco foi conferido contra um
superbloco **real**, gravado pelo `mke2fs` 1.47.0 (e2fsprogs, Ubuntu no WSL)
com as opções do Raspberry Pi OS; os valores esperados no teste são os que o
`dumpe2fs -h` imprimiu para o mesmo arquivo, inclusive a soma de verificação
(`tests/teste_ext4.cpp`). A imagem gerada foi conferida no WSL com `fdisk`,
`blkid -p` (TYPE=ext4, LABEL=rootfs; vfat LABEL=bootfs; PTUUID=5c3a91e4) e
`dumpe2fs -h`, segundo a mensagem do commit `7de9e59`. Essas conferências no
WSL foram feitas por quem desenvolveu a frente e **não foram repetidas** para
este relatório; o que foi repetido aqui são os comandos do próprio
`disco-cli`, acima. **A FAT32 gerada não passou por `fsck` externo.**

**Comandos.**

```
disco-cli imagem-rpi rpi.img                     [--alinhamento=4 para as imagens anteriores a 2025]
disco-cli particoes rpi.img                      MBR, PARTUUID, lacuna de alinhamento de 8 MiB
disco-cli ls rpi.img --particao=1                a bootfs, com os nomes longos
disco-cli cat rpi.img \cmdline.txt --particao=1  root=PARTUUID=...-02
disco-cli superbloco rpi.img --particao=2        o superbloco ext4 campo a campo
disco-cli particoes demo.img                     alinhamento a 1 MiB na imagem de demonstração
```

**Testes.** `teste_rpi.cpp` (14 casos), que confere a imagem gerada pelos
leitores do próprio projeto, e `teste_ext4.cpp` (14 casos), com o superbloco
real do `mke2fs`.

**Modo didático.** O tópico `cartao-sd` (agora "Cartão SD do Raspberry Pi")
aponta para `imagem-rpi` e explica o boot pela GPU; `sistema-embarcado` lê a
`bootfs` da imagem (`ls rpi.img --particao=1`) em vez da partição EFI do PC,
que exige administrador; `alinhamento-em-flash` traz os 8 MiB do pi-gen; e
`wear-leveling` aponta para a explicação de `imagem-rpi`, dizendo que nada
mede o FTL. Entraram dois tópicos de extensão: `partuuid`
(`cat rpi.img \cmdline.txt --particao=1`) e `superbloco-ext4` (as máscaras
compat, incompat e ro_compat; `superbloco rpi.img --particao=2`). O
levantamento da ementa (`docs/ementa/topicos-11-17.md`) passou a dizer setor
16384 (8 MiB) nas imagens atuais e 8192 nas anteriores a 03/2025.

Uma ressalva encontrada nessa conferência: `particoes --detalhe` só informava
o alinhamento a **1 MiB** (`LBA % 2048`). Desde o commit `317f99a` ele também
imprime o **maior** alinhamento de cada partição; conferido em 10/11:
"maior alinhamento ......... 8 MiB" na `rpi.img`, 4 MiB com `--alinhamento=4`
e 1 MiB na `demo.img`.

---

## 4. Segurança e proteção

Editar o disco cru pode corromper o sistema de arquivos ou impedir o Windows de
iniciar. As proteções ficam na **camada 1** e na montagem da pilha, e não na
interface: assim, a CLI e a GUI aplicam as mesmas regras.

### 4.1 Somente leitura por padrão

Sem `--escrita`, o alvo é aberto somente para leitura e nenhuma camada chega a
tentar a gravação. Conferido em 10/11:

```
disco-cli editar demo.img 4098 0 41 42 43
erro: editar grava no alvo e exige --escrita. ...           código de saída 2
```

### 4.2 O disco do sistema

`abrirAlvo` (`src/cli/alvo.cpp`) **recusa a escrita no disco do sistema antes
de abrir**, e a `Sessao` da GUI força o mesmo. O disco do sistema é descoberto
por `IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS` sobre o volume da pasta do sistema.
Desde a revisão de segurança (seção 4.5), a recusa compara a **identidade** do
dispositivo (`IOCTL_STORAGE_GET_DEVICE_NUMBER`), e não o texto do caminho:
antes, grafias como `//./PhysicalDrive0`, o nome em minúsculas ou `\\.\C:`
passavam pela comparação de texto.
Além disso, o próprio Windows bloqueia a escrita direta em setores de um
volume montado, mesmo com administrador. Para escrever num pendrive, o
programa trava e desmonta os volumes dele (seção 4.7).

### 4.3 Faixas vitais

Cada camada declara o que não pode ser escrito, e o `RegistroDeDesfazer`
recusa a escrita nessas faixas, contando sobreposição parcial:

- **MBR e GPT** (`faixasDoParticionamento`, camada 2): setor 0, cabeçalho GPT,
  vetor de entradas e cópia de segurança. A mesma lista é aplicada pela GUI e
  pela CLI, com ou sem `--particao`.
- **FAT32**: setor de boot, FSInfo, cópia do boot, FAT1 e FAT2.
- **NTFS**: boot, cópia do boot, `$MFT`, `$MFTMirr`, `$Bitmap` e `$LogFile`.

Esta proteção tem histórico: até 03/11 a CLI **não** protegia a tabela de
partições, e `editar x.img 0 0 FF --escrita --sim` gravava no MBR e devolvia
0. O defeito foi encontrado numa conferência entre documentação e código e
corrigido no commit `2f54c62`. Conferido de novo em 10/11:

```
disco-cli editar demo.img 0 0 FF --escrita --sim                     código 3 (MBR)
disco-cli editar demo.img 2048 0 FF --escrita --sim --particao=1     código 3 (boot da FAT32)
```

### 4.4 Journal com escrita antecipada (write-ahead)

Toda escrita passa por `RegistroDeDesfazer::escreverSetores`, que confere as
faixas protegidas, lê o conteúdo anterior, pede confirmação, **anota e salva o
registro**, grava, relê e compara.

A ordem "anota antes de gravar" é recente. Até o commit `c3641ba` (05/11), o
setor era gravado e **só depois** o registro ia para o arquivo. Num disco
físico o caminho padrão do registro era `\\.\PhysicalDriveN.desfazer.txt`, que
não é um arquivo: a gravação do registro falhava **depois** que o disco já
tinha mudado, e a edição ficava sem desfazer. Agora o registro é salvo antes;
se não puder ser salvo, a escrita não acontece. É o *write-ahead logging* do
journal do NTFS, aplicado ao próprio programa. O commit acrescentou dois casos
a `teste_desfazer`; segundo a mensagem do commit, o caso de write-ahead falha
no código anterior (conferido numa worktree separada) e passa no novo.

`desfazer` devolve o conteúdo anterior, da escrita mais recente para a mais
antiga (só essa ordem reconstrói o original quando duas escritas tocaram o
mesmo setor), recusa se o disco mudou por fora desde a escrita (a menos que se
use `--forcar`) e confere byte a byte depois de restaurar.

Uma revisão de bugs feita em 10/11 sobre todo o código novo achou e corrigiu
sete problemas, cada correção com um caso de teste que falha no código
anterior e passa no novo:

| Problema | Correção |
|---|---|
| A conferência "o disco ainda contém o *depois*?" existia só no comando `desfazer` da CLI; a GUI restaurava sem conferir. Como o número `PhysicalDriveN` muda entre conexões, o registro de um pendrive podia ser aplicado a **outro** pendrive | a conferência foi para o próprio `RegistroDeDesfazer::desfazer` (camada 1), para todos os caminhos |
| Uma escrita que falhava depois do write-ahead deixava no arquivo a anotação de uma escrita que não aconteceu | a anotação é retirada, e o arquivo é apagado se ela era a única |
| Com o histórico cheio, uma escrita que falhava descartava junto o desfazer de uma escrita real | o descarte só acontece depois de a escrita dar certo |
| O registro de disco físico ia para a pasta atual (pode não ser gravável) e só reconhecia a grafia `\\.\` | vai para `%LOCALAPPDATA%\DiskEditor`, com qualquer grafia do caminho |
| Se o disco do sistema não pudesse ser identificado, a escrita era liberada em todos os discos | a escrita em disco físico é recusada (na dúvida, trata-se o disco como o do sistema) |
| Um superbloco ext4 forjado estourava 64 bits no tamanho total e escondia a incoerência | a conta satura no máximo |
| `particoes --detalhe` supunha setor de 512 bytes no alinhamento | o número de setores por MiB vem do tamanho do setor |

Ciclo conferido em 10/11 sobre `demo.img`:

```
SHA-256 original ............ 8316af1dba07c981...
editar demo.img 4098 0 41 42 43 --escrita --sim
SHA-256 depois de editar .... fc029a6c1966d8cf...
desfazer demo.img --tudo --escrita --sim
SHA-256 depois de desfazer .. 8316af1dba07c981...   (idêntico ao original)
```

Diferenças honestas em relação a um journal de sistema de arquivos: é um
**undo de setores**, e não um log de transações de metadados com *redo*; e não
é atômico entre vários setores.

### 4.5 Revisão de segurança: "a imagem é maliciosa"

O programa interpreta bytes que vêm de fora: uma imagem baixada, um pendrive
de procedência desconhecida, um disco com setores corrompidos. Os testes das
seções anteriores provam que a estrutura **correta** é lida corretamente. A
revisão do commit `b2ba751` prova a outra metade da regra 4 da arquitetura:
diante de bytes **errados**, o programa recusa com mensagem, e nunca cai,
trava, pede memória absurda porque um campo forjado mandou, nem deixa escapar
exceção que não seja recusa.

**Como os defeitos foram achados.** De dois jeitos: lendo os interpretadores
à procura de campo forjado usado sem conferência, e com um **fuzzer de
estruturas** (`tests/teste_fuzz.cpp`). O fuzzer parte de quatro imagens-base
saídas das fábricas do projeto (FAT32 com MBR; NTFS sem particionamento; MBR
com cadeia estendida e NTFS; GPT com NTFS) e aplica de 1 a 12 mutações
concentradas nas estruturas: setor de boot, FAT, diretórios, registros MFT,
blocos INDX, MBR/EBR, cabeçalho e vetor da GPT. O operador `new` desse
executável recusa alocação acima de 256 MiB, o que transforma "o programa
tentaria alocar 4 TiB" numa falha observável.

Execução conferida em 10/11:

```
fuzz: 3000 casos, semente 0x5EC0D15C, 8.5 s; 140008 etapas, 3643 recusas,
      2800 montagens, 2857 particoes, 23966 leituras de arquivo, 0 falhas
```

Segundo a mensagem do commit, uma execução mais longa, de 80 000 casos em
duas sementes, também terminou sem falha; essa não foi repetida aqui. A
semente é fixa e um caso que falhar pode ser reproduzido isoladamente pela
variável `DISCO_FUZZ_CASO`.

**Os defeitos corrigidos**, cada um com um caso em `tests/teste_seguranca.cpp`
reduzido ao mínimo que o reproduz:

| Camada | Campo forjado ou entrada | Consequência antes da correção |
|---|---|---|
| 1 | pedido de leitura fora do meio | `Dispositivo::ler` alocava o buffer **antes** de conferir os limites: um campo forjado alocava gigabytes |
| 1 | `offset + tamanho` em `lerFaixa`/`escreverFaixa` | conferência de estouro de 64 bits acrescentada; o caso é **guarda de regressão** e já passava antes (por isso a tabela tem dez linhas e o commit fala em nove defeitos) |
| 1 | caminho do disco do sistema em outra grafia | a escrita passava pela recusa por texto (seção 4.2) |
| 3, NTFS | tamanho do registro MFT de 2³⁰ bytes no setor de boot | alocação absurda; agora o registro e o bloco de índice vão até 64 KiB |
| 3, NTFS | tamanho de cluster que estoura 32 bits | o cluster virava zero; agora vai até 2 MiB |
| 3, NTFS | bloco de índice de tamanho zero | o fluxo de índice inteiro era lido |
| 3, NTFS | soma de deslocamentos de *data runs* | estouro de `int64` |
| 3, FAT32 | posição da área de dados além de 32 bits | estouro na conta do LBA |
| 3, FAT32 | diretório com entradas cruzadas na mesma cadeia | listagem O(n²): 203 s no caso de teste; agora linear, 0,05 s |
| 2, GPT | posição do vetor de entradas e da cópia | as faixas protegidas não seguiam o que o cabeçalho declara |

A mensagem do commit lista ainda proteções sem caso próprio na tabela: `$MFT`
e `$Bitmap` limitados ao tamanho do dispositivo e `$ATTRIBUTE_LIST` não
residente de tamanho implausível ignorado. Segundo a mesma mensagem, 8 dos
casos falhavam no código anterior (conferido pelo autor da revisão), e o de
`lerFaixa` é guarda de regressão, que já passava. Essa conferência no código
anterior **não** foi repetida para este relatório; o que foi conferido aqui é
que os 10 casos passam no `master`. Na execução de 10/11, o caso do diretório
cruzado imprimiu `listar \BOMBA: 96000 entradas em 0.10 s`.

**Limite da revisão.** O fuzzer e os casos cobrem as estruturas de FAT32,
NTFS, MBR e GPT fabricadas pelo projeto. O leitor de superbloco ext4 (seção
3.6), que entrou no mesmo dia, não está entre as imagens-base do fuzzer.

### 4.6 O registro de desfazer como entrada não confiável (01/12)

Na apresentação inicial, a pergunta foi: "e se alguém editar o
`.desfazer.txt` à mão?". O desfazer aplica ao disco o conteúdo desse arquivo,
e por projeto passa **por baixo** das faixas vitais (restaurar a tabela de
partições não pode ser recusado justamente por ela ser vital). Erros
acidentais já eram recusados pelo leitor e pela conferência do "depois"; uma
adulteração deliberada não era. No disco físico isso era uma fraqueza real:
o registro ficava em `%LOCALAPPDATA%`, que qualquer processo do usuário grava
**sem** elevação, e seria aplicado ao disco pelo programa elevado (um
*confused deputy*).

Correções:

- **Confirmação no desfazer**, na CLI e na GUI, com o antes e depois e um
  aviso quando a restauração cai numa faixa protegida.
- **Pasta protegida**: o registro de disco físico foi para
  `%ProgramData%\DiskEditor`, criado com dono Administradores e DACL só de
  administrador; dono, permissões e ponto de reparse são conferidos antes de
  ler e de gravar. É a matriz de proteção da unidade de memória aplicada aos
  objetos do sistema de arquivos do Windows: a ACL é a lista de controle de
  acesso, por objeto, com sujeito e direito.

Junto vieram a **detecção de BitLocker** (volume cifrado é explicado, não
montado; o BitLocker To Go mantém uma FAT plausível e seria montado por
engano), o **SHA-256** dentro do programa (comando `hash`, para a prova de
"voltou ao original" não depender de ferramenta externa) e o **diário de
operações** (`%LOCALAPPDATA%\DiskEditor\diskeditor.log`: aberturas, recusas,
escritas, desfazer e erros, nunca o conteúdo de setor). O que foi feito, os
28 casos de teste novos e o que **não** foi conferido (um volume BitLocker
real, a pasta protegida com dono Administradores de verdade) estão em
`docs/PENDENCIAS.md`. O modal "confirmar desfazer" da GUI foi conferido na
tela em 01/12. A pasta protegida com dono Administradores de verdade foi
conferida depois, no teste em hardware (seção 4.7).

### 4.7 Escrita em disco físico: o que só o hardware mostrou (01/12)

Até 01/12, toda escrita tinha sido feita em `.img`. O primeiro teste num
pendrive real (Kingston DataTraveler, 3,84 GiB, formatado pelo próprio
Windows) achou defeitos que nenhum teste sobre imagem podia achar. Todos foram
corrigidos, cada um com um caso de teste:

1. **O Windows nega escrita crua em setores de um volume montado** (desde o
   Vista) e, num volume posto offline, responde `ERROR_NOT_READY`. A camada 1
   passou a fazer o que fazem as ferramentas de gravação de imagem: ao abrir
   um disco para escrita, `travarVolumesDoDisco` enumera os volumes daquele
   disco (`IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS`), trava cada um
   (`FSCTL_LOCK_VOLUME`, com algumas tentativas, porque Explorer e antivírus
   abrem o volume por instantes) e o desmonta (`FSCTL_DISMOUNT_VOLUME`). A
   trava fica com o processo enquanto o disco estiver aberto: é exclusão
   mútua entre o editor e o sistema de arquivos do Windows sobre o mesmo
   recurso. Se um volume estiver em uso e não puder ser travado, a abertura é
   recusada com a explicação.
2. **O setor de boot de um superfloppy era lido como MBR.** Um pendrive
   formatado sem tabela de partições começa direto no setor de boot do
   volume, que também termina em `55 AA`. O texto de boot nos bytes 446-509
   virava uma "partição" de 913 GiB, e, com o disco tido como particionado, a
   FAT ficava sem proteção. O leitor do MBR passou a reconhecer o setor de
   boot de volume (BPB válido e entradas de partição impossíveis).
3. **Sem `--particao`, as estruturas do volume não entravam na proteção**, na
   CLI e na GUI.
4. **O MBR protetor com 0xFFFFFFFF setores**, que a UEFI permite e o Windows
   grava, saía como erro.
5. **O nome de partição GPT gravado em ASCII** pelo fabricante, num campo que
   é UTF-16LE, saía ilegível.
6. **exFAT e FAT16** davam erro técnico de BPB. Agora o programa diz o que são
   e por que não monta.

**A GUI escrevendo no disco físico.** A GUI precisa rodar como administrador
para abrir um disco, e o Windows (UIPI, *User Interface Privilege Isolation*)
não deixa um processo sem elevação mandar cliques para uma janela elevada: a
automação por cliques é impossível por desenho. O teste
`tests/gui/teste_gui_disco_fisico.cpp` compila a **mesma** classe `Sessao` da
GUI e executa, em cada passo, o mesmo código que o botão executa. A parte
visual (botões e modais de confirmação) foi conferida na tela sobre `.img`. No
pendrive, deu 14 de 14 verificações:

- abrir com "liberar escrita";
- montar a partição;
- "gravar no disco" 1 byte, que vira uma anotação verificada;
- "gravar no disco" na FAT1 e no setor 0, ambos recusados;
- o modal de desfazer vendo o disco igual ao "depois";
- "restaurar", com o setor de volta byte a byte;
- o disco do sistema aberto só para leitura mesmo pedindo escrita.

A CLI conferiu de fora o SHA-256 da região e o registro de desfazer, que é o
mesmo arquivo para as duas interfaces.

---

## 5. Testes e verificação

### 5.1 Sem framework externo

`tests/prova.hpp` define `PROVA("nome") { CONFERE(...) }`. Uma falha não
interrompe os demais casos; o executável devolve 0 se tudo passou, que é o que
o `ctest` observa. O arquivo temporário de cada teste leva o PID no nome, para
`ctest -j` não misturar arquivos. Todo `tests/teste_*.cpp` vira um executável
de teste automaticamente.

Contagem conferida em 01/12/2026, rodando cada executável (em 10/11, no commit
`7dc4fee`, eram 360 casos em 17 executáveis):

| Executável | Casos | Módulo |
|---|---:|---|
| `teste_bytes` | 8 | endianness, CRC32, GUID, UTF-16, datas |
| `teste_tarefas` | 18 | PCB, estados, FORK/JOIN, semáforos, produtor/consumidor |
| `teste_travas` | 37 | grafo de alocação, Coffman, redução, prevenção, correção |
| `teste_banqueiro` | 17 | tabela P/T/M, estado seguro, sequência segura |
| `teste_escalonador_cpu` | 28 | escalonamento de CPU de processos |
| `teste_eventos` | 40 | vetor de eventos: exceção × interrupção, máscara, prioridade, escrita interrompível |
| `teste_cache` | 14 | seis políticas de substituição, ETP, métricas |
| `teste_escalonador` | 12 | escalonamento de E/S |
| `teste_desfazer` | 38 | journal, faixas protegidas, write-ahead, gravação atômica, bloqueio, conferência antes de desfazer |
| `teste_pasta_protegida` | 13 | dono, DACL e junction da pasta do registro de disco físico |
| `teste_cripto` | 11 | SHA-256 (vetores do NIST) e detecção de BitLocker |
| `teste_diario` | 6 | diário de operações, sem conteúdo de setor |
| `teste_busca` | 12 | busca de bytes: fronteira entre blocos, sobrepostas, UTF-16, faixa |
| `teste_mbr` | 18 | MBR, cadeia estendida, superfloppy, MBR protetor |
| `teste_gpt` | 24 | dois CRC32, cópia de segurança, nome em ASCII |
| `teste_fat32` | 27 | FAT32 e a fábrica de imagem |
| `teste_ntfs` | 44 | fixup, MFT, atributos, data runs, `$I30`, `$Bitmap` |
| `teste_ext4` | 15 | superbloco ext2/3/4, contra um superbloco real do `mke2fs` |
| `teste_rpi` | 14 | imagem do cartão SD do Raspberry Pi, lida pelos leitores do projeto |
| `teste_seguranca` | 10 | os defeitos da revisão "a imagem é maliciosa" (seção 4.5) |
| `teste_fuzz` | 3 | imagens-base íntegras; 3000 imagens mutadas; mutações desfeitas |
| `teste_cli` | 26 | o executável `disco-cli` de fora: códigos de saída, SHA-256, diário, `buscar`, `gravar` |
| **Total** | **435** | `ctest`: 22 de 22 passaram |

Fora do `ctest` fica `tests/gui/teste_gui_disco_fisico.cpp` (seção 4.7), que
exige administrador e um disco de teste.

O `teste_fuzz` conta 3 casos `PROVA`, mas o do meio percorre 3000 imagens
mutadas; ele não foi contado como 3000.

Os documentos anteriores citam 240 e 245 casos: eram as contagens de 30/10 e
03/11, antes dos dois casos de write-ahead, dos 28 do escalonador de CPU, dos
28 do ext4 e do Raspberry Pi, dos 13 da revisão de segurança e dos 40 do vetor
de eventos. Nesta
conferência a suíte foi rodada uma vez, em sequência; a repetição com
`ctest -j 8` dez vezes seguidas foi feita em 03/11, sobre os 245 casos de
então, e refeita em 01/12 sobre os 403 (21 executáveis): dez rodadas, nenhuma
falha.

### 5.2 As fábricas conferem o leitor

A imagem FAT32 e o volume NTFS dos testes são **escritos byte a byte** pelo
próprio projeto e lidos pelo próprio leitor. Um erro de interpretação aparece
como divergência entre os dois caminhos, e fabricar obriga a entender cada
campo. Corrupções também são fabricadas: CRC errado, cópia da GPT divergente,
cadeia estendida circular, MBR híbrido, LFN órfão, escrita rasgada no fixup.

**O risco que sobra**: escritor e leitor podem compartilhar o **mesmo**
mal-entendido da especificação. Por isso era preciso ler um volume formatado
por um produtor independente. Isso foi feito em 01/12/2026: o Windows formatou
o pendrive e um VHD, e o leitor do projeto leu FAT32 e NTFS, sobre MBR e GPT
(seção 5.4). Dois casos de layout real que as fábricas não produziam viraram
defeitos corrigidos: o superfloppy e o nome GPT em ASCII (seção 4.7).

### 5.3 Teste de mutação

Teste de mutação é testar os testes: introduz-se um defeito pequeno de
propósito (o mutante), roda-se a suíte, e se nenhum caso falha o mutante
**sobreviveu**, revelando um comportamento que nenhum teste observa.

A varredura de `gerenciador_travas.cpp` em 03/11, registrada em
`docs/GUIA_DO_PROJETO.md` §8.3, foi feita numa worktree separada: 48 mutantes
mais uma combinação de dois; na primeira passada, 36 mortos e 12
sobreviventes. Quatro sobreviventes eram buracos reais e viraram quatro casos
novos em `teste_travas`; cada mutante foi reaplicado contra o seu caso e
morreu. Os demais foram analisados um a um como equivalentes (não mudam
comportamento observável), e um foi registrado como não testável de forma
determinística. Esta varredura **não** foi refeita para este relatório, e os
outros módulos **não** passaram por teste de mutação.

**O incidente que originou a regra de versionamento.** Durante uma varredura
anterior, um `git add -A` commitou a cópia de trabalho com um mutante
aplicado: em `Impl::corrigir`, a linha que retira as posses da vítima estava
trocada por `(void)t;`, e a correção de impasse escolhia a vítima, anunciava
a correção e **não liberava nada** (commit `a70d3a9`). A suíte pegava o
defeito (o caso "a correção toma à força os recursos da vítima de menor
custo" falhava no HEAD); o que falhou foi o versionamento. A correção veio no
commit `5c34042`, e a regra ficou em `docs/ARQUITETURA.md` §4.1: com trabalho
em paralelo, commitar por caminho explícito, nunca `git add -A`.

### 5.4 O que foi verificado na prática, e o que não foi

| Afirmação | Situação |
|---|---|
| 435 casos passam (22 executáveis, com as pendências, o acabamento, a busca, o `gravar` e a validação final) | **Verificado** em 01/12, `ctest` sequencial; 360 no `master` (`41f773e`) em 10/11 |
| Mesma suíte estável sob `ctest -j 8`, dez rodadas | **Verificado em 01/12**, com 403 casos em 21 executáveis: 10 de 10 rodadas sem falha (antes, em 03/11, com 245) |
| Fuzzer: 3000 imagens mutadas, 0 falhas | **Verificado** em 10/11; a execução de 80 000 casos é do autor da revisão e não foi repetida |
| Os casos de `teste_seguranca` falhavam antes da correção | **Afirmado no commit `b2ba751`**; não repetido aqui |
| Imagem do cartão SD do Raspberry Pi: partições em LBA 16384 (8 MiB) e 8192 (`--alinhamento=4`), PARTUUID coerente com o `cmdline.txt`, superbloco com crc32c conferindo | **Verificado** na CLI, 10/11 |
| Leitor de superbloco contra `mke2fs`/`dumpe2fs`/`blkid` reais | **Verificado no WSL** por quem desenvolveu a frente (commit `7de9e59`, `teste_ext4`); não repetido aqui |
| A imagem do Raspberry Pi montar no Linux | **Não monta**, por construção: só há o superbloco do ext4 |
| FAT32 da imagem do Raspberry Pi validada por `fsck` externo | **Não feito** |
| Imagem FAT32 da fábrica lida pelo leitor (lacuna de 1 MiB, `?EGREDO.TXT`, nome longo, 12 faixas, espaço livre) | **Verificado** em `.img` |
| Ciclo `editar` → `desfazer` com SHA-256 idêntico ao original | **Verificado** em `.img`, em 03/11 e de novo em 10/11 |
| Recusa sem `--escrita` (código 2), no MBR e no boot da FAT32 (código 3) | **Verificado** em `.img`, 10/11 |
| Impasse com as quatro condições de Coffman e prevenção por ordem total | **Verificado** (`travas`, `travas --prevencao`), 10/11 |
| Escalonamento de CPU: `cpu --comparar`, starvation com e sem envelhecimento, `cpu-io` | **Verificado** na CLI, 10/11 |
| `cpu --medir` separando CPU-bound de I/O-bound | **Ruidoso**: o CRC32 oscilou entre 46,9% e 73,3% de E/S em quatro execuções |
| Enumeração de discos sem privilégio | **Verificado** no PC real |
| Leitura de setor recusada sem elevação (erro 5) | **Verificado** no PC real, 10/11 |
| GUI aberta e funcional, 12 painéis originais | **Verificado na tela** (commit `e2d8645`) |
| Painel "Escalonador de CPU" | **Verificado na tela** (10/11), igual à CLI; defeito de largura achado e corrigido |
| Vetor de eventos: `eventos`, `--demonstrar`, escrita interrompível com Ctrl-Break (desfeita) e Ctrl-C (adiado, depois `desfazer --tudo`), SHA-256 original de volta nos dois casos | **Verificado** na CLI, 10/11, por injeção (`--injetar`) |
| Ctrl-C e Ctrl-Break reais entregues pelo Windows ao vetor de eventos | **Verificado** (10/11), por `GenerateConsoleCtrlEvent` a um console próprio: Ctrl-C adiado, Ctrl-Break desfez com SHA-256 original |
| Remoção física do dispositivo durante uma operação | **Só simulada**, por injeção |
| Vetor de eventos na GUI | **Verificado na tela** (01/12): painel novo; a demonstração dá a mesma ordem de atendimento da CLI, a sinalização manual fica pendente até a fronteira, a varredura do alvo aberto funciona |
| Confirmação do desfazer na GUI (modal) | **Verificado na tela** (01/12), numa `.img`: "cancelar" não grava, "restaurar" desfaz |
| `buscar` e `gravar` | **Verificado** em `.img` (01/12): achado com o dono do setor, texto de arquivo apagado em cluster livre, gravação no slack invisível ao `cat` e achada pela busca, desfazer com SHA-256 original |
| Journal da GUI gravado em arquivo | **Verificado na tela** (10/11): editar e gravar pela GUI, fechar, reabrir, "desfazer a última", SHA-256 original |
| NTFS e GPT | **Verificados em volumes criados pelo Windows** (01/12/2026): o pendrive formatado em NTFS/FAT32 sobre MBR e GPT, e o disco do sistema |
| Ler a GPT, a partição EFI e o `C:` deste PC | **Verificado** (01/12/2026, somente leitura): GPT com os dois CRC32 conferindo, 6 partições, EFI (FAT32) e `C:` (NTFS, 216,77 GiB) montados e listados |
| Escrever em pendrive | **Verificado em pendrive real** (01/12/2026, Kingston DataTraveler 3,84 GiB, formatado pelo próprio Windows): FAT32 e NTFS, em MBR e em GPT - leitura, busca, recusas (setor 0, setor de boot, FAT1), editar → desfazer com SHA-256 idêntico, registro de desfazer com dono Administradores; exFAT e FAT16 reconhecidos e recusados com explicação |
| Escrever num VHD | **Verificado** (01/12/2026): VHD de 256 MiB criado e formatado em FAT32 pelo Windows; recusas e editar → desfazer com o SHA-256 do **disco inteiro** idêntico (`A273D597…DBA3E5`), igual pelo `hash` e pelo `Get-FileHash` |
| SHA-256 do pendrive inteiro antes e depois do desfazer | **Verificado** (01/12/2026): os 3,84 GiB, `5708BC9A…43880370` original = desfeito, PowerShell e `hash` concordando |
| A GUI escrevendo no disco físico | **Verificado** (01/12/2026), pela `Sessao` da GUI, sem cliques (seção 4.7): 14 de 14, conferido de fora pela CLI. Os botões e modais na tela foram conferidos sobre `.img` |

> **Teste em alvo físico: FEITO em 01/12/2026**, num pendrive, num VHD e no
> disco do sistema (somente leitura). Os scripts ficam em `scripts/` e exigem
> uma janela de administrador:
>
> | Script | O que faz | Resultado |
> |---|---|---|
> | `teste-formatos.ps1` | formata o pendrive pelo Windows em FAT32 e NTFS (MBR e GPT), exFAT e FAT16, e roda leitura, busca, recusas e editar → desfazer em cada formato | 52/52 |
> | `teste-alvo-fisico.ps1 -Disco 1 -Rapido` | o roteiro completo no pendrive, com o SHA-256 da região editada, e a leitura do disco do sistema | 17/17 |
> | `teste-alvo-fisico.ps1 -Disco 1` | o mesmo, com o SHA-256 do pendrive inteiro | 0 falhas |
> | `teste-alvo-fisico.ps1` (sem `-Disco`) | cria um VHD de 256 MiB, formata em FAT32 pelo Windows, roda o roteiro com o SHA-256 do disco inteiro e apaga o VHD | 0 falhas |
> | `teste-gui-disco-fisico.ps1 -Disco 1 -Modelo Kingston` | a GUI (`Sessao`) gravando e desfazendo no pendrive, conferida pela CLI | 14/14 |
> | `formatar-pendrive.ps1 -Formato <f>` | deixa o pendrive num de seis formatos, com os arquivos de demonstração | NTFS/GPT e FAT32/MBR conferidos |
>
> Os scripts que apagam o pendrive recusam disco que não seja USB, que seja o
> disco do sistema ou cujo modelo não contenha o nome dado. O VHD e o pendrive
> foram formatados **pelo próprio Windows**, um produtor independente das
> fábricas do projeto, o que responde ao risco da seção 5.2. Os defeitos que só
> o hardware mostrou estão na seção 4.7. Logs em `docs/evidencias/`.

---

## 6. Limitações

Em ordem de importância para a avaliação:

1. **Alvo físico: um pendrive e um VHD, e o disco do sistema só lido.** Desde
   01/12/2026 a escrita foi verificada num pendrive real, formatado pelo
   Windows em FAT32 e NTFS sobre MBR e GPT, e num VHD. O SHA-256 do disco
   inteiro voltou idêntico depois do desfazer nos dois casos, e o disco do
   sistema foi lido em somente leitura (seção 5.4). Arrancar o pendrive
   durante uma escrita continua só simulado, por injeção. A GUI no disco
   físico foi testada pela `Sessao`, sem cliques: o Windows não deixa
   automatizar uma janela elevada (seção 4.7).
2. **Fábrica e leitor do mesmo autor - agora só em parte.** NTFS, FAT32 e
   GPT foram conferidos contra volumes criados pelo Windows (01/12/2026). A
   FAT32 da imagem do Raspberry Pi continua lida só sobre a fábrica do
   projeto; o superbloco ext4 é conferido contra um do `mke2fs` real.
3. **Preempção, suspensão e cancelamento cooperativos** no
   `GerenciadorDeTarefas`; não há salvamento de contexto em modo usuário.
4. **O escalonador de CPU é simulado**, por decisão de projeto; a ponte com o
   programa real (`--medir`) é ruidosa e distorce rajadas curtas.
5. **Tempos do `bench` de E/S** vêm de um modelo de custo declarado, não de
   cronômetro.
6. **Interrupção só por analogia em modo usuário** (seção 3.1): o vetor de
   eventos não toca a IDT, a fronteira de instrução é explícita e a remoção do
   dispositivo foi só simulada.
   Não há E/S assíncrona nem DMA.
7. **Não implementado**: descompressão LZNT1, leitura de diretórios e arquivos
   de ext4 (só o superbloco é lido, e por isso a imagem do Raspberry Pi não
   monta no Linux; os arquivos de firmware dela são stubs) e exFAT. A gravação
   num arquivo pelo caminho (`gravar`, desde 01/12) é **no lugar**: não cresce o
   arquivo nem aloca cluster.
8. **Código que só os testes exercitam**: `FilaLimitada` (produtor/consumidor)
   e `TravaDeGiro` (test-and-set).
9. **Tópicos da ementa sem contrapartida observável** num programa em modo
   usuário que lê setores: histórico e hardware (UCP, barramento, pipelining),
   troca de mensagens, jantar dos filósofos, escalonamento de tempo real e de
   multiprocessadores, overlay, partições estáticas e dinâmicas de memória,
   HPFS, RTOS e Linux embarcado (`docs/ARQUITETURA.md` §7). A ACL ganhou
   contrapartida em 01/12 (a pasta protegida do registro de desfazer), mas a
   ACL dos arquivos do NTFS continua não decodificada.
10. **Extensões declaradas** na base didática: escalonamento de disco, RAID,
    seek e latência, algoritmo ótimo, GPT, alinhamento, UEFI, wear leveling,
    PARTUUID e superbloco ext4.
    Estão marcadas como "extensão", e não como conteúdo dos slides. Há dois
    tópicos marcados como "slide" cujo conteúdo vai além do slide: a segunda
    chance (slide 12) e a MFT com fixup (slide 16).

---

## 7. Conclusão

O DiskEditor cobre as seis unidades do plano de ensino com código executável,
e não com exercícios isolados: cada conceito tem um lugar no programa em que
ele é necessário, um número que o mede e um comando que o mostra. A estrutura
em cinco camadas, com a pilha de decoradores da camada 1, reproduz a abordagem
em camadas do slide 06 e garante por montagem, e não por disciplina de quem
chama, que nenhuma escrita escape das proteções. O escalonamento de CPU
completa a unidade 2 sobre o objeto que o slide 10 de fato descreve, os
processos, com resultados determinísticos que conferem com a conta feita à mão.
A imagem do cartão SD do Raspberry Pi leva a unidade 6 para um embarcado
concreto sem exigir hardware, com o layout do gerador oficial e o superbloco
ext4 conferido contra as ferramentas reais do Linux.

O trabalho também registra o que **não** foi feito, como a remoção física do
pendrive durante uma escrita, que ficou só simulada, e as limitações da
analogia de interrupção em modo usuário. A escrita e a leitura em alvo físico e
a validação da FAT32 e do NTFS contra volumes criados pelo Windows, que faltavam
no rascunho de 10/11, foram feitas em 01/12, e o hardware real achou seis
defeitos que nenhum teste sobre imagem mostrava (seção 4.7). A revisão de segurança mostrou que a regra "estrutura inválida não
lança, relata" não estava garantida só por estar escrita: nove defeitos
reais, cada um agora com um caso de teste. O que falta verificar está marcado
na seção 5.4.

---

## Referências

Bibliografia básica do plano de ensino:

- DAHMKE, Mark. *Sistemas operacionais para microcomputadores*. Rio de Janeiro:
  Campus, 1983.
- MACHADO, Francis Berenger; MAIA, Luiz Paulo. *Arquitetura de sistemas
  operacionais*. 4. ed. Rio de Janeiro: LTC, 2007.
- STALLINGS, William. *Operating systems: internals and design principles*.
  4th ed. Upper Saddle River: Prentice Hall, 2001.
- TANENBAUM, Andrew S. *Sistemas operacionais modernos*. Rio de Janeiro: LTC,
  1999.
- TOSCANI, Simão Sirineo; OLIVEIRA, Rômulo Silva de; CARISSIMI, Alexandre da
  Silva. *Sistemas operacionais e programação concorrente*. Porto Alegre:
  Sagra Luzzatto, 2003.

Bibliografia complementar do plano de ensino citada neste relatório:

- MACHADO, Francis Berenger; MAIA, Luiz Paulo. *Introdução à arquitetura de
  sistemas operacionais*. Rio de Janeiro: LTC, 1992.
- OLIVEIRA, Rômulo Silva de; CARISSIMI, Alexandre da Silva; TOSCANI, Simão
  Sirineo. *Sistemas operacionais*. 3. ed. Porto Alegre: Sagra Luzzatto, 2004.
- TANENBAUM, Andrew S. *Operating systems: design and implementation*.
  Englewood Cliffs: Prentice-Hall, 1987.
- LUSEMBO, Plamedi Luzolo. *Protótipo de sistema de automação residencial
  integrado com Raspberry Pi utilizando Windows*. 2017. TCC (Ciência da
  Computação) — FURB, Blumenau, 2017.
- SCHWEDER, Jonathan André. *Protótipo de um alimentador automático de animais
  com Raspberry Pi*. 2015. TCC (Ciência da Computação) — FURB, Blumenau, 2015.
- STAROSKI, Ricardo Artur. *OBD-JRP: monitoramento veicular com Java e
  Raspberry Pi*. 2016. TCC (Ciência da Computação) — FURB, Blumenau, 2016.

Material da disciplina: slides 01 a 17 de Sistemas Operacionais (FURB, 2026/2),
cujo levantamento tópico a tópico está em `docs/ementa/topicos-01-10.md` e
`docs/ementa/topicos-11-17.md`.

Documentos do projeto: `docs/ARQUITETURA.md`, `docs/GUIA_DO_PROJETO.md`,
`docs/RETOMAR.md`, `docs/ROTEIRO_APRESENTACAO.md`.
