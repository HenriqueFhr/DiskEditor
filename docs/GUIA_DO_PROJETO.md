# DiskEditor — Guia do projeto para a apresentação

**Trabalho Final — Sistemas Operacionais (CMP.185.0.1) — FURB — 2026/2**
Autor: Henrique Fuhrmann · Prof. Danton Cavalcanti Franco Junior

Este guia explica o projeto camada por camada, para que você consiga
**defender** cada decisão, e não só repeti-la.

**Estado conferido.** Consolidado em 10/11/2026 sobre o `master` no commit
`317f99a`. As referências `caminho:linha` apontam esse commit: as que vieram da
primeira versão do guia (commit `74696ae`, 03/11) foram remapeadas pelo diff
entre os dois commits e conferidas por amostragem. As contagens (comandos,
painéis, casos, tópicos) foram refeitas compilando o `317f99a` numa *worktree*
separada e rodando cada executável. As saídas citadas com data de 10/11 vêm
desse build; as de 03/11 vêm da primeira versão e são marcadas assim.

**Atualizado em 01/12/2026** com as pendências P1 a P4 (`docs/PENDENCIAS.md`), os
comandos `hash`, `buscar` e `gravar`, o painel do vetor de eventos e o teste em
hardware real (pendrive, VHD, disco do sistema e a GUI escrevendo no pendrive).
As seções novas ou refeitas: 4.2, 4.6, 7.1, 7.2, 9 e as perguntas "Sobre o
teste em hardware" (seção 11). Referências `:linha` em trechos de 01/12 apontam
a árvore de trabalho desse dia.

Os números de slide seguem o padrão `NN p.X` — por exemplo, `09 p.11` é a página
11 de `09-ProcessoIII.pdf`.

---

## 1. Em uma página

**O que é.** Um editor de disco que lê **abaixo do sistema de arquivos**. Em vez
de pedir ao Windows "abra `C:\x.txt`", o programa pede "me dê o setor N" e
interpreta os bytes por conta própria: MBR, GPT, FAT32 e NTFS. Ele também edita
setores com segurança (journal de desfazer, faixas protegidas, releitura).

**A tese acadêmica.** Os conceitos da disciplina não aparecem como exercícios
isolados: eles são **a infraestrutura que o programa usa**.

- O cache de setores *é* a memória virtual: molduras, ETP, falta de página e
  substituição (slide 12).
- O escalonador de E/S *é* a fila de prontos, com FCFS, SJF, circular,
  prioridade e múltiplas filas (slide 10).
- O registro de desfazer *é* um journal (slide 16 p.21).
- O recorte de partição *é* o par de registradores base e limite
  (slides 11 e 13).
- O gerenciador de travas reproduz um deadlock real, detecta, previne e corrige
  (slide 09).
- O escalonador de CPU resolve os exercícios do slide 10 sobre **processos**,
  de forma determinística, com Gantt, turnaround, espera e starvation.
- O vetor de eventos é o **vetor de interrupção** do slide 05: exceção ×
  interrupção, máscara, prioridade e os cinco passos, ligado a uma escrita
  que um Ctrl-Break desfaz.
- A imagem do cartão SD do Raspberry Pi leva o slide 17 para um embarcado
  concreto, sem hardware, com o superbloco ext4 conferido contra o `mke2fs`.

**Números para ter na ponta da língua.**

| Item | Valor |
|---|---|
| Linguagem / UI | C++20, interface gráfica de painéis sobre Win32 + OpenGL 3, ligação estática |
| Executáveis | `disco-cli.exe` (30 comandos) e `diskeditor.exe` (14 painéis) |
| Testes | 437 casos em 22 executáveis, sem framework externo (`tests/prova.hpp`); o fuzzer percorre 3000 imagens mutadas |
| Base didática | 117 tópicos em 17 unidades: 106 dos slides e 11 de extensão declarada |
| Dependência externa | só a biblioteca de interface; FAT32 e NTFS são fabricados byte a byte para os testes |

**O que falta, sem rodeios.** Desde 01/12/2026 o programa leu o disco real
deste PC (somente leitura) e escreveu num pendrive formatado pelo Windows em
FAT32 e NTFS, sobre MBR e GPT, e num VHD, com o SHA-256 do disco inteiro de
volta ao original depois do desfazer. A GUI escreveu no pendrive pela mesma
`Sessao` dos botões, sem cliques automatizados: o Windows não deixa automatizar
uma janela elevada. Do ext4 só se lê o superbloco; a descompressão LZNT1 não
existe. A remoção física de um pendrive durante uma operação foi só simulada.

---

## 2. Arquitetura: as cinco camadas

```
Camada 4  APRESENTAÇÃO      src/cli (30 comandos) · src/ui (14 painéis) · src/didatico
Camada 3  SISTEMA DE ARQ.   SistemaDeArquivos ← VolumeFAT32 · VolumeNTFS
                            superbloco ext2/3/4 (só o superbloco) · fábrica do cartão do Pi
                            sondas de eventos (achados → evento síncrono)
Camada 2  PARTICIONAMENTO   MBR (com cadeia estendida) · GPT (2 CRC32 + cópia)
Camada 1  DISPOSITIVO       imagem · disco físico · recorte de volume
                            + decoradores: RegistroDeDesfazer → CacheDeSetores → EscalonadorDeIO
                            + observarDispositivo e escreverComInterrupcoes (eventos)
Camada 0  NÚCLEO DE APOIO   bytes · GerenciadorDeTarefas · GerenciadorDeTravas · Banqueiro
                            EscalonadorDeCpu · DespachanteDeEventos
```

### 2.1 Regras que você deve saber explicar (`docs/ARQUITETURA.md` §3)

1. **Só a camada 1 toca o alvo.** Acima dela só existem `lerSetores` e
   `escreverSetores` (`include/disco/dispositivo/dispositivo.hpp:93-99`). Essa
   regra é a "independência de dispositivo": FAT32 e NTFS não sabem se a
   origem é um `.img` ou o `\\.\PhysicalDrive0`.
