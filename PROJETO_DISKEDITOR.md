# DiskEditor — Documento do projeto

**Trabalho Final — Sistemas Operacionais (CMP.185.0.1) — 2026/2**
Universidade Regional de Blumenau — FURB
Prof. Danton Cavalcanti Franco Junior
Versão de 31/10/2026 (revisão da versão de 29/10, conferida contra o código)

---

## 1. Resumo

O DiskEditor é uma ferramenta que acessa o disco **abaixo do sistema de
arquivos**. Em vez de pedir ao sistema operacional "abra o arquivo X", ela pede
"me entregue o setor N" e interpreta os bytes por conta própria.

Com isso, a ferramenta deve:

1. **mapear o disco inteiro do computador**: tabela de partições, cada partição,
   o sistema de arquivos de cada uma e a ocupação do espaço;
2. **navegar por caminhos** (`C:\Users\...\arquivo.txt`) lendo as estruturas do
   sistema de arquivos diretamente do disco;
3. **mostrar os clusters** que cada arquivo ocupa, na ordem;
4. **mostrar o hexadecimal** de qualquer setor, cluster ou arquivo;
5. **alterar o conteúdo** direto no disco: editar bytes em hexadecimal e
   modificar arquivos e estruturas, com proteções de segurança;
6. **tornar executável** uma faixa ampla da ementa da disciplina — cache,
   escalonamento de E/S, processos e tarefas, produtor/consumidor, deadlock —
   medindo os números em vez de só descrevê-los.

É, em espaço de usuário, o trabalho que o driver de sistema de arquivos do
núcleo faz internamente, mais a infraestrutura de sistema operacional (cache,
escalonamento, concorrência) que sustenta esse trabalho. Ferramentas
profissionais do mesmo gênero, na parte de inspeção de disco: WinHex, HxD,
DMDE; na parte de interface, o ImHex é a referência direta de arquitetura
(seção 7.1).

---

## 2. Mudança de planos

Este documento já havia registrado uma mudança de foco (abandono da
recuperação de imagens apagadas, na entrega de 13/10). Em 29/10/2026 houve uma
segunda mudança, mais profunda: **o protótipo em Python foi abandonado e o
projeto foi reescrito do zero em C++20.**

| Até 28/10 | A partir de 29/10 | Por quê |
|---|---|---|
| Python, um arquivo de ~835 linhas | C++20, dividido em camadas e módulos | A disciplina é sobre o metal: chamadas de sistema de baixo nível (`CreateFileW`, `DeviceIoControl`), threads e travas nativas, alinhamento de memória — tudo isso é abstraído demais em Python para valer como demonstração. Em C++ cada um desses conceitos é uma chamada explícita, sem runtime no meio. |
| Só linha de comando | Linha de comando **e** interface gráfica de painéis dockáveis (Dear ImGui, no modelo do ImHex) | A navegação por disco e a edição hexadecimal ganham muito com uma interface visual; a CLI continua existindo para testar e demonstrar tudo sem depender de janela. |
| Sem concorrência real | Threads, semáforos, filas limitadas, cache com faltas de página, escalonador de E/S, detecção de deadlock — como infraestrutura que o programa de fato usa, não como exercício isolado | Varrer um disco de 238 GB, montar o mapa de ocupação ou procurar uma sequência de bytes são trabalhos longos; fazê-los de forma concorrente deixou de ser opcional e passou a ser a única forma de a interface gráfica não travar. Isso também cobre, com código executável, as unidades de processos, escalonamento e concorrência da ementa — que o protótipo em Python não tocava. |
| Lógica de FAT32/MBR validada e funcionando | A mesma lógica, **reescrita** em C++ — não migrada por tradução automática | A reescrita é deliberada: o protótipo em Python vale como referência de que a lógica (BPB, cadeia de clusters, nomes longos, MBR) está correta, mas o código em si não é reaproveitado. |

O protótipo em Python foi arquivado **fora** do repositório, em
`..\diskeditor_backup_v1\`, e é consultado apenas como referência da lógica já
validada (BPB, cadeia de clusters, nomes longos, MBR) e das armadilhas já
descobertas. Ele não faz parte do trabalho entregue e nenhuma linha dele foi
copiada.

O abandono do foco em recuperação de imagens apagadas, decidido em 13/10,
continua valendo: o objetivo é um disk editor completo (mapear, navegar,
inspecionar, editar), não uma ferramenta forense.

---

## 3. Contexto: os conceitos por trás do projeto

### 3.1 Do disco ao arquivo

```
  Aplicação          "abrir C:\Users\aluno\nota.txt"
      │
  Sistema de arquivos   NTFS / FAT32: traduz nome → lista de clusters
      │
  Partição           GPT / MBR: onde cada volume começa e termina
      │
  Dispositivo        "entregue o setor 4.096" (512 bytes)
