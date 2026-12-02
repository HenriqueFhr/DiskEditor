# DiskEditor — Arquitetura e regras de desenvolvimento

**Trabalho Final — Sistemas Operacionais (CMP.185.0.1) — 2026/2**
Universidade Regional de Blumenau — FURB · Prof. Danton Cavalcanti Franco Junior

Este documento é o **contrato** do projeto: define as camadas, quem pode
chamar quem, e a quem pertence cada arquivo. Os cabeçalhos em `include/disco/`
são a forma normativa das interfaces; este texto explica as decisões.

---

## 1. Decisões de base

| Decisão | Escolha | Por quê |
|---|---|---|
| Linguagem | **C++20** | A matéria é sobre o metal. `CreateFileW` sobre `\\.\PhysicalDrive0`, `DeviceIoControl`, `std::thread`/`mutex`/`condition_variable` e leitura alinhada ao setor são chamados direto, sem runtime no meio. |
| Interface gráfica | painéis ancoráveis sobre Win32 + OpenGL 3 | A janela não exige biblioteca alguma fora do Windows SDK além da biblioteca de interface vendorizada. |
| Dependências externas | **somente a biblioteca de interface**, vendorizada em `external/` | Nenhum `mkfs`, `dd` ou biblioteca de sistema de arquivos. Tudo o que o programa sabe sobre FAT32, NTFS, MBR e GPT está no código do trabalho. |
| Build | CMake 3.25 + Ninja, GCC 14 portátil | Sem instalação no sistema, sem privilégio de administrador para compilar. |
| Ligação | **estática** (`-static`) | O trabalho é entregue como um `.exe` único, que roda em qualquer Windows. |
| Idioma do código | **português** nos identificadores do domínio | O valor acadêmico do trabalho está em mostrar que `CacheDeSetores::faltas` *é* a falta de página do slide. Um nome em inglês quebraria esse elo. |

---

## 2. As camadas

```
  Camada 4  APRESENTAÇÃO     src/ui/ (painéis) · src/cli/ (comandos)
                             ├─ navegação, editor hexadecimal, mapa de clusters
                             └─ painéis de métricas e modo didático
       ─────────────────────── só chama a camada 3 e a 0 ───────────────────────
  Camada 3  SISTEMA DE ARQ.  include/disco/arquivos/sistema_arquivos.hpp
                             ├─ VolumeFAT32   src/arquivos/fat32/
                             ├─ VolumeNTFS    src/arquivos/ntfs/
                             ├─ superbloco ext2/3/4   src/arquivos/ext4/  (só o superbloco;
                             │                         NÃO implementa SistemaDeArquivos)
                             ├─ fábrica do cartão SD do Raspberry Pi   src/arquivos/raspberry/
                             └─ sondas de eventos     src/arquivos/sondas_de_eventos.cpp
       ─────────────────────── só chama a camada 2 e a 1 ───────────────────────
  Camada 2  PARTICIONAMENTO  include/disco/particao/tabela_particoes.hpp
                             └─ MBR · GPT (CRC32 + cópia de segurança)
       ────────────────────────── só chama a camada 1 ─────────────────────────
  Camada 1  DISPOSITIVO      include/disco/dispositivo/dispositivo.hpp
                             ├─ DispositivoImagem        (.img)
                             ├─ DiscoFisicoWindows       (\\.\PhysicalDriveN)
                             ├─ DispositivoDeVolume      (recorte: base + limite)
                             ├─ decoradores: RegistroDeDesfazer → CacheDeSetores
                             │                                 → EscalonadorDeIO
                             └─ observarDispositivo e escreverComInterrupcoes
                                (dispositivo_observado.cpp: a ponte com os eventos)
       ──────────────────────────── só fala com o SO ──────────────────────────
  Camada 0  NÚCLEO DE APOIO  GerenciadorDeTarefas · GerenciadorDeTravas ·
                             Banqueiro · bytes (endianness, CRC32, GUID, datas) ·
                             EscalonadorDeCpu (processos, simulação determinística) ·
                             DespachanteDeEventos (o vetor de interrupção)
```