2. **Transferência de setores inteiros.** Um pedido desalinhado ("7 bytes no
   offset 1234") é resolvido **só** em `Dispositivo::lerFaixa` e
   `escreverFaixa` (`src/dispositivo/dispositivo.cpp:64-108`). Esse código lê
   os setores inteiros e recorta em memória; na escrita, faz
   leitura-modificação-escrita.
3. **Nenhuma camada conhece a de baixo pelo tipo concreto.** É por isso que
   navegação, mapa e editor hexadecimal funcionam igual em FAT32 e NTFS.
4. **Estrutura inválida não lança, relata.** Um disco corrompido também precisa
   ser inspecionável. Por isso existem os campos `achados`.
5. **Nada de trabalho ilimitado em `Painel::desenhar()`.** Trabalho longo vai
   para o `GerenciadorDeTarefas`. É essa regra que torna a concorrência
   necessária, e não enfeite.
6. **O byte de tipo do MBR e o GUID da GPT podem mentir.** O sistema de
   arquivos é identificado pelo **conteúdo** do setor de boot
   (`src/particao/tabela_particoes.cpp:122-145`).

### 2.2 A pilha de dispositivos é a "máquina de níveis" (slide 01 p.11-16)

Cada decorador **é** um `Dispositivo` e **envolve** outro `Dispositivo`: ele
oferece a mesma interface com mais serviço. A ordem é decidida num lugar só,
`montarPilha` (`src/dispositivo/pilha.cpp:34-72`):

```
cliente → RegistroDeDesfazer → CacheDeSetores → EscalonadorDeIO → meio (.img / PhysicalDrive)
```

Por que essa ordem (comentário em `pilha.cpp:7-25`):

- **O desfazer fica no topo.** Ele precisa ver a escrita antes de qualquer
  cache. Senão anotaria como "antes" um conteúdo que o cache já alterou.
- **O escalonador fica embaixo do cache.** Escalonar pedidos que o cache
  atenderia seria medir uma fila que não existe.
- **As camadas de cima só recebem `topo`.** Elas não têm como obter um ponteiro
  para o meio: é a montagem, e não a disciplina de quem chama, que garante que
  nenhuma escrita escapa do journal.
- **`--cache=0` remove o cache da pilha** (`pilha.cpp:51-55`). Essa é a linha
  de base das comparações.

---

## 3. Camada 0 — núcleo de apoio

### 3.1 `bytes` — interpretação de campos crus

- **Arquivos:** `include/disco/nucleo/bytes.hpp`, `src/nucleo/bytes.cpp`.
- **O que faz:** lê inteiros little-endian byte a byte e confere os limites de
  toda leitura.
  - `leLe<T>`: `bytes.hpp:42-51`.
  - `exigeFaixa`: `bytes.cpp:16-26`. Lança `ErroDeEstrutura` em vez de ler
    lixo, o equivalente em modo usuário à violação de acesso.
  - `crc32`: polinômio refletido `0xEDB88320` (`bytes.cpp:79-86`).
  - `Guid::texto`: GUID em formato misto, com os 3 primeiros campos
    little-endian e os 2 últimos big-endian (`bytes.cpp:100-114`).
  - Também converte UTF-16 para UTF-8 e datas FAT/Windows.
- **Por que não sobrepor um `struct` ao buffer.** Os campos de disco não são
  alinhados: o LBA de uma entrada do MBR cai no offset 454, que não é múltiplo
  de 4. Usar `#pragma pack` seria uma suposição não portável sobre o
  compilador.
- **Testes:** `tests/teste_bytes.cpp`, 8 casos.

### 3.2 `GerenciadorDeTarefas` — PCB, estados, pool, semáforos

**Arquivos:** `include/disco/nucleo/gerenciador_tarefas.hpp`,
`src/nucleo/gerenciador_tarefas.cpp`.
**Slides:** 05 p.4 (30%×90%), 07 p.4 (PCB), 07 p.18 (listas encadeadas),
07 p.21 (Dispatch/TimeRunOut/WakeUp), 08 p.6 e 17 (operações, FORK/JOIN),
09 p.3-7 (test-and-set, espera ocupada, semáforos).

**PCB** = `DescritorDeTarefa` (`gerenciador_tarefas.hpp:220-260`). Os campos:

- identificação, pai e filhos (a árvore de processos);
- estado e prioridades estática e dinâmica;
- quantums, preempções e trocas de contexto;
- tempos em execução, em espera de E/S e na fila de prontos;
- quotas.

**Estados:** Nova, Pronta, Execução, Espera, Bloqueada, Suspensa e Terminada.
As transições levam os nomes do slide: `criacao`, `dispatch`, `timerunout`,
`execucao->espera`, `wakeup`, `bloqueio`, `desbloqueio`, `suspensao`,
`retomada` e `termino` (`gerenciador_tarefas.cpp:145-161`).

A contabilidade de tempo é fechada **na saída de cada estado**
(`gerenciador_tarefas.cpp:302-360`). Por isso o perfil CPU-bound × I/O-bound é
**medido, e não declarado**: a tarefa é I/O-bound se a espera de E/S for pelo
menos 50% do seu tempo (`gerenciador_tarefas.cpp:215-223`).

**Não existe transição Espera → Execução.** `sairDeEspera` registra `WakeUp`
(para Pronta) e depois `Dispatch` (`gerenciador_tarefas.cpp:583-598`). Ao
mesmo tempo, aplica o envelhecimento: quem volta da E/S ganha +1 de prioridade
dinâmica, até 9.

**Semáforo** (`gerenciador_tarefas.cpp:57-81`) segue a definição de 09 p.6: se
S = 0, bloqueia; senão, S := S − 1. A implementação usa mutex e variável de
condição, **sem espera ocupada**. O semáforo é instrumentado: guarda o mínimo
observado e conta quantas vezes alguém dormiu nele.

```cpp
// src/nucleo/gerenciador_tarefas.cpp:63-69
if (valor_ == 0) {
    ++bloqueios_;
    ++esperando_;
    cv_.wait(trava, [this] { return valor_ > 0; });
    --esperando_;
}
--valor_;
```

**TravaDeGiro** (`gerenciador_tarefas.cpp:115-126`) é o test-and-set em laço
com `std::atomic_flag`. O contador `giros_` mede o processador queimado na
espera ocupada. Ela existe **só para comparação** e é usada apenas no teste
(`tests/teste_tarefas.cpp:249-271`). Em 03/11 o teste mostrou
`giros queimados na espera ocupada: 84067`; o número varia com a máquina.

**FilaLimitada** (`gerenciador_tarefas.hpp:108-168`) é o produtor/consumidor do
slide 08 p.21. São dois semáforos contadores, `vazias_` e `cheias_`, mais um
mutex. **Atenção:** essa classe só é exercitada no teste
(`tests/teste_tarefas.cpp:707`). Nenhum comando nem painel a usa; veja a seção
12.

O semáforo que o pool usa de verdade é outro: `vagas`. Ele é o "vazio" que
limita a capacidade da fila de prontos (`gerenciador_tarefas.cpp:257-259` e
`:741-749`).

**Pool de threads.** O laço do trabalhador fica em
`gerenciador_tarefas.cpp:497-511`. O corpo da tarefa roda **fora** do mutex
(`:434-446`); senão as tarefas se serializariam.

**Deadlock de pool no JOIN** (`gerenciador_tarefas.cpp:619-658`). Se o filho
ainda não foi despachado, o pai o executa **na própria thread**. Sem isso, o
último trabalhador livre ficaria esperando um filho que ninguém executaria.

**Modo monotarefa × multitarefa.** É o mesmo corpo e o mesmo trabalho; só muda
o paralelismo (`gerenciador_tarefas.cpp:729-739`). A ocupação é o tempo em
execução dividido pelo tempo de parede, limitada a 1
(`gerenciador_tarefas.cpp:915-931`). É a conta do slide 05 p.4.

**Limitações declaradas no próprio código** (`gerenciador_tarefas.cpp:27-37`):

- Suspensão, cancelamento e preempção são **cooperativos**. Acontecem quando a
  tarefa relata progresso, porque congelar uma thread de fora (`SuspendThread`)
  com travas na mão é inseguro.
- A preempção por quantum (20 ms) faz um `yield` real, mas **não salva
  contexto**: a tarefa volta na mesma thread.

**Testes:** `tests/teste_tarefas.cpp`, 18 casos. Cobrem transições na ordem,
EmEspera, FORK/JOIN, JOIN sem travar o pool, cancelamento, suspensão, perfil
medido, mono × multi e produtor/consumidor sem perder item. Em 03/11 o teste
imprimiu:

```
ocupacao monotarefa 31.9% x multitarefa 100.0%
gargalo: 83 bloqueios de produtor, 86 de consumidor
```

Os números variam a cada execução.

### 3.3 `GerenciadorDeTravas` — deadlock de verdade

**Arquivos:** `include/disco/nucleo/gerenciador_travas.hpp`,
`src/nucleo/gerenciador_travas.cpp`.
**Slides:** 09 p.11 (as quatro condições), 09 p.12-13 (prevenção),
09 p.17 (detecção), 09 p.18 (correção), 09 p.19-25 (redução de grafo).

**Recursos.** São recursos reais da edição de um arquivo: Volume(0),
TabelaDeArquivos(1), IndiceDeDiretorio(2), MapaDeOcupacao(3), AreaDeDados(4),
RegistroDeDesfazer(5) e CacheDeSetores(6). O valor do enum **é** a ordem total
(`gerenciador_travas.hpp:50-58`, `gerenciador_travas.cpp:61-65`).

**Grafo de alocação.** É bipartido, com a convenção do slide 09 p.19:

- seta que **sai** do recurso = alocado;
- seta que **chega** ao recurso = pedido.

O grafo é montado em `gerenciador_travas.cpp:244-301`. O pedido é registrado
**antes** de a tarefa dormir (`:592-595`), e por isso o impasse fica visível
enquanto acontece.

**Detecção** (`diagnosticar`, `gerenciador_travas.cpp:307-423`) tem três
passos:

1. **Busca de ciclo** em profundidade, com as cores branco, cinza e negro. Uma
   aresta de retorno fecha o ciclo.
2. **Redução de grafo**, como no slide: elimina, um por um, os nós que só têm
   setas saindo ou só setas chegando. O que sobra é irredutível, e é o impasse.

   O comentário em `:403-406` registra uma armadilha: um ciclo puro não reduz
   nenhum nó. O veredito vem de quem sobrou vivo, e não de a lista de passos
   estar vazia.
3. **As quatro condições de Coffman**, conferidas no estado atual, e não
   afirmadas (`conferirCoffman`, `:425-469`):
   - **exclusão mútua:** há um pedido incompatível com quem detém o recurso;
   - **posse e espera:** alguém detém um recurso e pede outro;
   - **não-preempção:** a posse é mais antiga que o pedido e continua lá;
   - **espera circular:** o ciclo encontrado.

**Prevenção por ordem total** (`conferirOrdemTotal`, `:198-215`). Pedir um
recurso de ordem **menor ou igual** à de um recurso já detido lança
`OrdemDeTravasViolada` na hora, antes de haver espera.

**Correção** (`corrigir`, `:471-525`). Escolhe a **vítima de menor custo**
entre as tarefas irredutíveis que estão esperando. O custo é
`recursos detidos × 10⁶ + tempo de posse`. A vítima tem as posses retiradas à
força, e `adquirir` confere a marca de vítima **antes** de conferir a
disponibilidade (`:600-619`), para que a vítima receba `ImpasseDetectado`.

```cpp
// src/nucleo/gerenciador_travas.cpp:517-521 — o trecho que o mutante apagou (seção 8.3)
for (const Recurso r : kRecursos) {
    TravaDeRecurso& t = estadoDe(r);
    std::erase_if(t.posses, [vitima](const Elo& p) { return p.tarefa == vitima; });
}
detidos.erase(vitima);
```

**Detecção periódica.** Uma thread roda a detecção a cada 250 ms e só corrige
quando alguma espera passou de 5 s (`:527-552`). O motivo é o aviso do slide
09 p.17: percorrer o grafo custa.

**Guarda RAII** (`:731-762`). A trava é liberada até se uma exceção escapar. É
o análogo, em modo usuário, de o núcleo recuperar os recursos de um processo
que morreu.

**Testes:** `tests/teste_travas.cpp`, 37 casos. Cobrem impasse de 2 e de 3
tarefas, vítima, detector periódico, prevenção e "a correção toma à força os
recursos da vítima de menor custo" (`:1370`).

**Verificado na prática:** `disco-cli travas` mostrou as quatro condições em
SIM e escolheu a vítima 102; `travas --prevencao` recusou a aquisição fora de
ordem (saídas no roteiro).

### 3.4 `Banqueiro`

**Arquivo:** `src/nucleo/banqueiro.cpp`. **Slides:** 09 p.15-16 e p.26-29.

- **Tabela dos exercícios:** P = processo, T = o que **tem**, M = o **máximo**
  declarado, saldo = M − T (`banqueiro.cpp:8-11`). Os campos são `possui`,
  `totalMaximo` e `aindaPodePedir()`.
- **Algoritmo de segurança** (`ehSeguro`, `banqueiro.cpp:86-118`). Procura
  repetidamente uma tarefa cujo saldo caiba no disponível. Supõe que ela
  termina e devolve **o que tem** (não o máximo). Se todas terminam, o estado é
  seguro, e a ordem encontrada é a **sequência segura**, a prova do veredito.
- **Pedido** (`pedir`, `:182-247`):
  - acima do máximo declarado: erro;
  - acima do disponível: espera;
  - senão, **supõe** o atendimento e avalia o estado resultante.

  A recusa com o recurso disponível é o "caráter conservativo" criticado no
  slide 09 p.16.
- **Testes:** `tests/teste_banqueiro.cpp`, 17 casos.

### 3.5 `EscalonadorDeCpu` — escalonamento de processos (slide 10)

**Arquivos:** `include/disco/nucleo/escalonador_cpu.hpp`,
`src/nucleo/escalonador_cpu.cpp`, comando `cpu` (`src/cli/comandos_cpu.cpp`),
painel `src/ui/painel_escalonador_cpu.cpp`. Entrou no `master` pelo merge
`1a18149`. **Slides:** 10 p.5-20; estados e transições do 07.

**Por que existe, se já havia o `EscalonadorDeIO`.** O escalonador de E/S
aplica as políticas do slide 10 a **requisições de disco**. O slide fala de
**processos** disputando **um** processador, cada um com chegada, rajadas de
CPU intercaladas com rajadas de E/S e prioridade. Este módulo resolve
exatamente isso.

**É uma simulação, de propósito.** O tempo é um contador inteiro (unidades de
tempo, u.t.), e nenhum processo do Windows é escalonado. É o único modo de o
resultado ser determinístico e conferível contra a conta feita à mão nos
exercícios. As convenções que mudam o resultado de um exercício estão fixadas
no comentário do cabeçalho:

- num mesmo instante entram na fila, nesta ordem, quem chega, quem volta da
  E/S e quem perdeu a CPU;
- empate: vence quem entrou primeiro na fila; preempção só por desigualdade
  **estrita**;
- prioridade: menor número = maior prioridade (`--maior-primeiro` inverte);
- troca de contexto custa zero por padrão (`--troca=N` muda), para os
  exercícios clássicos baterem;
- espera = turnaround − CPU − E/S; resposta = primeiro dispatch − chegada.

**Políticas:** FIFO, SJF e prioridade **não preemptivas**; SRTF, circular,
prioridade preemptiva, múltiplas filas e múltiplas filas com realimentação
**preemptivas** (`politicaDeCpuEhPreemptiva`). A função central é
`escalonarCpu` (`escalonador_cpu.cpp:540`); o Gantt em texto é `ganttEmTexto`
(`:550`); as cargas de demonstração (`exemplo`, `cpu-io`, `starvation`) estão em
`cargaDeDemonstracao` (`:709`).

**Prioridade dinâmica, nas duas formas do slide:** o acréscimo ao sair da
espera (`acrescimoAoSairDaEspera`, `--acrescimo=N`) e o envelhecimento
(`envelhecimento`, `--envelhecimento --intervalo=N`, aplicado em `:467`). Nas
filas realimentadas, quem esgota o quantum desce e quem sai para E/S antes do
fim sobe; `promocoes` e `rebaixamentos` contam as migrações.

**Saídas reais (10/11).** Na carga `exemplo`, `cpu --comparar` dá:

```
  politica               preem. turnaround   espera  resposta espera max trocas
  fifo                   nao         17.00    11.40     11.40        22      4
  sjf                    nao         13.80     8.20      8.20        17      4
  srtf                   sim         12.20     6.60      4.40        17      5
  circular               sim         18.60    13.00      6.00        14      8
```

O SRTF tem a menor média; o circular tem a pior média, mas a **menor espera
máxima**: justiça em troca de mudanças de contexto. Com a carga `starvation`
e prioridade não preemptiva, o processo `LOTE` espera 30 u.t. e só roda quando
a corrente de prioritários acaba; com `--envelhecimento --intervalo=3`, roda no
instante 9. Com `--troca=1`, quantum 1 dá 25 trocas e 52,8% de utilização, e
quantum 8 dá 5 trocas e 84,8%, mas a resposta média sobe de 3,6 para 13,0.

**A ponte com o programa real: `cpu <imagem> --medir`.** Três tarefas reais
(percorrer a tabela de arquivos, ler o primeiro cluster de cada arquivo,
calcular o CRC32 de blocos) são cronometradas por um decorador de dispositivo
(`DispositivoCronometrado`, `comandos_cpu.cpp:60`): o tempo dentro das leituras
é E/S, o tempo entre elas é CPU. As rajadas medidas são convertidas em u.t. e
reproduzidas no simulador. **A medição é ruidosa:** em quatro execuções, o
CRC32, escrito para ser o CPU-bound, deu 46,9%, 54,5%, 73,3% e 60,1% de E/S. A
imagem está no cache do Windows, e ler 4 MiB custa o mesmo que calcular. Além
disso, uma rajada abaixo de 1 u.t. vira 1 u.t. (a tarefa TABELA mediu 0,09 u.t.
de CPU e foi simulada com 4). A saída diz as duas coisas.

**Testes:** `tests/teste_escalonador_cpu.cpp`, 28 casos: um ou mais por
política, as convenções de empate e de chegada simultânea, quantum maior que
qualquer rajada degenerando em FIFO, starvation e o fim dela com
envelhecimento, custo de troca, CPU ociosa no Gantt, invariantes em todas as
políticas e cargas, leitura de carga em texto com erro por linha.

**GUI:** o painel foi conferido na tela em 10/11 e mostra o mesmo Gantt e as mesmas médias da CLI.

### 3.6 `DespachanteDeEventos` — o vetor de interrupção (slide 05)

**Arquivos:** `include/disco/nucleo/vetor_de_eventos.hpp` e
`src/nucleo/vetor_de_eventos.cpp` (camada 0);
`include/disco/dispositivo/dispositivo_observado.hpp` e
`src/dispositivo/dispositivo_observado.cpp` (camada 1);
`include/disco/arquivos/sondas_de_eventos.hpp` e
`src/arquivos/sondas_de_eventos.cpp` (camada 3); comando `eventos`
(`src/cli/comandos_eventos.cpp`). Entrou no `master` pelo merge `70c348b`.
**Slide:** 05 (interrupção × exceção, máscara, prioridade, vetor, os passos).

**O vetor.** Dez entradas, indexadas pelo número do evento (`TipoDeEvento`),
cada uma com classe, mascarabilidade, prioridade e a rotina (um objeto
função). `instalar` troca só a rotina: classe, máscara e prioridade são do
tipo, como no hardware.

| n | Evento | Classe | Mascarável | Prioridade |
|---|---|---|---|---:|
| 0-5 | falha de leitura, falha de escrita, violação de proteção, CRC32 da GPT, fixup, assinatura de boot | síncrono (exceção) | não | 5 a 13 |
| 6 | remoção do dispositivo | assíncrono | não (NMI) | 15 |
| 7 | Ctrl-Break | assíncrono | não (NMI) | 14 |
| 8 | Ctrl-C | assíncrono | sim | 8 |
| 9 | temporizador | assíncrono | sim | 4 |

**O despacho** (`sinalizar`, `vetor_de_eventos.cpp:218`; `atenderPendentes`,
`:256`):

- **síncrono** é despachado na hora, na thread que o causou;
- **assíncrono** fica **pendente** até a próxima "fronteira de instrução", que
  é `atenderPendentes`; ali, os pendentes saem do mais para o menos
  prioritário, e o empate se resolve pela chegada;
- um mascarável pode ser **adiado** (fica pendente e é contado) ou
  **descartado**; um não mascarável recusa a máscara e passa sempre;
- durante a rotina os mascaráveis ficam mascarados, e o passo 5 restaura a
  máscara anterior;
- `SecaoSemInterrupcoes` (`:475`) é o `CLI ... STI` do x86.

Cada despacho registra os **cinco passos** do slide com o que de fato
aconteceu: salva o contexto (nome da operação, unidade corrente, máscara);
identifica a origem; obtém `vetor[n]`; trata; restaura.

**Ctrl-C e Ctrl-Break do console.** `LigacaoDoConsole` (`:530`) instala uma
rotina por `SetConsoleCtrlHandler`: enquanto ela existe, Ctrl-C não mata o
processo, vira o evento 8. O Windows chama essa rotina numa **thread criada por
ele**, e por isso `sinalizar` aceita chamadas de qualquer thread; o atendimento
acontece na thread da operação, como a interrupção é atendida pela CPU que
executa o programa. Para os testes, `simularSinal` chama a mesma rotina sem
gerar um Ctrl-C de verdade, que atingiria todos os processos do console,
inclusive o `ctest`.

**A escrita interrompível** (`escreverComInterrupcoes`,
`dispositivo_observado.cpp:158`). É onde o mascaramento tem consequência:

- a escrita é feita em unidades, com uma fronteira entre elas, dentro de uma
  seção sem interrupções mascaráveis: um Ctrl-C **espera** a escrita terminar;
- o conteúdo anterior é guardado antes de começar; se chega um evento **não
  mascarável**, as unidades já gravadas são **desfeitas**, sem fronteira no
  meio do desfazer;
- a escrita termina inteira ou é desfeita inteira; o teste confere isso para
  todo ponto de injeção e todo evento.

Saída real de 10/11, sobre uma imagem de `criar-imagem` (SHA-256 original
`8316af1d…`):

```
eventos t.img --escrita --escrever=6000 -n 8 --byte=0x55 --injetar=ctrl-break@3
desfecho: desfeita  (3 de 8 unidades gravadas, 3 desfeitas)          SHA-256: 8316af1d... (código de saída 3)

eventos t.img --escrita --escrever=6000 -n 8 --byte=0x55 --injetar=ctrl-c@3
desfecho: concluida  (8 de 8 unidades gravadas, 0 desfeitas)         SHA-256: a7438966...
desfazer t.img --escrita --tudo                                      SHA-256: 8316af1d...
```

**O observador e as sondas.** `observarDispositivo`
(`dispositivo_observado.cpp:141`) é mais um decorador da camada 1: se uma
leitura ou escrita falha, sinaliza o evento e **relança a mesma exceção**, de
modo que quem chamava recebe exatamente o que recebia antes. As sondas
(`varrerComEventos`, `sondas_de_eventos.cpp:196`) chamam as mesmas funções que
a CLI e a GUI já chamam e transformam em eventos síncronos os defeitos que elas
já relatavam em `achados`: CRC da GPT, fixup de MFT e INDX, assinatura `55 AA`
ausente. Entre uma estrutura e a seguinte há uma fronteira: é ali que um
Ctrl-C encerra a varredura de forma limpa. `eventos --fabricar=crc-gpt
ruim.img` cria um alvo com o defeito, e `eventos ruim.img` mostra a exceção.

**Onde a analogia não vale** (fim de `vetor_de_eventos.hpp`):

- nada roda em modo núcleo nem toca o vetor real (a IDT);
- a fronteira de instrução é um ponto que a operação chama explicitamente:
  uma operação que nunca o chama nunca é interrompida, enquanto no hardware a
  verificação é automática;
- "salvar o contexto" é copiar o nome da operação, a unidade e a máscara; não
  há registradores de CPU;
- as exceções de estrutura são achados que o chamador já recupera (regra 4):
  sinalizá-las é observar, e não desviar o fluxo;
- a remoção do dispositivo só é percebida quando uma E/S falha com o código
  correspondente.

**Testes:** `tests/teste_eventos.cpp`, 40 casos, incluindo duas threads (o
Ctrl-C chega com a escrita parada no meio), meio removido durante a escrita
(o desfazer também falha e o relato diz), escrita recusada na metade por faixa
protegida e as sondas sobre GPT, MBR, FAT32 e NTFS com defeitos fabricados.

**Ctrl-C real.** Em 10/11 o Ctrl-C e o Ctrl-Break foram entregues **pelo Windows** a um `disco-cli eventos --escrever` rodando num console próprio: um programa auxiliar se ligou a esse console (`AttachConsole`) e gerou o evento com `GenerateConsoleCtrlEvent`, o mesmo evento que o console produz quando a tecla é apertada. O registro mostrou `CTRL_C_EVENT entregue pelo Windows`: o Ctrl-C ficou adiado e a escrita terminou (8 de 8 unidades); e `CTRL_BREAK_EVENT entregue pelo Windows`: a escrita foi abortada na unidade 2, as 2 unidades gravadas foram desfeitas e o SHA-256 da imagem ficou idêntico ao original. O erro 87 que os agentes tinham visto vinha de os terminais deles não terem console real.

**O que não foi verificado:** a remoção **física** de um pendrive durante a
escrita, exercitada só por injeção. Não há painel na GUI.

---

## 4. Camada 1 — dispositivo

### 4.1 `Dispositivo`, imagem e recorte de volume

**Arquivos:** `dispositivo.hpp`, `src/dispositivo/imagem.cpp`.

- **`DispositivoImagem`** (`imagem.cpp:27-116`). Usa `std::fstream` com um
  mutex: a posição corrente do arquivo é uma região crítica.
- **`criarImagem`** (`imagem.cpp:182-220`). Recusa sobrescrever um arquivo
  existente e usa `resize_file`.
- **`DispositivoDeVolume`** (`imagem.cpp:119-170`) é o **registrador base e
  limite** (slide 11 p.18, slide 12; proteção no slide 13 p.8-10):
  - `exigeSetoresValidos` confere o **limite**;
  - a leitura soma a **base**.

  É por isso que FAT32 e NTFS podem supor que o volume começa no LBA 0.

```cpp
// src/dispositivo/imagem.cpp:150-152
exigeSetoresValidos(inicio, quantidade);        // confere o LIMITE
exigeBufferDeSetores(destino.size(), quantidade);
disco_->lerSetores(base_ + inicio, quantidade, destino, prioridade);  // soma a BASE
```

### 4.2 Disco físico do Windows

**Arquivo:** `src/dispositivo/disco_fisico_windows.cpp`. **Slides:** 06 p.7-10
(instrução privilegiada, modo usuário × kernel, system call).

**Abertura.** `CreateFileW` sobre `\\.\PhysicalDriveN` com `GENERIC_READ` e
`FILE_SHARE_READ|FILE_SHARE_WRITE` (`:165-185`). Sem elevação, o Windows
devolve `ERROR_ACCESS_DENIED` e o programa acrescenta a explicação
(`:176-179`).

**Geometria.** Vem de `DeviceIoControl`:

- `IOCTL_DISK_GET_DRIVE_GEOMETRY_EX`, ou `IOCTL_DISK_GET_LENGTH_INFO` para um
  volume (`:123-161`);
- `IOCTL_STORAGE_QUERY_PROPERTY`, que dá o setor físico de 4096 bytes.

**Leitura síncrona.** `SetFilePointerEx` + `ReadFile` **sem `OVERLAPPED`**, num
laço que insiste até completar (`:204-228`). Não há E/S assíncrona no
programa.

**`listarDiscosDoSistema`** (`:391-424`):

- abre cada disco com **acesso zero**, que permite consultar geometria e modelo
  sem privilégio;
- descobre o disco do sistema por `IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS` sobre
  o volume da pasta do sistema.

**`processoElevado`** consulta `TokenElevation` (`:426-441`). Pertencer ao grupo
Administradores não basta: o token precisa estar elevado.

**Recusa do disco do sistema por identidade** (`abrirDiscoFisico`,
`:365-389`, desde o commit `b2ba751`). Antes da revisão de segurança, a recusa
comparava o **texto** do caminho com o do disco do sistema, e grafias como
`//./PhysicalDrive0`, o nome em minúsculas ou `\\.\C:` passavam. Agora a própria
camada 1, ao abrir para escrita, pergunta ao Windows **qual disco físico** é
aquele (`IOCTL_STORAGE_GET_DEVICE_NUMBER`) e compara com o número do disco do
sistema. Se não conseguir descobrir, recusa: na dúvida, o disco é tratado como
o do sistema. As conferências da CLI (`alvo.cpp`) e da GUI (`sessao.cpp`)
continuam lá, mas deixaram de ser a única barreira.

**Trava dos volumes para escrever** (`travarVolumesDoDisco`, `:175-240`, desde
01/12/2026). O Windows nega escrita crua em setores de um volume **montado**
(desde o Vista) e, num volume posto offline (`mountvol /p`), responde
`ERROR_NOT_READY`. Ao abrir um disco **para escrita**, a camada 1:

1. pergunta o número do disco (`IOCTL_STORAGE_GET_DEVICE_NUMBER`);
2. enumera os volumes do Windows (`FindFirstVolumeW`) e, para cada um, pergunta
   em que disco ele está (`IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS`);
3. trava cada volume daquele disco (`FSCTL_LOCK_VOLUME`, com até 10 tentativas
   de 200 ms, porque o Explorer e o antivírus abrem o volume por instantes) e o
   desmonta (`FSCTL_DISMOUNT_VOLUME`);
4. guarda os punhos dos volumes travados. A trava dura enquanto o disco estiver
   aberto, e o Windows remonta o volume no próximo acesso depois de fechar.

É **exclusão mútua** entre o editor e o driver de sistema de arquivos do
Windows sobre o mesmo recurso: enquanto um escreve abaixo do sistema de
arquivos, o outro não pode ter o volume em cache. Se um volume estiver em uso e
não travar, a abertura é recusada com a explicação. Na prática, a letra do
pendrive some do Explorer enquanto o disco está aberto para escrita. Esse
defeito só apareceu no hardware real: sem a trava, nenhuma escrita em pendrive
formatado funcionava.

**Verificado na prática** (01/12/2026, com elevação): leitura do disco do
sistema (GPT com os dois CRC32 conferindo, 6 partições, EFI e `C:` montados) e
leitura e escrita num pendrive e num VHD (seção 9). Sem elevação, a enumeração
funciona (`discos` lista o SSD de 238,47 GiB, setor 512/4096, "disco do
sistema"), e a leitura é recusada com código 2, "Access is denied. (erro 5)".

### 4.3 `CacheDeSetores` — o cache como memória virtual

**Arquivo:** `src/dispositivo/cache_setores.cpp`. **Slides:** 12 p.16-30;
02 p.16-18 (hierarquia); 15 p.23-24 (cache de disco, write-through).

**Correspondência literal** (`cache_setores.cpp:8-15`):

| Slide | Código |
|---|---|
| página | bloco de 8 setores (4 KiB) |
| moldura | `Quadro` |
| ETP | `MolduraDeCache`, com os bits de validade, modificação e referência |
| page fault | `faltas` |
| page in / page out | leitura do bloco / `escritasDeVolta` |
| working set | `blocosDistintosReferenciados` |

**Ciclo de uma consulta** (`residir`, `:202-241`):

- **Acerto:** liga o bit de referência, incrementa o contador do LFU e atualiza
  a marca de tempo do LRU.
- **Falta:** escolhe a vítima; se ela estava suja, grava (page out); depois lê
  o bloco (page in).

**Políticas** (`escolherVitima`, `:114-189`):

- **aleatória:** semente fixa, para o experimento ser repetível;
- **FIFO:** menor `ordemDeEntrada`;
- **LRU:** menor `ultimoAcesso`;
- **NRU:** 4 classes de (referenciado, modificado); limpa os bits quando todas
  as molduras estão referenciadas;
- **LFU:** menor contador;
- **segunda chance:** relógio com agulha.

**Escrita.** Write-through propaga só os setores pedidos; a política
"preguiçosa" grava na substituição ou em `sincronizar` (`:329-376`).

**Decisão de projeto: a ida ao meio acontece com o mutex na mão**
(`:17-22`). Isso serializa as faltas, mas impede duas molduras para a mesma
página.

**Testes:** `tests/teste_cache.cpp`, 14 casos. Incluem "FIFO e LRU escolhem
vítimas diferentes na mesma sequência" e o último bloco parcial.

### 4.4 `EscalonadorDeIO`

**Arquivo:** `src/dispositivo/escalonador_io.cpp`. **Slides:** 10 p.5
(turnaround), p.8 (FIFO), p.9 (SJF), p.11 (circular), p.17-20 (múltiplas filas
com e sem realimentação). SSTF, SCAN e C-SCAN **não estão nos slides**: são
extensão declarada.

**Como funciona.** `lerSetores` **não lê**. Ele cria uma `Requisicao`, põe na
fila e dorme numa variável de condição própria da requisição
(`:336-358`). Isso imita a system call que leva o processo de Execução a
Espera. Uma thread servidora tira a requisição da fila pela política,
contabiliza o salto do cabeçote e faz a E/S **fora** do mutex (`:360-464`).

**Escolha do próximo** (`escolherCandidato`, `:115-215`). É uma função só,
usada pelo escalonador real **e** pela simulação de `compararPoliticas`. Por
isso a tabela comparativa prova algo sobre o escalonador de verdade.

- **SJF:** o critério é o número de setores, que em E/S é conhecido de antemão.
- **Preemptivas** (circular, prioridade, múltiplas filas): fatiam a requisição
  pelo quantum em setores. Quem esgota o quantum volta ao fim da fila; nas
  filas realimentadas, ainda desce um nível (`:444-458`).
- **Envelhecimento:** a cada 3 preterimentos a prioridade sobe um nível
  (`:86`, `:326-332`). É o remédio contra starvation.

**Ressalva honesta.** Os tempos da tabela de `bench` vêm de um **modelo de
custo declarado** (`kMsPorSetorDeBusca`, `kMsPorSetorTransferido`, `:91-97`),
e não de cronômetro. A saída do comando avisa isso.

**Testes:** `tests/teste_escalonador.cpp`, 12 casos (FCFS, SSTF, SCAN, C-SCAN,
prioridade, quantum, SJF, várias servidoras).

### 4.5 `RegistroDeDesfazer` — journal e bits R/W por faixa

**Arquivo:** `src/dispositivo/registro_desfazer.cpp`. **Slides:** 16 p.21
(journaling); 13 p.10 e 15 p.16 (proteção leitura/gravação).

**Toda escrita** passa por `escreverSetores` (`:257-378`), em seis passos:

1. confere as faixas protegidas, com sobreposição parcial contando
   (`FaixaProtegida::contem`, `:55-64`);
2. lê o conteúdo **anterior**;
3. pede confirmação, se houver um `Confirmador` instalado;
4. **anota e salva** o registro num arquivo-texto legível (`ANOTACAO`, `LBA`,
   `ANTES`, `DEPOIS`, `FIM`, formato em `:21-40`) **antes** de gravar;
5. grava;
6. **relê e compara**.

**Por que anotar antes (write-ahead, commit `c3641ba`).** Até 05/11 a ordem
era gravar e depois anotar. Num disco físico o caminho padrão do registro era
`\\.\PhysicalDriveN.desfazer.txt`, que não é um arquivo: o registro falhava
**depois** que o disco já tinha mudado, e a edição ficava sem desfazer. Agora,
se o registro não puder ser salvo, a escrita não acontece
(`RegistroDeDesfazer::escreverSetores`, passo 4), e o registro de um disco
físico vai para `%ProgramData%\DiskEditor\PhysicalDriveN.desfazer.txt`, em qualquer grafia do caminho
(`caminhoPadraoDoRegistro`), numa pasta que só administradores gravam
(`pasta_protegida.cpp`, desde 01/12/2026; antes era `%LOCALAPPDATA%`). É o *write-ahead logging* do journal do NTFS
aplicado ao programa.

**Revisão de 10/11.** Uma revisão de bugs sobre esse código achou e corrigiu
quatro problemas, cada um com um caso em `teste_desfazer` que falha no código
anterior:

- se a gravação falha depois do passo 4, a anotação sai do registro, e o
  arquivo é apagado se ela era a única (antes, ficava uma anotação de uma
  escrita que não aconteceu);
- o limite de anotações só descarta a mais antiga **depois** de a escrita dar
  certo (antes, uma escrita que falhava levava junto o desfazer de uma escrita
  real);
- o registro de disco físico saiu da pasta atual, que pode não ser gravável
  quando a GUI é aberta por um atalho;
- **o desfazer confere o disco antes de restaurar** (abaixo).

**`desfazer`** vai direto ao dispositivo de baixo, sem passar pelas
proteções: restaurar uma faixa vital não pode ser recusado. Mas, antes, confere
que o disco ainda contém o "depois" da anotação; se não contém, lança
`EscritaNegada` (salvo com `forcar`, que a CLI expõe como `--forcar`). O
número `PhysicalDriveN` muda entre conexões: sem essa conferência, o registro
de um pendrive seria aplicado a outro pendrive que recebesse o mesmo número.
Quando a releitura do passo 6 diverge, a anotação passa a guardar como
"depois" o que o disco de fato contém, para que esse desfazer continue
possível.

**`desfazerTudo`** desfaz da mais recente para a mais antiga (`:476-491`).
Só essa ordem reconstrói o original quando duas escritas tocaram o mesmo setor.

**Quem declara as faixas vitais:**

- **FAT32** (`volume_fat32.cpp:730-747`): setor de boot, FSInfo, cópia do boot,
  FAT1 e FAT2.
- **NTFS** (`volume_ntfs.cpp:1123-1152`): boot, cópia do boot, `$MFT`,
  `$MFTMirr`, `$Bitmap` e `$LogFile`.
- **MBR e GPT** (`faixasDoParticionamento`, em `tabela_particoes.cpp`): setor 0,
  cabeçalho GPT, vetor de entradas e cópia de segurança. A **mesma lista** é
  aplicada pela GUI (`Sessao`) e pela CLI (`editar`, com ou sem `--particao`).
  Até 03/11 só a GUI a aplicava; veja a seção 12.

**Testes:** `tests/teste_desfazer.cpp`, 38 casos em 01/12 (os de write-ahead
entraram no commit `c3641ba`; os de gravação atômica, bloqueio e confirmação
no desfazer, em 01/12).

**Verificado na prática** sobre `.img`, num pendrive e num VHD: editar,
desfazer e conferir o SHA-256 idêntico ao original (seção 9). No pendrive e no
VHD o SHA-256 foi do **disco inteiro**.

### 4.6 Pasta protegida, SHA-256 e diário (01/12/2026)

Os três vieram das pendências P1 a P3 (`docs/PENDENCIAS.md`, com o
detalhamento e os testes).

**Pasta protegida** (`src/dispositivo/pasta_protegida.cpp`). A pergunta da
apresentação inicial foi: "e se alguém editar o `.desfazer.txt` à mão?". O
desfazer aplica ao disco o conteúdo desse arquivo e, por projeto, passa por
baixo das faixas vitais. No disco físico o registro ficava em
`%LOCALAPPDATA%`, que qualquer processo do usuário grava **sem** elevação, e
seria aplicado pelo editor elevado: um *confused deputy*. Agora:

- o registro de disco físico fica em
  `%ProgramData%\DiskEditor\PhysicalDriveN.desfazer.txt`;
- a pasta é criada com dono **Administradores** (S-1-5-32-544) e DACL
  **protegida**, sem herança, que só dá acesso a Administradores e SYSTEM. Uma
  entrada OWNER RIGHTS tira do dono o direito implícito de trocar as
  permissões;
- antes de ler e antes de gravar, o programa confere o dono, as entradas da
  DACL e se há ponto de reparse (*junction*). Uma pasta pré-criada por outro
  processo é **recusada, não consertada**;
- se o registro estiver ilegível ou desprotegido, o `RegistroDeDesfazer` fica
  **bloqueado** (`bloqueio()`): o alvo abre, mas toda escrita e todo desfazer
  são recusados, e o arquivo nunca é sobrescrito;
- o registro é gravado em `<registro>.novo`, conferido e trocado de uma vez por
  `rename`. Assim, disco cheio ou queda no meio não deixam um registro cortado.

É a **matriz de proteção** da unidade de memória (slide 13) aplicada aos
objetos do Windows: a ACL é a lista de controle de acesso por objeto, com
sujeito e direito. Conferido em hardware: a pasta e o registro saíram com dono
Administradores, e o grupo Usuários sem acesso.

**SHA-256** (`src/nucleo/sha256.cpp`, FIPS 180-4, sem biblioteca externa) e o
comando `hash <alvo> [--particao=N] [--lba=N] [-n setores]`. Ele lê direto do
meio físico, por baixo do cache. Serve de prova de que o disco "voltou ao
original": mudar um bit muda o resumo inteiro. O CRC32 da GPT não serve para
isso, porque é fácil fabricar outro conteúdo com o mesmo CRC. Conferido contra
os vetores do NIST e contra o `Get-FileHash` do PowerShell, inclusive nos 3,84
GiB do pendrive.

**Diário de operações** (`src/nucleo/diario.cpp`), em
`%LOCALAPPDATA%\DiskEditor\diskeditor.log`, o mesmo para a CLI e a GUI. Grava
uma linha por evento: abrir, recusa, escrita, desfazer, registro, hash,
eventos e erros da GUI. Rotaciona em 1 MiB. **Nunca grava conteúdo de setor**,
nem os bytes do `editar` ou o texto do `gravar` vindos da linha de comando.
Quebras de linha na mensagem viram espaço, para uma mensagem vinda do disco
não forjar uma linha do diário. `DISKEDITOR_DIARIO=0` desliga.

**Detecção de BitLocker.** O OEM `-FVE-FS-` ou o GUID do BitLocker nos offsets
160 e 424 marcam o volume como cifrado, e ele **não é montado**, com a
explicação. Essa detecção vem antes da FAT: o BitLocker To Go mantém uma FAT
plausível, a do volume de descoberta, que seria montada por engano.

---

## 5. Camada 2 — particionamento

### 5.1 MBR (`src/particao/mbr.cpp`)

**Slides:** 02 p.25 (boot/MBR); 16 p.18-19 (CHS, os 8,4 GB, 1024 cilindros);
14 p.23 (partição, minidisk, volume).

Cuidado com a sigla: em 02 p.12-14, "MBR" é o *Memory Buffer Register* do
ciclo de leitura, e não o Master Boot Record.

**Mapa do setor 0** (`mbr.cpp:10-25`):

| Offset | Tamanho | Conteúdo |
|---|---|---|
| 0x000 | 440 | código de boot |
| 0x1B8 | 4 | assinatura NT |
| 0x1BE | 4 × 16 | quatro entradas de partição |
| 0x1FE | 2 | `55 AA` |

Cada entrada tem: indicador `0x80`, CHS, tipo, CHS, LBA inicial e número de
setores.

**Comportamento:**

- **Sem `0x55AA`, não decodifica as entradas** (`:357-368`). Um "superfloppy"
  tem o BPB exatamente ali, e decodificar inventaria partições.
- **Confere o CHS** contra três geometrias clássicas e relata saturação
  `0xFEFFFF` (`:194-220`).
- **Cadeia estendida** (`percorreCadeiaEstendida`, `:247-334`). É uma lista
  encadeada de EBRs, com proteção contra ciclo e limite de 256 elos. A entrada
  0 é relativa ao **próprio EBR**; a entrada 1 é relativa ao **início da
  estendida**.
- **Os 440 bytes de boot são apenas copiados e exibidos.** Ficam em
  `codigoDeInicializacao` (`:352-354`) e o painel de partições mostra quantos
  são. **Não são desmontados.**

### 5.2 GPT (`src/particao/gpt.cpp`) — extensão declarada

A GPT não está nos slides. Entrou porque o disco do PC é GPT.

- **Cabeçalho no LBA 1.** Assinatura `EFI PART`, **CRC32 do cabeçalho**
  calculado com o próprio campo **zerado** (`:151-157`), e **CRC32 do vetor de
  entradas**. O vetor tem 128 entradas de 128 bytes, com GUID de tipo, GUID
  único, LBAs, atributos e nome UTF-16 de 36 unidades.
- **Cópia de segurança.** Fica no LBA alternativo (o último setor) e é
  comparada **byte a byte** com a primária (`:424-438`).
- **Qual tabela usar** (`:440-473`): a primária, se estiver boa; senão a cópia;
  senão a que for legível, com aviso.
- **Proteções:** teto de 4 MiB contra vetor absurdo (`:71-74`). Um GUID de tipo
  nulo é um slot vazio, e não uma partição.

### 5.3 Decisão de formato, palpite e lacunas (`src/particao/tabela_particoes.cpp`)

**`lerTabelaDeParticoes`** (`:288-352`) lê o MBR e só tenta a GPT quando:

- há protetor `0xEE`;
- não há assinatura;
- ou o MBR não descreve partição real.

O resultado pode ser `Mbr`, `Gpt`, `GptComMbrProtetor` ou `MbrHibrido`, este
com aviso.

**Palpite do sistema de arquivos** pelo conteúdo do setor de boot (`:122-145`):

- `NTFS    ` e `EXFAT   ` no offset 3;
- a mágica `0xEF53` do ext no offset 1080;
- a assinatura de swap;
- o BPB da FAT. FAT12 e FAT16 se separam pela **contagem de clusters**
  (`:103-119`), e não pela string `BS_FilSysType` (slide 16).

**Lacunas** (`:161-200`): setores fora de qualquer partição. São a
**fragmentação externa** do meio, o conceito do slide 11 aplicado ao disco.

**Alinhamento** a 2048 setores (1 MiB): `Particao::alinhadaEm`
(`tabela_particoes.hpp:94-96`), extensão ligada a flash e embarcados.

**Testes:** `teste_mbr.cpp` (18 casos em 01/12, com o superfloppy e o MBR
protetor de 0xFFFFFFFF setores) e `teste_gpt.cpp` (24, com o nome em ASCII), com
corrupções fabricadas: CRC errado, cópia divergente, cadeia circular, MBR
híbrido.

---

## 6. Camada 3 — sistemas de arquivos

### 6.1 A interface comum (`include/disco/arquivos/sistema_arquivos.hpp`)

`SistemaDeArquivos` responde às perguntas do **conceito** (`:13-19`):

| Pergunta | Método |
|---|---|
| Que arquivos há neste diretório? | `listar` |
| Onde está este caminho? | `localizar` |
| Que clusters ele ocupa, em ordem? | `faixasDe` |
| Qual o conteúdo? | `ler` |
| Este cluster está livre? | `clusterLivre` |
| Quanto espaço livre há, e como é anotado? | `espacoLivre` |
| De quem é este cluster? | `donoDoCluster` |
| Quais são os metadados? | `metadados` |
| O que não pode ser escrito? | `faixasVitais` |

- **Endereço lógico → físico:** `lbaDoCluster`, a conta do relocador da MMU.
- **Origem de cada entrada:** `EntradaDeDiretorio` guarda `origemLba` e
  `origemOffset`. É a prova de que a navegação veio do disco cru.
- **`escrever`** existe na interface. Escreve no lugar, sem mudar tamanho nem
  alocar, e é implementado e testado nos dois sistemas. **Nenhum comando ou
  painel o expõe ainda.**

**Montagem** (`src/arquivos/montagem.cpp:34-58`). Palpite pelo setor 0 do
volume; se falhar, tenta cada montador, e cada um recusa o que não é seu com
`ErroDeEstrutura`. É a rotina de montagem de um núcleo: "este volume é seu?".

### 6.2 FAT32 (`src/arquivos/fat32/`)

**Slides:** 16 p.6-20 (cluster, FAT, slack, FAT12/16/32, VFAT, cópia da FAT);
15 p.3-6 (espaço livre), p.11-13 (alocação encadeada); 14 p.26 (diretório como
tabela de símbolos).

**BPB por deslocamento explícito** (`bpb.cpp:81-115`). O **tipo de FAT** vem da
contagem de clusters (até 4084 é FAT12; até 65524, FAT16; acima, FAT32), e não
de `BS_FilSysType` (`bpb.cpp:17-22`).

**Endereço lógico → físico** (`volume_fat32.cpp:192-205`):

```cpp
return primeiroSetorDeDados + (cluster - 2) * setoresPorCluster;   // clusters 0 e 1 não têm dados
```

**A FAT encadeia clusters.** A entrada N da FAT contém o número do **próximo**
cluster:

- valores `≥ 0x0FFFFFF8` = fim de cadeia;
- `0x0FFFFFF7` = cluster defeituoso;
- `0` = livre.

Só 28 bits valem: a máscara `0x0FFFFFF` é aplicada em
`volume_fat32.cpp:262-265`. A FAT é lida sob demanda em blocos de 64 setores,
com um pequeno cache FIFO (`:226-266`).

**`cadeiaDe`** (`:276-323`) percorre a cadeia com um **conjunto de visitados**:
uma cadeia circular num volume corrompido travaria o programa. É o
"cross-linked" do chkdsk.

**`faixasDe`** (`:359-419`) agrupa os clusters contíguos em faixas.

- Uma faixa = contíguo.
- Várias faixas = fragmentado, cada uma um "extent".
- Para um arquivo **apagado**, a cadeia foi liberada; o programa presume
  clusters contíguos a partir do primeiro (`:365-389`), a técnica clássica de
  recuperação.

**Diretório** (`diretorio.cpp`). Entradas de 32 bytes:

- **Fim do diretório:** o primeiro `0x00` (`:290-298`).
- **Apagado:** primeiro byte `0xE5`. O primeiro caractere do nome está perdido
  para sempre, e o programa mostra `?` (`:98-101`).
- **Nome longo (VFAT):** entradas extras com atributo `0x0F`, em UTF-16, em
  **ordem inversa**, com 13 caracteres espalhados em três faixas
  (`:129-147`). São amarradas à entrada curta por uma **soma de verificação**
  dos 11 bytes do nome 8.3 (`:74-82`).
- **LFN órfão:** se a soma não fecha, o nome longo é descartado e relatado
  (`:336-380`).
- **Primeiro cluster** em duas metades de 16 bits, nos offsets 20 e 26: herança
  da FAT16.

**Espaço livre nas três representações do slide 15** (`espacoLivre`,
`:524-591`). A forma nativa é a lista encadeada (FAT + FSInfo). Na mesma
passada, o código converte para tabela de segmentos e compara com o
`FSI_Free_Count` (um cache que pode estar desatualizado).

**Dono do cluster** (`:604-662`). A FAT diz **se** o cluster está ocupado em
O(1). Dizer **por quem** exige varrer a árvore inteira: é o trabalho longo que
justifica a tarefa concorrente.

**Fábrica** (`fabrica.cpp`, usada por `criar-imagem`). Imagem de 64 MiB com MBR,
partição no LBA 2048, cluster de 512 B e 126 976 clusters. Contém, de
propósito:

- `RELATORI.TXT`, fragmentado em 12 faixas;
- um nome longo de 38 caracteres;
- `SEGREDO.TXT`, apagado;
- dois níveis de subdiretório.

**Testes:** `teste_fat32.cpp`, 27 casos.

### 6.3 NTFS (`src/arquivos/ntfs/`)

**Slides:** 16 p.21-22. Os slides citam journaling, compressão, criptografia,
quotas e "transforma cada cluster em partes de 512 bytes". **MFT, fixup e data
runs não aparecem nos slides**: são o aprofundamento necessário para ler o
`C:`.

**Ordem de montagem** (`volume_ntfs.cpp:8-23`). O setor de boot é a única
estrutura de posição fixa e dá o LCN do `$MFT`. O registro 0 descreve o próprio
`$MFT`, com seus data runs: é o problema do ovo e da galinha. Depois vêm o
registro 6 (`$Bitmap`) e o registro 5 (a raiz, com o índice `$I30`).

**Setor de boot** (`setor_de_boot.cpp`):

- "setores por cluster" acima de `0x80` é um **expoente** em complemento de
  dois (`:113-116`);
- o tamanho do registro MFT negativo também é expoente:
  `0xF6 = −10 → 2¹⁰ = 1024 bytes` (`:72-81`).

**Fixup** (`registro_mft.cpp:86-136`). O disco só garante atomicidade de **um
setor**; um registro de 1024 bytes ocupa dois. O NTFS salva os dois últimos
bytes de cada setor num vetor e grava ali o **número de sequência de
atualização**.

Na leitura:

- se o fim de um setor tem o número de sequência, o leitor restaura os bytes
  verdadeiros;
- se não tem, o setor veio de uma gravação anterior. É uma escrita rasgada
  (*torn write*), e o programa **relata e não restaura**.

Os blocos `INDX` usam o mesmo mecanismo.

**Atributos** (`atributos.cpp`):

- um arquivo é uma lista de atributos: `$STANDARD_INFORMATION`, `$FILE_NAME`,
  `$DATA`, `$INDEX_ROOT` e `$INDEX_ALLOCATION`;
- **residente** = o conteúdo mora dentro do registro e não ocupa cluster
  algum;
- um `$DATA` nomeado = fluxo alternativo (ADS).

**Data runs** (`data_runs.cpp:69-151`). É a alocação **indexada** em forma de
extents, em pares (comprimento, deslocamento):

- o nibble alto do cabeçalho é a largura do deslocamento; o baixo, a do
  comprimento;
- o deslocamento é **relativo ao run anterior e com sinal**, e por isso um
  arquivo pode "voltar" no disco;
- largura de deslocamento zero = **buraco esparso**.

**Índice `$I30`** (`indice.cpp`). Árvore B+ sobre `$FILE_NAME`. O VCN do nó
filho é contado em clusters ou em setores, conforme o bloco seja maior ou
menor que o cluster (`:24-28`).

**Compressão LZNT1.** Um arquivo comprimido é **reconhecido e a leitura
recusada** (`volume_ntfs.cpp:701-712`): nunca devolve bytes silenciosamente
errados. Um arquivo esparso devolve zeros no buraco. Um arquivo criptografado
(EFS) também é recusado.

**Fábrica NTFS** (`fabrica.cpp`, só para testes). Volume de 4 MiB com:

- um arquivo residente;
- um contíguo;
- um fragmentado com delta negativo;
- um esparso;
- um comprimido;
- um subdiretório;
- um apagado;
- o ADS `$BadClus:$Bad`.

**Testes:** `teste_ntfs.cpp`, 44 casos, todos sobre o volume fabricado. O NTFS
**nunca** foi lido num volume real.

### 6.4 Superbloco ext4 e o cartão SD do Raspberry Pi (slide 17)

**Arquivos:** `include/disco/arquivos/ext4.hpp`,
`src/arquivos/ext4/superbloco.cpp`; `include/disco/arquivos/raspberry.hpp`,
`src/arquivos/raspberry/fabrica_rpi.cpp`; comandos `imagem-rpi` e `superbloco`
(`src/cli/comandos_rpi.cpp`). Entrou no `master` pelo merge `dfee2ae`.

**Escopo declarado: só o superbloco.** O leitor identifica o sistema de
arquivos, decodifica os campos e confere a soma crc32c, mas **não** percorre
diretórios, não lê i-nodes e não segue extents. Por isso o ext4 **não**
implementa `SistemaDeArquivos`: fingir que implementa, devolvendo listas
vazias, seria pior do que dizer que não. `ls` numa partição ext recusa e
aponta o comando `superbloco`.

Três particularidades que valem a explicação:

- o superbloco fica no **byte 1024** do volume, qualquer que seja o bloco (os
  primeiros 1024 bytes ficam livres para um setor de boot de outro sistema);
- o tamanho do bloco não é gravado, grava-se o **expoente**:
  `bloco = 2^(10 + s_log_block_size)`;
- as características vêm em **três máscaras**: `compat` (quem não conhece pode
  ignorar), `incompat` (quem não conhece **não pode montar**) e `ro_compat`
  (quem não conhece só monta para leitura). ext2, ext3 e ext4 têm a mesma
  mágica `0xEF53`; o programa decide a variante pelas características
  (`SuperblocoExt4::variante`): qualquer bit `incompat` ou `ro_compat` que o
  ext3 não conhece faz do volume um ext4.

**Conferido contra um superbloco real.** `tests/teste_ext4.cpp` guarda os 1024
bytes que o `mke2fs` 1.47.0 (e2fsprogs, Ubuntu no WSL) gravou com as opções do
Raspberry Pi OS, e os valores esperados são os que o `dumpe2fs -h` imprimiu,
inclusive a soma de verificação. Essa conferência no WSL foi feita por quem
desenvolveu a frente e não foi repetida.

**O cartão sem hardware.** O projeto não tem um Raspberry Pi. `imagem-rpi`
**gera**, pela camada 1, o *layout* que o **pi-gen** (o gerador oficial das
imagens) grava no cartão:

- MBR, com os 4 primeiros bytes do setor 0 sendo o stub `fa f4 eb fd`;
- partição 1, `bootfs`: FAT32 com cluster de 1 setor, tipo `0x0C`;
- partição 2, `rootfs`: ext4 sem `64bit` e sem `huge_file`, tipo `0x83`.

**Alinhamento de 8 MiB.** O pi-gen alinha as partições a 8 MiB desde o commit
`f621f9e` dele (12/03/2025); antes eram 4 MiB, e a `bootfs` começava no LBA
8192. A fábrica usa 8 MiB e aceita `--alinhamento=4`. Conferido em 10/11:

```
imagem-rpi rpi.img                   bootfs no LBA 16384, rootfs no LBA 114688
imagem-rpi rpi4.img --alinhamento=4  bootfs no LBA 8192,  rootfs no LBA 106496
particoes rpi.img --detalhe          maior alinhamento ......... 8 MiB
particoes rpi4.img --detalhe         maior alinhamento ......... 4 MiB
particoes demo.img --detalhe         maior alinhamento ......... 1 MiB
```

A linha "maior alinhamento" entrou no commit `317f99a`; antes, `particoes`
só informava o alinhamento a 1 MiB.

**PARTUUID.** O Linux acha a raiz por `root=PARTUUID=...` no `cmdline.txt`. Num
disco MBR, o PARTUUID é a **assinatura de disco** do MBR (4 bytes no offset
440, lidos como inteiro little-endian) em hexadecimal, mais `-01` ou `-02`
(`partuuidMbr`). Na imagem, os bytes no offset 440 são `e4 91 3a 5c`, e o
`cmdline.txt` gravado na `bootfs` diz `root=PARTUUID=5c3a91e4-02`, coerente
(`disco-cli cat rpi.img \cmdline.txt --particao=1`).

**O que é real e o que é fictício**, como a própria saída declara: o layout, o
alinhamento e o PARTUUID seguem o pi-gen; `start4.elf`, `fixup4.dat`,
`kernel8.img` e o `.dtb` são **stubs de texto** (os originais são firmware
proprietário); do ext4 **só existe o superbloco**, e por isso **a imagem não
monta no Linux**. A FAT32 gerada **não** passou por `fsck` externo.

**Testes:** `teste_ext4` (14 casos) e `teste_rpi` (14 casos, a imagem lida pelos
leitores do próprio projeto).

---

## 7. Camada 4 — apresentação

### 7.1 CLI (`src/cli/`)

**Forma dos comandos:** `disco-cli <comando> <alvo> [args] [--opções]`.

- **Registro dos comandos:** cada arquivo registra os seus comandos com um
  `RegistraComando` estático.
- **Erros:** toda exceção sai como `erro: ...`, com código 2
  (`main.cpp:197-204`).

**`abrirAlvo`** (`alvo.cpp:34-92`):

- decide entre disco físico (`\\.\`) e imagem;
- **recusa escrita no disco do sistema antes de abrir** (e a camada 1 repete a
  conferência por identidade, seção 4.2);
- traduz `--cache`, `--substituicao`, `--escalonador` e `--quantum` para a
  pilha.

**`montarDaLinhaDeComando`** (`alvo.cpp:94-159`) recorta a partição pedida por
`--particao=N` e registra as faixas vitais do sistema de arquivos, transladadas
para o LBA do **disco**.

**Cuidado na demonstração com o LBA:**

- `clusters`, `ls` e `volume` mostram LBA **do volume**;
- `hex` e `editar` usam LBA **do disco**.

Na imagem de demonstração, disco = volume + 2048. Exemplo: o cluster 4 de
`RELATORI.TXT` está no LBA 2050 do volume, que é o LBA 4098 do disco.

**`editar`** (`comandos_editar.cpp:181-308`). Antes de gravar, o comando:

- exige `--escrita` (sem ela, código 2);
- confere a proteção **antes** de pedir confirmação (código 3 se for faixa
  vital);
- mostra só as linhas alteradas, com `^^` sob os bytes;
- pede `[s/N]` (ou aceita `--sim`).

Depois de gravar, relê o meio **por baixo do cache**. O journal de uma imagem
fica em `<alvo>.desfazer.txt`; o de um disco físico, na pasta protegida
(seção 4.6).

**`gravar`** (`comandos_editar.cpp`, 01/12) escreve num **arquivo** pelo
caminho, no lugar:

```
disco-cli gravar demo.img \LEIAME.TXT --texto="novo" --particao=1 --escrita
```

O sistema de arquivos traduz o offset do arquivo para clusters e LBAs, e a
escrita desce pela mesma pilha e pelo mesmo journal do `editar`. A escrita é
**no lugar**: o tamanho do arquivo e a cadeia de clusters não mudam. O que
passa do tamanho cai no **slack** do último cluster: o `cat` não mostra, e o
`buscar` acha. O comando sugere desfazer por `--id=N`, e não `--tudo`, que
desfaria também escritas antigas sem relação.

**`buscar`** (`comandos_buscar.cpp` e `src/dispositivo/busca.cpp`, 01/12)
procura bytes em hexadecimal ou `--texto=` (ASCII, ou UTF-16LE com `--utf16`,
que é como FAT e NTFS guardam nomes longos) **nos setores**, sem montar nada.
Acha também o que o sistema de arquivos não mostra. Com `--particao`, cada
achado diz de quem é o setor: de qual arquivo, se está **livre** (resto de
arquivo apagado) ou se pertence a uma estrutura (FAT, MFT, diretório). Lê em
blocos e confere a fronteira entre blocos, para não perder uma ocorrência
cortada ao meio. Código de saída 0 se achou e 1 se não achou, como o `grep`.
Numa partição grande, use `--max=N`: a busca para no limite (no pendrive de 4
GB, `--max=1` leva 1 s; a varredura inteira, ~5 min em USB 2.0).

**`registro`** lista as anotações do journal (LBA, bytes alterados, se a
releitura conferiu, se já foi desfeita) e, relendo o disco agora, o estado
atual de cada uma. Por exemplo: "o disco esta como antes da escrita
(desfeita)".

**`desfazer`** (`:314-421`):

- recusa desfazer se o disco mudou desde a escrita, a menos que se use
  `--forcar`;
- confere byte a byte depois de restaurar.

### 7.2 GUI (`src/ui/`)

- **Janela:** Win32 + OpenGL 3 com painéis ancoráveis (`aplicativo.cpp`).
- **Quatorze painéis:** dispositivo, partições, navegação, clusters, mapa,
  hexadecimal, cache, escalonador, escalonador de CPU, tarefas, travas, desfazer,
  vetor de eventos e ajuda. O de CPU (`painel_escalonador_cpu.cpp`) foi aberto na tela em 10/11:
  o Gantt e a tabela batem com `cpu` na CLI. O do vetor de eventos
  (`painel_eventos.cpp`) foi aberto na tela em 01/12: a demonstração dá a
  mesma ordem de atendimento da CLI.
- **`Sessao`** (`sessao.cpp`) é o estado compartilhado. Ao trocar de alvo,
  **cancela e espera** as tarefas antes de destruir o dispositivo
  (`:7-15`), para evitar uso de memória liberada.
- **Editor hexadecimal** (`painel_hexadecimal.cpp:380-407`) é o único painel
  que escreve. Agrupa as alterações por setor e grava pela pilha (`topo`), com
  um popup próprio de confirmação.
- **Abertura pela linha de comando:** `diskeditor.exe demo.img` abre o alvo em
  somente leitura (`aplicativo.cpp:463`).
- **Privilégio:** o manifesto é `asInvoker`, e a GUI **não** pede elevação. A
  barra de estado mostra `usuario comum` ou `administrador`. Para abrir um
  disco físico, é preciso executar como administrador.
- **Escrita em disco físico:** a caixa **liberar escrita** do painel
  Dispositivo vale para o próximo **abrir**. O disco do sistema abre sempre só
  para leitura, com aviso. Ao abrir para escrita, os volumes do disco são
  travados (seção 4.2).
- **Desfazer com confirmação:** "desfazer a ultima" e "desfazer pelo id" abrem
  o modal **confirmar desfazer**, com as linhas "no disco agora" × "volta do
  registro". O botão **restaurar** fica desabilitado se o disco não confere
  mais com o "depois".
- **Verificado na tela:** os doze painéis originais (commit `e2d8645` e
  `PROJETO_DISKEDITOR.md` §9.1), o de CPU (10/11), o de eventos e o modal de
  desfazer (01/12), todos sobre `.img`.
- **Verificado no disco físico** (01/12, 14/14): `tests/gui/teste_gui_disco_fisico.cpp`
  compila a **mesma** `Sessao` e executa o mesmo código de cada botão: abrir
  com escrita, montar, "gravar no disco", gravação na FAT1 e no setor 0
  recusada, modal de desfazer, restaurar, disco do sistema só para leitura. Os
  cliques não podem ser automatizados porque o Windows (UIPI) não deixa um
  processo sem elevação mandar entrada para uma janela elevada. Roda por
  `scripts/teste-gui-disco-fisico.ps1` e não entra no `ctest`.
- **Roteiro da demonstração na tela:** `docs/ROTEIRO_DEMONSTRACAO_GUI.md`.

### 7.3 Modo didático (`src/didatico/`)

São 117 `Topico`s em 17 unidades: 106 dos slides e 11 de extensão. Cada um
liga o **conceito do slide**, a **estrutura real** e o **comando que mede**. A
procedência é marcada como "slide" ou "extensão" (`didatico.hpp:17-23`).

As 10 extensões são: escalonamento de disco, RAID, seek e latência, algoritmo
ótimo, GPT, alinhamento, UEFI, wear leveling, PARTUUID e superbloco ext4.

Em 10/11 (commit `aa87294`) três unidades foram religadas aos módulos novos:
o slide 05 ganhou cinco tópicos de interrupção (comando `eventos`); os tópicos
do slide 10 passaram a apontar para o comando `cpu` (o escalonador de E/S
ficou como segunda aplicação), com um tópico novo de preemptivo × não
preemptivo; e os do slide 17 passaram a usar a imagem do cartão do Pi.

Comandos: `disco-cli didatico --ementa`, `didatico <id>` e
`didatico --unidade=N`.

---

## 8. Como o projeto é testado

### 8.1 Sem framework, com estruturas fabricadas

`tests/prova.hpp` define `PROVA("nome") { CONFERE(...) }`. Uma falha não
interrompe os demais casos, e o executável devolve 0 se tudo passou, que é o
que o `ctest` observa. O arquivo temporário leva o PID no nome
(`prova.hpp:37-55`), para `ctest -j` não misturar arquivos.

Contagem por executável, conferida em 10/11/2026 no commit `317f99a`
(linha `OK  N casos` de cada um):

| Executável | Casos | | Executável | Casos |
|---|---:|---|---|---:|
| `teste_bytes` | 8 | | `teste_mbr` | 15 |
| `teste_tarefas` | 18 | | `teste_gpt` | 23 |
| `teste_travas` | 37 | | `teste_fat32` | 27 |
| `teste_banqueiro` | 17 | | `teste_ntfs` | 44 |
| `teste_escalonador_cpu` | 28 | | `teste_ext4` | 15 |
| `teste_eventos` | 40 | | `teste_rpi` | 14 |
| `teste_cache` | 14 | | `teste_seguranca` | 10 |
| `teste_escalonador` | 12 | | `teste_fuzz` | 3 |
| `teste_desfazer` | 35 | | **Total** | **360** |

**Em 01/12/2026** (contagem refeita rodando cada executável, 437 casos em 22):

| Executável | Casos | | Executável | Casos |
|---|---:|---|---|---:|
| `teste_bytes` | 8 | | `teste_mbr` | 18 |
| `teste_tarefas` | 19 | | `teste_gpt` | 24 |
| `teste_travas` | 37 | | `teste_fat32` | 27 |
| `teste_banqueiro` | 17 | | `teste_ntfs` | 44 |
| `teste_escalonador_cpu` | 28 | | `teste_ext4` | 15 |
| `teste_eventos` | 40 | | `teste_rpi` | 14 |
| `teste_cache` | 14 | | `teste_seguranca` | 10 |
| `teste_escalonador` | 12 | | `teste_fuzz` | 3 |
| `teste_desfazer` | 38 | | `teste_cripto` (SHA-256, BitLocker) | 11 |
| `teste_busca` | 12 | | `teste_diario` | 6 |
| `teste_pasta_protegida` | 14 | | `teste_cli` (o `disco-cli` de fora) | 26 |
| | | | **Total** | **437** |

Fora do `ctest` fica `teste_gui_disco_fisico` (`tests/gui/`), que exige
administrador e um disco de teste (seção 7.2).

O `teste_fuzz` tem 3 casos `PROVA`, mas o do meio percorre 3000 imagens
mutadas (seção 8.4). Os 17 passaram em 10/11 com `ctest` sequencial, e os 22
em 01/12. A
repetição com `ctest -j 8` dez vezes seguidas foi feita em 03/11, sobre os 245
casos de então, e refeita em 01/12 sobre os 403 (21 executáveis): dez rodadas,
nenhuma falha.

### 8.2 As fábricas conferem o leitor

A imagem FAT32 e o volume NTFS são **escritos byte a byte** pelo próprio
projeto e lidos pelo próprio leitor. Um erro de interpretação aparece como
divergência entre os dois caminhos.

O risco que sobra: escritor e leitor podem compartilhar o **mesmo** mal-entendido
da especificação. Por isso a leitura de um volume real formatado pelo Windows
ainda é necessária.

### 8.3 Teste de mutação e o incidente do mutante commitado

**Teste de mutação** é testar os testes:

1. introduz-se de propósito um defeito pequeno no código (o **mutante**), por
   exemplo trocar `>=` por `>` ou apagar uma linha virando `(void)x;`;
2. roda-se a suíte;
3. se algum teste falha, o mutante foi **morto**. Se todos passam, ele
   **sobreviveu**: existe um comportamento que nenhum teste observa.

Um mutante sobrevivente é um buraco de cobertura, e a correção é escrever um
caso que o mate.

**O incidente** (commits `a70d3a9` e `5c34042`, registrado em `ARQUITETURA.md`
§4.1):

- **O que houve.** Durante uma varredura de mutação em
  `gerenciador_travas.cpp`, um `git add -A` commitou a cópia de trabalho com o
  mutante aplicado. Em `Impl::corrigir`, o `std::erase_if` que retira as posses
  da vítima estava trocado por `(void)t;`. A correção de impasse escolhia a
  vítima, anunciava a correção e **não liberava nada**.
- **Como foi pego.** O `git diff --stat` não fechava com o esperado.
- **Como foi confirmado.** Compilando a versão do HEAD, o caso "a correção toma
  à força os recursos da vítima de menor custo" (`teste_travas.cpp:1370`)
  **falhava**, enquanto a cópia de trabalho passava os 33 casos.
- **Lição 1:** a suíte pegava o defeito; o que falhou foi o versionamento.
- **Lição 2:** com trabalho em paralelo, commitar por caminho explícito, nunca
  `git add -A`.

**A varredura de 03/11** (refeita do zero, numa *worktree* separada, para que
nenhum mutante pudesse vazar para a cópia de trabalho):

- **48 mutantes** em `gerenciador_travas.cpp`, mais uma combinação de dois.
- **Primeira passada:** 36 mortos, 12 sobreviventes.
- **Quatro buracos reais**, cada um coberto por um caso novo em
  `teste_travas.cpp`:
  - o detector periódico corrigir **antes** do limite de espera (`>=` virando `<`);
  - a redução de grafo fazer **uma passada só**, ou contar setas de nós já
    reduzidos: falta uma corrente que exija várias passadas;
  - a exclusão mútua com `||` virando `&&`: um leitor barrado por um escritor;
  - a combinação de dois mutantes na condição de posse e espera.
- **Reverificação:** os mutantes foram reaplicados contra os casos novos, e cada
  um **morre** no caso escrito para ele. O mutante do incidente continua morto.
- **Equivalentes**, que não mudam nenhum comportamento observável:
  - não marcar o nó como "negro" na busca em profundidade (só fica mais lenta);
  - o filtro `interessa` de Coffman e a marcação incondicional de exclusão mútua
    (dentro de um ciclo, as três condições já são verdadeiras);
  - aceitar como vítima quem não espera (toda tarefa irredutível espera);
  - não contar `impassesCorrigidos` (contador escrito e **nunca lido**);
  - as duas metades da combinação de posse e espera, cada uma sozinha.
- **Não testável de forma determinística:** não apagar `detidos` da vítima. Só
  se observa na janela entre a correção e o despertar da vítima.

### 8.4 Revisão de segurança: "a imagem é maliciosa" (commit `b2ba751`)

O programa interpreta bytes que vêm de fora: uma imagem baixada, um pendrive
de procedência desconhecida, um disco com setores corrompidos. Os testes das
seções anteriores provam que a estrutura **correta** é lida corretamente. A
revisão prova a outra metade da regra 4: diante de bytes **errados** o
programa recusa com mensagem, e nunca cai, trava, pede memória absurda porque
um campo forjado mandou, nem deixa escapar exceção que não seja recusa.

**O fuzzer** (`tests/teste_fuzz.cpp`). Parte de quatro imagens-base das
fábricas do projeto (FAT32 com MBR; NTFS sem particionamento; MBR com cadeia
estendida e NTFS; GPT com NTFS) e aplica de 1 a 12 mutações concentradas nas
estruturas. O operador `new` desse executável recusa alocação acima de 256 MiB,
o que transforma "tentaria alocar 4 TiB" numa falha observável. A semente é
fixa, e um caso pode ser reproduzido sozinho pela variável `DISCO_FUZZ_CASO`.
Execução de 10/11:

```
fuzz: 3000 casos, semente 0x5EC0D15C, 8.5 s; 140008 etapas, 3643 recusas,
      2800 montagens, 2857 particoes, 23966 leituras de arquivo, 0 falhas
```

**Os defeitos**, cada um com um caso em `tests/teste_seguranca.cpp`:

| Camada | Entrada forjada | Consequência antes da correção |
|---|---|---|
| 1 | pedido de leitura fora do meio | `Dispositivo::ler` alocava o buffer **antes** de conferir os limites: um campo forjado alocava gigabytes |
| 1 | `offset + tamanho` em `lerFaixa`/`escreverFaixa` | conferência de estouro de 64 bits acrescentada; o caso é guarda de regressão e já passava |
| 1 | caminho do disco do sistema em outra grafia | a escrita passava pela comparação de texto (seção 4.2) |
| 3, NTFS | registro MFT de 2³⁰ bytes no setor de boot | alocação absurda; agora registro e bloco de índice vão até 64 KiB |
| 3, NTFS | tamanho de cluster que estoura 32 bits | o cluster virava zero; agora vai até 2 MiB |
| 3, NTFS | bloco de índice de tamanho zero | o fluxo de índice inteiro era lido |
| 3, NTFS | soma de deslocamentos de data runs | estouro de `int64` |
| 3, FAT32 | posição da área de dados além de 32 bits | estouro na conta do LBA |
| 3, FAT32 | diretório com entradas cruzadas na mesma cadeia | listagem O(n²), 203 s no caso de teste; agora linear, 0,05 s |
| 2, GPT | posição do vetor de entradas e da cópia | as faixas protegidas não seguiam o que o cabeçalho declara |

São dez casos para nove defeitos: o de `lerFaixa` é guarda de regressão. A
mensagem do commit lista ainda `$MFT` e `$Bitmap` limitados ao tamanho do
dispositivo e `$ATTRIBUTE_LIST` não residente de tamanho implausível ignorado.
Segundo a mesma mensagem, 8 casos falhavam no código anterior; essa
conferência é do autor da revisão e não foi repetida aqui. Em 10/11 os 10 casos
passaram, e o do diretório cruzado imprimiu
`listar \BOMBA: 96000 entradas em 0.10 s`.

**Limite:** o superbloco ext4, que entrou no mesmo dia, não está entre as
imagens-base do fuzzer.

---

## 9. O que foi verificado na prática, e o que não foi

| Afirmação | Situação |
|---|---|
| 437 casos passam (22 executáveis) | **Verificado** (01/12/2026, `ctest` sequencial, com busca, `gravar` e o painel de eventos; 360 em 17 até 10/11) |
| A suíte estável sob `ctest -j 8`, dez rodadas | **Verificado em 01/12**, com 403 casos em 21 executáveis: 10 de 10 rodadas sem falha (antes, em 03/11, com 245) |
| Imagem FAT32 da fábrica lida pelo leitor (partições, lacuna de 1 MiB, `?EGREDO.TXT`, nome longo, 12 faixas, espaço livre) | **Verificado** em `.img` |
| Ciclo `editar` → `desfazer` com SHA-256 idêntico | **Verificado** em `.img`. Em 03/11: original `8316AF1D…E853`, editado `F08A0516…C235`, desfeito `8316AF1D…E853` |
| Recusa sem `--escrita` (código 2) e na faixa vital (código 3) | **Verificado** em `.img` |
| Impasse com as quatro condições e prevenção recusando a ordem errada | **Verificado** (`travas`, `travas --prevencao`) |
| Enumeração de discos sem privilégio | **Verificado** no PC real |
| Leitura de setor recusada sem elevação | **Verificado** (`PROJETO_DISKEDITOR.md` §9.1, e de novo em 10/11: "Access is denied. (erro 5)", código 2) |
| GUI aberta e funcional, doze painéis originais | **Verificado na tela** (commit `e2d8645`) |
| Painel "Escalonador de CPU" | **Verificado na tela** (10/11): Gantt P1..P5 em 0, 8, 12, 21, 26, 28 e médias 17,00 / 11,40, iguais à CLI. A primeira abertura revelou um defeito (o painel abria com ~30 px de largura, por não estar no arranjo padrão), corrigido |
| Journal da GUI gravado em arquivo | **Verificado na tela** (10/11): byte do LBA 3000 editado e gravado pela GUI, janela fechada e reaberta, "desfazer a última" no painel, SHA-256 da imagem idêntico ao original |
| Escalonamento de CPU: `cpu --comparar`, starvation com e sem envelhecimento, `cpu-io` | **Verificado** na CLI (10/11) |
| `cpu --medir` separando CPU-bound de I/O-bound | **Ruidoso**: o CRC32 deu 46,9%, 54,5%, 73,3% e 60,1% de E/S em quatro execuções |
| Vetor de eventos: `eventos`, `--demonstrar`, escrita interrompível com Ctrl-Break (desfeita) e com Ctrl-C (adiado, depois `desfazer --tudo`), SHA-256 original de volta | **Verificado** na CLI (10/11), **por injeção** (`--injetar`) |
| Ctrl-C e Ctrl-Break reais entregues pelo Windows | **Verificado** (10/11): `CTRL_C_EVENT` adiado e a escrita concluída; `CTRL_BREAK_EVENT` abortou e desfez, SHA-256 original. Entregues por `GenerateConsoleCtrlEvent` a um console próprio, não por tecla física |
| Remoção física do dispositivo durante uma operação | **Só simulada**, por injeção |
| Imagem do cartão do Pi: bootfs no LBA 16384, `particoes --detalhe` com "maior alinhamento 8 MiB" (4 MiB com `--alinhamento=4`), PARTUUID coerente com o `cmdline.txt`, crc32c do superbloco | **Verificado** na CLI (10/11) |
| Leitor de superbloco contra `mke2fs`, `dumpe2fs` e `blkid` reais | **Verificado no WSL** por quem desenvolveu a frente (commit `7de9e59`); não repetido |
| A imagem do Pi montar no Linux | **Não monta**, por construção: do ext4 só existe o superbloco |
| FAT32 da imagem do Pi por `fsck` externo | **Não feito** |
| Fuzzer: 3000 imagens mutadas, 0 falhas | **Verificado** (10/11); os 80 000 casos citados no commit `b2ba751` não foram repetidos |
| NTFS | **Verificado em volumes do Windows** (01/12/2026): o pendrive formatado em NTFS sobre MBR e GPT e o `C:` deste PC; antes, só o volume fabricado dos testes |
| GPT | **Verificado em GPTs do Windows** (01/12/2026): o pendrive em GPT e o disco do sistema, com os dois CRC32 conferindo; antes, só GPTs fabricadas |
| Ler a GPT, a partição EFI e o `C:` deste PC | **Verificado** (01/12/2026, somente leitura): GPT com os dois CRC32 conferindo, 6 partições, EFI (FAT32) e `C:` (NTFS, 216,77 GiB) montados e listados |
| Escrever em pendrive | **Verificado em pendrive real** (01/12/2026, Kingston DataTraveler 3,84 GiB, formatado pelo próprio Windows): FAT32 e NTFS, em MBR e em GPT - leitura, busca, recusas (setor 0, setor de boot, FAT1), editar → desfazer com SHA-256 idêntico, registro de desfazer com dono Administradores; exFAT e FAT16 reconhecidos e recusados com explicação. 52/52 em `teste-formatos.ps1` |
| Escrever num VHD | **Verificado** (01/12/2026): VHD de 256 MiB formatado em FAT32 pelo Windows; recusas e editar → desfazer com o SHA-256 do disco inteiro idêntico (`A273D597…DBA3E5`) |
| SHA-256 do pendrive inteiro | **Verificado** (01/12/2026): os 3,84 GiB, `5708BC9A…43880370` antes = depois do desfazer, PowerShell e `hash` concordando |
| A GUI escrevendo no disco físico | **Verificado** (01/12/2026), pela `Sessao` e sem cliques (seção 7.2): 14/14, conferido de fora pela CLI |
| ext4 além do superbloco, LZNT1, exFAT | **Não implementado** |
| Busca de bytes (`buscar`) e gravação num arquivo pelo caminho (`gravar`) | **Verificado** (01/12) em `.img`, na CLI e no `teste_cli`; o `buscar` também no pendrive (texto de arquivo apagado achado em cluster livre, em FAT32 e NTFS) |

Os logs dos testes em hardware ficam em `docs/evidencias/`, e os scripts em
`scripts/`:

| Script | Para quê |
|---|---|
| `teste-formatos.ps1` | a matriz dos seis formatos no pendrive |
| `teste-alvo-fisico.ps1` | o roteiro completo num VHD (padrão) ou num pendrive (`-Disco N`, com `-Rapido` para o SHA só da região) |
| `teste-gui-disco-fisico.ps1` | a `Sessao` da GUI gravando e desfazendo no pendrive |
| `formatar-pendrive.ps1` | deixa o pendrive num formato pré-definido para a demonstração |

**Ressalva sobre medidas.** `tarefas --comparar` na imagem de 64 MiB dura
microssegundos e a ocupação oscila muito. Em 03/11 deu 4,7% × 90,5%; outra vez
pode dar outra coisa. Para o número do slide 05, cite o teste (~30% × 85-100%).

---

## 10. Tabela módulo × slide

| Slide | Tópico | Onde no código |
|---|---|---|
| 01 p.11-16 | Máquina de níveis | Pilha de decoradores (`pilha.cpp`) |
| 02 p.16-18 | Hierarquia, cache | `CacheDeSetores` |
| 02 p.25 | Boot, MBR | `mbr.cpp` |
| 05 p.4 | 30% × 90% | `GerenciadorDeTarefas` mono × multi |
| 05 | Interrupção × exceção, vetor, máscara, prioridade, os cinco passos | `DespachanteDeEventos`, `escreverComInterrupcoes`, sondas; comando `eventos` |
| 05 p.20 | Buffering | Cache e leitura em blocos (não há DMA nem OVERLAPPED) |
| 06 p.7-10 | Instrução privilegiada, modo usuário × kernel | `CreateFileW` → `ERROR_ACCESS_DENIED`; `processoElevado` |
| 07 p.4, 18, 21 | PCB, listas, transições | `DescritorDeTarefa`, `prontos`/`espera`, `nomeDaTransicao` |
| 08 p.17-21 | FORK/JOIN, região crítica, produtor/consumidor | `criarSubtarefa`/`aguardar`; mutex; `FilaLimitada` |
| 09 p.3-7 | Test-and-set, espera ocupada, semáforos | `TravaDeGiro`, `Semaforo` |
| 09 p.11-25 | Deadlock: condições, prevenção, detecção, correção, grafo | `GerenciadorDeTravas` |
| 09 p.15-16, 26-29 | Banqueiro | `Banqueiro` |
| 10 p.5-20 | FIFO, SJF/SRTF, circular, prioridade, múltiplas filas, preemptivo × não preemptivo, starvation | `EscalonadorDeCpu` e comando `cpu`; as mesmas políticas sobre requisições de disco no `EscalonadorDeIO` |
| 11 p.18-33 | Partições, fragmentação externa, first/best-fit | Lacunas, `segmentosLivres`, `DispositivoDeVolume` |
| 12 p.16-30 | Paginação, ETP, page fault, working set, substituição | `CacheDeSetores` |
| 13 p.8-10 | Proteção R/W | `FaixaProtegida` |
| 14 p.23-26 | Partição/volume, diretório como tabela de símbolos | Camada 2; `listar`/`localizar` |
| 15 p.3-14 | Espaço livre e alocação contígua, encadeada, indexada | `EspacoLivre`, `faixasDe` |
| 15 p.23-24 | Cache de disco, write-through | `PoliticaDeEscrita` |
| 16 p.6-20 | Cluster, slack, FAT12/16/32, CHS, VFAT | FAT32 |
| 16 p.21-22 | NTFS, journaling | NTFS; `RegistroDeDesfazer` |
| 17 | Cartão SD, firmware, alinhamento em flash | Fábrica do cartão do Pi (`imagem-rpi`), superbloco ext4 (`superbloco`); o cartão físico nunca foi lido |

---

## 11. Perguntas que o professor pode fazer

### Sobre privilégio e o sistema operacional

**Por que precisa de administrador para ler o disco físico?**

Ler setores crus contorna todo o controle de acesso do sistema de arquivos:
quem lê o disco cru lê qualquer arquivo de qualquer usuário. Por isso o núcleo
só concede esse acesso a um token elevado.

É o conceito de **instrução privilegiada e modos de acesso** (slide 06 p.7-10):

- a operação existe e o programa sabe pedi-la (`CreateFileW` com
  `GENERIC_READ`);
- quem executa de fato é o **núcleo, em modo kernel**, via system call;
- o núcleo confere o direito e devolve `ERROR_ACCESS_DENIED` (erro 5).

Perguntar **quais** discos existem não é privilegiado: abre-se com acesso zero
(`disco_fisico_windows.cpp:401-407`). **Ler** é. O programa não pede elevação
de propósito, porque um programa que escreve em setor cru não deve rodar
elevado por padrão.

**O programa roda em modo kernel?**

Não. Ele roda inteiramente em modo usuário e faz em espaço de usuário o
trabalho que o driver de sistema de arquivos faz no núcleo. O acesso ao disco
continua passando pelo driver do Windows; o programa só pula a camada de
sistema de arquivos.

**Por que o Windows recusa escrita no `C:` mesmo com administrador?**

Desde o Vista o Windows bloqueia a escrita direta em setores de um volume
montado (comentário em `disco_fisico_windows.cpp:28-32`). Além disso, o
programa nunca abre o disco do sistema para escrita (`alvo.cpp:46-59`,
`sessao.cpp:120-129`).

### Sobre particionamento

**Diferença entre MBR e GPT?**

| | MBR | GPT |
|---|---|---|
| Onde fica | setor 0 | LBA 1 em diante |
| Entradas | 4 primárias de 16 bytes (lógicas via cadeia de EBRs) | 128 de 128 bytes |
| Endereçamento | LBA de 32 bits (limite de 2 TiB) | LBA de 64 bits |
| Identificação | byte de tipo | GUID de tipo e GUID único, nome UTF-16 |
| Detecção de erro | nenhuma | 2 CRC32 (cabeçalho e vetor) |
| Redundância | nenhuma | cópia de segurança no fim do disco |

Um disco GPT mantém um **MBR protetor** (tipo `0xEE`) para que ferramentas
antigas vejam o disco ocupado.

**Como o CRC do cabeçalho GPT é calculado?**

Sobre os `tamanho` bytes do cabeçalho, com o próprio campo de CRC **zerado**
(`gpt.cpp:151-157`).

**Por que não confiar no byte de tipo do MBR?**

É declaratório: `0x07` significa "NTFS, exFAT ou HPFS". O programa identifica
pelo conteúdo do setor de boot.

**O que são os 440 bytes do MBR?**

Código de inicialização que o firmware BIOS carrega e executa. O programa os
isola e **exibe**, mas **não os desmonta**.

**Para que serve o alinhamento a 1 MiB?**

Uma partição que não começa num múltiplo do bloco de apagamento da flash
obriga leitura e regravação extra a cada escrita. `particoes --detalhe` relata
o alinhamento a 1 MiB e, desde o commit `317f99a`, o **maior** alinhamento da
partição: 1 MiB na imagem de demonstração, 8 MiB na do Raspberry Pi.

### Sobre FAT32

**Como o FAT32 encadeia clusters?**

A entrada de diretório guarda o **primeiro** cluster, em duas metades de 16
bits. A entrada desse cluster na FAT guarda o número do **próximo**, e assim
por diante até um valor ≥ `0x0FFFFFF8` (fim de cadeia). Uma entrada 0 indica
cluster livre. É a alocação **encadeada** do slide 15 p.11, com a lista
guardada numa tabela separada.

Consequência: para chegar ao enésimo bloco é preciso percorrer N entradas. O
comando `alocacao` mostra "12 leituras de entrada da FAT" para o último cluster
de `RELATORI.TXT`.

**Por que "FAT32" se só usa 28 bits?**

Os 4 bits altos são reservados (slide 16 p.15). O código aplica a máscara
`0x0FFFFFFF`.

**Como se sabe se a FAT é de 12, 16 ou 32 bits?**

Pela **contagem de clusters** (≤ 4084, ≤ 65524 ou acima), e não pela string
`BS_FilSysType`, que é informativa.

**O que acontece ao apagar um arquivo na FAT?**

O primeiro byte do nome vira `0xE5` e a cadeia é liberada na FAT. Os dados
continuam no disco. O primeiro caractere se perde, e por isso o programa
mostra `?EGREDO.TXT`.

**Como funcionam os nomes longos?**

Entradas extras com atributo `0x0F`, em UTF-16 e em ordem inversa, ligadas à
entrada 8.3 por uma soma de verificação de 11 bytes. Se a soma não fecha, o
nome longo é órfão e é descartado.

**O que é slack?**

Fragmentação interna: o último cluster é alocado inteiro mesmo que o arquivo
use parte dele. `RELATORI.TXT` tem 6120 bytes e 6144 alocados, logo 24 bytes
de slack (slide 16 p.9).

### Sobre NTFS

**O que é fixup no NTFS?**

O disco garante que um **setor** é gravado atomicamente, mas um registro MFT de
1024 bytes ocupa dois setores. Se a energia cair entre os dois, o registro fica
metade novo e metade velho, sem nada no conteúdo que denuncie.

O NTFS resolve assim:

1. Antes de gravar, copia os 2 últimos bytes de cada setor para um vetor no
   cabeçalho e grava, no lugar deles, o **número de sequência de
   atualização**.
2. Na leitura, confere se cada setor termina com esse número e restaura os
   bytes verdadeiros a partir do vetor.
3. Se algum setor não termina com o número, houve uma escrita interrompida, e
   o programa **relata em vez de restaurar** (`registro_mft.cpp:106-133`).

Esquecer o fixup corrompe silenciosamente 2 bytes por setor.

**O que é a MFT? Como se acha a MFT se ela é um arquivo?**

É a tabela de registros de 1 KiB: "tudo é arquivo", inclusive `$MFT`,
`$Bitmap` e `$LogFile`. O setor de boot dá o LCN do início da `$MFT`. Lê-se o
registro 0 "à mão", e os data runs dele dizem onde está o resto da tabela.

**O que são data runs?**

Pares (comprimento, deslocamento), com largura variável e deslocamento
relativo com sinal. Deslocamento de largura zero é buraco de arquivo esparso.
É a alocação indexada por extents.

**O que é atributo residente?**

Um conteúdo pequeno mora dentro do próprio registro MFT e não ocupa cluster.

**Por que recusar a leitura de um arquivo comprimido?**

LZNT1 não está implementado. Devolver os clusters crus seria devolver bytes
errados sem aviso.

### Sobre concorrência

**Por que as quatro condições de Coffman?**

São as **necessárias e, juntas, suficientes** para o deadlock num sistema com
recursos de instância única (slide 09 p.11):

1. **exclusão mútua:** o recurso não é compartilhável;
2. **posse e espera:** quem detém um recurso pede outro;
3. **não-preempção:** ninguém toma o recurso à força;
4. **espera circular:** há um ciclo de esperas.

Se qualquer uma falta, o deadlock é impossível, e por isso a **prevenção**
ataca uma delas (slide 09 p.12-13). As três primeiras valem em quase todo
sistema com trava exclusiva; a quarta é a que decide. No comando `travas`, as
quatro são **conferidas no estado real**, e não afirmadas.

**Qual prevenção você usou e por quê?**

Ordem total de aquisição, que ataca a espera circular. Se todos pedem em ordem
crescente, não pode haver ciclo. As outras vias custariam caro
(`gerenciador_travas.cpp:17-27`):

- tirar a exclusão mútua exigiria que o volume fosse compartilhável;
- pedir tudo de uma vez travaria o volume durante toda a edição;
- a preempção tomaria a MFT de quem está no meio de uma escrita.

Ressalva honesta: o slide 09 p.13 descreve a 4ª via como "forçar o uso de um
recurso por vez". A ordem total é **outra técnica** para o mesmo ataque.

**Detecção × prevenção × correção?**

- **Prevenção:** torna o impasse impossível (`--prevencao`).
- **Detecção:** monta o grafo e procura ciclo, ou reduz o grafo.
- **Correção:** escolhe uma vítima de menor custo e libera os recursos dela.

**O que o banqueiro garante?**

Que o sistema **nunca entra num estado inseguro**. Só concede um pedido se,
supondo que todos peçam o máximo que ainda podem, existe uma ordem em que
todos terminam: a sequência segura. Com isso o deadlock é **evitado**.

Ele **não garante** que todo estado inseguro levaria a impasse: é
conservativo e recusa pedidos que talvez fossem inofensivos. Os outros
problemas, todos do slide 09 p.16: exige o máximo declarado de antemão, número
fixo de processos e recursos, e é difícil prever esse número.

Na demo: a tarefa 3 pede 2 molduras, há 3 livres, e mesmo assim é recusada,
porque o saldo ficaria (1, 5, 4) e nenhuma ordem fecharia.

**Por que a espera ocupada desperdiça CPU?**

Quem não consegue entrar fica num laço testando a variável
(`while (test_and_set) ;`). Cada volta consome processador e não produz
trabalho útil. Pior: rouba ciclo justamente de quem detém a trava e precisa
terminar para liberá-la. Com uma única CPU, ela pode girar até o fim do
quantum sem nenhuma chance de progresso.

O semáforo resolve isso **pondo o processo para dormir** numa fila, e o `up`
o acorda. O teste mede a diferença: dezenas de milhares de giros na
`TravaDeGiro` (84 067 em 03/11) contra zero espera ativa no `Semaforo`, que
dorme numa variável de condição (slide 09 p.4-7).

**Test-and-set é atômico por quê?**

A instrução é indivisível no hardware. Em C++, `std::atomic_flag::test_and_set`
garante isso.

**Semáforo × mutex × monitor?**

- **Semáforo:** um inteiro não negativo com `down` e `up`.
- **Mutex:** o semáforo binário aplicado à exclusão mútua.
- **Monitor:** encapsula os dados, e só os procedimentos dele os tocam. O
  `GerenciadorDeTravas` funciona assim: grafo privado e variável de condição
  `mudou`.

**O produtor/consumidor está no programa?**

A `FilaLimitada` implementa o esquema dos slides e é **testada**: não perde
nem duplica itens e mede o gargalo nos dois sentidos. Mas **nenhum comando a
usa hoje**. O semáforo contador que o pool usa de verdade é `vagas`, que limita
a fila de prontos.

**Se é preemptivo, onde está a troca de contexto?**

Em modo usuário não há como salvar o contexto de uma função C++ em execução. O
TimeRunOut faz um `yield` real, mas a tarefa volta na mesma thread. Suspensão e
cancelamento são cooperativos. Está escrito no código.

**Por que há 30% × 90%?**

Em monotarefa a única thread fica parada em cada espera de E/S. No pool,
enquanto uma tarefa espera, outra processa. Na imagem pequena o número oscila;
o teste mostra ~30% × 85-100%.

### Sobre escalonamento de E/S

**Por que o escalonador fica abaixo do cache?**

Só o que o cache não atende vai ao meio. Escalonar acertos de cache seria
medir uma fila que não existe.

**SJF tem o problema de prever o tempo?**

Em CPU, sim. Em E/S, o tamanho do pedido em setores é conhecido, então o SJF é
exato.

**O que é turnaround e o que é espera?**

- **Turnaround:** do momento em que a requisição entra na fila até o término.
- **Espera:** do momento em que entra até o início do serviço.

**Os tempos do `bench` são reais?**

Os da tabela comparativa vêm de um **modelo de custo declarado** do simulador
(busca proporcional ao deslocamento, transferência proporcional aos setores).
A saída diz isso. O escalonador real mede tempos de parede.

### Sobre memória

**Onde está a memória virtual no seu programa?**

No `CacheDeSetores`:

| Memória virtual | Cache de setores |
|---|---|
| página | bloco de 8 setores |
| moldura | quadro do cache |
| ETP | `MolduraDeCache`, com bits V, M e R |
| page fault | bloco ausente; vai ao meio |
| page out | moldura suja gravada na substituição |

O `bench` mostra a curva de faltas por número de molduras e procura a anomalia
de Belady no FIFO.

**Onde estão base e limite?**

No `DispositivoDeVolume`: endereço físico = base + lógico, e o acesso fora de
[0, limite) é recusado.

**Por que o LRU empatou com o FIFO no `bench`?**

A sequência percorre os mesmos blocos em ciclo, maior que a memória: é o pior
caso dos dois. A saída do comando explica isso.

### Sobre o journal

**O registro de desfazer é journaling de verdade?**

É a mesma ideia: o antes e o depois de cada escrita, persistidos antes de
considerar a operação feita, permitem o rollback. Diferenças em relação a um
`$LogFile`:

- é **undo** de setores, e não um log de transações de metadados com redo;
- não é atômico entre vários setores.

**E se o disco mudou depois da escrita?**

O `desfazer` recusa, porque restaurar apagaria a escrita posterior. Exige
`--forcar`.

### Sobre interrupções e o vetor de eventos

**O programa trata interrupções de verdade?**

Não. Ele reproduz o **mecanismo** do slide 05 em modo usuário: vetor indexado
pelo número do evento, máscara, prioridade, pendentes e os cinco passos. Nada
roda em modo núcleo e nada toca a IDT. O que existe de real é o Ctrl-C do
console, que o Windows entrega por `SetConsoleCtrlHandler`, e as falhas reais
de E/S, que o observador da camada 1 transforma em eventos.

**Qual a diferença entre exceção e interrupção no seu programa?**

A **causa**. Exceção (síncrona) nasce da própria operação, sempre no mesmo
ponto: setor ilegível, CRC da GPT errado, fixup incorreto. É despachada na hora.
Interrupção (assíncrona) vem de fora e a qualquer momento: Ctrl-C, Ctrl-Break,
remoção do pendrive, temporizador. Fica pendente até a próxima fronteira.

**Onde a analogia da interrupção não vale?**

Em quatro pontos, e todos estão escritos no fim de `vetor_de_eventos.hpp`:

1. não há modo núcleo nem IDT: o Ctrl-C chega por uma thread que o Windows
   cria, e não por desvio da CPU;
2. a "fronteira de instrução" é chamada explicitamente pela operação; no
   hardware a CPU confere a cada instrução, sem o programa pedir;
3. "salvar o contexto" é guardar o nome da operação, a unidade e a máscara, e
   não registradores;
4. a remoção do dispositivo só é percebida quando uma E/S falha; o modo usuário
   não recebe a interrupção do controlador.

**Por que o Ctrl-C espera e o Ctrl-Break desfaz?**

O Ctrl-C é **mascarável**: a escrita roda numa seção sem interrupções, e ele
fica adiado até a escrita terminar. O Ctrl-Break é **não mascarável**: passa
mesmo na seção, aborta a escrita e as unidades já gravadas são desfeitas com o
conteúdo guardado antes. Nos dois casos o meio fica todo antigo ou todo novo.

**Você testou o Ctrl-C de verdade?**

Sim. Em 10/11 o Ctrl-C e o Ctrl-Break foram entregues **pelo Windows** a um `disco-cli eventos --escrever` rodando num console próprio: um programa auxiliar se ligou a esse console (`AttachConsole`) e gerou o evento com `GenerateConsoleCtrlEvent`, o mesmo evento que o console produz quando a tecla é apertada. O registro mostrou `CTRL_C_EVENT entregue pelo Windows`: o Ctrl-C ficou adiado e a escrita terminou (8 de 8 unidades); e `CTRL_BREAK_EVENT entregue pelo Windows`: a escrita foi abortada na unidade 2, as 2 unidades gravadas foram desfeitas e o SHA-256 da imagem ficou idêntico ao original. O erro 87 que os agentes tinham visto vinha de os terminais deles não terem console real. Os testes automáticos continuam usando
`simularSinal`, porque um Ctrl-C real atingiria também o `ctest`. A remoção
física do pendrive foi só simulada.

**E DMA, E/S assíncrona?**

Continuam fora. A leitura do disco físico é síncrona (`ReadFile` sem
`OVERLAPPED`).

### Sobre o escalonador de CPU

**Por que simular em vez de escalonar processos de verdade?**

Porque um programa em modo usuário não escolhe quem o Windows põe na CPU, e
porque o resultado precisa ser **determinístico** para conferir com a conta do
exercício. As convenções que mudam o resultado (ordem na fila num mesmo
instante, desempate, prioridade) estão fixadas no cabeçalho.

**Então nada é medido?**

O `cpu <imagem> --medir` mede: cronometra as rajadas de CPU e de E/S de três
tarefas reais e as reproduz no simulador. Mas a medida é ruidosa: o CRC32 deu
entre 46,9% e 73,3% de E/S em quatro execuções, e rajadas abaixo de 1 u.t.
viram 1 u.t. Para o conceito, use as cargas fixas.

**SJF exige saber a rajada. Isso não é trapaça?**

É a suposição que o slide critica: no simulador a rajada está na carga e é
conhecida. No escalonador de E/S ela é exata de verdade (o tamanho do pedido em
setores).

**Mostre a starvation.**

`cpu --carga=starvation --politica=prioridade`: o `LOTE` espera 30 u.t. e só
roda quando a corrente de prioritários acaba. Com `--envelhecimento
--intervalo=3`, a prioridade dele melhora a cada 3 u.t. na fila, e ele roda no
instante 9.

**Qual o compromisso do quantum, em número?**

Na carga `exemplo`, com troca de 1 u.t.: quantum 1 dá 25 trocas e 52,8% de
utilização, com resposta média 3,6; quantum 8 dá 5 trocas e 84,8%, com resposta
média 13,0.

**O painel da GUI funciona?**

Sim, conferido na tela em 10/11: o Gantt e a tabela batem com a CLI. A
primeira abertura mostrou um defeito, o painel abria com uns 30 pixels de
largura porque não estava no arranjo padrão de painéis; foi corrigido dando a
todo painel novo um tamanho inicial.

### Sobre o cartão SD do Raspberry Pi e o ext4

**Vocês leram um cartão de Raspberry Pi?**

Não. A imagem é **gerada** com o layout do pi-gen, o gerador oficial: MBR,
`bootfs` FAT32 e `rootfs` ext4, alinhamento e PARTUUID. Os binários de firmware
são stubs, e do ext4 só existe o superbloco. A imagem não monta no Linux.

**Por que a partição de boot é FAT32?**

No Pi 4, quem lê o cartão primeiro é a GPU, por um firmware na EEPROM, antes de
a CPU ARM começar. O firmware precisa de um sistema de arquivos simples, e a FAT
é o que cabe. É o mesmo motivo de a partição EFI de um PC ser FAT32.

**Por que 8 MiB e não 4 MiB?**

O pi-gen passou a alinhar a 8 MiB em 03/2025 (commit `f621f9e` dele): cartões
maiores têm bloco de apagamento maior. Uma partição desalinhada faz uma escrita
cruzar dois blocos de apagamento (write amplification). `--alinhamento=4`
reproduz as imagens antigas, com a `bootfs` no LBA 8192.

**O que o programa lê do ext4?**

Só o superbloco: geometria, i-nodes, rótulo, UUID, características e a soma
crc32c. Diretórios, i-nodes e extents ficam de fora, e o programa diz isso em
vez de fingir.

**O que são as três máscaras?**

`compat` pode ser ignorada por quem não a conhece; `incompat` impede a
montagem; `ro_compat` permite montar só para leitura. É o jeito de o formato
evoluir sem quebrar leitores antigos, e é o que separa ext3 de ext4, que têm a
mesma mágica `0xEF53`.

**Como você sabe que o leitor está certo, se escreveu a fábrica também?**

Para o ext4, o teste usa um superbloco gravado pelo `mke2fs` real, com os
valores conferidos no `dumpe2fs`. Para a FAT32 da imagem do Pi, esse risco
continua: ela não passou por `fsck` externo.

### Sobre a revisão de segurança

**O que é "a imagem é maliciosa"?**

A premissa de que os bytes podem ter sido forjados para derrubar o programa. A
regra 4 diz que estrutura inválida é relatada, e não lançada; a revisão
procurou onde isso não valia e achou nove defeitos. Cada um ganhou um caso de
teste; segundo o commit, oito desses casos falhavam antes da correção, e um é
guarda de regressão.

**Dê um exemplo concreto.**

O NTFS guarda o tamanho do registro MFT no setor de boot. Um valor forjado de
2³⁰ bytes fazia o programa tentar alocar 1 GiB por registro. Agora o registro é
limitado a 64 KiB. Outro: um diretório FAT32 com entradas cruzadas levava 203 s
para listar (O(n²)); agora leva 0,05 s.

**O que é o fuzzer e o que ele garante?**

Ele aplica mutações aleatórias, mas reproduzíveis, às estruturas de quatro
imagens-base e confere que o programa só recusa, nunca cai nem trava. 3000
casos, 0 falhas, em 10/11. Ele não garante ausência de defeitos: só que nenhum
apareceu nesses casos. O ext4 não está entre as imagens-base.

**O disco do sistema estava mesmo protegido antes?**

Pela comparação de texto do caminho, e ela falhava: `//./PhysicalDrive0` ou o
nome em minúsculas passavam. Agora a camada 1 compara o **número do disco
físico** e, na dúvida, recusa. Na prática o Windows também recusa a escrita em
setores de um volume montado, mas o programa não depende disso.

### Sobre testes e engenharia

**O que é teste de mutação? Conte o incidente.**

Veja a seção 8.3.

**Por que fabricar imagens em vez de usar `mkfs`?**

Não há dependência externa, e fabricar obriga a entender cada campo. A
fragilidade é que fábrica e leitor podem errar juntos. Por isso, em 01/12, o
leitor foi conferido em volumes formatados pelo próprio Windows, e o volume
real achou dois casos que a fábrica não produzia: o superfloppy e o nome GPT
em ASCII.

### Sobre o teste em hardware

**Por que a gravação na FAT1 e no setor 0 é recusada?**

É a regra das **faixas protegidas**: leitura sim, escrita não. O setor 0 guarda
a tabela de partições (offset 446). Com um byte errado ali, a partição some e o
Windows passa a ver o disco como "não alocado". A FAT1 é a lista encadeada de
clusters: um valor errado faz um arquivo "continuar" dentro de outro, ou um
cluster ocupado parecer livre, e a próxima gravação escreve por cima de dados.
A conferência é o **primeiro** passo de `escreverSetores`, antes do journal, da
confirmação e do disco. Por isso a GUI diz "GRAVACAO RECUSADA - nada foi
escrito no disco". E a proteção vale para o setor inteiro, porque o disco só
grava setores inteiros: mudar 1 byte do setor 0 regrava a tabela e a
assinatura juntas.

**Por que o programa trava o volume antes de escrever?**

Porque o Windows nega escrita crua num volume montado. E porque dois "donos"
do mesmo disco, o driver de sistema de arquivos com o cache dele e o editor
abaixo dele, corromperiam um ao outro. É exclusão mútua entre processos sobre
um recurso, como no slide 09 (seção 4.2).

**Como a GUI foi testada no disco físico, se não dá para automatizar os cliques?**

A GUI precisa rodar elevada para abrir o disco, e o Windows (UIPI) não deixa um
processo sem elevação mandar entrada para uma janela elevada. O teste
`teste_gui_disco_fisico` compila a mesma `Sessao` da GUI e chama o mesmo código
de cada botão. Os botões e os modais foram vistos na tela sobre `.img`. Na
demonstração, o roteiro da GUI (`docs/ROTEIRO_DEMONSTRACAO_GUI.md`) faz o
mesmo ciclo à mão no pendrive.

**Como você sabe que o disco voltou exatamente ao que era?**

O SHA-256 do disco **inteiro** antes de editar e depois de desfazer é o mesmo,
calculado pelo comando `hash` do programa e, de forma independente, pelo
`Get-FileHash` do PowerShell. Isso foi feito no VHD e nos 3,84 GiB do pendrive.

**E se arrancarem o pendrive no meio da escrita?**

O registro é gravado **antes** do setor (write-ahead) e trocado por `rename`.
Assim, ou a anotação existe e o desfazer é possível, ou a escrita não
começou. Isso foi testado por injeção de falha, não arrancando o pendrive de
verdade.

**Por que C++ e não Python?**

As chamadas do metal (`CreateFileW`, `DeviceIoControl`, threads e atomics
nativos) ficam explícitas, sem runtime no meio. O protótipo em Python foi
abandonado.

---

## 12. Inconsistências encontradas entre documentação e código

Estas são diferenças que você deve **conhecer** antes de ser perguntado. As
marcadas **CORRIGIDO** foram resolvidas no código em 03/11, logo depois deste
levantamento. As outras continuam valendo.

1. **CORRIGIDO. A CLI não protegia a tabela de partições.** Era pior do que
   parecia: sem `--particao`, `editar demo.img 0 0 FF --escrita --sim` **gravou**
   no MBR e devolveu 0. Agora a lista de faixas do particionamento mora na
   camada 2 (`faixasDoParticionamento`) e as duas portas de escrita a aplicam.
   O mesmo comando é recusado com código 3. O relato original:
   - **O que a documentação diz:** `ARQUITETURA.md` §6.3, o README e
     `PROJETO_DISKEDITOR.md` §8.3 dizem que a escrita na tabela de partições é
     recusada pela camada 1.
   - **O que a GUI faz:** protege o setor 0 e a GPT (`sessao.cpp:73-89`).
   - **O que a CLI faz:** só registra as faixas vitais do sistema de arquivos,
     e só com `--particao` (`alvo.cpp:142-147`).
   - **Conferido:** `disco-cli editar demo.img 0 0 00 --escrita --particao=1`
     **pediu confirmação** em vez de recusar. Só o "N" impediu a gravação.
2. **CORRIGIDO. O registro de desfazer da GUI não era persistido.** Agora a GUI
   usa o mesmo arquivo da CLI (`<imagem>.desfazer.txt`) e o carrega ao abrir.
   Num disco físico o registro continua só em memória, e o botão diz isso em vez
   de anunciar sucesso. O relato original:
   - **Como acontece:** a `Sessao` monta a pilha com a configuração padrão
     (`sessao.cpp:100`), em que `arquivoDoRegistro` é vazio. Com isso,
     `salvar()` retorna sem gravar (`registro_desfazer.cpp:178`).
   - **Efeito:** o botão "salvar o registro em arquivo"
     (`painel_desfazer.cpp:157-163`) anuncia "registro salvo" sem ter gravado
     nada.
   - **Só a CLI** grava o journal em arquivo (`<alvo>.desfazer.txt`).
3. **COMENTÁRIOS CORRIGIDOS. Produtor/consumidor e test-and-set ficam fora do
   programa.** O fato continua: as duas só rodam nos testes. O que mudou é que o
   comentário e o modo didático agora dizem isso.
   - **O que os comentários dizem:** `gerenciador_tarefas.hpp:104-106` afirma
     que "no programa, os produtores são os leitores de setores e os
     consumidores são os decodificadores".
   - **O que o código faz:** `FilaLimitada` e `TravaDeGiro` só são usadas em
     `tests/teste_tarefas.cpp`.
   - **No modo didático:** o tópico `produtor-consumidor` indica
     `tarefas --didatico` como forma de observar, mas essa saída não mostra
     produtor/consumidor.
4. **CORRIGIDO. A notação P/T/M estava errada num comentário de cabeçalho.**
   - **Comentário errado:** `gerenciador_travas.hpp:194-195` diz
     "P = possui agora, T = total, M = ainda pode pedir".
   - **O certo:** o slide 09 p.27-28, `banqueiro.cpp:8-11` e a saída do comando
     usam **P = processo, T = tem, M = máximo**.
5. **CORRIGIDO. Os slides citados nos comentários sobre semáforo e test-and-set
   estavam errados.** Havia um terceiro, em `gerenciador_tarefas.cpp:258`. `gerenciador_tarefas.cpp:52` e `:116` citam o slide 08, mas o
   conteúdo está em 09 p.3-7. O modo didático já usa a unidade 9
   corretamente.
6. **COMENTÁRIOS CORRIGIDOS. A "quarta via" da prevenção não é a técnica do
   slide.** Continua sendo a ordem total; agora o comentário e a saída de
   `travas --prevencao` dizem que o slide sugere outra técnica. Os comentários e a
   saída de `travas` chamam a ordem total de "a quarta via dos slides". O
   slide 09 p.13 descreve a 4ª via como "forçar o uso de apenas um recurso por
   vez". As duas atacam a espera circular, mas são técnicas diferentes.
7. **A interface de sistema de arquivos não é só de leitura.**
   `PROJETO_DISKEDITOR.md` §5.5 diz que é. Ela tem `escrever()`, implementado
   e testado em FAT32 e NTFS, mas sem comando que o use.
8. **Segunda chance não está nos slides.** O modo didático a inclui num tópico
   de procedência "slide", mas o slide 12 p.27-30 traz aleatória, FIFO, LRU,
   NRU e LFU. Do mesmo modo, MFT e fixup não aparecem nos slides (só "NTFS",
   journaling e compressão, em 16 p.21-22), embora o tópico `ntfs-mft` esteja
   marcado como "slide".
9. **A ajuda lista só 7 escalonadores.** `--escalonador` aceita 9, incluindo
   `multifilas` e `multifilas-realimentadas`. Já estava registrado em
   `PROJETO_DISKEDITOR.md` §5.6.
10. **Os números de RETOMAR variam.** "~125 mil giros" e "31% × 81-96%" mudam a
    cada execução; em 03/11 foram 84 067 giros e 31,9% × 100%. Apresente-os
    como ordem de grandeza.

### Inconsistências encontradas em 10/11

11. **CORRIGIDO. Os tópicos do slide 10 apontavam para o escalonador de E/S.**
    Até o commit `aa87294`, FIFO, SJF, circular, prioridades, múltiplas filas,
    turnaround e quantum citavam `bench --escalonador=todas`, isto é,
    requisições de disco, e não processos. Agora apontam para o comando `cpu`.
12. **CORRIGIDO. O levantamento da ementa dizia "tipicamente no setor 8192"**
    para a partição de boot do Raspberry Pi. É o valor anterior a 03/2025;
    as imagens atuais do pi-gen começam no setor 16384 (8 MiB). Corrigido em
    `docs/ementa/topicos-11-17.md` no commit `aa87294`.
13. **CORRIGIDO. `particoes --detalhe` só informava o alinhamento a 1 MiB.**
    Os 8 MiB da imagem do Pi só se liam pelo LBA inicial. A linha "maior
    alinhamento" entrou no commit `317f99a`.
14. **CORRIGIDO. Três tópicos do modo didático citavam
    `editar demo.img 4098 0 4C494E4841 --escrita` sem `--sim`.** O comando pede
    confirmação `[s/N]` e, sem terminal, sai com código 1. Os três ganharam
    `--sim` no commit `317f99a`.
15. **CORRIGIDO. A recusa do disco do sistema comparava o texto do caminho.**
    `//./PhysicalDrive0`, o nome em minúsculas e `\\.\C:` passavam. Desde o
    commit `b2ba751` a camada 1 compara o número do disco físico (seção 4.2).
16. **Este guia, até esta revisão, apontava linhas do commit `74696ae`.**
    Vários trechos tinham se deslocado (por exemplo, o trecho que o mutante
    apagou estava citado em `gerenciador_travas.cpp:512-516` e hoje está em
    `:517-521`). As referências foram remapeadas para o `317f99a`; as da seção
    12 continuam apontando o código **antigo**, de propósito, porque descrevem
    o que estava errado.

Nenhuma afirmação de E/S assíncrona aparece neste guia: a leitura é síncrona,
com `ReadFile` sem `OVERLAPPED`. Os 440 bytes de boot são **exibidos, não
decodificados**.
