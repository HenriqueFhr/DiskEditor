# DiskEditor — Guia do projeto para a apresentação

**Trabalho Final — Sistemas Operacionais (CMP.185.0.1) — FURB — 2026/2**
Autor: Henrique Fuhrmann · Prof. Danton Cavalcanti Franco Junior

Este guia explica o projeto camada por camada, para que você consiga
**defender** cada decisão, e não só repeti-la. Cada afirmação sobre o código foi
conferida no `HEAD` do repositório (commit `74696ae`); as referências são
`caminho:linha` do `HEAD`. As saídas citadas foram obtidas rodando
`build\disco-cli.exe` em 03/11/2026 sobre uma imagem criada com `criar-imagem`.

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

**Números para ter na ponta da língua.**

| Item | Valor |
|---|---|
| Linguagem / UI | C++20, Dear ImGui 1.92.9b (docking), Win32 + OpenGL 3, ligação estática |
| Executáveis | `disco-cli.exe` (23 comandos) e `diskeditor.exe` (12 painéis) |
| Testes | 245 casos em 11 executáveis, sem framework externo (`tests/prova.hpp`) |
| Base didática | 107 tópicos em 17 unidades: 99 dos slides e 8 de extensão declarada |
| Dependência externa | só o ImGui; FAT32 e NTFS são fabricados byte a byte para os testes |

**O que falta, sem rodeios.** O programa nunca leu o disco real deste PC (a
leitura exige administrador) e nunca escreveu em pendrive ou VHD (toda escrita
verificada foi em `.img`). ext4 e descompressão LZNT1 não existem.

---

## 2. Arquitetura: as cinco camadas

```
Camada 4  APRESENTAÇÃO      src/cli (23 comandos) · src/ui (12 painéis) · src/didatico
Camada 3  SISTEMA DE ARQ.   SistemaDeArquivos ← VolumeFAT32 · VolumeNTFS
Camada 2  PARTICIONAMENTO   MBR (com cadeia estendida) · GPT (2 CRC32 + cópia)
Camada 1  DISPOSITIVO       imagem · disco físico · recorte de volume
                            + decoradores: RegistroDeDesfazer → CacheDeSetores → EscalonadorDeIO
Camada 0  NÚCLEO DE APOIO   bytes · GerenciadorDeTarefas · GerenciadorDeTravas · Banqueiro
```

### 2.1 Regras que você deve saber explicar (`docs/ARQUITETURA.md` §3)

1. **Só a camada 1 toca o alvo.** Acima dela só existem `lerSetores` e
   `escreverSetores` (`include/disco/dispositivo/dispositivo.hpp:93-99`). Essa
   regra é a "independência de dispositivo": FAT32 e NTFS não sabem se a
   origem é um `.img` ou o `\\.\PhysicalDrive0`.