### A pilha de dispositivos é a "máquina de níveis"

Cada decorador **é** um `Dispositivo` e **envolve** um `Dispositivo`, oferecendo a
mesma interface com mais serviço. É, literalmente, a máquina de níveis da
unidade 1:

```
  cliente
    │  lerSetores(LBA 4096, 8 setores)
    ▼
  RegistroDeDesfazer   anota o antes e o depois de cada escrita, confere faixas protegidas
    ▼
  CacheDeSetores       responde do cache se a moldura for válida; senão, falta de página
    ▼
  EscalonadorDeIO      enfileira a requisição; a servidora a atende pela política escolhida
    ▼
  DiscoFisicoWindows   SetFilePointerEx + ReadFile, alinhado ao setor
```

Montada por `montarPilha()`. É a montagem — não a disciplina de quem chama —
que garante que nenhuma escrita escape do registro de desfazer.

---

## 3. Regras invioláveis

1. **Só a camada 1 acessa o alvo.** Nenhum arquivo fora de `src/dispositivo/`
   pode abrir, ler ou gravar o disco, a imagem ou um volume por API do
   hospedeiro — nem com `CreateFileW`, nem com `<fstream>`, nem com a API de
   sistema de arquivos do Windows. Acima da camada 1 existe apenas
   `lerSetores` e `escreverSetores`.

   A proibição é sobre **chegar aos dados do alvo por fora**, não sobre a API
   do Windows em geral: a camada 4 usa `<windows.h>` legitimamente para criar
   a janela, tratar mensagens e abrir o diálogo de escolha de arquivo — do
   diálogo ela extrai um *caminho*, que entrega à camada 1. O teste para saber
   se um uso é legítimo: se o código lê bytes do disco sem passar por
   `Dispositivo`, está errado.

2. **Transferência é de setores inteiros e alinhada.** Pedidos desalinhados são
   resolvidos **só** em `Dispositivo::lerFaixa` e `escreverFaixa`, que leem os
   setores que contêm a faixa e recortam em memória. Nenhum outro lugar do
   programa trata alinhamento.

3. **Nenhuma camada superior conhece a inferior pelo tipo concreto.** A camada 3
   recebe um `DispositivoPtr`, nunca um `DiscoFisicoWindows*`. A camada 4
   recebe um `SistemaDeArquivos*`, nunca um `VolumeNTFS*` — é isso que faz
   navegação, mapa e editor hexadecimal funcionarem igual em FAT32 e NTFS, sem
   uma linha de condicional por tipo.

4. **Estrutura de disco inválida não lança: relata.** Um disco corrompido
   também precisa ser inspecionável — é para isso que a ferramenta existe. O
   relato vai em `achados` / campos de conferência. Exceção só para falha do
   dispositivo (`ErroDeDispositivo`) ou estrutura irrecuperavelmente ilegível
   (`ErroDeEstrutura`).

5. **Nada de trabalho longo dentro de `Painel::desenhar()`.** O desenho roda a
   cada quadro; trabalho ilimitado ali trava a janela. Varredura da tabela de
   arquivos, mapa de ocupação, busca por sequência de bytes e qualquer coisa
   proporcional ao tamanho do disco vão obrigatoriamente para o
   `GerenciadorDeTarefas`.

   Uma leitura **limitada e sob demanda** é permitida: o editor hexadecimal lê
   os poucos setores da janela visível quando o LBA em foco muda — não a cada
   quadro —, com `Prioridade::Interativa`, e normalmente servida pelo cache. O
   critério é o limite: se o custo cresce com o tamanho do disco, é tarefa; se
   é um número fixo e pequeno de setores disparado por uma ação do usuário,
   pode ficar no desenho.

   Esta regra é o motivo pelo qual o programa **precisa** de concorrência — ela
   não é enfeite para cumprir ementa.

6. **O byte de tipo do MBR e o GUID da GPT são declaratórios e podem mentir.**
   A identificação do sistema de arquivos vem sempre do conteúdo do setor de
   boot. O mesmo vale para `BS_FilSysType` da FAT, que os slides observam ser
   meramente informativa: o tipo de FAT é determinado pela **contagem de
   clusters**, conforme a especificação.

