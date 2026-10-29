# DiskEditor — Documento do projeto

**Trabalho Final — Sistemas Operacionais (CMP.185.0.1) — 2026/2**
Universidade Regional de Blumenau — FURB
Prof. Danton Cavalcanti Franco Junior
Versão de 29/10/2026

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
(seção 9.1).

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
`docs/ementa/topicos-11-17.md`. Resumo por unidade:

| Unidade | Conteúdo | Onde aparece no projeto |
|---|---|---|
| 1 | Estrutura do SO, máquina de níveis | A pilha de decoradores da camada de dispositivo (seção 9.2) |
| 2 | Boot, hierarquia de memória | MBR decodificado; cache de setores |
| 3 | Memória principal e secundária | Endereço lógico (cluster) × físico (LBA); cache de setores |
| 4, 5, 6 | Processos, concorrência, escalonamento | Gerenciador de tarefas (PCB, estados), escalonador de E/S, produtor/consumidor |
| 8, 9 | Exclusão mútua, deadlock, banqueiro | Gerenciador de travas, grafo de alocação, algoritmo do banqueiro |
| 10 | Escalonamento de CPU e de disco | Escalonador de E/S: FIFO, SJF, circular, prioridades, múltiplas filas, SSTF, SCAN, C-SCAN |
| 11, 12, 13 | Gerência de memória, memória virtual, substituição de página | Cache de setores com molduras, bits de validade/modificação/referência, políticas de substituição |
| 14, 15, 16 | Gerência de arquivos | Núcleo do trabalho: FAT32, NTFS, diretórios, alocação, espaço livre |
| 5 (ext.) | Gerência de dispositivos | Acesso bruto ao dispositivo de bloco, alinhamento de setor |
| 17 | Sistemas embarcados | Etapa opcional: partição EFI deste PC; cartão SD de Raspberry Pi |

A tabela detalhada, com o nome exato da classe ou função que implementa cada
tópico, está em `docs/ARQUITETURA.md`, seção 7.

---

## 4. O disco real deste PC

Levantado hoje (29/10/2026) com `disco-cli discos`, já funcionando sobre o
disco físico, sem privilégio de administrador:

| Item | Valor |
|---|---|
| Dispositivo | `\\.\PhysicalDrive0` |
| Modelo | WDSN740-SDDPNQD-256G-1004 (SSD NVMe) |
| Tamanho | 238,47 GiB |
| Setor lógico / físico | 512 / 4096 bytes |
| Identificação | disco do sistema |

Particionamento e sistemas de arquivos, levantados anteriormente com
`Get-Disk`/`Get-Partition`/`Get-Volume` (somente leitura):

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

- O PC usa **GPT**, não MBR. O leitor de GPT é obrigatório.
- O `C:` é **NTFS**. Sem suporte a NTFS, não dá para navegar nos caminhos do PC.
- A partição EFI é **FAT32**. É o primeiro alvo real de teste de navegação.
- **Ler setores do disco físico exige administrador.** Sem elevação,
  `CreateFileW` sobre `\\.\PhysicalDrive0` devolve `ERROR_ACCESS_DENIED`
  (erro 5) — verificado neste computador. Isso entra no relatório como caso
  concreto de instrução privilegiada e da fronteira modo usuário/núcleo
  (unidades 1 e 6): perguntar "que discos existem" não é privilegiado; **ler**
  os setores é.

---

## 5. Requisitos

### 5.1 Mapear o disco inteiro
- Listar os discos físicos do computador. **Pronto** (`disco-cli discos`).
- Ler a tabela de partições (GPT e MBR) e mostrar cada partição: início,
  tamanho, tipo, nome e sistema de arquivos. Em desenvolvimento.
- Mostrar o **mapa de ocupação**: clusters livres e usados de cada volume, e a
  posição das estruturas internas (MFT, FAT, diretório raiz). Planejado.

### 5.2 Navegar por caminhos
- Listar diretórios e resolver caminhos completos (`C:\Windows\notepad.exe`)
  lendo o disco cru, sem usar a API de arquivos do Windows. Planejado.
