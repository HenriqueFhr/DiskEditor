# Conteúdo programático — slides 11 a 17

Sistemas Operacionais (CMP.185.0.1) — FURB — Prof. Danton Cavalcanti Franco Junior

Levantamento feito a partir da leitura integral dos sete PDFs indicados. Os
termos entre aspas são os termos exatos usados nos slides (inclusive quando os
slides grafam de forma não canônica, caso de "Trashing" e "Realocação de
Páginas"). Ao final há um checklist consolidado com prioridade para o
DiskEditor.

Observação metodológica: cada arquivo foi extraído por completo. Alguns tópicos
que o enunciado do levantamento sugeria procurar **não aparecem** nestes slides
(escalonamento de disco, tempo de seek, latência rotacional, RAID, journaling
além da menção no NTFS, bitmap como mapa de blocos livres do ext). Esses casos
estão marcados explicitamente, para que o trabalho não alegue cobrir ementa que
não existe e, ao mesmo tempo, possa tratá-los como extensão opcional.

---

## 11-GerenciaMemoriaI

Tema: gerência de memória principal **sem** memória virtual — alocação contígua
e particionada.

### Tópicos cobertos

- Papel do "gerente de memória" do SO: segurança e eficiência; criticidade em
  sistemas multiprogramáveis; SO deve ocupar pouca memória e otimizar seu uso.
- Distinção **memória principal** (onde residem programas e dados usados pelo
  processador) × **memória secundária** (meio permanente, abundante, baixo custo).
- **Alocação contígua simples**: memória dividida em duas partes (SO e área do
  programa do usuário); programador não pode ultrapassar o espaço disponível.
- Risco de o usuário destruir o SO; **proteção por registrador**; controle do
  endereço de memória; **access violation** (cancelamento por referência a área
  do SO).
- **Técnica de overlay (sobreposição)**: divide o programa em módulos
  independentes que compartilham a mesma área de memória; a "área de overlay" é
  definida pelo maior overlay disponível; cuidado com a transferência
  disco/memória.
- **Alocação particionada** como resposta à ociosidade do processador em
  monoprogramação.
- **Alocação particionada estática**: partições de tamanho fixo definidas na
  inicialização; mudar o tamanho exigia desativar e reinicializar o sistema.
  - **estática absoluta**: só código absoluto (compilador/montador); o programa
    só roda na sua partição.
  - **estática relocável**: código relocável; roda em qualquer partição que o
    suporte.
  - proteção por **dois registradores (inferior e superior)**; **tabela de
    partições** com partição, tamanho e disponibilidade.
  - **fragmentação** (espaços perdidos): programas não ocupam a partição toda e
    partições adjacentes somadas não são aproveitadas.
- **Alocação particionada dinâmica (variável)**: elimina a partição fixa, cada
  programa usa o espaço de que necessita; **fragmentação na saída** (espaços
  cada vez menores conforme programas terminam).
- Soluções para a fragmentação dinâmica: **juntar partes adjacentes
  (coalescência)** e **relocar os programas — alocação dinâmica com relocação,
  isto é, compactação** (consome muito recurso, muito complexa).
- **Estratégias de escolha da partição** (o fator decisivo é o tamanho do
  programa), sempre apoiadas numa **lista de áreas livres**:
  - **Best-fit**: menor sobra; lista ordenada por tamanho; tende a produzir
    muitas áreas pequenas não contíguas, agravando a fragmentação.
  - **Worst-fit**: maior sobra; deixa espaços livres maiores, permitindo mais
    programas e diminuindo a fragmentação.
  - **First-fit**: primeira partição suficiente; lista ordenada por endereços
    crescentes; é a mais rápida; tende a deixar uma grande partição livre nos
    endereços mais altos.

### Definições/fórmulas/estruturas que os slides cobram

- Diferença conceitual precisa entre memória principal e secundária (o
  DiskEditor vive na secundária e simula, no disco, as mesmas políticas).
- Que o espaço utilizável é "tamanho da memória principal menos o espaço
  ocupado pelo SO".
- A **lista de áreas livres** com endereço e tamanho de cada lacuna, e a ordem
  de ordenação de cada estratégia (best-fit por tamanho, first-fit por
  endereço) — esse detalhe é cobrado.
- Fragmentação: nos slides, o termo é usado como "espaços perdidos". A
  distinção interna/externa não é nomeada aqui; ela aparece de fato no slide 16
  sob o nome **slack space** (interna) e no slide 15 como "fragmentação dos
  espaços livres" (externa). Vale explicitar essa correspondência no trabalho.

### Ganchos para o DiskEditor

1. **Comando `mapa` como "lista de áreas livres" do disco.** O mapa de ocupação
   já implementado passa a emitir, além do desenho, a lista de *extents* livres
   (`cluster inicial, quantidade`) ordenada de duas formas — por endereço
   (first-fit) e por tamanho (best-fit) —, mostrando na tela exatamente a
   estrutura dos slides. No FAT32 a lista vem do varrimento da FAT (entradas
   `0x00000000`); no NTFS, do arquivo `$Bitmap`.
2. **Simulador de estratégia de alocação `alocar --n <clusters>
   --estrategia best|worst|first`**: dado o mapa real de um pendrive ou VHD, o
   comando responde em qual *extent* livre o arquivo cairia por cada estratégia
   e quanta sobra ficaria. Não altera nada em modo leitura; é cálculo sobre o
   bitmap/FAT reais. Demonstra as três políticas com dados reais, não
   fabricados.
3. **Relatório de fragmentação externa**: percentual de espaço livre total × o
   maior *extent* livre contíguo. É literalmente o problema "o disco tem espaço
   livre, mas não em áreas contíguas" dos slides, medido no disco do aluno.
4. **Paralelo "alocação contígua simples" ↔ layout do volume**: o comando
   `particoes` mostra que o início de cada volume é reservado a estruturas do
   sistema (boot sector, FAT/MFT) e o resto é "área do usuário" — mesma divisão
   em duas partes do slide, com as áreas de metadados protegidas contra escrita
   (equivalente ao registrador de proteção e ao *access violation*).
5. **Proteção por limites = guarda de escrita da camada 1**: a verificação de
   que um LBA pertence à faixa da partição selecionada (LBA inicial ≤ LBA ≤ LBA
   final, lida do GPT) é o "registrador de base e limite" implementado em
   software; violar devolve um erro nomeado `access violation`.

---

## 12-GerenciaMemoriaII

Tema: swapping, MMU, memória virtual, paginação e substituição de páginas.

### Tópicos cobertos

- **Swapping**: resolve a insuficiência de memória; o sistema escolhe um
  programa residente, leva-o para o disco (**swap out**) e o traz de volta
  (**swap in**) "como se nada tivesse ocorrido"; custo do tempo de carregamento
  (**relocação dinâmica**).
- **MMU (Memory Management Unit)**: componente de hardware que provê os
  mecanismos de gerência; **mapeia endereços lógicos** gerados pelos processos
  nos **endereços físicos** enviados à memória.
- Mecanismos de proteção da MMU: **registrador de limite** (testa o intervalo;
  fora dele é endereço ilegal) e **registrador de base e limite** (testa o
  limite e soma a base para obter o endereço físico).
- **Memória virtual**: combina memória principal e secundária (ilusão de haver
  mais memória que a principal); permite executar programas não carregados na
  memória física; desvincula o tamanho do programa do tamanho da memória
  física; **minimiza a fragmentação**.
- **Espaço de endereçamento virtual**: analogia com vetor; programas referenciam
  endereços virtuais, não endereços reais/físicos.
- **Mapeamento**: tradução de endereço virtual em endereço real no momento da
  execução; um programa **não precisa estar contíguo na memória real**.
- Tradução por hardware em conjunto com o SO; **memória associativa ou lookside
  buffer**; **tabelas exclusivas de mapeamento** por processo.
- **Paginação (paging)**: espaços virtual e real divididos em blocos de mesmo
  tamanho (**páginas**), tipicamente de 512 bytes a 64 KB; no espaço virtual
  são **páginas virtuais**, no real **páginas reais ou frames (molduras)**.
- **Tabela de páginas** e **ETP (entrada na tabela de páginas)**, contendo a
  localização da página virtual (**número e deslocamento**) e o **bit de
  validade** (0 = não está na memória física; 1 = está).
- **Page fault**; **paginação por demanda (demand paging)** — páginas
  transferidas conforme referenciadas, podendo partes do programa nunca serem
  carregadas; **paginação antecipada (antecipatory paging)** — previsão, com
  perda de tempo e memória se errar.
- **Working set**: conjunto de páginas constantemente referenciadas que
  permanecem na memória principal; cada page fault custa ao menos uma operação
  de I/O; working set grande → pouco page fault, poucos processos; pequeno →
  muito page fault, muitos processos.
- **Localidade**: tendência do programa a concentrar referências num mesmo
  conjunto de páginas; programas estruturados têm localidade bem definida; não
  existe ferramenta que preveja a próxima página referenciada.
- **Taxa de paginação** ao longo do tempo de execução: muitos page faults na
  carga, caindo depois que o working set se forma.
- **Realocação (substituição) de páginas**: decidir quais páginas saem; uso do
  **bit de modificação (dirty ou modify bit)** para evitar perda de dados;
  **page out / page in** contra o **arquivo de paginação**.
- Estratégias de substituição: **Aleatória (Random)**, **FIFO
  (First-In-First-Out)** com fila simples, **LRU (Least-Recently-Used)** com
  grande overhead de atualização do último acesso, **NRU (Not-Recently-Used)**
  por flag 0/1, **LFU (Least-Frequently-Used)** por contador de referências,
  com o problema de penalizar páginas recém-carregadas.
- **Tamanho da página**: fragmentação existe também com paginação, em menor
  escala, e é consequência do tamanho da página; páginas pequenas → tabelas de
  mapeamento grandes, mais acessos à memória secundária, menos fragmentação;
  tamanho associado ao hardware; estudos modernos apontam páginas pequenas como
  ideais.

### Definições/fórmulas/estruturas que os slides cobram

- Endereço virtual = **número da página + deslocamento**; endereço físico
  obtido pela tabela de páginas (frame) + mesmo deslocamento.
- Endereço físico no esquema base/limite = **base + endereço lógico**, após o
  teste de limite.
- Conteúdo mínimo de uma ETP: localização (número e deslocamento), **bit de
  validade** e, para substituição, o **bit de modificação**.
- Semântica exata de cada algoritmo: FIFO = mais antiga a entrar; LRU = mais
  tempo sem ser referenciada; NRU = flag de referência; LFU = menor contador.
  O enunciado do levantamento pede também o **algoritmo ótimo**, que **não
  aparece nestes slides** — se o trabalho o citar, deve marcá-lo como
  complemento bibliográfico (Tanenbaum), não como conteúdo da aula.

### Ganchos para o DiskEditor

1. **O cache de setores é uma tabela de páginas, e isso dá para mostrar.** O
   cache já existente passa a expor o comando `cache` com: entradas
   (`LBA → bloco em memória`), **bit de validade** por entrada e **dirty bit**
   marcando setores alterados pelo editor hex e ainda não gravados. É a ETP dos
   slides implementada de verdade, com nomes iguais.
2. **Política de substituição configurável no cache de setores**: `--cache-pol
   fifo|lru|nru|lfu|random`, com estatísticas de **hit/miss** (o *page fault*
   do cache) ao fim de cada comando. Varrer a MFT inteira ou gerar o mapa de um
   volume de 216 GB produz padrões de acesso reais; comparar o número de
   leituras físicas entre as políticas é uma demonstração honesta e mensurável
   de FIFO × LRU × NRU × LFU.
3. **Tamanho de bloco do cache = tamanho da página.** Permitir
   `--cache-bloco 512|4096|65536` e medir o trade-off exato do slide: blocos
   pequenos → mais entradas na tabela e mais I/O; blocos grandes → menos I/O e
   mais desperdício. No disco do PC isso casa com setor lógico de 512 e físico
   de 4096 bytes.
4. **Endereço lógico × físico explícito**: o comando `clusters` já traduz
   `cluster → LBA`; formalizar a saída como `cluster N = base_da_partição +
   (N - 2) * setores_por_cluster + deslocamento`, nomeando a tradução como
   mapeamento e o módulo que a faz como a **MMU do volume**. No NTFS, os **data
   runs** são a tabela de mapeamento (com saltos — não contíguo, exatamente a
   propriedade que a paginação permite).
5. **Swapping observável no disco**: no Windows, `pagefile.sys` é um arquivo
   NTFS comum. O comando `clusters "\pagefile.sys"` mostra os clusters do
   **arquivo de paginação** dos slides, e `hex` sobre eles mostra o conteúdo
   paginado em cru. É o único ponto do trabalho em que swap out/swap in podem
   ser vistos como bytes reais. Análogo no cartão SD: `/swapfile` ou a partição
   de swap do Linux (assinatura `SWAPSPACE2`).

---

## 13-GerenciaMemoriaIII

Tema: segmentação, proteção, compartilhamento e thrashing.

### Tópicos cobertos

- **Segmentação**: programas divididos em sub-rotinas e estruturas de dados,
  colocadas em blocos de referências de memória, cada um com seu próprio
  endereçamento; enquanto a paginação divide em partes de tamanho fixo, a
  segmentação mantém relação entre a **lógica do programa** e sua divisão na
  memória (exemplo com programa principal, procedimento X, função Y, array,
  variável).
- **TMS — Tabela de Mapeamento de Segmentos**: contém o **tamanho do segmento**,
  se está ou não em memória e sua **proteção**.
- Endereço composto por **número do segmento + deslocamento**; **endereço
  absoluto = endereço inicial do segmento + deslocamento**.
- Só os segmentos referenciados são transferidos para a memória real; exige
  programas bem modularizados; **também há fragmentação**.
- **Segmentação com paginação**: divide em segmentos e cada segmento em
  páginas; endereço formado por **número do segmento + número da página dentro
  do segmento + deslocamento**.
- **Proteção** em sistema multiprogramável: mecanismo que proteja o espaço de
  cada usuário, principalmente a área do SO; com memória virtual cada processo
  tem sua própria área, sendo impossível invadir espaços alheios (salvo de forma
  explícita); impede que o processo modifique áreas como a do executável;
  implementada por **bits de proteção em cada página**.
- Tabela de proteção com **dois bits (R/W)**: `0 0` sem acesso, `1 0` acesso de
  leitura, `1 1` acesso para leitura/gravação; a entrada guarda `R W` +
  endereço da página/segmento.
- **Compartilhamento de memória** e **reentrância** (editores de texto,
  compiladores, utilitários do sistema): basta que entradas das tabelas de
  páginas/segmentos de processos distintos apontem para as mesmas áreas da
  memória principal; vantagem na gerência de estruturas dinâmicas e no uso
  adequado da memória.
- **Swapping em memória virtual**: funciona como o swapping em disco, mas os
  processos são salvos na memória virtual.
- **"Trashing"** (grafia dos slides; o termo corrente é *thrashing*): excessiva
  transferência de páginas/segmentos entre memória principal e secundária.
  Motivos listados: page faults; mau dimensionamento do working set (pequeno);
  acesso a páginas fora do working set; muitos processos competindo pela
  memória.

### Definições/fórmulas/estruturas que os slides cobram

- `endereço absoluto = endereço_inicial_do_segmento + deslocamento` (com o
  teste contra o **tamanho do segmento** guardado na TMS).
- Endereço de três partes na segmentação paginada: `(segmento, página,
  deslocamento)`.
- A tabela de dois bits R/W com as três combinações válidas — é o tipo de
  quadro que costuma ser pedido literalmente.
- As quatro causas de thrashing, nessa ordem.

### Ganchos para o DiskEditor

1. **Partição = segmento.** Diferente da página (tamanho fixo), a partição tem
   **tamanho variável e significado lógico** (EFI, reservada, sistema,
   recuperação) — é a melhor analogia real da segmentação no trabalho. O
   comando `particoes` imprime a tabela GPT no formato da **TMS**: número,
   endereço inicial, tamanho, presente/ausente, proteção. Endereço absoluto do
   setor = `LBA_inicial_da_partição + deslocamento`, com validação contra o
   tamanho — a fórmula do slide, executada.
2. **Segmentação com paginação, literal**: `(partição, cluster, offset)` é
   exatamente `(segmento, página, deslocamento)`. Um comando
   `endereco -p 3 --cluster 123456 --off 10` que imprime cada etapa da tradução
   até o LBA e o byte final torna o endereço de três partes visível.
3. **Bits de proteção R/W por área.** A tabela de regras de escrita (seção 8 do
   projeto) é implementada como uma matriz de permissão por faixa: boot
   sector/GPT/FAT/MFT/`$Bitmap` em `1 0` (somente leitura), área de dados de
   pendrive/VHD em `1 1`, disco do sistema `C:` inteiro em `1 0`, e áreas
   críticas em `0 0`. O comando de edição mostra os dois bits da faixa antes de
   confirmar e recusa com o motivo. É o esquema de proteção dos slides como
   mecanismo real de segurança do programa.
4. **Reentrância/compartilhamento ↔ hard links do NTFS.** Dois nomes de arquivo
   em diretórios distintos cujos atributos `$FILE_NAME` apontam para o **mesmo
   registro MFT** e, portanto, para os mesmos clusters: é "entradas de tabelas
   distintas apontando para a mesma área". O comando `dono <cluster>` que
   devolve mais de um caminho demonstra o compartilhamento sem nenhuma
   fabricação.
5. **Thrashing medido**: executar o mapa do volume com cache deliberadamente
   subdimensionado (`--cache-blocos 4`) e comparar o número de leituras físicas
   com o cache bem dimensionado. A curva de I/O explodindo quando o "working
   set" de setores não cabe no cache é thrashing reproduzido com números do
   disco real.

---

## 14-SistemaArquivosI

Tema: conceito de arquivo, organização, métodos de acesso, system calls,
atributos, partições e estruturas de diretório. **Unidade central do trabalho.**

### Tópicos cobertos

- **Requisitos do armazenamento a longo prazo**: armazenar grande quantidade de
  informação; a informação deve sobreviver ao término do processo que a usa;
  vários processos devem poder manipulá-la concorrentemente.
- **Arquivos**: informações logicamente relacionadas (programas = instruções
  compreendidas pelo processador; dados = estruturados livremente); armazenados
  pelo SO; identificados por um **nome**.
- **Organização de arquivos**: modo como os dados estão internamente
  armazenados; definida no momento da criação; a forma mais simples é a
  **sequência não estruturada de bytes** (não impõe estrutura lógica, a
  aplicação define tudo — flexível); contraposta à **organização indexada** (com
  registros).
- **Métodos de acesso**:
  - **Acesso sequencial**: mais simples; informação processada em sequência, um
    registro após o outro (fitas); leitura na ordem de gravação.
  - **Acesso direto ou relativo**: registros de tamanho fixo; leitura e
    gravação rápidas sem sequência particular; arquivo visto como sequência
    numerada de blocos de registros; pode-se ler o bloco 14, depois o 53 e
    gravar o 7; **exige registros de mesmo tamanho**; assemelha-se ao acesso aos
    arquivos no disco.
  - **Acesso por chave ou indexado**: criação de um **arquivo de índice** com
    apontadores para vários blocos; pesquisa-se o índice e usa-se o apontador
    para obter acesso direto.
- **Operações de E/S por system calls**: tradução de nomes de endereços;
  leitura e gravação de dados; criação e eliminação de arquivos; interface
  simples e uniforme entre aplicação e dispositivos. Tabela de comandos cobrada:
  **CREATE, OPEN, READ, WRITE, CLOSE, RENAME, DELETE**.
- **Atributos de arquivos** (informações de controle): tamanho, proteção, UID do
  criador, data de criação.
  - imutáveis por natureza: **organização**, **data/hora de criação**;
  - alterados pelo SO: **tamanho**, **data/hora do último acesso**, **backup
    realizado**;
  - atributos do usuário: **proteção do arquivo**, **tamanho máximo**, **senha
    de acesso**.
  - tabela cobrada: TAMANHO, PROTEÇÃO, DONO, CRIAÇÃO, BACKUP, ORGANIZAÇÃO,
    SENHA.
- **Divisão do disco** em duas partes organizacionais: **partições** e
  **diretórios**.
- **Partições — minidisks**: também chamadas **minidisks, volumes ou discos
  virtuais**; cada disco possui no mínimo uma partição; é uma **estrutura de
  baixo nível** em que arquivos e diretórios residem; podem separar áreas de um
  mesmo disco com **sistemas de arquivos diferentes**; cada partição é tratada
  como um disco separado.
- **Estrutura de diretórios** / **tabela de conteúdo do volume**: cada partição
  guarda informações sobre seus arquivos — **nome, localização, tamanho e
  tipo**; o diretório pode ser visto como uma **tabela de símbolos que traduz o
  nome do arquivo em posição**.
  - **Nível único**: um só nível com todos os arquivos; impossível ter arquivos
    de mesmo nome.
  - **Dois níveis (two-level directory)**: **UFD (User File Directory)** por
    usuário e **MFD (Master File Directory)** como nível adicional, com entradas
    que apontam para o diretório pessoal, indexadas pelo nome do usuário.
  - **Árvore (tree-structured directory)**: raiz é a MFD, galhos são os UFD,
    folhas são os arquivos; referenciar um arquivo exige nome **e** diretório
    (**path**); quantos diretórios e subdiretórios se queira; diretórios também
    são tratados como "arquivos", com atributos.
- **Operações sobre diretório**: pesquisar arquivo, criar arquivo, eliminar
  arquivo, listar entradas do diretório, alterar o nome de um arquivo.

### Definições/fórmulas/estruturas que os slides cobram

- A frase-chave "o diretório é uma **tabela de símbolos que traduz nome em
  posição**" — é a tese que o DiskEditor comprova byte a byte.
- As duas tabelas (system calls e atributos) na forma em que aparecem.
- Que a partição é **estrutura de baixo nível** e que cada uma pode ter sistema
  de arquivos diferente.
- Hierarquia MFD → UFD → arquivos e a necessidade do **path** a partir de dois
  níveis.

### Mapeamento conceito ↔ estrutura real (o ponto mais valioso)

| Conceito do slide | Estrutura real correspondente |
|---|---|
| Partição / minidisk / volume | Entrada de 128 bytes da **GPT** (GUID de tipo, GUID único, LBA inicial e final, nome UTF-16) ou entrada de 16 bytes do **MBR** |
| "Cada partição pode ter sistema de arquivos diferente" | Neste PC: partição 1 FAT32 (EFI), partição 3 NTFS (`C:`) — comprovado pelo boot sector de cada uma |
| Diretório = tabela de símbolos nome → posição | **FAT32**: entrada de diretório de 32 bytes (nome 8.3 + cluster inicial). **NTFS**: atributo `$FILE_NAME` + índice `$I30` (`$INDEX_ROOT`/`$INDEX_ALLOCATION`) |
| Diretório de nível único | **Diretório raiz** do FAT32 — uma lista plana de entradas de 32 bytes |
| MFD / raiz da árvore | FAT32: cluster do diretório raiz apontado pelo BPB. NTFS: registro MFT nº 5 (`.`), raiz da árvore |
| Árvore de diretórios, entradas `.` e `..` | FAT32: entradas `.` e `..` nos subdiretórios. NTFS: campo de **referência ao diretório pai** dentro do `$FILE_NAME` |
| "Diretório também é um arquivo com atributos" | FAT32: subdiretório é um arquivo com bit `ATTR_DIRECTORY` (0x10) e sua própria cadeia de clusters. NTFS: diretório é um registro MFT como qualquer outro |
| Atributos (TAMANHO, DONO, CRIAÇÃO, BACKUP, PROTEÇÃO) | FAT32: byte de atributos (R/H/S/A/D/V) + campos de data/hora + tamanho em 4 bytes. NTFS: `$STANDARD_INFORMATION` (as quatro datas MACE) e descritor de segurança (`$Secure`) |
| Organização "sequência não estruturada de bytes" | Atributo `$DATA` do NTFS / cadeia de clusters do FAT32: o sistema de arquivos não interpreta o conteúdo |
| Organização indexada / acesso por chave | Índice B+ `$I30` do NTFS, indexado pelo nome do arquivo — índice real, com apontadores para blocos |
| Acesso direto / relativo por número de bloco | O próprio comando `hex <setor>` e a navegação por LBA: "ler o bloco 14, depois o 53" |
| System calls CREATE/OPEN/READ/WRITE/CLOSE/DELETE | A interface `SistemaDeArquivos` (`listar`, `localizar`, `clusters`, `ler`, `escrever`) é o lado de dentro dessas chamadas |

### Ganchos para o DiskEditor

1. **`ls` e `localizar` provam a tese do diretório como tabela de símbolos.** O
   comando resolve `\Users\henri\nota.txt` lendo apenas setores: parte da raiz,
   acha a entrada com aquele nome, extrai dela a posição (cluster inicial no
   FAT32, número de registro MFT no NTFS) e repete por nível. Uma flag
   `--mostrar-passos` imprime cada tradução nome → posição, com o LBA e o offset
   em que a entrada foi encontrada. Isso é o slide 14 inteiro em um comando.
2. **Tabela de atributos lida do disco, não da API.** Para qualquer arquivo,
   imprimir a tabela do slide (TAMANHO, DONO, CRIAÇÃO, BACKUP, ORGANIZAÇÃO,
   PROTEÇÃO) com o valor e o **offset em bytes** de onde cada campo veio: byte
   de atributos e datas da entrada de 32 bytes no FAT32; `$STANDARD_INFORMATION`
   no NTFS. Fecha o argumento de que atributos são bytes num lugar concreto.
3. **Demonstração de "nível único × dois níveis × árvore"** com os três alvos
   reais: a raiz plana da partição EFI (FAT32, nível único na prática), a árvore
   do `C:` (NTFS) e, no cartão SD, `/home/<usuário>` do ext4 como MFD→UFD.
   Comando `arvore -p N --prof 2`.
4. **Acesso sequencial × direto, medido.** Dois modos no comando `cat`:
   sequencial (segue a cadeia FAT cluster a cluster) e direto (calcula o
   enésimo cluster pelos data runs do NTFS e salta para ele). Mostrar o número
   de leituras de cada um prova por que o FAT32 "só permite o acesso sequencial
   desses blocos" (slide 15) e o indexado não.
5. **`particoes` como a "divisão do disco" do slide**, incluindo o caso em que a
   mesma mídia tem sistemas de arquivos diferentes — e, no cartão SD do
   Raspberry Pi, FAT32 e ext4 lado a lado no mesmo dispositivo.

---

## 15-SistemaArquivosII

Tema: alocação de espaço em disco, controle de espaço livre, proteção e cache de
disco. **Unidade central do trabalho.**

### Tópicos cobertos

- A criação de arquivos exige que o SO controle **quais áreas ou blocos estão
  livres**, por meio de uma **lista ou tabela**.
- **Tabela de mapa de bits (bit map)**: cada entrada associada a um bloco do
  disco, valendo **0 (livre) ou 1 (ocupado)**; problema de gasto de memória,
  pois cada bloco exige uma entrada.
- **Lista encadeada**: cada bloco possui uma área reservada para indicar o
  **próximo bloco**; a partir do primeiro bloco encontra-se toda a sequência.
- **Tabela de segmentos de blocos livres**: blocos livres alocados ou liberados
  simultaneamente; disco visto como conjunto de **segmentos de blocos livres**;
  tabela com o **endereço do segmento e a quantidade de blocos livres**
  (exemplo dos slides: `bloco 4 / contador 5`, `bloco 10 / 1`, `bloco 13 / 7`…
  ao lado do bitmap `00011101 10111101 …`).
- **Alocação contígua**: armazena o arquivo em blocos sequencialmente dispostos;
  um arquivo de n blocos exige uma cadeia de n blocos sequenciais; o **disco é
  visto como um grande vetor**; estratégias **best-fit, first-fit e worst-fit**;
  tabela de diretório com `Arquivo | Bloco | Extensão`.
  - problemas: **fragmentação dos espaços livres** (disco com espaço livre, mas
    não em áreas contíguas) e dificuldade de estabelecer o tamanho do arquivo na
    criação; **desfragmentação** como remédio.
- **Alocação encadeada**: conjunto de blocos **ligados logicamente**,
  independentemente da localização física; cada bloco tem um **ponteiro para o
  bloco seguinte**; a quebra do arquivo em diversos pedaços é denominada
  **extents**.
  - problemas: fragmentação ocasiona **perda de tempo no acesso** (o propósito
    da desfragmentação é ganho de performance); o **espaço gasto com o endereço
    do próximo bloco**; e **só permite acesso sequencial** aos blocos.
- **Alocação indexada**: mantém os ponteiros de todos os blocos do arquivo em
  uma única estrutura, o **bloco de índice**; não guarda informação do próximo
  bloco, ganhando espaço; **permite acesso direto a qualquer bloco** do arquivo.
- **Proteção — acesso controlado** por tipo de operação: **leitura** (qualquer
  operação em que o arquivo possa ser visualizado, inclusive cópia),
  **gravação** (qualquer alteração de conteúdo), **execução**, **eliminação**.
- Proteção em dois níveis: **físico (confiabilidade)** e **contra acessos
  indevidos (segurança)**; confiabilidade por duplicação de arquivos e
  mecanismos de recuperação contra crash; segurança por remoção de discos
  (**disk less**), atributos de arquivos e outros.
- **Senhas**: simples; libera o acesso em sua totalidade e não por operações;
  dificulta o compartilhamento.
- **Grupos**: o sistema verifica a lista de acessos e identifica o usuário;
  níveis de proteção **Owner (dono), Group (grupo), All (todos)**, associados a
  leitura, escrita, execução e eliminação.
- **Lista de controle de acesso (ACL)**: lista por arquivo com usuários e tipos
  de acesso permitidos; pode ser extensa; **alto overhead** porque todo acesso
  deve ser verificado; alguns sistemas combinam grupos e listas.
- **Implementação de caches**: acesso a disco é lento comparado à memória
  principal, por causa da arquitetura dos discos magnéticos — problema de
  desempenho. **Buffer cache**: área da memória reservada pelo SO para caches de
  operações de acesso ao disco; **o sistema sempre verifica o buffer cache antes
  do disco**; políticas de substituição de blocos: **FIFO e LRU (Least Recently
  Used)**.
- Risco de perda: blocos por muito tempo na memória podem ser perdidos em falta
  de energia. Soluções: **rotina periódica que atualiza os blocos** (gera muita
  I/O) ou **write-through caches** (atualização imediata do disco a cada
  modificação no cache).

### Definições/fórmulas/estruturas que os slides cobram

- As **três formas de controle de espaço livre** (bitmap; lista encadeada de
  blocos livres; tabela de segmentos endereço+contador) com suas desvantagens.
- A convenção **0 = livre, 1 = ocupado** do bitmap (atenção: o ext2/3/4 e o
  NTFS usam a mesma convenção; vale conferir e dizer explicitamente no
  trabalho).
- As **três formas de alocação** com vantagem/desvantagem de cada: contígua
  (rápida, fragmenta), encadeada (ponteiro por bloco, só sequencial), indexada
  (bloco de índice, acesso direto).
- O termo **extents** com o sentido dado no slide (os pedaços em que o arquivo
  se quebra).
- `Arquivo | Bloco inicial | Extensão` como registro de diretório na alocação
  contígua.
- As duas políticas de cache (FIFO, LRU) e a diferença entre atualização
  periódica e **write-through**.

### Mapeamento conceito ↔ estrutura real (o ponto mais valioso)

| Conceito do slide | Estrutura real correspondente |
|---|---|
| **Bitmap de blocos livres** | NTFS: arquivo de metadados **`$Bitmap`** (um bit por cluster). ext4 (cartão SD): **block bitmap** de cada grupo de blocos. FAT32: equivalente funcional é varrer a FAT procurando entradas `0x00000000` |
| **Lista encadeada de blocos livres** | **FAT32** é exatamente isso para blocos *ocupados*; para livres, o campo `FSI_Nxt_Free` do `FSInfo` (setor 1) é a ponta dessa lista. Linux swap e alguns FS históricos usam a lista pura |
| **Tabela de segmentos livres (endereço + contador)** | A lista de **extents livres** que o `mapa` produz; é também a forma nativa do ext4 (**extent tree**) e dos **data runs** do NTFS, que são pares `(comprimento, deslocamento)` |
| **Alocação contígua** | Partições em si (GPT: LBA inicial + tamanho); arquivo não fragmentado no NTFS = **um único data run**; a tabela `Arquivo \| Bloco \| Extensão` do slide é literalmente um data run |
| **Alocação encadeada** | **FAT32**: cada entrada da FAT contém o número do **próximo cluster**; `0x0FFFFFFF`/`0x0FFFFFF8` = fim de cadeia (EOC). O "espaço gasto com o endereço do próximo bloco" é a própria FAT, e a cópia redundante FAT1/FAT2 |
| **Alocação indexada / bloco de índice** | **NTFS**: lista de **data runs** no atributo `$DATA` do registro MFT (e `$ATTRIBUTE_LIST` quando não cabe). **ext4**: o **i-node** com seus 15 ponteiros (12 diretos, 1 indireto, 1 duplo, 1 triplo) ou a extent tree — o "bloco de índice" do slide com nome próprio |
| "Só permite acesso sequencial" (encadeada) | Para ler o cluster 5000 de um arquivo FAT32 é preciso percorrer 5000 entradas da FAT; no NTFS, basta somar comprimentos de data runs |
| **Extents** / fragmentação / desfragmentação | Contagem de descontinuidades na cadeia FAT ou no vetor de data runs — já implementado como "detecção de fragmentação" |
| **Proteção: leitura/gravação/execução/eliminação** | FAT32: byte de atributos (`R`, `H`, `S`, `A`). NTFS: descritor de segurança em `$Secure`/`$SDS`. ext4: bits `rwx` de `i_mode` no i-node |
| **Owner / Group / All** | ext4: `i_uid`, `i_gid` e os nove bits de permissão do i-node — os três níveis do slide, em campos nomeados |
| **Lista de controle de acesso (ACL)** | NTFS: **ACL** real (DACL com ACEs) no descritor de segurança; ext4: atributo estendido `system.posix_acl_access` |
| **Buffer cache** + FIFO/LRU | O cache de setores da camada 1 do DiskEditor |
| **Write-through cache** | A regra 6 da seção de segurança: toda escrita grava o setor e **relê para verificar** — write-through implementado |

### Ganchos para o DiskEditor

1. **Comando `livres` com as três representações do slide, lado a lado.** Para o
   volume selecionado, emitir: (a) o **bitmap** em blocos de 8 bits, com a
   convenção 0/1 explicada e lida de `$Bitmap` (NTFS) ou do block bitmap (ext4);
   (b) a **lista encadeada** (no FAT32, a sequência de entradas livres a partir
   de `FSI_Nxt_Free`); (c) a **tabela de segmentos** `endereço | contador`. É o
   slide reproduzido com dados do disco do aluno, incluindo o custo em memória
   de cada representação (um bit por cluster × número de clusters).
2. **Comando `alocacao <arquivo>` que classifica o arquivo nas três alocações.**
   Para um arquivo FAT32, imprimir a **cadeia encadeada** entrada por entrada,
   com o LBA de cada entrada da FAT e o valor do ponteiro, até o EOC. Para um
   arquivo NTFS, imprimir a **lista de data runs** decodificada (cabeçalho
   nibble, comprimento, deslocamento relativo assinado) e dizer se é contígua
   (um run) ou indexada (vários). Para o ext4 do cartão SD, imprimir os **15
   ponteiros do i-node** ou a extent tree. Um mesmo comando que exibe,
   simultaneamente, alocação contígua, encadeada e indexada em estruturas reais
   — é o núcleo demonstrativo do trabalho.
3. **`dono <cluster>` é o inverso da alocação e só é possível conhecendo-a.**
   Para responder "de quem é o cluster N", o programa percorre a FAT inteira ou
   varre a MFT somando data runs. Explicitar no relatório o custo de cada via
   mostra por que o bitmap diz apenas *se* está ocupado, mas não *por quem* — um
   ponto que os slides deixam implícito.
4. **Relatório de fragmentação e simulação de desfragmentação.** Medir número de
   extents por arquivo e distância média entre eles; o comando
   `desfrag --simular` calcula a nova disposição contígua (sem gravar) e informa
   quantos clusters teriam de ser movidos. Reproduz o desenho
   `aaa/bb/cccc → aaab/bccc` do slide com números reais.
5. **Cache com estatísticas e write-through verificável.** Imprimir, por
   comando, hits/misses do buffer cache e a política usada; na escrita,
   demonstrar os dois regimes do slide: `--write-back` (flush periódico, com
   contagem de setores sujos pendentes) e `--write-through` (gravação e releitura
   imediatas, padrão). O *undo log* é o "mecanismo de recuperação contra crash"
   do item confiabilidade.
6. **Proteção lida do disco**: comando `permissoes <caminho>` que mostra o byte
   de atributos do FAT32, a **ACL** do NTFS (contando ACEs) e, no ext4,
   `i_mode`/`i_uid`/`i_gid` traduzidos para `owner/group/all` com r-w-x. Os três
   mecanismos do slide (senha não existe em FS moderno, grupos e ACL existem)
   observados em estruturas reais, com a observação de que o DiskEditor **passa
   por cima de toda essa proteção** por ler o dispositivo cru — argumento
   didático forte sobre por que proteção de arquivo não é proteção de disco.

---

## 16-SistemaArquivosIII

Tema: geometria do disco, cluster, famílias FAT, NTFS, HPFS e ext. **Unidade
mais diretamente implementada pelo trabalho.**

### Tópicos cobertos

- **Sistema de arquivos** definido como "conjunto de estruturas lógicas e de
  rotinas que permitem ao SO controlar o acesso ao disco rígido"; conhecendo o
  sistema de arquivos, o SO **decodifica** os dados e os lê ou grava.
- **Capacidade de armazenamento**: disco dividido em **setores (512 bytes)**;
  capacidade = número total de setores × 512 bytes. Geometria **trilhas e
  setores**, cilindros e cabeças.
  - exemplo cobrado: 2448 cilindros × 16 cabeças × 63 setores/trilha =
    2.467.584 setores → × 512 = 1.263.403.008 bytes ≈ 1,17 GB;
  - disquete 1.44: 80 × 2 × 18 = 2.880 setores → 1.474.560 bytes.
- **Cluster (agrupamento)**: menor parte reconhecida pelo SO, formado por vários
  setores; arquivo maior que o cluster é distribuído em vários clusters; **um
  cluster não pode pertencer a mais de um arquivo**.
- **FAT**: sistema do MS-DOS; **Tabela de Alocação de Arquivos (File Allocation
  Table)**, que é um **mapa de utilização do disco** — permite ao SO saber onde
  exatamente um arquivo está armazenado; a entrada de diretório contém os
  **atributos e o primeiro cluster** do arquivo (exemplo dos slides:
  `A.txt 12KB R--H 3`, `B.txt 5KB RS-- 7`).
- **Arquivos têm tamanho múltiplo do cluster**; cálculo de desperdício cobrado:
  arquivo de 100 KB com clusters de 8 KB → 13 clusters = 104 KB (4 KB
  perdidos); com 16 KB → 7 clusters = 112 KB (12 KB); com 32 KB → 4 clusters =
  128 KB (28 KB). O desperdício chama-se **slack space** (é a fragmentação
  interna da ementa).
- **FAT12**: de 1977; usada até hoje pelo Windows para formatar disquetes;
  limite de partição de 16 MB; clusters de 512 B, 1 K, 2 K e 4 K; **12 bits**
  para endereçar clusters → 4096 clusters de até 4 KB.
- **FAT16**: variável de **16 bits** → 65.536 posições; 65.536 × 512 bytes =
  32 MB se cada posição apontasse um setor; por isso usam-se **unidades de
  alocação (clusters)**, conjuntos de 1, 2, 4 ou mais setores. Tabela de
  eficiência cobrada: 2 KB/128 MB/98%; 4 KB/256 MB/96%; 8 KB/512 MB/92%;
  16 KB/1 GB/85%; 32 KB/2 GB/73%; 64 KB (Win NT)/4 GB/56%. Exemplos: HD de
  630 MB usa cluster de 16 KB; de 1,7 GB usa 32 KB.
- **FAT32**: resolve o desperdício e o limite de 2 GB da FAT16; clusters
  sensivelmente menores; discos de até **2 TB** reconhecidos diretamente; usa
  **28 bits** de endereçamento (não 32). Tabela: 512 B/256 MB; 4 KB/8 GB;
  8 KB/16 GB; 16 KB/32 GB; 32 KB/2 TB.
  - vantagens: confiável e flexível; **aloca o diretório raiz em qualquer parte
    do disco**; permite **redimensionamento da partição**; possui **cópia de
    segurança da própria FAT**.
  - problemas: incompatibilidade com outros sistemas; em geral **6% mais lento**
    que a FAT16 (quanto mais clusters, mais lento).
- **FAT32X** e endereçamento: discos acima de 8,4 GB e o esquema **CHS
  (Cylinder-Head-Sector)**; criação do **LBA (Logical Block Addressing)**, em
  que cada setor é endereçado por um número único fornecido pelo **BIOS**;
  problema de partições com mais de **1024 cilindros**; a FAT32X **desloca a
  tabela de alocação para o fim do disco** para burlar a limitação.
- **VFAT (Virtual File Allocation Table)**: introduzido no Windows 95; mesmas
  características da FAT, mas com **nomes longos** — a FAT só trabalha com
  nomes **8.3**; o VFAT permite até 256 caracteres mais 3 de extensão; a FAT32
  herdou todas as características do VFAT.
- **NTFS (New Technology File System)**: usado em todas as versões do Windows NT
  desde o 3.1; desenvolvido para servidores; implementa noções originadas no
  UNIX. Recursos: **journaling** (recuperação rápida de problemas sem verificar
  a integridade de todo o sistema de arquivos); **permissões**; **compressão de
  arquivos**; **encriptação transparente**; **quotas** de espaço por usuário;
  transforma cada cluster em partes de 512 bytes, com **4 KB** apontado como a
  média ideal.
- **HPFS (High Performance File System)**: do OS/2 da IBM; recursos próximos do
  NTFS; nomes de até 254 caracteres com espaços; grandes partições; unidades de
  alocação de 512 bytes; caiu em desuso, hoje suportado só pelo Linux.
- **EXT/EXT2/EXT3 (Extended File System)**: usado no Linux; evoluiu de EXT até
  EXT3, com EXT4 em desenvolvimento na época do slide; "contém uma estrutura de
  lista composta por **nós**, que armazenam informações" — o slide final mostra
  a **estrutura de i-node do Linux** (os ponteiros diretos, indireto simples,
  duplo e triplo).

### Definições/fórmulas/estruturas que os slides cobram

- `capacidade = cilindros × cabeças × setores_por_trilha × 512`.
- `clusters_necessários = teto(tamanho_do_arquivo / tamanho_do_cluster)` e
  `slack = clusters × tamanho_cluster − tamanho_do_arquivo`.
- Largura de endereçamento de cada FAT: **12 / 16 / 28 bits** (e o cuidado de
  que a FAT32 usa 28, não 32).
- As duas tabelas cluster × capacidade (FAT16 com eficiência, FAT32 sem).
- Diferença **CHS × LBA** e por que o LBA foi necessário.
- Nomes **8.3** × nomes longos do VFAT.
- A lista de recursos do NTFS (journaling, permissões, compressão, encriptação,
  quotas) e o i-node como estrutura do ext.
- **Journaling aparece aqui e só aqui** nos slides, como característica do NTFS.
  No trabalho, o correspondente real é o `$LogFile` do NTFS e o `jbd2`/journal
  do ext4 — ambos localizáveis, mesmo que não interpretados.
- **RAID não aparece em nenhum dos sete slides.** Se entrar no trabalho, deve
  ser apresentado como extensão.

### Mapeamento conceito ↔ estrutura real (o ponto mais valioso)

| Conceito do slide | Estrutura real correspondente |
|---|---|
| Setor de 512 bytes | Setor lógico do dispositivo; neste PC, **512 lógicos / 4096 físicos** — a diferença que obriga ao alinhamento |
| Geometria CHS (cilindro/cabeça/setor) | Campos CHS das entradas de partição do **MBR** (hoje preenchidos com valores de saturação `0xFEFFFF`) |
| **LBA** | Único endereçamento usado pelo DiskEditor e pela **GPT** (`StartingLBA`/`EndingLBA`, 64 bits) |
| Cluster / unidade de alocação | `BPB_SecPerClus` no boot sector FAT32; `setores por cluster` no boot sector NTFS; `s_log_block_size` no superbloco ext4 |
| "Um cluster não pode pertencer a mais de um arquivo" | Invariante verificável: varrer todos os arquivos e detectar **cross-linked clusters** — um teste de consistência real |
| **Tabela de Alocação de Arquivos (FAT)** como mapa do disco | A FAT propriamente: vetor de entradas de 32 bits (28 úteis) a partir de `BPB_RsvdSecCnt` |
| "Cópia de segurança da própria FAT" | `BPB_NumFATs = 2`: **FAT1 e FAT2**; o DiskEditor pode compará-las byte a byte e apontar divergências |
| Entrada de diretório com atributos e primeiro cluster | Entrada de 32 bytes: nome 8.3, byte de atributos, `DIR_FstClusHI`/`DIR_FstClusLO`, `DIR_FileSize` |
| **Slack space** (fragmentação interna) | Bytes entre `DIR_FileSize` e o fim do último cluster — legíveis no disco e frequentemente contendo dados antigos |
| Nomes **8.3** × **VFAT** nomes longos | Entradas LFN com atributo `0x0F`, em UTF-16, encadeadas antes da entrada curta, com checksum do nome 8.3 |
| "Diretório raiz em qualquer parte do disco" (FAT32) | `BPB_RootClus` no BPB — no FAT12/16 a raiz tinha posição fixa |
| FAT32 limitada a **2 TB** e 28 bits | Verificável: contagem de clusters do volume × tamanho do cluster |
| **NTFS**: tudo é um registro | **MFT**, registros de 1 KiB, com assinatura `FILE` e **fixup (update sequence array)** obrigatório antes da leitura |
| NTFS journaling | Arquivo de metadados **`$LogFile`** (registro MFT nº 2) — localizável e mensurável pelo DiskEditor |
| NTFS permissões / quotas / compressão / encriptação | `$Secure` (nº 9), `$Quota`, flag de compressão no cabeçalho do atributo e unidade de compressão, flag de encriptação + `$EFS` |
| NTFS "4 KB é a média ideal" | Confirmado no boot sector do `C:` deste PC: cluster de 4 KiB = 8 setores |
| **i-node** do ext | i-node de 256 bytes do ext4 no cartão SD: `i_mode`, `i_uid`, `i_size`, `i_blocks` e `i_block[15]` — **12 diretos + indireto + duplo + triplo**, o desenho final do slide |
| HPFS | Não implementável com proveito; citar como contexto histórico (assinatura do superbloco, se aparecer numa imagem de teste) |

### Ganchos para o DiskEditor

1. **Comando `geometria`/`info` que recalcula a conta do slide no disco real.**
   Imprimir setores lógicos e físicos, total de setores, capacidade, e repetir o
   exercício `cilindros × cabeças × setores × 512` com os valores CHS do MBR
   protetor quando existirem, explicando por que esses campos estão saturados e
   o LBA os substituiu. Faz a ponte CHS→LBA com evidência.
2. **Comando `slack <arquivo>`**: calcula `clusters_necessários`,
   `espaço alocado`, `tamanho real` e **slack space**, e faz o **hexdump dos
   bytes de slack**, mostrando resíduos de conteúdo anterior. Reproduz a conta
   dos 100 KB do slide com um arquivo escolhido pelo usuário e, de quebra,
   demonstra fragmentação interna de forma inegável. Repetir o mesmo arquivo em
   volumes com cluster de 4 KB e de 32 KB (formatando um pendrive) reconstrói a
   tabela de eficiência da FAT16.
3. **Comando `fat --comparar`**: lê FAT1 e FAT2 do volume FAT32 e reporta
   divergências; e `fsinfo` para o setor `FSInfo` (contagem de clusters livres e
   `FSI_Nxt_Free`). Demonstra "possui cópia de segurança da própria FAT" como
   verificação executada, não como afirmação.
4. **Comando `nomes <diretório> --lfn`**: mostra, para cada arquivo, a entrada
   curta 8.3 e a sequência de entradas **LFN (VFAT)** que a precede, com o
   checksum validado. É a diferença FAT × VFAT do slide vista em bytes.
5. **Comando `mft <n>` com fixup explicado**: hexdump do registro MFT antes e
   depois de aplicar o *update sequence*, destacando os dois bytes substituídos
   ao fim de cada setor. Depois, a lista de atributos do registro. Prova que
   NTFS "transforma cada cluster em partes de 512 bytes" e expõe o mecanismo de
   integridade que é a base do journaling.
6. **Comando `metadados`** que lista os arquivos de metadados do NTFS por número
   de registro (`$MFT` 0, `$MFTMirr` 1, **`$LogFile` 2** — o journaling do
   slide —, `$Volume` 3, `$Bitmap` 6, `$Boot` 7, `$Secure` 9) com tamanho e
   clusters de cada um. Transforma a lista de recursos do NTFS do slide num
   inventário medido do disco do aluno. No ext4, o equivalente é `superbloco` +
   `grupos` + i-nodes reservados (2 = raiz, 8 = journal).
7. **Decodificador de i-node ext4 (etapa do cartão SD)**: comando `inode <n>`
   que imprime `i_mode`, `i_uid`/`i_gid`, `i_size`, e os 15 ponteiros
   `i_block[]` ou a extent tree. É o último slide do arquivo 16 implementado, e
   fecha o trio alocação contígua (extents) / encadeada (FAT) / indexada
   (i-node) com três sistemas de arquivos reais.

---

## 17-SistemasEmbarcados

Tema: conceito, histórico, características, abordagens de SO, exemplos de RTOS,
hardware, interfaces, comunicação, sensores, acionadores e linguagens.

### Tópicos cobertos

- **Conceito**: sistema embarcado (*embedded system*, sistema embutido) é um
  sistema **microprocessado** em que o computador está **completamente
  encapsulado ou dedicado** ao dispositivo que controla; o PC tem propósito
  geral, o embarcado realiza um **conjunto de tarefas predefinidas**, geralmente
  com requisitos específicos.
- Otimização de projeto por engenharia: redução de tamanho, **recursos
  computacionais** e custo; **hardware e software coexistem — firmware**;
  "um hardware + software produzidos com o propósito de ser uma aplicação
  dedicada".
- SO aplicado a embarcados: **gerenciamento de multitarefa**; aumento da
  complexidade/capacidade do hardware; **conectividade (IoT)**.
- **História**: anos 40, computadores dedicados a uma única tarefa, mas
  gigantescos; anos 60, **Apollo Guidance Computer (AGC)**; guerra fria e
  controle de mísseis levando à produção em larga escala; anos 70-80, surgimento
  dos **microcontroladores e microprocessadores** (Intel 4004) e ganho de
  escala; a partir dos anos 90, mais processamento e menor custo.
- **Classificação geral**: computação geral; sistemas de controle;
  processamento de sinais; comunicação ou rede.
- **Aplicações**: computadores de bordo automotivos; controle de acesso
  biométrico; controle de temperatura de ar-condicionado; MP3 players;
  impressoras; equipamentos de rede; robótica; monitoramento médico;
  smartphones e PDAs; equipamentos portáteis de medição; calculadoras; relógios
  digitais.
- **Características**: quantidade **reduzida de recursos** como memória e poder
  de processamento; não são projetados para usar SOs de computadores pessoais;
  geralmente usam **sistemas operacionais de tempo real** especiais, que
  consomem muito menos memória e processamento e são mais estáveis e confiáveis
  ("imagine uma tela azul em um sistema médico ou no controle de um avião");
  baixo custo; tamanho e peso reduzidos; **consumo de energia**; **robustez**
  (variações de temperatura, vibrações, poeira); **confiança**.
- **Abordagens de SO**:
  - **Bare metal** ("metal nu"): poucas tarefas; **orientado a eventos
    (interrupções de hardware)**; arquitetura simples; **loop infinito com n
    interrupções**; **acesso direto a registradores da CPU e periféricos**;
    cresce o sistema, cresce a complexidade de tratar os eventos.
  - **RTOS (Sistemas Operacionais de Tempo Real)**: gerenciamento de recursos;
    coordenação e execução de tarefas baseadas em algum critério; gerenciamento
    de memória; gerenciamento de hardware; comunicação entre tarefas
    "paralelas"; recursos para execução em tempo real.
  - **Linux Embarcado**: recursos reduzidos em relação ao desktop; **baixo
    consumo de RAM e armazenamento**; pouca ou nenhuma interação com o usuário;
    **impossibilidade de atualização via pacotes (apt, pacman)**; extremamente
    customizado para um hardware específico; distribuição muito específica; usado
    em roteadores, autoatendimento, smartphones.
- **Exemplos de SO**:
  - **FreeRTOS**: tempo real, código aberto, Real Time Engineers Ltd, adquirido
    pela Amazon (portfólio IoT); mais de 35 arquiteturas de CPU; licença MIT;
    **kernel com apenas 3 arquivos em C**.
  - **TinyOS**: open source para **redes de sensores sem fio**; arquitetura
    baseada em componentes; minimiza o tamanho do código; **implementa a
    restrição de memória inerente aos dispositivos**; biblioteca com protocolos
    de rede, serviços distribuídos, drivers de sensor e aquisição de dados.
  - **Contiki**: código aberto; portátil e multitarefa para redes de
    dispositivos com **memória limitada**; escrito em C, projetado para
    microcontroladores com pouca memória; Swedish Institute of Computer Science;
    implementa a camada de adaptação **6LoWPAN** (compressão de IPv6).
- **Hardware**: baseados em **microcontroladores, microprocessadores e chips DSP
  (Digital Signal Processing)**; arquiteturas **ARM, PowerPC, PIC, AVR, 8051,
  Blackfin, Coldfire, TMS320**.
- **Interfaces**: nenhuma; gráficas simples (LCD); sinais sonoros; botões; LEDs;
  remota (Ethernet/USB/RS-232); interface gráfica complexa.
- **Comunicação**: interfaces seriais; **cartão SD, Compact Flash**; rede
  Ethernet; **GPIO**; barramentos especializados (PROFIBUS); wireless (XBee,
  Bluetooth).
- **Sensores**: detectam eventos ou alterações em variáveis do ambiente, gerando
  saída por sinais elétricos ou óticos (temperatura, velocidade, pressão);
  tipos: fotoelétrico, detector de sons, velocidade, temperatura, pressão,
  acelerômetro, giroscópio, gás e fumaça, magnéticos.
- **Acionadores**: enviam sinais de controle para acionar elementos externos
  (motor, luzes, som, máquinas); tipos: relés, drivers de motores, drivers de
  LEDs, emissores de IR, **SCR** (só pulso positivo), **TRIACS** (pulso positivo
  e negativo).
- **Linguagens**: Assembly, C, C++, Java, Python.
- **Próximos capítulos**: **user space, kernel space, drivers, cross
  compiling**.

### Definições/fórmulas/estruturas que os slides cobram

- A definição exata de sistema embarcado (microprocessado, encapsulado ou
  dedicado, tarefas predefinidas) e o contraste com propósito geral.
- **Firmware** como coexistência de hardware e software.
- As **três abordagens** (bare metal / RTOS / Linux embarcado) com as
  características de cada, especialmente "loop infinito com n interrupções" e
  "acesso direto a registradores" no bare metal.
- As **restrições**: memória, processamento, energia, custo, tamanho, robustez,
  confiança.
- Observação de escopo: **wear leveling de flash, alinhamento de partição,
  UEFI/boot e os quatro tópicos dos "próximos capítulos" não são desenvolvidos
  neste slide** — aparecem apenas indiretamente (cartão SD como meio de
  comunicação; firmware; drivers prometidos). O DiskEditor pode tratá-los, mas
  devem ser apresentados como **aprofundamento justificado**, ancorado nos
  termos que o slide de fato usa: restrição de memória, firmware, cartão SD,
  confiabilidade.

### O que dá para demonstrar com o cartão SD de um Raspberry Pi

O cartão de um Raspberry Pi é o alvo ideal porque reúne, num único dispositivo
de baixo custo e removível, quase todo o conteúdo das unidades 14 a 16 e o
contexto da unidade 17. Layout típico:

- **MBR** (não GPT) no setor 0 — o Pi usa tabela de partição MBR;
- **partição 1, `/boot` ou `/boot/firmware`, FAT32**, tipo `0x0C`, começando
  no setor 16384 nas imagens atuais do Raspberry Pi OS (alinhamento de 8 MiB
  no pi-gen desde o commit `f621f9e`, de 12/03/2025; antes era 4 MiB, e a
  partição começava no setor 8192), com `start*.elf`, `config.txt`,
  `cmdline.txt`, `kernel*.img` e os *device tree blobs* `*.dtb` / `overlays/`
  (`bootcode.bin` só nos modelos anteriores ao Pi 4, que dá boot pela EEPROM);
- **partição 2, rootfs, ext4**, tipo `0x83`, com superbloco no offset 1024 do
  início da partição, grupos de blocos, block/inode bitmaps, tabela de i-nodes e
  journal (i-node 8).

Demonstrações concretas:

1. **Por que a partição de boot é FAT32 e não ext4**: o **firmware** do
   SoC Broadcom (e, no caso de PC, o **UEFI**) só sabe ler FAT. Isso dá
   significado prático ao slide 16: a simplicidade da FAT é a razão de ela
   sobreviver no boot. O DiskEditor lê `bootcode.bin` e `config.txt` do FAT32
   com código próprio e mostra o hexdump — é o firmware sendo lido byte a byte,
   exatamente como o chip o lê.
2. **Dois sistemas de arquivos na mesma mídia** (slide 14: "partições podem
   possuir sistemas de arquivos diferentes"), com **MBR** em vez de GPT, o que
   permite comparar as duas tabelas de partição no mesmo trabalho.
3. **Alocação indexada com i-node de verdade** (último slide do 16): decodificar
   o i-node da raiz do ext4 e de um arquivo grande, exibindo os 12 ponteiros
   diretos, o indireto, o duplo e o triplo — ou a extent tree, se o FS usar
   `extents`. Mostrar lado a lado com a cadeia FAT da partição de boot deixa
   encadeada × indexada visíveis no mesmo comando e no mesmo cartão.
4. **Bitmap de blocos livres** (slide 15) no ext4: o **block bitmap** de cada
   grupo, com a convenção 0/1, e o cálculo de blocos livres conferido contra o
   campo do superbloco. No FAT32 da partição de boot, a lista encadeada da FAT.
5. **Owner/Group/All** (slide 15) nos campos `i_mode`, `i_uid` e `i_gid` do
   i-node — os três níveis de proteção em bits reais, impossível de mostrar no
   FAT32.
6. **Journaling** (slide 16): localizar o i-node 8 (`.journal`) e o campo
   `s_journal_inum` do superbloco, informando o tamanho do journal. Não é preciso
   interpretar os registros para mostrar que a estrutura existe e onde está.
7. **Alinhamento e flash** (aprofundamento): verificar se o início de cada
   partição é múltiplo de 8 MiB (4 MiB nas imagens anteriores a 03/2025; ao
   menos 8 setores) e explicar que o
   desalinhamento força o controlador a reescrever páginas inteiras da NAND —
   write amplification. O comando `particoes --detalhe` reporta o
   alinhamento a 1 MiB (`LBA % 2048`) de cada partição; o de 8 MiB se lê no
   LBA inicial (16384) e na lacuna de 8 MiB antes da primeira partição. Isso liga diretamente a restrição de
   recursos do slide 17 à geometria do slide 16.
8. **Wear leveling** (aprofundamento): explicar, a partir do que a ferramenta
   observa, que o **LBA do cartão SD é virtual** — o FTL (Flash Translation
   Layer) do controlador remapeia blocos lógicos em blocos físicos para
   distribuir o desgaste. É a mesma indireção endereço lógico → físico das
   unidades 12 e 13, agora dentro do próprio dispositivo, e é a razão pela qual
   "editar o setor N" não garante que a célula física seja a mesma. Esse é o
   argumento que une gerência de memória e sistemas embarcados no trabalho.
9. **Restrição de memória** (slide 17): demonstrar que o DiskEditor não carrega
   o volume em memória — lê por setores com cache limitado, com `--cache-blocos`
   configurável. Rodar o próprio DiskEditor **no Raspberry Pi** (mesmo
   compilando na máquina de desenvolvimento, isto é, **cross compiling**, um dos
   "próximos capítulos") e medir pico de RAM transforma "quantidade reduzida de
   recursos" em número medido.
10. **Bare metal / acesso direto** (slide 17): o DiskEditor conversa com
    `/dev/mmcblk0` ou `\\.\PhysicalDriveN` por leitura e escrita de setores
    alinhados, sem passar pelo driver de sistema de arquivos. É a postura do
    bare metal — "acesso direto" ao dispositivo, com o programa interpretando
    tudo — em espaço de usuário, e deixa claro o contraste **user space × kernel
    space × drivers** anunciado no fim do slide.

### Conceitos de embarcado que o DiskEditor efetivamente toca

| Conceito do slide 17 | Como o DiskEditor o toca de fato |
|---|---|
| Firmware | Lê `bootcode.bin`/`start.elf` do FAT32 do Pi e a partição **EFI System** do PC (`\EFI\Microsoft\Boot\bootmgfw.efi`), ambos carregados por firmware antes de qualquer SO |
| UEFI / boot | Decodifica o **MBR protetor** (tipo `0xEE`), o cabeçalho **GPT** com CRC32 e a partição ESP FAT32; explica por que o UEFI exige FAT |
| Restrição de memória | Cache de setores com limite configurável; nunca carrega o volume inteiro; mapa resumido por faixas em discos grandes |
| Acesso direto a periféricos (bare metal) | Camada 1: `ler_setor` / `escrever_setor` no dispositivo de bloco, sem API de arquivos |
| Alinhamento | Toda leitura e escrita alinhada ao setor; relatório de alinhamento de partição em múltiplos de 4 MiB |
| Wear leveling / flash | Explicação do FTL como camada de tradução de endereços; justificativa para não usar pendrive do dia a dia como alvo de escrita |
| Confiabilidade / robustez | Undo log, releitura após gravação (write-through), modo somente leitura por padrão — as exigências de confiança do slide aplicadas ao próprio software |
| Cartão SD como meio de comunicação | Alvo real da etapa 17 do trabalho |
| RTOS | **Não implementável** no escopo. Tratar apenas como contraste conceitual: o DiskEditor não tem garantia de tempo de resposta porque depende de I/O de bloco com latência variável — observação honesta, com medição do tempo de leitura de setor para mostrar a variabilidade |
| Cross compiling / user space × kernel space | Compilar e rodar no Pi; argumentar que o DiskEditor faz em user space o que o driver de FS faz em kernel space |

---

## Resumo: checklist de tópicos

| Tópico | Unidade/slide | Prioridade (essencial/desejável) |
|---|---|---|
| Memória principal × memória secundária | 11 | essencial |
| Alocação contígua simples e proteção por registrador | 11 | desejável |
| Access violation (violação de limites) | 11 | essencial |
| Técnica de overlay (sobreposição) | 11 | desejável |
| Alocação particionada estática (absoluta/relocável) | 11 | desejável |
| Alocação particionada dinâmica e compactação | 11 | desejável |
| Lista de áreas livres (endereço + tamanho) | 11 e 15 | essencial |
| Estratégias best-fit / worst-fit / first-fit | 11 e 15 | essencial |
| Fragmentação: espaços perdidos (externa) | 11 e 15 | essencial |
| Swapping (swap out / swap in) e arquivo de paginação | 12 | desejável |
| MMU; registrador de base e limite | 12 | essencial |
| Memória virtual; endereço lógico × físico; mapeamento | 12 | essencial |
| Paginação; páginas virtuais × frames (molduras) | 12 | essencial |
| Tabela de páginas / ETP; bit de validade | 12 | essencial |
| Page fault; demand paging; paginação antecipada | 12 | desejável |
| Working set; localidade; taxa de paginação | 12 | desejável |
| Bit de modificação (dirty bit); page in / page out | 12 | essencial |
| Substituição: Random, FIFO, LRU, NRU, LFU | 12 e 15 | essencial |
| Tamanho da página e trade-off de fragmentação | 12 e 16 | essencial |
| Segmentação; TMS; número do segmento + deslocamento | 13 | essencial |
| Endereço absoluto = início do segmento + deslocamento | 13 | essencial |
| Segmentação com paginação (segmento, página, offset) | 13 | essencial |
| Bits de proteção R/W por página/segmento | 13 | essencial |
| Compartilhamento de memória e reentrância | 13 | desejável |
| Thrashing ("Trashing") e suas quatro causas | 13 | desejável |
| Conceito de arquivo; organização; sequência não estruturada de bytes | 14 | essencial |
| Métodos de acesso: sequencial, direto/relativo, indexado | 14 | essencial |
| System calls CREATE/OPEN/READ/WRITE/CLOSE/RENAME/DELETE | 14 | desejável |
| Atributos de arquivo (tamanho, dono, criação, backup, proteção) | 14 | essencial |
| Partições / minidisks / volumes; FS diferentes na mesma mídia | 14 | essencial |
| Diretório como tabela de símbolos nome → posição | 14 | essencial |
| Diretórios: nível único, dois níveis (MFD/UFD), árvore e path | 14 | essencial |
| Operações sobre diretórios | 14 | desejável |
| Controle de espaço livre: bitmap (0 livre / 1 ocupado) | 15 | essencial |
| Controle de espaço livre: lista encadeada de blocos livres | 15 | essencial |
| Controle de espaço livre: tabela de segmentos (endereço + contador) | 15 | essencial |
| Alocação contígua em disco e suas estratégias | 15 | essencial |
| Alocação encadeada; ponteiro para o próximo bloco; extents | 15 | essencial |
| Alocação indexada; bloco de índice; acesso direto a qualquer bloco | 15 | essencial |
| Desfragmentação e perda de desempenho | 15 | desejável |
| Proteção: leitura, gravação, execução, eliminação | 15 | essencial |
| Confiabilidade (físico) × segurança (acesso indevido) | 15 | desejável |
| Senhas; grupos (Owner/Group/All); lista de controle de acesso | 15 | essencial |
| Buffer cache; verificar o cache antes do disco; FIFO e LRU | 15 | essencial |
| Write-through cache × atualização periódica | 15 | essencial |
| Setor de 512 bytes; capacidade = C × H × S × 512 | 16 | essencial |
| Trilhas, setores, cilindros, cabeças | 16 | desejável |
| Cluster (agrupamento); um cluster não pertence a dois arquivos | 16 | essencial |
| FAT como mapa de utilização do disco; entrada de diretório | 16 | essencial |
| Slack space (fragmentação interna) e cálculo do desperdício | 16 | essencial |
| FAT12 / FAT16 / FAT32: 12, 16 e 28 bits; tabelas cluster × capacidade | 16 | essencial |
| Cópia de segurança da FAT (FAT1/FAT2) e FSInfo | 16 | essencial |
| CHS × LBA; limite de 1024 cilindros; FAT32X | 16 | essencial |
| VFAT; nomes 8.3 × nomes longos | 16 | essencial |
| NTFS: MFT, journaling, permissões, compressão, encriptação, quotas | 16 | essencial |
| HPFS | 16 | desejável |
| EXT/EXT2/EXT3/EXT4 e estrutura de i-node | 16 | essencial |
| GPT (não está nos slides; exigido pelo disco real) | extensão de 16 | essencial |
| Journaling observado (`$LogFile`, journal do ext4) | 16 | desejável |
| RAID (ausente dos slides) | extensão | desejável |
| Escalonamento de disco, seek, latência rotacional (ausentes dos slides) | extensão | desejável |
| Conceito de sistema embarcado; firmware | 17 | essencial |
| Restrição de recursos (memória, processamento, energia) | 17 | essencial |
| Bare metal: interrupções, loop infinito, acesso direto a registradores | 17 | essencial |
| RTOS (FreeRTOS, TinyOS, Contiki) | 17 | desejável |
| Linux embarcado; customização para hardware específico | 17 | desejável |
| Cartão SD como meio de armazenamento/comunicação | 17 | essencial |
| Boot FAT32 + rootfs ext4 do Raspberry Pi | 17 | essencial |
| Alinhamento de partição em memória flash | extensão de 17 | essencial |
| Wear leveling / FTL como tradução de endereços | extensão de 17 | desejável |
| UEFI / partição EFI System | extensão de 17 | essencial |
| User space × kernel space × drivers; cross compiling | 17 | desejável |
| Arquiteturas (ARM, PIC, AVR), sensores, acionadores, linguagens | 17 | desejável |