7. **Escrita: somente leitura por padrão.** As regras completas estão na
   seção 6. Duas delas mudaram em 11/2026 e moram na camada 1, e não na
   interface: o registro de desfazer é salvo **antes** de o setor mudar
   (write-ahead, commit `c3641ba`), e a escrita no disco do sistema é recusada
   pela **identidade** do disco físico, e não pelo texto do caminho (commit
   `b2ba751`).

---

## 4. Propriedade de arquivos

Trabalho em paralelo sem conflito. **Cada arquivo tem um dono; ninguém edita o
arquivo de outro.**

| Módulo | Arquivos | Camada |
|---|---|---|
| **Infraestrutura** (comum) | `CMakeLists.txt`, `compilar.ps1`, `include/disco/**` exceto os cabeçalhos atribuídos abaixo, `src/nucleo/bytes.cpp`, `src/dispositivo/dispositivo.cpp`, `src/dispositivo/imagem.cpp`, `src/dispositivo/disco_fisico_windows.cpp`, `src/arquivos/sistema_arquivos.cpp`, `src/arquivos/montagem.cpp`, `tests/prova.hpp`, `tests/teste_bytes.cpp` | 0, 1 |
| **Dispositivo** | `src/dispositivo/cache_setores.cpp`, `escalonador_io.cpp`, `registro_desfazer.cpp`, `pilha.cpp`; `tests/teste_cache.cpp`, `teste_escalonador.cpp`, `teste_desfazer.cpp` | 1 |
| **Partições** | `src/particao/*.cpp` (`mbr.cpp`, `gpt.cpp`, `tabela_particoes.cpp`, `tipos.cpp`); `tests/teste_mbr.cpp`, `teste_gpt.cpp` | 2 |
| **FAT32** | `src/arquivos/fat32/*.cpp` (`bpb.cpp`, `diretorio.cpp`, `volume_fat32.cpp`, `fabrica.cpp`), `include/disco/arquivos/fat32.hpp`; `tests/teste_fat32.cpp` | 3 |
| **NTFS** | `src/arquivos/ntfs/*.cpp` (`setor_de_boot.cpp`, `registro_mft.cpp`, `atributos.cpp`, `data_runs.cpp`, `indice.cpp`, `volume_ntfs.cpp`, `fabrica.cpp`), `include/disco/arquivos/ntfs.hpp`; `tests/teste_ntfs.cpp` | 3 |
| **Concorrência** | `src/nucleo/gerenciador_tarefas.cpp`, `gerenciador_travas.cpp`, `banqueiro.cpp`; `tests/teste_tarefas.cpp`, `teste_travas.cpp`, `teste_banqueiro.cpp` | 0 |
| **Escalonador de CPU** (merge `1a18149`) | `include/disco/nucleo/escalonador_cpu.hpp`, `src/nucleo/escalonador_cpu.cpp`, `src/cli/comandos_cpu.cpp`, `src/ui/painel_escalonador_cpu.cpp`; `tests/teste_escalonador_cpu.cpp` | 0, 4 |
| **Vetor de eventos** (merge `70c348b`) | `include/disco/nucleo/vetor_de_eventos.hpp`, `src/nucleo/vetor_de_eventos.cpp` (despachante); `include/disco/dispositivo/dispositivo_observado.hpp`, `src/dispositivo/dispositivo_observado.cpp` (observador e escrita interrompível); `include/disco/arquivos/sondas_de_eventos.hpp`, `src/arquivos/sondas_de_eventos.cpp` (sondas); `src/cli/comandos_eventos.cpp`; `tests/teste_eventos.cpp` | 0, 1, 3, 4 |
| **ext4 e Raspberry Pi** (merge `dfee2ae`) | `include/disco/arquivos/ext4.hpp`, `src/arquivos/ext4/superbloco.cpp`; `include/disco/arquivos/raspberry.hpp`, `src/arquivos/raspberry/fabrica_rpi.cpp`; `src/cli/comandos_rpi.cpp`; `tests/teste_ext4.cpp`, `teste_rpi.cpp` | 3, 4 |
| **Segurança** (commit `b2ba751`) | `tests/teste_fuzz.cpp` (fuzzer de estruturas) e `tests/teste_seguranca.cpp` (um caso por defeito corrigido). As correções ficaram nos arquivos dos módulos donos. | — |
| **Interface gráfica** | `src/ui/*.cpp` (`aplicativo.cpp`, `sessao.cpp` e os `painel_*.cpp`, treze desde o painel do escalonador de CPU) | 4 |
| **Linha de comando** | `src/cli/main.cpp`, `alvo.cpp`, `comandos_discos.cpp`, `comandos_dispositivo.cpp`, `comandos_particoes.cpp`, `comandos_arquivos.cpp`, `comandos_imagem.cpp` | 4 |
| **Modo didático** | `include/disco/didatico/didatico.hpp`, `src/didatico/*.cpp` (`base.cpp` e os quatro `topicos_*.cpp`); em `src/cli/`: `comandos_mapa.cpp`, `comandos_concorrencia.cpp`, `comandos_bench.cpp`, `comandos_didatico.cpp`, `comandos_editar.cpp` | 4 |
| **Documentação** | `README.md`, `PROJETO_DISKEDITOR.md`, `docs/ARQUITETURA.md`, `docs/RETOMAR.md`, `docs/GUIA_DO_PROJETO.md`, `docs/ROTEIRO_APRESENTACAO.md`, `docs/RELATORIO_FINAL.md`, `docs/ementa/*.md` | — |