```

O DiskEditor reimplementa as três camadas de baixo. Ele só pede setores ao
dispositivo; todo o resto é interpretação feita pelo próprio programa.

### 3.2 Termos básicos

| Termo | O que é |
|---|---|
| **Setor** | Menor unidade que o disco lê ou grava. 512 bytes lógicos; discos modernos usam 4096 físicos. |
| **LBA** | Número do setor, contando a partir de 0. |
| **Tabela de partições** | Diz onde cada partição começa e termina. **MBR**: formato antigo, no setor 0. **GPT**: formato atual, nos setores 1 em diante, com CRC32 e cópia de segurança no fim do disco. |
| **Cluster** | Grupo de setores que o sistema de arquivos aloca como unidade. No `C:` deste PC são 4 KiB (8 setores). |
| **Sistema de arquivos** | Organização dentro da partição: onde ficam os nomes, os atributos e os clusters de cada arquivo. |
| **FAT32** | Tabela com o "próximo cluster" de cada cluster (alocação encadeada). Simples; usado em pendrives e na partição de boot UEFI. |
| **NTFS** | Sistema do Windows. Tudo é um registro na **MFT** (Master File Table). Os clusters de um arquivo são descritos por *data runs* (faixas de clusters). |
| **Hexadecimal** | Forma de mostrar cada byte como dois dígitos (`00`–`FF`). É a "visão crua" do disco. |
| **Falta de página** | Pedido de um bloco que não está em memória; obriga a ida ao meio físico e, sem moldura livre, a escolha de uma vítima. No projeto, é literalmente o que acontece quando o cache de setores erra. |
| **Escalonamento** | A ordem em que requisições concorrentes (de CPU ou de E/S) são atendidas, segundo uma política (FIFO, SJF, por prioridade, SSTF, SCAN...). |
| **Deadlock** | Impasse em que duas ou mais tarefas esperam, cada uma, um recurso detido pela outra. |

### 3.3 Vínculo com o plano de ensino

O levantamento completo, tópico por tópico (cerca de 190 tópicos nos 17
conjuntos de slides da disciplina), está em `docs/ementa/topicos-01-10.md` e
`docs/ementa/topicos-11-17.md`. Desse levantamento saiu a base do modo
didático: **107 tópicos em 17 unidades** (99 dos slides e 8 de extensão
declarada), cada um ligado à estrutura de disco e à medida que o programa
produz. A tabela completa sai de `disco-cli didatico --ementa`. Resumo por
unidade:

| Unidade | Conteúdo | Onde aparece no projeto |
|---|---|---|
| 1 | Estrutura do SO, máquina de níveis | A pilha de decoradores da camada de dispositivo (seção 7) |
| 2 | Boot, hierarquia de memória | MBR decodificado; cache de setores |
| 3 | Memória principal e secundária | Endereço lógico (cluster) × físico (LBA); cache de setores |
| 4, 5, 6 | Processos, concorrência, escalonamento | Gerenciador de tarefas (PCB, estados), escalonador de E/S, produtor/consumidor |
| 8, 9 | Exclusão mútua, deadlock, banqueiro | Gerenciador de travas, grafo de alocação, algoritmo do banqueiro |
| 10 | Escalonamento de CPU e de disco | Escalonador de E/S: FIFO, SJF, circular, prioridades, múltiplas filas (com e sem realimentação), SSTF, SCAN, C-SCAN |
| 11, 12, 13 | Gerência de memória, memória virtual, substituição de página | Cache de setores com molduras, bits de validade/modificação/referência, políticas de substituição |
| 14, 15, 16 | Gerência de arquivos | Núcleo do trabalho: FAT32, NTFS, diretórios, alocação, espaço livre |
| 5 (ext.) | Gerência de dispositivos | Acesso bruto ao dispositivo de bloco, alinhamento de setor |
| 17 | Sistemas embarcados | Alinhamento de partição em 1 MiB (`particoes`); a partição EFI deste PC ainda não foi lida (seção 4). O cartão SD de Raspberry Pi **não** existe no projeto: exigiria um leitor de ext4 |

Ficaram fora da base didática, por não terem contrapartida observável num
programa em modo usuário que lê setores: hardware e histórico (UCP,
barramento, pipelining, fases e tipos de sistema), interrupções e DMA,
troca de mensagens, jantar dos filósofos, escalonamento de tempo real e de
multiprocessadores, overlay e partições estáticas/dinâmicas de memória,
senhas e ACL do NTFS, HPFS, RTOS e Linux embarcado.

A tabela detalhada, com o nome exato da classe ou função que implementa cada
tópico, está em `docs/ARQUITETURA.md`, seção 7.

---

## 4. O disco real deste PC

Levantado com `disco-cli discos` (29/10/2026, conferido de novo em
31/10/2026), sem privilégio de administrador:

| Item | Valor |
|---|---|
| Dispositivo | `\\.\PhysicalDrive0` |
| Modelo | WDSN740-SDDPNQD-256G-1004 (SSD NVMe) |
| Tamanho | 238,47 GiB |
| Setor lógico / físico | 512 / 4096 bytes |
| Identificação | disco do sistema |

Particionamento e sistemas de arquivos, levantados com
`Get-Disk`/`Get-Partition`/`Get-Volume` (somente leitura) — **não** pelo
próprio programa. O leitor de GPT existe e passa nos seus 22 casos de teste,
mas a GPT deste disco nunca foi lida por ele: isso exige uma janela de
administrador, que não esteve disponível nas sessões de desenvolvimento
(roteiro em `docs/RETOMAR.md`, seção 5):

| Item | Valor |
|---|---|
| Tabela de partições | **GPT** |

| Partição | Tipo | Tamanho | Sistema de arquivos |
|---|---|---|---|
| 1 | EFI System | 0,3 GB | FAT32 |
| 2 | Microsoft Reserved | ~16 MB | nenhum |
| 3 | `C:` (Básica) | 216,8 GB | **NTFS**, cluster de 4 KiB |
| 4, 5, 6 | Recuperação | 1,1 / 19,4 / 1 GB | NTFS |

**Consequências para o projeto:**

- O PC usa **GPT**, não MBR. Por isso o leitor de GPT foi feito (pronto).
- O `C:` é **NTFS**. Por isso o leitor de NTFS foi feito (pronto, testado
  sobre imagens NTFS geradas pelo próprio projeto; ainda não sobre o `C:`).
- A partição EFI é **FAT32**. Continua sendo o primeiro alvo real de
  navegação, pendente da execução como administrador.
- **Ler setores do disco físico exige administrador.** Sem elevação,
  `CreateFileW` sobre `\\.\PhysicalDrive0` devolve `ERROR_ACCESS_DENIED`
  (erro 5) — verificado neste computador, mais recentemente em 31/10:
  `disco-cli hex \\.\PhysicalDrive0 0 -n 1` termina com código 2 e a
  mensagem "Access is denied. (erro 5)", seguida da explicação de que o
  acesso bruto ao disco é operação privilegiada. Isso entra no relatório como caso
  concreto de instrução privilegiada e da fronteira modo usuário/núcleo
  (unidades 1 e 6): perguntar "que discos existem" não é privilegiado; **ler**
  os setores é.

---

## 5. Requisitos

Cada item diz **Pronto** (implementado e exercitado), **Parcial** (o que
existe e o que falta) ou **Não feito**. "Exercitado" significa executado de
fato sobre um alvo, não apenas compilado; os detalhes estão na seção 9.

### 5.1 Mapear o disco inteiro
- Listar os discos físicos do computador. **Pronto** (`disco-cli discos`),
  sem privilégio de administrador.
- Ler a tabela de partições (MBR e GPT, com conferência de CRC32 e da cópia
  de segurança da GPT) e mostrar cada partição: início, tamanho, tipo, nome e
  sistema de arquivos, este reconhecido pelo conteúdo do setor de boot.
  **Pronto** (`disco-cli particoes`), com 15 casos de teste do MBR e 22 da
  GPT. Exercitado sobre imagem MBR; a GPT do disco real ainda não foi lida
  (exige administrador, seção 4).
- Mostrar o **mapa de ocupação**: clusters livres e usados e a fragmentação
  do espaço livre. **Parcial**: pronto por volume (`disco-cli mapa <alvo>
  --particao=N`), com a posição das estruturas internas em `metadados` e
  `volume`. Não há um mapa único do disco inteiro somando todas as
  partições; `particoes` mostra a ocupação do meio por partição e as lacunas
  entre elas.

### 5.2 Navegar por caminhos
- Listar diretórios e resolver caminhos completos lendo o disco cru, sem a
  API de arquivos do Windows. **Pronto** para FAT32 (nomes longos VFAT,
  entradas apagadas com `--apagados`, resolução passo a passo com
  `--mostrar-passos`) e para NTFS (índices `$I30`, registros MFT com
  *fixup*). Exercitado sobre imagens; o `C:` real não foi navegado.
- Mostrar os metadados de cada entrada: tamanho, datas, atributos, número do
  registro MFT ou da entrada de diretório. **Pronto** (`ls`, `volume`,
  `metadados`).

### 5.3 Clusters
- Para qualquer arquivo, a **lista de clusters** em ordem, os LBAs
  correspondentes e se o arquivo está fragmentado, com o slack do último
  cluster. **Pronto** (`clusters`, `alocacao`, `slack`).
- O caminho inverso: dado um cluster, dizer **a qual arquivo ele pertence**.
  **Pronto** (`dono`).

### 5.4 Hexadecimal
- Hexdump de qualquer faixa de setores. **Pronto** (`hex`). Exercitado sobre
  imagem; sobre o disco físico, só a recusa sem elevação foi exercitada.
- Hexdump de um arquivo inteiro, seguindo a alocação. **Pronto**
  (`cat --hex`). Editor hexadecimal na interface gráfica: **Pronto**.
- Destaque de estruturas conhecidas no hexdump e busca por sequência de
  bytes. **Não feito.**

### 5.5 Edição
- Editar bytes de um setor em hexadecimal. **Pronto**: `editar`, com
  confirmação, hexdump de antes e depois e registro de desfazer; `desfazer`
  e `registro`; e o editor hexadecimal da interface gráfica, que grava pela
  mesma pilha. Exercitado sobre imagem gerada pelo próprio programa.
- Alterar o conteúdo de um arquivo diretamente nos seus clusters. **Não
  feito** como operação própria. Hoje é possível localizar o LBA com
  `clusters` e editar o setor com `editar`, mas não há comando que receba um
  caminho e um novo conteúdo.
- Alterar campos de estruturas (atributos, datas, nome na entrada de
  diretório). **Não feito.** A interface `SistemaDeArquivos` é só de
  leitura.
- Toda escrita passa pelas regras de segurança da seção 8. **Pronto**: as
  regras ficam na camada de dispositivo, e nem a linha de comando nem a
  interface gráfica têm caminho próprio até o disco.
- Escrita em pendrive ou VHD. **Não exercitada.** Toda escrita verificada até
  agora foi sobre arquivo `.img`.

### 5.6 Cobertura da ementa em código executável
Todos os itens abaixo estão **prontos e testados**. Entre parênteses, o
número de casos de teste automatizados do módulo:

- Cache de setores com as políticas de substituição aleatória, FIFO, LRU,
  NRU, LFU e segunda chance, e estatísticas de falta de página (14 casos).
- Escalonador de requisições de E/S: FCFS, SJF, circular, prioridades,
  múltiplas filas com e sem realimentação, SSTF, SCAN e C-SCAN, medindo
  turnaround, espera e deslocamento do cabeçote (12 casos).
- Registro de desfazer com faixas protegidas e verificação depois de gravar
  (30 casos).
- Gerenciador de tarefas com PCB, estados e transições nomeadas como nos
  slides (*dispatch*, *timerunout*, *wakeup*); produtor/consumidor com
  semáforos contadores sobre uma fila limitada real (18 casos).
- Detecção e prevenção de impasse: grafo de alocação, redução de grafo, as
  quatro condições de Coffman, prevenção por ordem total (33 casos).
- Algoritmo do banqueiro sobre as quotas do próprio programa (17 casos).
- Modo didático: o conceito do slide ao lado do número medido, em 107
  tópicos (comando `didatico` e opção `--didatico` nos comandos de medida),
  com os comandos de experimento `bench`, `tarefas`, `travas` e `banqueiro`.

Observação: a ajuda de `disco-cli` lista em `--escalonador` só sete nomes
(`fcfs | sjf | circular | prioridade | sstf | scan | c-scan`). As duas
políticas de múltiplas filas existem no código (`multifilas` e a variante
realimentada), mas não aparecem nessa linha.

---

## 6. O que já existe hoje (31/10/2026)

O projeto tem cerca de 29 mil linhas de C++ (fontes e cabeçalhos, sem o
ImGui), **240 casos de teste passando** em 11 executáveis e **dois
executáveis funcionando**: `disco-cli.exe`, com 23 comandos, e
`diskeditor.exe`, a interface gráfica.

| Item | Situação |
|---|---|
| Infraestrutura de build: CMake + Ninja, toolchain GCC 14 portátil, ligação estática, `compilar.ps1` | **Pronto** |
| Dear ImGui 1.92.9b (branch docking) vendorizado, backends Win32 + OpenGL3 | **Pronto** |
| Camada 0: bytes crus (endianness, CRC32, GUID da UEFI, UTF-16, datas) | **Pronto**, 8 casos de teste |
| Camada 0: gerenciador de tarefas, semáforos, fila limitada | **Pronto**, 18 casos |
| Camada 0: gerenciador de travas, Coffman, redução de grafo | **Pronto**, 33 casos |
| Camada 0: banqueiro | **Pronto**, 17 casos |
| Camada 1: imagem, disco físico do Windows, recorte de volume | **Pronto**; no disco físico só a recusa sem elevação foi exercitada |
| Camada 1: cache de setores | **Pronto**, 14 casos |
| Camada 1: escalonador de E/S | **Pronto**, 12 casos |
| Camada 1: registro de desfazer e faixas protegidas | **Pronto**, 30 casos |
| Camada 2: MBR | **Pronto**, 15 casos |
| Camada 2: GPT | **Pronto**, 22 casos; a GPT do disco real não foi lida |
| Camada 3: FAT32, com nomes longos, entradas apagadas, espaço livre e fábrica de imagem | **Pronto**, 27 casos |
| Camada 3: NTFS, com MFT e *fixup*, atributos, *data runs*, índices `$I30` e fábrica de imagem para teste | **Pronto** para leitura, 44 casos. Arquivos comprimidos são reconhecidos e a leitura deles é recusada (LZNT1 não implementado); arquivos esparsos são lidos com os buracos como zeros |
| Comando `criar-imagem`: imagem FAT32 válida, byte a byte, sem ferramenta externa | **Pronto** (a fábrica NTFS só é usada pelos testes) |
| Linha de comando, 23 comandos | **Pronto** |
| Interface gráfica: painéis de dispositivo, partições, navegação, clusters, mapa, hexadecimal, cache, escalonador, tarefas, travas, desfazer e ajuda | **Pronto**, aberta e conferida na tela |
| Modo didático: 107 tópicos, `bench`, `tarefas`, `travas`, `banqueiro` | **Pronto** |
| Edição de setor com confirmação, registro de desfazer e verificação | **Pronto**, exercitada sobre `.img` |
| Edição de arquivo pelo caminho e de campos de estrutura | **Não feito** |
| Busca por sequência de bytes | **Não feito** |
| exFAT, ext4, descompressão LZNT1 | **Não feito** |

O desenvolvimento foi feito em paralelo por módulo (seção 4 de
`docs/ARQUITETURA.md`): cada módulo compilou e rodou os próprios testes antes
de os executáveis linkarem.

---

## 7. Arquitetura em camadas

```
  Camada 4  APRESENTAÇÃO       src/ui/ (painéis ImGui, dockáveis) · src/cli/ (23 comandos)
                               · src/didatico/ (base de 107 tópicos)        (pronto)
  Camada 3  SISTEMA DE ARQ.    interface SistemaDeArquivos
                               ├─ VolumeFAT32   (pronto)
                               └─ VolumeNTFS    (pronto para leitura)
  Camada 2  PARTICIONAMENTO    MBR · GPT (pronto)
  Camada 1  DISPOSITIVO        DispositivoImagem (.img) · DiscoFisicoWindows
                               + cache de setores + escalonador de E/S
                               + registro de desfazer (pronto)
  Camada 0  NÚCLEO DE APOIO    bytes crus · gerenciador de tarefas ·
                               gerenciador de travas · banqueiro (pronto)
