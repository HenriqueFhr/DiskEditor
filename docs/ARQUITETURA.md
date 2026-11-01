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
| Interface gráfica | **Dear ImGui 1.92.9b (branch `docking`)**, backends Win32 + OpenGL 3 | Painéis dockáveis como no ImHex. Essa combinação de backends não exige GLFW nem biblioteca alguma fora do Windows SDK. |
| Dependências externas | **somente o ImGui**, vendorizado em `external/imgui` | Nenhum `mkfs`, `dd` ou biblioteca de sistema de arquivos. Tudo o que o programa sabe sobre FAT32, NTFS, MBR e GPT está no código do trabalho. |
| Build | CMake 3.25 + Ninja, GCC 14 portátil | Sem instalação no sistema, sem privilégio de administrador para compilar. |
| Ligação | **estática** (`-static`) | O trabalho é entregue como um `.exe` único, que roda em qualquer Windows. |
| Idioma do código | **português** nos identificadores do domínio | O valor acadêmico do trabalho está em mostrar que `CacheDeSetores::faltas` *é* a falta de página do slide. Um nome em inglês quebraria esse elo. |

### O que foi aproveitado do ImHex, e o que não foi

O ImHex (em `Disk/ImHex`) foi usado como referência de **arquitetura**, não de
código. Aproveitado:

| Ideia do ImHex | Onde está aqui |
|---|---|
| `Provider` — uma fonte de bytes abstrata | `disco::Dispositivo` |
| `CachedProvider` — cache envolvendo um provider | `disco::CacheDeSetores` |
| `undo_redo/` — histórico de alterações | `disco::RegistroDeDesfazer` |
| `TaskManager` — trabalho longo em segundo plano | `disco::GerenciadorDeTarefas` |
| `View` + registro de conteúdo | `disco::ui::Painel` + `RegistroDePaineis` |
| `disk_provider.cpp` — acesso ao disco físico | `src/dispositivo/disco_fisico_windows.cpp` |

**Deliberadamente não aproveitado:** plugins em DLL, *pattern language*, barramento
de eventos, conquistas, localização, gerenciador de temas e tutoriais. São o que
faz o ImHex ter centenas de milhares de linhas, e não acrescentariam nada ao que
a disciplina avalia.

---

## 2. As camadas