Os comandos de medida e de edição (`mapa`, `alocacao`, `slack`, `tarefas`,
`travas`, `banqueiro`, `bench`, `didatico`, `editar`, `desfazer`, `registro`;
`cpu`, `eventos`, `imagem-rpi` e `superbloco` pertencem aos módulos acima)
ficam em `src/cli/`, mas pertencem ao módulo didático. Cada um deles termina
com o parágrafo que liga o número medido ao conceito do slide, e esse texto
precisa ficar coerente com a base de tópicos.

**Se um cabeçalho público precisar mudar**, não altere: relate a necessidade. O
cabeçalho é contrato de mais de um módulo, e uma mudança unilateral quebra o
trabalho de outra pessoa.

`CMakeLists.txt` **nunca** precisa ser editado para acrescentar código: os
fontes são coletados por `GLOB CONFIGURE_DEPENDS`. Basta criar o `.cpp` no
diretório do módulo. Um `tests/teste_*.cpp` novo vira um executável de teste
automaticamente.

---

## 4.1 Versionamento com agentes em paralelo

**Nunca use `git add -A` enquanto houver trabalho em paralelo na árvore.**
Commite por caminho explícito.

Isto não é preferência de estilo: já custou caro. Durante a auditoria de
31/10, um `git add -A` varreu `src/nucleo/gerenciador_travas.cpp` no exato
momento em que uma varredura de mutação tinha um mutante aplicado na cópia de
trabalho. O commit `a70d3a9` gravou no HEAD uma versão em que a correção de
impasse **escolhia a vítima, anunciava a correção e não liberava os recursos
dela**. O defeito sobreviveu no HEAD até alguém notar que
`git diff --stat` não fechava.

Três coisas salvaram o caso, e vale saber quais:

1. a suíte de testes pegava o defeito — compilar a versão do HEAD faz
   `teste_travas` falhar no caso "a correção toma à força os recursos da vítima
   de menor custo";
2. a cópia de trabalho estava correta, então nada se perdeu;
3. alguém conferiu `git diff` em vez de confiar que a árvore estava limpa.

A regra prática: antes de commitar, rode `git status --short` e commite apenas
os caminhos que você mesmo alterou. Se um arquivo de outro módulo aparecer
modificado sem que você o tenha tocado, **não o inclua** — ou pior que perder o
trabalho dele, você grava um estado intermediário como se fosse final.

---

## 5. Compilar e testar

```powershell
.\compilar.ps1                      # tudo
.\compilar.ps1 -Alvo disco          # só a biblioteca (camadas 0 a 3)
.\compilar.ps1 -Alvo teste_gpt      # um teste só
.\compilar.ps1 -Pasta build-ntfs    # pasta de build separada
.\compilar.ps1 -Testar              # compila e roda todos os testes
```

