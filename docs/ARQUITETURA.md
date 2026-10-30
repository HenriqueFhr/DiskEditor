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
| **Infraestrutura** (comum) | `CMakeLists.txt`, `compilar.ps1`, todo `include/disco/**`, `src/nucleo/bytes.cpp`, `src/dispositivo/dispositivo.cpp`, `src/dispositivo/imagem.cpp`, `src/dispositivo/disco_fisico_windows.cpp`, `src/arquivos/sistema_arquivos.cpp`, `src/arquivos/montagem.cpp`, `tests/prova.hpp` | 0, 1 |
| **Dispositivo** | `src/dispositivo/cache_setores.cpp`, `escalonador_io.cpp`, `registro_desfazer.cpp`, `pilha.cpp`; `tests/teste_cache.cpp`, `teste_escalonador.cpp`, `teste_desfazer.cpp` | 1 |
| **Partições** | `src/particao/*.cpp`; `tests/teste_mbr.cpp`, `teste_gpt.cpp` | 2 |
| **FAT32** | `src/arquivos/fat32/*.cpp`, `include/disco/arquivos/fat32.hpp`; `tests/teste_fat32.cpp` | 3 |
| **NTFS** | `src/arquivos/ntfs/*.cpp`, `include/disco/arquivos/ntfs.hpp`; `tests/teste_ntfs.cpp` | 3 |
| **Concorrência** | `src/nucleo/gerenciador_tarefas.cpp`, `gerenciador_travas.cpp`, `banqueiro.cpp`; `tests/teste_tarefas.cpp`, `teste_travas.cpp`, `teste_banqueiro.cpp` | 0 |
| **Interface gráfica** | `src/ui/*.cpp` | 4 |
| **Linha de comando** | `src/cli/*.cpp` | 4 |
| **Modo didático** | `src/didatico/*.cpp` | 4 |

**Se um cabeçalho público precisar mudar**, não altere: relate a necessidade. O
cabeçalho é contrato de mais de um módulo, e uma mudança unilateral quebra o
trabalho de outra pessoa.

`CMakeLists.txt` **nunca** precisa ser editado para acrescentar código: os
fontes são coletados por `GLOB CONFIGURE_DEPENDS`. Basta criar o `.cpp` no
diretório do módulo. Um `tests/teste_*.cpp` novo vira um executável de teste
automaticamente.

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
Portanto, durante o desenvolvimento em paralelo:

- construa `disco` e o seu próprio `teste_*` — isso funciona desde o primeiro dia;
- `disco-cli` e `diskeditor` só linkam quando todos os módulos estiverem prontos.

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

Resumo de onde cada unidade aparece **em código executável**:

| Unidade | Tópico | Onde, no programa |
|---|---|---|
| 1 | Máquina de níveis, independência de dispositivo | A pilha de decoradores da camada 1 |
| 1, 6 | Instrução privilegiada, modo usuário × núcleo | `processoElevado()`; o `ERROR_ACCESS_DENIED` ao abrir o disco sem elevação |
| 2 | Hierarquia de memória, ciclo de leitura | `CacheDeSetores`: molduras, LBA corrente, buffer de setor |
| 2 | Boot, MBR | Os 440 bytes de código de inicialização, decodificados |
| 3 | Endereço lógico × físico, relocação | `lbaDoCluster()`: `LBA = base + (cluster − primeiro) × setores_por_cluster` |
| 4, 5 | Concorrência, ocupação 30% × 90% | `GerenciadorDeTarefas` em modo monotarefa × multitarefa, com ocupação medida |
| 5 | Buffering, interrupção, DMA | Leitura em blocos grandes; E/S assíncrona (`OVERLAPPED`) |
| 7, 8 | PCB, estados, transições, árvore de processos | `DescritorDeTarefa` e o registro de `dispatch`/`timerunout`/`wakeup` |
| 8, 9 | Exclusão mútua, produtor/consumidor, semáforos | `Semaforo`, `FilaLimitada`, `TravaDeGiro` (test-and-set, para comparação) |
| 9 | Deadlock, Coffman, banqueiro, redução de grafo | `GerenciadorDeTravas`, `Banqueiro` |
| 10 | FIFO, SJF, circular, prioridades, múltiplas filas | `EscalonadorDeIO`, com turnaround e espera medidos |
| 10 (ext.) | Escalonamento de disco: SSTF, SCAN, C-SCAN | O mesmo escalonador, sobre a posição do cabeçote |
| 11, 15 | Áreas livres, first/best/worst-fit, fragmentação externa | `EspacoLivre::segmentosLivres`, lacunas da tabela de partições |
| 12 | Memória virtual, ETP, falta de página, dirty bit | `MolduraDeCache` com bits de validade, modificação e referência |
| 12, 15 | Substituição: Random, FIFO, LRU, NRU, LFU | `PoliticaDeSubstituicao`, trocável em tempo de execução |
| 13 | Segmentação com paginação, base e limite, bits R/W | `DispositivoDeVolume` (base + limite); `FaixaProtegida` |
| 14 | Diretório como tabela de símbolos, métodos de acesso | `listar()` / `localizar()`, resolvendo caminho passo a passo |
| 15 | Alocação contígua, encadeada, indexada | `faixasDe()`: cadeia FAT × *data runs* do NTFS |
| 15 | Espaço livre: bitmap, lista encadeada, tabela de segmentos | `EspacoLivre`, com as três representações sobre os mesmos dados |
| 16 | Cluster, slack space, FAT12/16/32, FAT1/FAT2, VFAT | `EntradaDeDiretorio::slack()`; contagem de clusters; nomes longos |
| 16 | NTFS: MFT, journaling, permissões | `VolumeNTFS`; `metadados()` mostrando `$MFT`, `$Bitmap`, `$LogFile` |
| 17 | Embarcado, firmware, UEFI, alinhamento em flash | Partição EFI (FAT32) do próprio PC; `Particao::alinhadaEm()` |
| 17 | Cartão SD de Raspberry Pi | Etapa opcional: boot FAT32 + rootfs ext4 na mesma mídia |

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
- `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion` estão ligados. Num
  programa que interpreta bytes crus, um aviso de conversão implícita quase
  sempre é um erro de decodificação.