- Mostrar os metadados de cada entrada: tamanho, datas, atributos, número do
  registro MFT ou da entrada de diretório. Planejado.

### 5.3 Clusters
- Para qualquer arquivo, mostrar a **lista de clusters** em ordem, os LBAs
  correspondentes e se o arquivo está fragmentado. Planejado.
- O caminho inverso: dado um cluster ou setor, dizer **a qual arquivo ele
  pertence**. Planejado.

### 5.4 Hexadecimal
- Hexdump de qualquer faixa de setores. **Pronto** (`disco-cli hex`), sobre
  arquivo de imagem e sobre disco físico.
- Hexdump de cluster ou arquivo inteiro, com destaque de estruturas conhecidas
  e busca por sequência de bytes. Planejado.

### 5.5 Edição
- Editar bytes de um setor em hexadecimal.
- Alterar o conteúdo de um arquivo diretamente nos seus clusters.
- Alterar campos de estruturas: atributos, datas, nome na entrada de diretório.
- Toda escrita passa pelas regras de segurança da seção 8.

Nenhum item desta subseção está implementado ainda; a infraestrutura de
segurança (registro de desfazer, faixas protegidas) está em desenvolvimento
junto com a camada de dispositivo.

### 5.6 Cobertura da ementa em código executável
- Cache de setores com políticas de substituição (Random, FIFO, LRU, NRU,
  LFU, segunda chance) e estatísticas de falta de página.
- Escalonador de requisições de E/S: FIFO, SJF, circular, prioridades,
  múltiplas filas, SSTF, SCAN, C-SCAN — medindo turnaround, espera e
  deslocamento do cabeçote.
- Gerenciador de tarefas com PCB, estados e transições nomeadas como nos
  slides (dispatch, timerunout, wakeup).
- Produtor/consumidor com semáforos contadores, sobre uma fila limitada real.
- Detecção e prevenção de deadlock: grafo de alocação, redução de grafo,
  as quatro condições de Coffman, prevenção por ordem total.
- Algoritmo do banqueiro sobre as quotas do próprio programa (molduras de
  cache, buffers, descritores de arquivo).
- Modo didático: o conceito do slide ao lado do número medido pelo programa.

Todos os itens desta subseção estão em desenvolvimento.

---

## 6. O que já existe hoje (29/10/2026)

| Item | Situação |
|---|---|
| Infraestrutura de build: CMake + Ninja, toolchain GCC 14 portátil, ligação estática, `compilar.ps1` | **Pronto** |
| Dear ImGui 1.92.9b (branch docking) vendorizado, backends Win32 + OpenGL3 | **Pronto** |
| Camada 0 — interpretação de campos crus: endianness little-endian, CRC32, GUID da UEFI, UTF-16, datas | **Pronto**, com 8 casos de teste passando, incluindo o GUID real da partição EFI System e o vetor de referência do CRC32 |
| Enumeração de discos físicos do computador, sem privilégio de administrador | **Pronto** (`disco-cli discos`) |
| Consulta de geometria de um disco ou imagem | **Pronto** (`disco-cli info`) |
| Hexdump de setores, sobre imagem e sobre disco físico | **Pronto** (`disco-cli hex`) |
| Cache de setores, escalonador de E/S, registro de desfazer | **Em desenvolvimento** |
| MBR e GPT | **Em desenvolvimento** |
| FAT32 | **Em desenvolvimento** (reescrita em C++; a lógica do protótipo em Python serve de referência validada) |
| NTFS | **Em desenvolvimento** |
| Concorrência: gerenciador de tarefas, gerenciador de travas, banqueiro | **Em desenvolvimento** |
| Interface gráfica (painéis) e modo didático | **Planejado** |
| Edição de setor/arquivo (escrita) | **Planejado** |

Estes itens estão sendo desenvolvidos em paralelo, por módulo (seção 4 de
`docs/ARQUITETURA.md`), já que um módulo não precisa dos demais para compilar
e ter seus próprios testes executados.

---

## 7. Arquitetura em camadas