O toolchain portátil está em `C:\Users\henri\devtools` (GCC 14.2, Ninja, GDB) e
não foi instalado no sistema. Para remover: apagar a pasta.

`libdisco.a` é biblioteca estática: ela **compila e linka mesmo com símbolos
ainda não implementados**. Só os executáveis que os referenciam é que falham.
Por isso, durante o desenvolvimento em paralelo, cada módulo construiu `disco`
e o seu próprio `teste_*` desde o primeiro dia, e `disco-cli` e `diskeditor`
só linkaram quando todos os módulos ficaram prontos. Esse marco foi atingido em
30/10/2026 (commit `e396704`). Em 10/11/2026, no commit `317f99a`, os dois
executáveis linkam sem aviso de compilação e os 17 executáveis de teste
passam, com 360 casos: bytes 8, tarefas 18, travas 37, banqueiro 17,
escalonador de CPU 28, eventos 40, cache 14, escalonador 12, desfazer 35,
MBR 15, GPT 23, FAT32 27, NTFS 44, ext4 15, Raspberry Pi 14, segurança 10 e
fuzz 3 (o terceiro caso do fuzz percorre 3000 imagens mutadas). Em
01/12/2026, com as pendências P1 a P3 (`docs/PENDENCIAS.md`), passaram a ser
20 executáveis e 388 casos: SHA-256 e BitLocker 11, diário de operações 6 e
pasta protegida 11. No mesmo dia, o acabamento acrescentou o `teste_cli`
(13 casos, roda o executável `disco-cli` de fora) e 2 casos à pasta
protegida: **21 executáveis e 403 casos**. Ainda em 01/12, a busca de bytes
(`teste_busca`, 12 casos) e os casos de `buscar` e `gravar` no `teste_cli`
(+7) levaram a **22 executáveis e 422 casos**; a validação final do mesmo
dia acrescentou 3 (registro atômico, offset perto de 2^64, diário sem o
conteúdo do argv): **425 casos**; o registro ilegível que bloqueia a escrita
e a opção sem valor distinguida de `=1` levaram a **429**; o teste em
hardware real (pendrive, disco do sistema) acrescentou 6: **435**; o ensaio da
demonstração da GUI achou o desfazer com a pasta do registro afrouxada no meio
da sessão (o disco voltava e o registro não), corrigido com 1 caso: **436**; e
o painel de tarefas, com "setores lidos" sempre em 0 e sem como limpar as
terminadas, mais 1: **437**. Fora do
`ctest` há `tests/gui/teste_gui_disco_fisico.cpp`, que compila a `Sessao` da
GUI e grava num disco físico. Ele exige administrador e um disco de teste e
roda por `scripts/teste-gui-disco-fisico.ps1`. Fica em `tests/gui/` para não
entrar no GLOB de `tests/teste_*.cpp`.

Trabalhando em paralelo, use `-Pasta build-<seumodulo>`: duas invocações do
Ninja na mesma pasta se atropelam.

---

## 6. Segurança da escrita

Editar o disco cru pode corromper o sistema de arquivos ou impedir o Windows de
iniciar. As regras são aplicadas pela **camada 1**, não pela interface:

1. **Somente leitura por padrão.** A escrita exige liberação explícita.
2. **O disco do sistema é somente leitura, sempre.** `listarDiscosDoSistema()`
   marca qual é (`ehDiscoDoSistema`) consultando onde está o volume de boot.
   Desde o commit `b2ba751`, a recusa é feita pela **identidade** do
   dispositivo, na própria camada 1: `abrirDiscoFisico`, ao abrir para escrita,
   pergunta ao Windows o número do disco físico
   (`IOCTL_STORAGE_GET_DEVICE_NUMBER`) e o compara com o do disco do sistema;
   se não conseguir descobrir, recusa. Antes, a comparação era pelo **texto**
   do caminho, e `//./PhysicalDrive0`, o nome em minúsculas ou `\\.\C:`
   passavam. O Windows, de todo modo, recusa a escrita em setores de volume
   montado — `ERROR_ACCESS_DENIED` —, e a mensagem do programa explica isso.