```

A regra de ouro: **só a camada 1 fala com o sistema operacional hospedeiro**
(`CreateFileW`, `DeviceIoControl`). Nenhuma camada acima dela sabe se a
origem é um arquivo `.img` ou `\\.\PhysicalDrive0` — ela só pode pedir
setores. É a "independência de dispositivo" da unidade 1 e o papel do driver
de dispositivo da unidade 5.

Os decoradores da camada 1 (registro de desfazer, cache de setores,
escalonador de E/S) são, cada um, um `Dispositivo` que envolve outro
`Dispositivo`, oferecendo a mesma interface com mais serviço — a "máquina de
níveis" da unidade 1:

```
  cliente
    │  lerSetores(LBA 4096, 8 setores)
    ▼
  RegistroDeDesfazer   anota o antes e o depois de cada escrita
    ▼
  CacheDeSetores       responde do cache; senão, falta de página
    ▼
  EscalonadorDeIO      enfileira a requisição; a servidora a atende pela política escolhida
    ▼
  DiscoFisicoWindows   leitura alinhada ao setor
```

A descrição completa dessa arquitetura — incluindo o que foi deliberadamente
aproveitado e descartado do ImHex, a tabela de propriedade de arquivos por
módulo, e as regras invioláveis de dependência entre camadas — está em
`docs/ARQUITETURA.md`.

### 7.1 O ImHex como referência de arquitetura, não de código

O ImHex (`Disk/ImHex`) foi estudado como referência de organização. Aproveitado:
a ideia de `Provider` (fonte de bytes abstrata), de cache sobre um provider, de
histórico de desfazer, de um gerenciador de tarefas para trabalho longo em
segundo plano, e o par "painel de interface" / registro de painéis.
Deliberadamente descartado: plugins em DLL, *pattern language*, barramento de
eventos, conquistas e localização — características que fazem o ImHex ter
centenas de milhares de linhas e que não acrescentariam nada ao que a
disciplina avalia.

### 7.2 Comandos (exemplos com a sintaxe real)

A forma é `disco-cli <comando> <alvo> [argumentos] [opções]`; a partição é
escolhida com `--particao=N`. Os exemplos sobre a imagem funcionam hoje; os
exemplos sobre `\\.\PhysicalDrive0` estão implementados, mas só rodam como
administrador e ainda não foram executados assim (seção 9.2).

```bash
disco-cli discos                                       # sem elevação
disco-cli criar-imagem demo.img --tamanho=64           # alvo seguro de teste
disco-cli particoes demo.img
disco-cli ls demo.img --particao=1 --apagados
disco-cli clusters demo.img "\RELATORI.TXT" --particao=1
disco-cli dono demo.img 49 --particao=1                # de quem é o cluster 49?
disco-cli cat demo.img "\LEIAME.TXT" --hex --particao=1
disco-cli editar demo.img 4098 0 4C494E4841 --escrita  # edição hex, com desfazer
disco-cli desfazer demo.img --tudo --escrita
disco-cli bench demo.img --particao=1 --substituicao=todas
disco-cli particoes \\.\PhysicalDrive0 --detalhe       # exige administrador
disco-cli ls \\.\PhysicalDrive0 --particao=3           # NTFS do C:, exige administrador
```

A escrita de arquivo pelo caminho (`escrever "\nota.txt" novo.txt`), prevista
na versão de 29/10, não foi implementada.

---

## 8. Segurança da edição

Editar o disco cru pode corromper o sistema de arquivos ou impedir o Windows de
iniciar. Por isso, aplicado pela própria camada de dispositivo, não pela
interface:

1. **Somente leitura por padrão.** A escrita só é liberada com `--escrita`.
2. **O disco do sistema (`C:`) é sempre só leitura.** O programa identifica
   qual disco contém o volume de boot e nunca libera escrita nele. O Windows,
   de todo modo, recusa a escrita direta em setores de um volume montado
   (`ERROR_ACCESS_DENIED`). As edições de teste serão feitas em:
   - **pendrives** usados só para teste;
   - **discos virtuais (VHD/VHDX)** criados no Windows;
   - **arquivos de imagem** (`.img`).

   Até 31/10/2026, só o terceiro alvo foi exercitado (seção 9).
3. **Faixas vitais protegidas.** Cada sistema de arquivos declara onde estão
   a tabela de partições, a FAT, a MFT, o `$Bitmap` e o setor de boot; a
   camada de dispositivo recusa escrita nessas faixas, mesmo que solicitada.
4. **Registro de desfazer.** Antes de cada escrita, o conteúdo original do
   setor é salvo num registro persistente, com data, LBA, bytes antigos e
   novos — a mesma técnica de *journaling* que o próprio programa inspeciona
   no `$LogFile` do NTFS.
5. **Confirmação explícita**, mostrando o hexdump de antes e depois.
6. **Escrita alinhada ao setor**, sempre lendo o setor inteiro, alterando os
   bytes e gravando o setor inteiro de volta.
7. **Verificação depois de gravar.** O setor é relido e comparado com o que foi
   escrito.

O detalhamento normativo dessas regras está em `docs/ARQUITETURA.md`, seção 6.

---

## 9. O que foi verificado na prática

Compilar e passar nos testes não basta para dizer que uma ferramenta de disco
funciona. Esta seção registra o que foi **executado de fato**, sobre qual
alvo, e qual foi o resultado. A seção 9.2 lista com a mesma franqueza o que
não foi executado.

### 9.1 Verificado

**Testes automatizados (31/10/2026).** Os 11 executáveis de teste em `build/`
terminam todos com OK, 240 casos ao todo: bytes 8, cache 14, escalonador 12,
MBR 15, GPT 22, desfazer 30, FAT32 27, NTFS 44, tarefas 18, travas 33,
banqueiro 17.

**A imagem gerada pela própria fábrica é lida pelo próprio leitor.**
`criar-imagem` monta uma imagem FAT32 de 64 MiB byte a byte, sem `format`,
`mkfs` ou `dd`. A mesma imagem, lida pelas camadas 1 a 4:

- `particoes`: MBR, uma partição FAT32 no LBA 2048 com 129.024 setores,
  reconhecida pelo conteúdo do setor de boot, e a lacuna de 1 MiB antes dela
  relatada como fragmentação externa do meio;
- `ls --apagados`: as entradas da raiz, com o nome longo de 38 caracteres
  ("Relatorio de Sistemas Operacionais.txt") remontado das entradas `0x0F` e
  o arquivo apagado aparecendo como `?EGREDO.TXT` (o primeiro caractere é
  destruído pela marca `0xE5`);
- `clusters` do arquivo fragmentado: 12 faixas de um cluster cada, cada
  salto marcado como descontinuidade, e 24 bytes de slack no último cluster;
- `livres`: o mesmo espaço livre nas três representações dos slides (bitmap,
  lista encadeada, tabela de segmentos), e a constatação de que há 61,99 MiB
  livres mas o maior arquivo contíguo que cabe tem 61,98 MiB;
- o FSInfo conferido contra a varredura da FAT, e os dois batem.

Os dois caminhos, escrever a estrutura e lê-la, conferem um ao outro: um erro
de interpretação apareceria como divergência entre eles. Para o NTFS, o
mesmo papel é cumprido pela fábrica de imagem NTFS usada nos 44 casos de
teste.

**O ciclo de escrita e desfazer devolve a imagem idêntica.** Sobre a imagem
de demonstração, com `--particao=1`:

1. `editar` sem `--escrita` é recusado (código de saída 2);
2. `editar` no LBA 2048, setor de boot do volume, é recusado **antes** de
   pedir confirmação, porque a faixa é vital (código 3);
3. uma edição confirmada mostra antes e depois apenas das linhas alteradas e
   relê o setor do meio, abaixo do cache;
4. uma segunda edição no mesmo setor faz `registro` marcar a primeira como
   divergente, e `desfazer --id=1` é recusado enquanto a segunda estiver
   pendente;
5. `desfazer --tudo` desfaz da mais recente para a mais antiga e confere
   1.536 bytes no meio, com 0 divergentes.

SHA-256 da imagem inteira: `8316AF1D…E853` antes, `464E1C91…7B86` depois
das edições, `8316AF1D…E853` depois do desfazer — idêntico ao original.

**O impasse provocado mostra as quatro condições de Coffman, de forma
estável.** `disco-cli travas` provoca um impasse real entre threads, monta o
grafo de alocação, aplica a redução de grafo e confere as quatro condições
(exclusão mútua, posse e espera, não preempção, espera circular). Em três
execuções seguidas o resultado foi o mesmo: as quatro presentes e impasse
detectado. Uma execução anterior, feita com a biblioteca compilada enquanto
`src/nucleo/gerenciador_travas.cpp` estava sendo editado por outro módulo,
mostrou "posse e espera: não" junto com "há impasse: sim"; depois de
recompilar com a versão corrente, a contradição não se repetiu. O teste de
uma execução só não teria revelado essa diferença.

**A janela foi aberta e conferida na tela.** `diskeditor.exe` foi executado,
fotografado e corrigido oito vezes até o arranjo de painéis ficar utilizável.
Verificado na tela: alvo aberto pela linha de comando, partição detectada,
setor 0 mostrando o MBR da própria fábrica ("DiskEditor FURB - imagem de
teste - nao bootavel"), análise de alinhamento de 1 MiB, lacunas e métricas
em abas, com 23 threads, memória estável e sem travar. A decisão de
reduzir o arranjo padrão de três para duas colunas, e o motivo, estão no
histórico do repositório (commit `e2d8645`).

**A fronteira de privilégio foi observada no disco real.** Sem elevação,
`discos` lista o SSD do sistema (238,47 GiB, setor 512/4096, marcado como
disco do sistema e somente leitura), e `hex \\.\PhysicalDrive0 0 -n 1`
termina com código 2 e "Access is denied. (erro 5)".

### 9.2 Não verificado, ou não feito

- **Escrita em disco físico real** (pendrive descartável ou VHD): não
  exercitada. Toda escrita verificada foi sobre arquivo `.img`.
- **Leitura do disco real deste PC**: a GPT, a partição EFI e o NTFS do `C:`
  não foram lidos pelo programa, porque exigem execução como administrador.
  O código existe e passa nos testes sobre imagens; o roteiro de verificação
  está em `docs/RETOMAR.md`, seção 5.
- **ext4 e o cartão SD de Raspberry Pi**: não existem no projeto. A unidade
  17 é coberta pelo alinhamento de partição e pela leitura de FAT32, não por
  um rootfs Linux.
- **Compressão NTFS**: atributos comprimidos (LZNT1) são reconhecidos e
  relatados, e a leitura deles é recusada em vez de devolver bytes errados. A
  descompressão não foi implementada.
- **Edição pelo sistema de arquivos**: alterar um arquivo pelo caminho, ou
  campos de entrada de diretório, não foi implementado; só a edição de setor.
- **Busca por sequência de bytes**: não implementada.
- **Medidas de tempo em imagem pequena**: em `tarefas --comparar` sobre a
  imagem de 64 MiB o trabalho dura microssegundos e a ocupação varia muito
  entre execuções; numa delas o modo multitarefa foi mais lento que o
  monotarefa. O comando avisa quando isso ocorre. O contraste de ocupação do
  slide (30% × 90%) aparece com clareza no teste de tarefas (25,6% × 84,1%
  na execução de 31/10), não na imagem de demonstração. Os tempos de `bench`
  para o escalonador vêm do modelo de custo do simulador, não de cronômetro,
  e a saída do comando diz isso.

---

## 10. Cronograma até o fim do semestre

A versão de 29/10 deste documento previa quatro etapas, de 12/11 até a
entrega final. As etapas 1 e 2 e a maior parte das etapas 3 e 4 foram
concluídas entre 29/10 e 31/10/2026, adiantadas em relação ao previsto. O que
resta é verificação sobre alvos reais e o fechamento acadêmico.

| Etapa | Previsto | Situação em 31/10/2026 |
|---|---|---|
| **1. Dispositivo e partições** | até 12/11 | **Concluída em 30/10.** Cache, escalonador com todas as políticas, registro de desfazer com faixas protegidas, MBR, GPT com CRC32, `particoes`, `mapa`. Falta: ler a GPT do disco real (exige administrador). |
| **2. Concorrência + FAT32** | até 26/11 | **Concluída em 30/10.** Tarefas, travas, banqueiro, `VolumeFAT32`, `ls`, `clusters`, `dono`, `hex`, fábrica de imagem. Falta: navegação na partição EFI real (exige administrador). |
| **3. NTFS + escrita** | até 10/12 | **Parcial.** Leitura NTFS completa (MFT com *fixup*, atributos, *data runs*, `$I30`) e edição de setor com desfazer e verificação, concluídas em 30–31/10. Faltam: navegação do `C:` real; edição de arquivo pelo caminho; testes de escrita em pendrive e VHD. |
| **4. Interface e fechamento** | até a entrega final | **Parcial.** Interface gráfica com painéis dockáveis e modo didático concluídos em 31/10; testes automatizados com 240 casos. Faltam: relatório final e roteiro de apresentação. |

Próximos passos, em ordem de prioridade:

1. Execução como administrador: roteiro da seção 5 de `docs/RETOMAR.md`
   (GPT, EFI, `C:`), registrando a saída real.
2. Escrita e desfazer num pendrive descartável, com a mesma conferência de
   SHA-256 feita sobre a imagem.
3. Relatório final e apresentação, a partir dos comentários do código e das
   saídas reais da seção 9.

Se sobrar tempo: busca por sequência de bytes, edição de arquivo pelo
caminho, descompressão LZNT1, exFAT e a etapa embarcada (cartão SD de
Raspberry Pi, que exigiria um leitor de ext4).

---

## 11. Riscos e decisões

| Risco | Decisão |
|---|---|
| Corromper o disco do PC | `C:` sempre só leitura; edição só em pendrive, VHD ou `.img`; registro de desfazer e faixas vitais protegidas |
| NTFS é muito maior que FAT32 | Começar pela leitura; na escrita, só alterações do mesmo tamanho, sem alocar clusters novos |
| Reescrever em C++ sob prazo apertado | Reaproveitar a lógica já validada no protótipo em Python como referência (não como código); trabalho em paralelo por módulo, com propriedade de arquivo clara, para que a ausência de um módulo não bloqueie os demais |
| Concorrência introduz bugs sutis (corrida, deadlock) | O próprio gerenciador de travas detecta e demonstra deadlock de propósito; testes automatizados por módulo (`tests/teste_*.cpp`) |
| Precisa de administrador para ler o disco físico | Documentado; o modo `.img`/VHD continua funcionando sem privilégio, para desenvolvimento e teste de escrita |
| Disco grande (238 GB) deixa o mapa lento | Leitura em blocos grandes, cache de setores, mapa resumido por faixas, varredura concorrente via gerenciador de tarefas |
| Leitura não alinhada falha no Windows | A camada de dispositivo sempre lê setores inteiros e recorta em memória |

---

## 12. Referências

- MICROSOFT. *Microsoft Extensible Firmware Initiative FAT32 File System
  Specification*, versão 1.03, 2000.
- UEFI FORUM. *Unified Extensible Firmware Interface Specification*, cap. 5
  (GUID Partition Table).
- MICROSOFT. *NTFS Technical Reference* / documentação da plataforma Windows
  sobre o NTFS.
- CARRIER, B. *File System Forensic Analysis*. Addison-Wesley, 2005 (capítulos
  sobre MBR, GPT, FAT e NTFS).
- RUSSON, R.; FLEDEL, Y. *NTFS Documentation* (Linux-NTFS Project).
- MICROSOFT. Documentação da API Win32: `CreateFile`, `DeviceIoControl`,
  `ReadFile`/`WriteFile` para acesso a dispositivos de bloco.
- OSDEV WIKI. *GPT*, *MBR (x86)*, *FAT*, *NTFS*.
- MACHADO, F. B.; MAIA, L. P. *Arquitetura de sistemas operacionais*. 4. ed.
  Rio de Janeiro: LTC, 2007.
- TANENBAUM, A. S. *Sistemas operacionais modernos*. Rio de Janeiro: LTC, 1999.