2. **Transferência de setores inteiros.** Um pedido desalinhado ("7 bytes no
   offset 1234") é resolvido **só** em `Dispositivo::lerFaixa` e
   `escreverFaixa` (`src/dispositivo/dispositivo.cpp:59-95`). Esse código lê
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

**PCB** = `DescritorDeTarefa` (`gerenciador_tarefas.hpp:219-259`). Os campos:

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

**FilaLimitada** (`gerenciador_tarefas.hpp:107-167`) é o produtor/consumidor do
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
(`gerenciador_travas.hpp:50-58`, `gerenciador_travas.cpp:56-60`).

**Grafo de alocação.** É bipartido, com a convenção do slide 09 p.19:

- seta que **sai** do recurso = alocado;
- seta que **chega** ao recurso = pedido.

O grafo é montado em `gerenciador_travas.cpp:239-296`. O pedido é registrado
**antes** de a tarefa dormir (`:587-590`), e por isso o impasse fica visível
enquanto acontece.

**Detecção** (`diagnosticar`, `gerenciador_travas.cpp:302-418`) tem três
passos:

1. **Busca de ciclo** em profundidade, com as cores branco, cinza e negro. Uma
   aresta de retorno fecha o ciclo.
2. **Redução de grafo**, como no slide: elimina, um por um, os nós que só têm
   setas saindo ou só setas chegando. O que sobra é irredutível, e é o impasse.

   O comentário em `:398-401` registra uma armadilha: um ciclo puro não reduz
   nenhum nó. O veredito vem de quem sobrou vivo, e não de a lista de passos
   estar vazia.
3. **As quatro condições de Coffman**, conferidas no estado atual, e não
   afirmadas (`conferirCoffman`, `:420-464`):
   - **exclusão mútua:** há um pedido incompatível com quem detém o recurso;
   - **posse e espera:** alguém detém um recurso e pede outro;
   - **não-preempção:** a posse é mais antiga que o pedido e continua lá;
   - **espera circular:** o ciclo encontrado.

**Prevenção por ordem total** (`conferirOrdemTotal`, `:193-210`). Pedir um
recurso de ordem **menor ou igual** à de um recurso já detido lança
`OrdemDeTravasViolada` na hora, antes de haver espera.

**Correção** (`corrigir`, `:466-520`). Escolhe a **vítima de menor custo**
entre as tarefas irredutíveis que estão esperando. O custo é
`recursos detidos × 10⁶ + tempo de posse`. A vítima tem as posses retiradas à
força, e `adquirir` confere a marca de vítima **antes** de conferir a
disponibilidade (`:595-614`), para que a vítima receba `ImpasseDetectado`.

```cpp
// src/nucleo/gerenciador_travas.cpp:512-516 — o trecho que o mutante apagou (seção 8.3)
for (const Recurso r : kRecursos) {
    TravaDeRecurso& t = estadoDe(r);
    std::erase_if(t.posses, [vitima](const Elo& p) { return p.tarefa == vitima; });
}
detidos.erase(vitima);
```

**Detecção periódica.** Uma thread roda a detecção a cada 250 ms e só corrige
quando alguma espera passou de 5 s (`:522-547`). O motivo é o aviso do slide
09 p.17: percorrer o grafo custa.

**Guarda RAII** (`:726-757`). A trava é liberada até se uma exceção escapar. É
o análogo, em modo usuário, de o núcleo recuperar os recursos de um processo
que morreu.

**Testes:** `tests/teste_travas.cpp`, 33 casos. Cobrem impasse de 2 e de 3
tarefas, vítima, detector periódico, prevenção e "a correção toma à força os
recursos da vítima de menor custo" (`:1199`).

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

**`listarDiscosDoSistema`** (`:320-377`):

- abre cada disco com **acesso zero**, que permite consultar geometria e modelo
  sem privilégio;
- descobre o disco do sistema por `IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS` sobre
  o volume da pasta do sistema.

**`processoElevado`** consulta `TokenElevation` (`:379-394`). Pertencer ao grupo
Administradores não basta: o token precisa estar elevado.

**Verificado na prática:** só a enumeração sem elevação (`discos` lista o
SSD de 238,47 GiB, setor 512/4096, "disco do sistema"). A recusa de leitura
(código 2, "Access is denied. (erro 5)") está registrada em
`PROJETO_DISKEDITOR.md` §4 e §9.1. A leitura com elevação **nunca** foi feita.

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

**Toda escrita** passa por `escreverSetores` (`:257-338`), em seis passos:

1. confere as faixas protegidas, com sobreposição parcial contando
   (`FaixaProtegida::contem`, `:55-64`);
2. lê o conteúdo **anterior**;
3. pede confirmação, se houver um `Confirmador` instalado;
4. grava;
5. **relê e compara**;
6. anota e salva um arquivo-texto legível (`ANOTACAO`, `LBA`, `ANTES`,
   `DEPOIS`, `FIM`, formato em `:21-40`).

**`desfazer`** (`:403-434`) vai direto ao dispositivo de baixo, sem passar pelas
proteções: restaurar uma faixa vital não pode ser recusado.

**`desfazerTudo`** desfaz da mais recente para a mais antiga (`:436-451`).
Só essa ordem reconstrói o original quando duas escritas tocaram o mesmo setor.

**Quem declara as faixas vitais:**

- **FAT32** (`volume_fat32.cpp:730-747`): setor de boot, FSInfo, cópia do boot,
  FAT1 e FAT2.
- **NTFS** (`volume_ntfs.cpp:1083-1112`): boot, cópia do boot, `$MFT`,
  `$MFTMirr`, `$Bitmap` e `$LogFile`.
- **MBR e GPT** (`faixasDoParticionamento`, em `tabela_particoes.cpp`): setor 0,
  cabeçalho GPT, vetor de entradas e cópia de segurança. A **mesma lista** é
  aplicada pela GUI (`Sessao`) e pela CLI (`editar`, com ou sem `--particao`).
  Até 03/11 só a GUI a aplicava; veja a seção 12.

**Testes:** `tests/teste_desfazer.cpp`, 30 casos.

**Verificado na prática** sobre `.img`: editar, desfazer e conferir o SHA-256
idêntico ao original (seção 9).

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
  comparada **byte a byte** com a primária (`:406-420`).
- **Qual tabela usar** (`:422-455`): a primária, se estiver boa; senão a cópia;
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
(`tabela_particoes.hpp:93-95`), extensão ligada a flash e embarcados.

**Testes:** `teste_mbr.cpp` (15 casos) e `teste_gpt.cpp` (22 casos), com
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

- **Fim do diretório:** o primeiro `0x00` (`:237-245`).
- **Apagado:** primeiro byte `0xE5`. O primeiro caractere do nome está perdido
  para sempre, e o programa mostra `?` (`:97-100`).
- **Nome longo (VFAT):** entradas extras com atributo `0x0F`, em UTF-16, em
  **ordem inversa**, com 13 caracteres espalhados em três faixas
  (`:128-146`). São amarradas à entrada curta por uma **soma de verificação**
  dos 11 bytes do nome 8.3 (`:73-81`).
- **LFN órfão:** se a soma não fecha, o nome longo é descartado e relatado
  (`:283-327`).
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
  dois (`:108-111`);
- o tamanho do registro MFT negativo também é expoente:
  `0xF6 = −10 → 2¹⁰ = 1024 bytes` (`:67-76`).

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

**Data runs** (`data_runs.cpp:68-134`). É a alocação **indexada** em forma de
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
recusada** (`volume_ntfs.cpp:680-691`): nunca devolve bytes silenciosamente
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
- **recusa escrita no disco do sistema antes de abrir**;
- traduz `--cache`, `--substituicao`, `--escalonador` e `--quantum` para a
  pilha.

**`montarDaLinhaDeComando`** (`alvo.cpp:94-149`) recorta a partição pedida por
`--particao=N` e registra as faixas vitais do sistema de arquivos, transladadas
para o LBA do **disco**.

**Cuidado na demonstração com o LBA:**

- `clusters`, `ls` e `volume` mostram LBA **do volume**;
- `hex` e `editar` usam LBA **do disco**.

Na imagem de demonstração, disco = volume + 2048. Exemplo: o cluster 4 de
`RELATORI.TXT` está no LBA 2050 do volume, que é o LBA 4098 do disco.

**`editar`** (`comandos_editar.cpp:181-301`). Antes de gravar, o comando:

- exige `--escrita` (sem ela, código 2);
- confere a proteção **antes** de pedir confirmação (código 3 se for faixa
  vital);
- mostra só as linhas alteradas, com `^^` sob os bytes;
- pede `[s/N]` (ou aceita `--sim`).

Depois de gravar, relê o meio **por baixo do cache**. O journal fica em
`<alvo>.desfazer.txt`.

**`desfazer`** (`:307-414`):

- recusa desfazer se o disco mudou desde a escrita, a menos que se use
  `--forcar`;
- confere byte a byte depois de restaurar.

### 7.2 GUI (`src/ui/`)

- **Janela:** Win32 + OpenGL 3 + ImGui com docking (`aplicativo.cpp`).
- **Doze painéis:** dispositivo, partições, navegação, clusters, mapa,
  hexadecimal, cache, escalonador, tarefas, travas, desfazer e ajuda.
- **`Sessao`** (`sessao.cpp`) é o estado compartilhado. Ao trocar de alvo,
  **cancela e espera** as tarefas antes de destruir o dispositivo
  (`:7-15`), para evitar uso de memória liberada.
- **Editor hexadecimal** (`painel_hexadecimal.cpp:380-407`) é o único painel
  que escreve. Agrupa as alterações por setor e grava pela pilha (`topo`), com
  um popup próprio de confirmação.
- **Abertura pela linha de comando:** `diskeditor.exe demo.img` abre o alvo em
  somente leitura (`aplicativo.cpp:463`).
- **Verificado na tela:** commit `e2d8645` e `PROJETO_DISKEDITOR.md` §9.1.

### 7.3 Modo didático (`src/didatico/`)

São 107 `Topico`s em 17 unidades. Cada um liga o **conceito do slide**, a
**estrutura real** e o **comando que mede**. A procedência é marcada como
"slide" ou "extensão" (`didatico.hpp:17-23`).

As 8 extensões são: escalonamento de disco, RAID, seek e latência, algoritmo
ótimo, GPT, alinhamento, UEFI e wear leveling.

Comandos: `disco-cli didatico --ementa`, `didatico <id>` e
`didatico --unidade=N`.

---

## 8. Como o projeto é testado

### 8.1 Sem framework, com estruturas fabricadas

`tests/prova.hpp` define `PROVA("nome") { CONFERE(...) }`. Uma falha não
interrompe os demais casos, e o executável devolve 0 se tudo passou, que é o
que o `ctest` observa. O arquivo temporário leva o PID no nome
(`prova.hpp:37-55`), para `ctest -j` não misturar arquivos.

Contagem por executável: bytes 8, tarefas 18, travas 37, banqueiro 17, cache 14,
escalonador 12, desfazer 30, MBR 15, GPT 23, FAT32 27, NTFS 44. **Total: 245.**
Todos passaram em 03/11/2026, também com `ctest -j 8` repetido dez vezes.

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
  à força os recursos da vítima de menor custo" (`teste_travas.cpp:1199`)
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

---

## 9. O que foi verificado na prática, e o que não foi

| Afirmação | Situação |
|---|---|
| 245 casos passam, também com `ctest -j 8` | **Verificado** (03/11/2026) |
| Imagem FAT32 da fábrica lida pelo leitor (partições, lacuna de 1 MiB, `?EGREDO.TXT`, nome longo, 12 faixas, espaço livre) | **Verificado** em `.img` |
| Ciclo `editar` → `desfazer` com SHA-256 idêntico | **Verificado** em `.img`. Em 03/11: original `8316AF1D…E853`, editado `F08A0516…C235`, desfeito `8316AF1D…E853` |
| Recusa sem `--escrita` (código 2) e na faixa vital (código 3) | **Verificado** em `.img` |
| Impasse com as quatro condições e prevenção recusando a ordem errada | **Verificado** (`travas`, `travas --prevencao`) |
| Enumeração de discos sem privilégio | **Verificado** no PC real |
| Leitura de setor recusada sem elevação | **Verificado** anteriormente (`PROJETO_DISKEDITOR.md` §9.1) |
| GUI aberta e funcional | **Verificado na tela** (commit `e2d8645`) |
| NTFS | **Só sobre o volume fabricado** dos testes |
| GPT | **Só sobre GPTs fabricadas** nos testes |
| Ler a GPT, a partição EFI e o `C:` deste PC | **Não feito**: exige administrador |
| Escrever em pendrive ou VHD | **Não feito** |
| ext4, LZNT1, exFAT, busca de bytes, edição por caminho | **Não implementado** |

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
| 05 p.20 | Buffering | Cache e leitura em blocos (não há DMA nem OVERLAPPED) |
| 06 p.7-10 | Instrução privilegiada, modo usuário × kernel | `CreateFileW` → `ERROR_ACCESS_DENIED`; `processoElevado` |
| 07 p.4, 18, 21 | PCB, listas, transições | `DescritorDeTarefa`, `prontos`/`espera`, `nomeDaTransicao` |
| 08 p.17-21 | FORK/JOIN, região crítica, produtor/consumidor | `criarSubtarefa`/`aguardar`; mutex; `FilaLimitada` |
| 09 p.3-7 | Test-and-set, espera ocupada, semáforos | `TravaDeGiro`, `Semaforo` |
| 09 p.11-25 | Deadlock: condições, prevenção, detecção, correção, grafo | `GerenciadorDeTravas` |
| 09 p.15-16, 26-29 | Banqueiro | `Banqueiro` |
| 10 p.5-20 | FIFO, SJF, circular, prioridade, múltiplas filas | `EscalonadorDeIO` |
| 11 p.18-33 | Partições, fragmentação externa, first/best-fit | Lacunas, `segmentosLivres`, `DispositivoDeVolume` |
| 12 p.16-30 | Paginação, ETP, page fault, working set, substituição | `CacheDeSetores` |
| 13 p.8-10 | Proteção R/W | `FaixaProtegida` |
| 14 p.23-26 | Partição/volume, diretório como tabela de símbolos | Camada 2; `listar`/`localizar` |
| 15 p.3-14 | Espaço livre e alocação contígua, encadeada, indexada | `EspacoLivre`, `faixasDe` |
| 15 p.23-24 | Cache de disco, write-through | `PoliticaDeEscrita` |
| 16 p.6-20 | Cluster, slack, FAT12/16/32, CHS, VFAT | FAT32 |
| 16 p.21-22 | NTFS, journaling | NTFS; `RegistroDeDesfazer` |
| 17 p.20 | Cartão SD | **não implementado** (exigiria ext4) |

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
(`disco_fisico_windows.cpp:354-360`). **Ler** é. O programa não pede elevação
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
obriga leitura e regravação extra a cada escrita. O comando `particoes`
relata isso.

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
(`gerenciador_travas.cpp:17-22`):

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

### Sobre escalonamento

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

### Sobre testes e engenharia

**O que é teste de mutação? Conte o incidente.**

Veja a seção 8.3.

**Por que fabricar imagens em vez de usar `mkfs`?**

Não há dependência externa, e fabricar obriga a entender cada campo. A
fragilidade é que fábrica e leitor podem errar juntos, e por isso falta o
volume real.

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

Nenhuma afirmação de E/S assíncrona aparece neste guia: a leitura é síncrona,
com `ReadFile` sem `OVERLAPPED`. Os 440 bytes de boot são **exibidos, não
decodificados**.