3. **Faixas vitais protegidas.** Cada sistema de arquivos declara em
   `faixasVitais()` onde estão tabela de partições, FAT, MFT, `$Bitmap` e setor
   de boot. O `RegistroDeDesfazer` **recusa** escrita nelas.
4. **Registro de desfazer, gravado antes (write-ahead).** Antes de cada
   escrita, o conteúdo original é lido e guardado com data, LBA, bytes antigos
   e novos, em arquivo persistente, e o arquivo é **salvo antes de o setor
   mudar**: se o registro não puder ser salvo, a escrita não acontece (commit
   `c3641ba`; antes, o setor era gravado primeiro, e num disco físico o
   registro falhava depois da escrita). O registro de um disco físico vai para
   `%ProgramData%\DiskEditor\PhysicalDriveN.desfazer.txt`, numa pasta com dono
   Administradores e permissões só de administrador, conferidas antes de ler e
   de gravar o registro (até 01/12/2026 era `%LOCALAPPDATA%`, que qualquer
   processo do usuário grava; ver `pasta_protegida.hpp`). O desfazer confere que o disco
   ainda contém o "depois" de cada anotação antes de restaurar, mostra o antes
   e depois, avisa quando a restauração cai numa faixa protegida e pede
   confirmação (CLI e GUI). É a mesma técnica de
   *journaling* que o programa inspeciona no `$LogFile`.
5. **Confirmação explícita**, com hexdump de antes e depois.
6. **Verificação após gravar.** O setor é relido e comparado.
7. **Alvos de teste de escrita:** arquivos `.img`, discos virtuais VHD/VHDX e
   pendrives. Nunca o `C:`. Desde 01/12/2026 a escrita foi verificada num
   pendrive real (FAT32 e NTFS, MBR e GPT) e num VHD, pela CLI
   (`scripts/teste-formatos.ps1` e `teste-alvo-fisico.ps1`) e pela `Sessao` da
   GUI (`teste-gui-disco-fisico.ps1`). Para escrever em disco físico, a camada
   1 trava e desmonta os volumes do disco (FSCTL_LOCK_VOLUME +
   FSCTL_DISMOUNT_VOLUME) e segura a trava enquanto o disco estiver aberto: o
   Windows nega escrita crua em volume montado. Os scripts que apagam um disco
   (`teste-formatos.ps1`, `formatar-pendrive.ps1`) só aceitam disco USB que não
   seja o do sistema e cujo modelo contenha o nome passado em `-Modelo`.
8. **Interpretação de bytes hostis.** Toda estrutura lida de um alvo é tratada
   como possivelmente forjada: tamanhos e posições são conferidos antes de
   alocar ou somar (revisão de segurança, commit `b2ba751`, com um caso por
   defeito em `tests/teste_seguranca.cpp` e um fuzzer em `tests/teste_fuzz.cpp`).
   É a regra 4 da seção 3 aplicada a quem quer derrubar o programa.

---

## 7. Vínculo com o plano de ensino

O levantamento completo dos tópicos, slide por slide, com os ganchos de
implementação, está em:

- `docs/ementa/topicos-01-10.md` — conceitos, hardware, software, tipos de SO,
  multiprogramáveis, estrutura do SO, processos I a III, escalonamento
- `docs/ementa/topicos-11-17.md` — gerência de memória I a III, sistema de
  arquivos I a III, sistemas embarcados

Desses cerca de 190 tópicos saiu a **base didática do programa**:
**117 tópicos em 17 unidades**, 106 dos slides e 11 de extensão declarada, em
`src/didatico/` (`topicos_fundamentos.cpp`, `topicos_processos.cpp`,
`topicos_memoria.cpp`, `topicos_arquivos.cpp`). Cada tópico registra o texto
do conceito, a estrutura real de disco ou do programa que o materializa e o
comando que mede o número correspondente. A base é a fonte normativa desta
seção. A tabela abaixo é um resumo, e a tabela completa é gerada por:

```
disco-cli didatico --ementa        tópico × onde aparece, nas 17 unidades
disco-cli didatico --unidade=12    só os tópicos de uma unidade
disco-cli didatico <id>            a ficha completa de um tópico
```

Os tópicos que ficaram de fora não têm contrapartida observável num programa
em modo usuário que lê setores. São eles: hardware e histórico (UCP,
barramento, pipelining, fases e tipos de sistema), DMA e E/S assíncrona, troca
de mensagens, jantar dos filósofos, escalonamento de tempo real e de
multiprocessadores, overlay e partições estáticas/dinâmicas de memória,
senhas, HPFS, RTOS e Linux embarcado. A ACL saiu desta lista em 01/12/2026:
o registro de desfazer de disco físico fica numa pasta cuja DACL o programa
cria e confere entrada por entrada (tópico `lista-de-controle-de-acesso`);
a ACL dos arquivos do NTFS (`$Secure`) continua não decodificada.

Resumo de onde cada unidade aparece **em código executável**:

| Unidade | Tópico | Onde, no programa |
|---|---|---|
| 1 | Máquina de níveis, independência de dispositivo | A pilha de decoradores da camada 1 |
| 1, 6 | Instrução privilegiada, modo usuário × núcleo | `processoElevado()`; o `ERROR_ACCESS_DENIED` ao abrir o disco sem elevação |
| 2 | Hierarquia de memória, ciclo de leitura | `CacheDeSetores`: molduras, LBA corrente, buffer de setor |
| 2 | Boot, MBR | Os 440 bytes de código de inicialização, isolados em `TabelaDeParticoes::codigoDeInicializacao` e exibidos (não desmontados) |
| 3 | Endereço lógico × físico, relocação | `lbaDoCluster()`: `LBA = base + (cluster − primeiro) × setores_por_cluster` |
| 4, 5 | Concorrência, ocupação 30% × 90% | `GerenciadorDeTarefas` em modo monotarefa × multitarefa, com ocupação medida |
| 5 | Buffering | Leitura em blocos de vários setores e o cache de setores como buffer. DMA e E/S assíncrona (`OVERLAPPED`) **não** estão no programa: a leitura do disco físico é síncrona (`ReadFile` sem `OVERLAPPED`) |
| 5 | Interrupção × exceção, vetor de interrupção, máscara, prioridade, os cinco passos | `DespachanteDeEventos` (vetor de 10 entradas, pendentes, máscara, `SecaoSemInterrupcoes`), `escreverComInterrupcoes` (Ctrl-C adiado, Ctrl-Break desfaz a escrita) e as sondas; comando `eventos`. É uma analogia em modo usuário: não toca a IDT e a fronteira de instrução é explícita. Ctrl-C e Ctrl-Break reais do Windows conferidos em 10/11 |
| 7, 8 | PCB, estados, transições, árvore de processos | `DescritorDeTarefa` e o registro de `dispatch`/`timerunout`/`wakeup` |
| 8, 9 | Exclusão mútua, produtor/consumidor, semáforos | `Semaforo`, `FilaLimitada`, `TravaDeGiro` (test-and-set, para comparação) |
| 9 | Deadlock, Coffman, banqueiro, redução de grafo | `GerenciadorDeTravas`, `Banqueiro` |
| 10 | FIFO, SJF/SRTF, circular, prioridades, múltiplas filas (com e sem realimentação), preemptivo × não preemptivo, starvation e envelhecimento | `EscalonadorDeCpu`: processos com rajadas de CPU e E/S, Gantt, turnaround, espera e resposta; comando `cpu` (`--comparar`, cargas `exemplo`, `cpu-io`, `starvation`). As mesmas políticas sobre requisições de disco no `EscalonadorDeIO` (`bench --escalonador=todas`) |
| 10 (ext.) | Escalonamento de disco: SSTF, SCAN, C-SCAN | O mesmo escalonador, sobre a posição do cabeçote |
| 11, 15 | Áreas livres, first/best/worst-fit, fragmentação externa | `EspacoLivre::segmentosLivres`, lacunas da tabela de partições |
| 12 | Memória virtual, ETP, falta de página, dirty bit | `MolduraDeCache` com bits de validade, modificação e referência |
| 12, 15 | Substituição: aleatória, FIFO, LRU, NRU, LFU, segunda chance | `PoliticaDeSubstituicao`, trocável em tempo de execução; `bench --substituicao=todas` e `bench --cache=N1,N2,...` (curva de faltas e procura da anomalia de Belady) |
| 13 | Segmentação com paginação, base e limite, bits R/W | `DispositivoDeVolume` (base + limite); `FaixaProtegida` |
| 14 | Diretório como tabela de símbolos, métodos de acesso | `listar()` / `localizar()`, resolvendo caminho passo a passo |
| 15 | Alocação contígua, encadeada, indexada | `faixasDe()`: cadeia FAT × *data runs* do NTFS |
| 15 | Espaço livre: bitmap, lista encadeada, tabela de segmentos | `EspacoLivre`, com as três representações sobre os mesmos dados |
| 16 | Cluster, slack space, FAT12/16/32, FAT1/FAT2, VFAT | `EntradaDeDiretorio::slack()`; contagem de clusters; nomes longos |
| 16 | NTFS: MFT, journaling | `VolumeNTFS`; `metadados()` mostrando `$MFT`, `$Bitmap`, `$LogFile`; o `RegistroDeDesfazer` como journal do próprio programa (`editar`, `desfazer`, `registro`) |
| 16 | NTFS: compressão, esparsos | Atributos comprimidos (LZNT1) reconhecidos e com leitura recusada; esparsos lidos com os buracos como zeros. A descompressão não está implementada. A ACL dos arquivos do NTFS não é decodificada; a ACL entra na base pelo tópico `lista-de-controle-de-acesso` (unidade 15), com a pasta protegida do registro |
| 17 | Firmware, UEFI, alinhamento em flash | `Particao::alinhadaEm()` e `particoes --detalhe`, que informa o alinhamento a 1 MiB e o maior alinhamento da partição. A partição EFI do próprio PC exige administrador e ainda não foi lida |
| 17 | Cartão SD de Raspberry Pi | `imagem-rpi` gera o layout do pi-gen (MBR, `bootfs` FAT32 no LBA 16384 com alinhamento de 8 MiB, `rootfs` ext4, PARTUUID coerente com o `cmdline.txt`); `superbloco` decodifica o superbloco ext4. Do ext4 só se lê o superbloco, os binários de firmware são stubs, a imagem não monta no Linux, e nenhum cartão físico foi lido |