```
  Camada 4  APRESENTAÇÃO     src/ui/ (painéis ImGui) · src/cli/ (comandos)
                             ├─ navegação, editor hexadecimal, mapa de clusters
                             └─ painéis de métricas e modo didático
       ─────────────────────── só chama a camada 3 e a 0 ───────────────────────
  Camada 3  SISTEMA DE ARQ.  include/disco/arquivos/sistema_arquivos.hpp
                             ├─ VolumeFAT32   src/arquivos/fat32/
                             └─ VolumeNTFS    src/arquivos/ntfs/
       ─────────────────────── só chama a camada 2 e a 1 ───────────────────────
  Camada 2  PARTICIONAMENTO  include/disco/particao/tabela_particoes.hpp
                             └─ MBR · GPT (CRC32 + cópia de segurança)
       ────────────────────────── só chama a camada 1 ─────────────────────────
  Camada 1  DISPOSITIVO      include/disco/dispositivo/dispositivo.hpp
                             ├─ DispositivoImagem        (.img)
                             ├─ DiscoFisicoWindows       (\\.\PhysicalDriveN)
                             ├─ DispositivoDeVolume      (recorte: base + limite)
                             └─ decoradores: RegistroDeDesfazer → CacheDeSetores
                                                               → EscalonadorDeIO
       ──────────────────────────── só fala com o SO ──────────────────────────
  Camada 0  NÚCLEO DE APOIO  GerenciadorDeTarefas · GerenciadorDeTravas ·
                             Banqueiro · bytes (endianness, CRC32, GUID, datas)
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
   seção 6.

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
| **Interface gráfica** | `src/ui/*.cpp` (`aplicativo.cpp`, `sessao.cpp` e os doze `painel_*.cpp`) | 4 |
| **Linha de comando** | `src/cli/main.cpp`, `alvo.cpp`, `comandos_discos.cpp`, `comandos_dispositivo.cpp`, `comandos_particoes.cpp`, `comandos_arquivos.cpp`, `comandos_imagem.cpp` | 4 |
| **Modo didático** | `include/disco/didatico/didatico.hpp`, `src/didatico/*.cpp` (`base.cpp` e os quatro `topicos_*.cpp`); em `src/cli/`: `comandos_mapa.cpp`, `comandos_concorrencia.cpp`, `comandos_bench.cpp`, `comandos_didatico.cpp`, `comandos_editar.cpp` | 4 |
| **Documentação** | `README.md`, `PROJETO_DISKEDITOR.md`, `docs/ARQUITETURA.md`, `docs/RETOMAR.md`, `docs/ementa/*.md` | — |

Os comandos de medida e de edição (`mapa`, `alocacao`, `slack`, `tarefas`,
`travas`, `banqueiro`, `bench`, `didatico`, `editar`, `desfazer`, `registro`)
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
30/10/2026 (commit `e396704`). Hoje os dois executáveis linkam e os 11
executáveis de teste passam, com 240 casos: bytes 8, cache 14, escalonador 12,
MBR 15, GPT 22, desfazer 30, FAT32 27, NTFS 44, tarefas 18, travas 33,
banqueiro 17.

Trabalhando em paralelo, use `-Pasta build-<seumodulo>`: duas invocações do
Ninja na mesma pasta se atropelam.

---

## 6. Segurança da escrita

Editar o disco cru pode corromper o sistema de arquivos ou impedir o Windows de
iniciar. As regras são aplicadas pela **camada 1**, não pela interface:

1. **Somente leitura por padrão.** A escrita exige liberação explícita.
2. **O disco do sistema é somente leitura, sempre.** `listarDiscosDoSistema()`
   marca qual é (`ehDiscoDoSistema`) consultando onde está o volume de boot. O
   Windows, de todo modo, recusa a escrita em setores de volume montado —
   `ERROR_ACCESS_DENIED` —, e a mensagem do programa explica isso.
3. **Faixas vitais protegidas.** Cada sistema de arquivos declara em
   `faixasVitais()` onde estão tabela de partições, FAT, MFT, `$Bitmap` e setor
   de boot. O `RegistroDeDesfazer` **recusa** escrita nelas.
4. **Registro de desfazer.** Antes de cada escrita, o conteúdo original é lido e
   guardado com data, LBA, bytes antigos e novos, em arquivo persistente. É a
   mesma técnica de *journaling* que o programa inspeciona no `$LogFile`.
5. **Confirmação explícita**, com hexdump de antes e depois.
6. **Verificação após gravar.** O setor é relido e comparado.
7. **Alvos de teste de escrita:** arquivos `.img`, discos virtuais VHD/VHDX e
   pendrives. Nunca o `C:`.

---

## 7. Vínculo com o plano de ensino

O levantamento completo dos tópicos, slide por slide, com os ganchos de
implementação, está em:

- `docs/ementa/topicos-01-10.md` — conceitos, hardware, software, tipos de SO,
  multiprogramáveis, estrutura do SO, processos I a III, escalonamento
- `docs/ementa/topicos-11-17.md` — gerência de memória I a III, sistema de
  arquivos I a III, sistemas embarcados

Desses cerca de 190 tópicos saiu a **base didática do programa**:
**107 tópicos em 17 unidades**, 99 dos slides e 8 de extensão declarada, em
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
barramento, pipelining, fases e tipos de sistema), interrupções e DMA, troca
de mensagens, jantar dos filósofos, escalonamento de tempo real e de
multiprocessadores, overlay e partições estáticas/dinâmicas de memória,
senhas e ACL do NTFS, HPFS, RTOS e Linux embarcado.

Resumo de onde cada unidade aparece **em código executável**:

| Unidade | Tópico | Onde, no programa |
|---|---|---|
| 1 | Máquina de níveis, independência de dispositivo | A pilha de decoradores da camada 1 |
| 1, 6 | Instrução privilegiada, modo usuário × núcleo | `processoElevado()`; o `ERROR_ACCESS_DENIED` ao abrir o disco sem elevação |
| 2 | Hierarquia de memória, ciclo de leitura | `CacheDeSetores`: molduras, LBA corrente, buffer de setor |
| 2 | Boot, MBR | Os 440 bytes de código de inicialização, isolados em `TabelaDeParticoes::codigoDeInicializacao` e exibidos (não desmontados) |
| 3 | Endereço lógico × físico, relocação | `lbaDoCluster()`: `LBA = base + (cluster − primeiro) × setores_por_cluster` |
| 4, 5 | Concorrência, ocupação 30% × 90% | `GerenciadorDeTarefas` em modo monotarefa × multitarefa, com ocupação medida |
| 5 | Buffering | Leitura em blocos de vários setores e o cache de setores como buffer. Interrupção, DMA e E/S assíncrona (`OVERLAPPED`) **não** estão no programa: a leitura do disco físico é síncrona (`ReadFile` sem `OVERLAPPED`) |
| 7, 8 | PCB, estados, transições, árvore de processos | `DescritorDeTarefa` e o registro de `dispatch`/`timerunout`/`wakeup` |
| 8, 9 | Exclusão mútua, produtor/consumidor, semáforos | `Semaforo`, `FilaLimitada`, `TravaDeGiro` (test-and-set, para comparação) |
| 9 | Deadlock, Coffman, banqueiro, redução de grafo | `GerenciadorDeTravas`, `Banqueiro` |
| 10 | FIFO, SJF, circular, prioridades, múltiplas filas (com e sem realimentação) | `EscalonadorDeIO`, com turnaround e espera medidos; `compararPoliticas()` e o comando `bench --escalonador=todas` |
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
| 16 | NTFS: compressão, esparsos | Atributos comprimidos (LZNT1) reconhecidos e com leitura recusada; esparsos lidos com os buracos como zeros. A descompressão não está implementada. Permissões (ACL) não estão na base |
| 17 | Firmware, UEFI, alinhamento em flash | `Particao::alinhadaEm()` e o relatório de alinhamento de `particoes`. A partição EFI do próprio PC exige administrador e ainda não foi lida |
| 17 | Cartão SD de Raspberry Pi | **Não implementado**: exigiria um leitor de ext4, que não existe no projeto |

---

## 8. Convenções de código

- **Nomes**: classes em `MaiusculaCamelo`, funções e variáveis em
  `minusculaCamelo`, membros privados com sufixo `_`, constantes em
  `kMaiusculaCamelo`. Domínio em português; API do ImGui e do Windows ficam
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