```
  Camada 4  APRESENTAÇÃO       src/ui/ (painéis ImGui, dockáveis) · src/cli/ (comandos)
  Camada 3  SISTEMA DE ARQ.    interface SistemaDeArquivos
                               ├─ VolumeFAT32   (em desenvolvimento)
                               └─ VolumeNTFS    (em desenvolvimento)
  Camada 2  PARTICIONAMENTO    MBR · GPT (em desenvolvimento)
  Camada 1  DISPOSITIVO        DispositivoImagem (.img) · DiscoFisicoWindows (pronto)
                               + cache de setores + escalonador de E/S
                               + registro de desfazer (em desenvolvimento)
  Camada 0  NÚCLEO DE APOIO    bytes crus (pronto) · gerenciador de tarefas ·
                               gerenciador de travas · banqueiro (em desenvolvimento)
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

### 7.2 Comandos planejados (exemplos)

```bash
disco-cli discos                                    # já funciona
disco-cli info \\.\PhysicalDrive0                   # já funciona
disco-cli hex \\.\PhysicalDrive0 0 -n 1              # já funciona
disco-cli \\.\PhysicalDrive0 particoes               # GPT/MBR do disco inteiro
disco-cli \\.\PhysicalDrive0 mapa                    # ocupação de todas as partições
disco-cli \\.\PhysicalDrive0 -p 3 ls "\Users"        # navega no NTFS do C:
disco-cli \\.\PhysicalDrive0 -p 3 clusters "\Windows\notepad.exe"
disco-cli \\.\PhysicalDrive0 -p 3 dono 123456        # de quem é o cluster 123456?
disco-cli teste.vhd --escrita editar 4096            # edição hex de um setor
disco-cli teste.vhd --escrita -p 1 escrever "\nota.txt" novo.txt
```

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

## 10. Cronograma até o fim do semestre

Datas estimadas a partir de hoje (29/10/2026); ajustar ao calendário oficial
da disciplina. Diferente da versão anterior deste documento, este cronograma
inclui explicitamente concorrência, escalonamento e sincronização — que não
eram parte do trabalho até a mudança de tecnologia e passaram a ser.

Partida: infraestrutura de build, Dear ImGui vendorizado, camada 0 de bytes
crus (testada) e acesso ao disco físico do Windows (leitura, com
administrador) já estão prontos hoje.

| Etapa | Período | Entregas |
|---|---|---|
| **1. Dispositivo e partições** | até 12/11 | Cache de setores com as políticas de substituição e estatísticas de falta de página; escalonador de E/S com todas as políticas (FIFO, SJF, circular, prioridades, múltiplas filas, SSTF, SCAN, C-SCAN) medindo turnaround e espera; registro de desfazer com faixas protegidas; leitor de GPT com validação de CRC32; MBR; comandos `particoes` e `mapa` do disco inteiro |
| **2. Concorrência + FAT32** | até 26/11 | Gerenciador de tarefas (PCB, estados, árvore de tarefas, fila limitada produtor/consumidor); gerenciador de travas com grafo de alocação, detecção de deadlock por redução de grafo e prevenção por ordem total; algoritmo do banqueiro; `VolumeFAT32` reescrito sobre a nova camada de dispositivo; navegação (`ls`, `clusters`, `dono`, `hex`) na partição EFI real do PC |
| **3. NTFS + escrita** | até 10/12 | Boot sector NTFS, registros MFT com fixup, atributos (`$STANDARD_INFORMATION`, `$FILE_NAME`, `$DATA`, `$INDEX_ROOT`/`$INDEX_ALLOCATION`), data runs, diretórios `$I30`; navegação do `C:` real; edição de setor e de arquivo no lugar, com undo log, confirmação e verificação; testes em pendrive e VHD |
| **4. Interface e fechamento** | até a entrega final | Interface gráfica com painéis dockáveis (navegação, editor hexadecimal, mapa, métricas); modo didático (conceito ao lado do número medido); testes automatizados finais; documentação e apresentação |

Se sobrar tempo: exFAT, arquivos NTFS comprimidos ou esparsos, e a etapa
embarcada (cartão SD de Raspberry Pi, boot FAT32 + rootfs ext4).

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