---

## 8. Convenções de código

- **Nomes**: classes em `MaiusculaCamelo`, funções e variáveis em
  `minusculaCamelo`, membros privados com sufixo `_`, constantes em
  `kMaiusculaCamelo`. Domínio em português; API de bibliotecas externas e do Windows ficam
  como são.
- **Comentários explicam *por quê*, não *o quê*.** Em especial: quando um campo
  de estrutura de disco tem comportamento surpreendente (o `0xE5` da FAT, o
  *fixup* do registro MFT, o endianness misto do GUID), o comentário registra a
  razão. É esse comentário que vira texto do relatório.
- **Sem variável global mutável.** Estado compartilhado vive na `Sessao` ou no
  gerenciador correspondente, com trava explícita.
- **Interpretação por deslocamento explícito**, com `leLe<T>(buf, offset)` —
  nunca sobrepondo um `struct` ao buffer. Os campos das estruturas de disco não
  são alinhados, e o `#pragma pack` seria uma suposição não portável sobre o
  compilador.
- **Toda leitura confere limites** (`exigeFaixa`) e lança em vez de devolver
  lixo.
- Estão ligados `-Wall -Wextra -Wpedantic -Wshadow -Wconversion
  -Wsign-conversion -Wcast-qual -Wdouble-promotion -Wnon-virtual-dtor
  -Woverloaded-virtual -Wmissing-declarations` (`CMakeLists.txt`), e a meta é
  zero aviso. Num programa que interpreta bytes crus, um aviso de conversão
  implícita quase sempre é um erro de decodificação.
