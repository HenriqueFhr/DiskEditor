# DiskEditor — Roteiro da demonstração da interface gráfica

Roteiro **completo** da GUI: onde clicar, o que aparece e o que falar, em linguagem simples. Complementa o
[ROTEIRO_APRESENTACAO.md](ROTEIRO_APRESENTACAO.md), que é feito pela CLI.

**Duração:** cerca de 20 min completo. A versão curta, de 12 min, está no fim.

## A ideia da demonstração: três discos, duas comparações

Três discos ficam prontos **ao mesmo tempo**, e nada é formatado durante a apresentação:

| Disco | O que é | Formato | Partição com os arquivos |
|---|---|---|---|
| `PhysicalDrive1` | pendrive Kingston | **FAT32 sobre MBR** | 1, no LBA 128 |
| `PhysicalDrive2` | disco virtual (VHD) | **NTFS sobre MBR** | 1, no LBA 128 |
| `PhysicalDrive3` | disco virtual (VHD) | **NTFS sobre GPT** | **2**, no LBA 32768 (a 1 é a MSR, vazia) |

Os três têm os **mesmos arquivos**: `LEIAME.TXT`, um nome longo, `PASTA\` com blocos apagados, um `FRAGMENT.BIN` em
5 pedaços e um `SEGREDO.TXT` que foi gravado e **apagado**.

As duas comparações que a demonstração faz:

1. **Disco 1 × Disco 2:** a **mesma tabela** (MBR), com **outro sistema de arquivos** (FAT32 × NTFS).
2. **Disco 2 × Disco 3:** o **mesmo sistema de arquivos** (NTFS), com **outra tabela** (MBR × GPT).

> Os números dos discos podem mudar se outro USB for plugado. O script de preparação imprime a lista certa no
> fim, e use essa.

---

## 0. Preparação (antes de entrar na sala, ~3 min)

PowerShell **como administrador**, na pasta do projeto:

```powershell
.\scripts\preparar-demonstracao.ps1 -Disco 1 -Modelo Kingston
```

O script **apaga o pendrive**, formata-o em FAT32/MBR, cria os dois VHDs (NTFS/MBR e NTFS/GPT, 512 MiB cada, em
`Documentos\diskeditor-demo-*.vhd`) e grava os arquivos de demonstração nos três. Ele termina com a lista
`PRONTO PARA A DEMONSTRACAO`, que diz qual `PhysicalDrive` é cada disco. Leva uns 40 s.

> Se o PC for reiniciado depois disso, os VHDs não voltam sozinhos. Rode o mesmo script com `-Anexar`, que só
> anexa de novo, sem formatar.

Opcional, mas recomendado: prove que a escrita pela GUI funciona hoje, neste hardware. O teste grava 1 byte e
desfaz, e dá 14 OK:

```powershell
.\scripts\teste-gui-disco-fisico.ps1 -Disco 1 -Modelo Kingston
```

Depois:

1. Abra `build\diskeditor.exe` com **clique direito → Executar como administrador** e maximize a janela.
2. Se um painel citado abaixo não estiver na tela, abra pelo menu **Paineis**:
   - **1. Dispositivo**: Dispositivo, **Desfazer e protecao**, Cache de setores, Escalonador de E/S;
   - **2. Particoes**: Particoes;
   - **3. Arquivos**: Navegacao, Clusters do arquivo, Mapa de ocupacao;
   - **4. Hexadecimal**: Hexadecimal;
   - **0. Concorrencia**: Escalonador de CPU, Tarefas, Travas e impasses, Vetor de eventos.

> **Não abra `C:\ProgramData\DiskEditor` no Explorer.** Se aparecer "Você não tem permissão para acessar esta
> pasta" e você clicar em **Continuar**, o Windows dá controle total da pasta ao seu usuário. A partir daí o
> programa **recusa** gravar e desfazer, porque qualquer programa seu, mesmo sem administrador, poderia trocar o
> registro de desfazer. Para **mostrar o arquivo do registro**, use o botão **ver o arquivo do registro** (A9): o
> programa já roda como administrador e mostra o conteúdo, só para leitura. Se já aconteceu, veja o Plano B.

**Ficha de números (deixe à mão):**

| | Pendrive (1) | VHD NTFS/MBR (2) | VHD NTFS/GPT (3) |
|---|---|---|---|
| partição para montar | 1 | 1 | **2** |
| setor de boot da partição | LBA 128 | LBA 128 | LBA 32768 |
| setor livre para gravar | **8060728** | 1048376 | 1048376 |

---

## PARTE A — Pendrive, FAT32 sobre MBR (o principal, ~9 min)

### A1. Privilégio (slide 06)

| Clique | O que aparece | O que falar |
|---|---|---|
| Olhe a **barra de estado** (rodapé) | `administrador` | "Ler o disco cru exige administrador. Quem lê os setores lê o arquivo de qualquer usuário, por isso o Windows só deixa um processo elevado." |
| Painel **Dispositivo**, lista de discos | 4 discos: o SSD marcado **"disco do sistema - somente leitura"**, o Kingston **"removivel"** e os dois **Msft Virtual Disk** | "Listar os discos não é privilegiado. **Ler** os bytes é. A fronteira está na operação, não no dispositivo." |

### A2. Abrir só para leitura

| Clique | O que aparece | O que falar |
|---|---|---|
| Deixe **liberar escrita** desmarcado → **abrir** na linha `PhysicalDrive1` | "Alvo aberto": tamanho 3,84 GiB, setor de 512 bytes, **modo: somente leitura** | "Abrir é sempre só leitura, a não ser que eu marque a caixa de propósito." |

### A3. A tabela de partições, MBR (slides 02, 14)

| Clique | O que aparece | O que falar |
|---|---|---|
| Painel **Particoes** | formato **MBR**, "assinatura 0x55AA presente no deslocamento 510", 1 partição, tipo **FAT32 (LBA)**, sist. arq. **FAT32** | "O MBR é o setor 0. Ele tem o código de boot, a tabela de 4 entradas e termina em `55 AA`." |
| Coluna **1 MiB** | **NAO** (a partição começa no LBA 128) | "O Windows alinhou a 64 KiB, e não a 1 MiB, porque é mídia removível. O programa mostra o alinhamento porque a flash apaga em blocos." |
| **Espaco fora de qualquer particao** | 128 setores antes da partição | "Esses 64 KiB não são de ninguém: o setor 0 e a folga até a partição." |

### A4. Os bytes de verdade (Hexadecimal)

| Clique | O que aparece | O que falar |
|---|---|---|
| **Hexadecimal** → botão **MBR** | setor 0; no fim, `55 AA` | "A partir do byte 446 estão as 4 entradas de 16 bytes. O programa lê a tabela daqui, sem perguntar nada ao Windows." |
| Botão **p1** | setor 128, o setor de boot do volume; à direita aparecem `MSDOS5.0` e `FAT32` | "Este é o setor de boot da partição. Quem diz que é FAT32 é ele, e não o byte de tipo da tabela." |

### A5. Arquivos lidos direto do disco (slides 15 e 16)

| Clique | O que aparece | O que falar |
|---|---|---|
| **Dispositivo** → **montar** na partição 1 | o botão vira **montada** | "Montar é ler o setor de boot e entender o volume. Tudo daqui para frente é o programa lendo a FAT, sem a API de arquivos do Windows." |
| Painel **Navegacao** | `LEIAME.TXT`, o nome longo, `PASTA\` | "Este nome longo não cabe nos 8+3 do FAT. Ele fica em entradas extras de diretório, em UTF-16." |
| Marque **incluir apagados** | aparece **`?EGREDO.TXT`** marcado **[apagada]** | "Apagar no FAT troca a 1ª letra do nome por `E5` e libera os clusters. **Os dados continuam no disco.** A primeira letra se perdeu: por isso aparece `?`." |
| Selecione `?EGREDO.TXT` → **ver os bytes da entrada de diretorio** | o Hexadecimal vai à entrada; o 1º byte é `E5` | "Aqui está a marca de apagado, no byte." |

### A6. Clusters, fragmentação e slack (slides 15 e 16)

| Clique | O que aparece | O que falar |
|---|---|---|
| **Navegacao**: duplo clique em `PASTA` → selecione **`FRAGMENT.BIN`** → painel **Clusters do arquivo** | **5 fragmentos**: 5 faixas de clusters com saltos; colunas cluster (lógico) e LBA (físico) | "O arquivo está em 5 pedaços. Ele cresceu junto com outro arquivo, que depois foi apagado. É a **fragmentação** do slide. No FAT, a lista dos pedaços é a própria FAT: alocação **encadeada**." |
| A fórmula no painel | `LBA = base + (cluster - 2) x setores` | "Cluster é endereço lógico, LBA é físico. É a mesma conta do registrador base da MMU." |
| Volte, selecione **`LEIAME.TXT`** → **Clusters do arquivo**, seção "slack" | 45 bytes usados de 4096 alocados: **4051 bytes de slack** | "O arquivo tem 45 bytes, mas ocupa um cluster de 4 KiB. O resto é **fragmentação interna**." |

### A7. Mapa e espaço livre

| Clique | O que aparece | O que falar |
|---|---|---|
| **Mapa de ocupacao** → **construir o mapa** | clusters ocupados e livres; os buracos são os blocos apagados | "O mapa roda como uma **tarefa** em segundo plano, e a janela não trava. Embaixo estão as três formas de guardar o espaço livre dos slides: bitmap, lista e tabela." |

### A8. As áreas protegidas

| Clique | O que aparece | O que falar |
|---|---|---|
| Painel **Desfazer e protecao** → seção **Faixas protegidas** | MBR, setor de boot, FSInfo, cópia do boot, **FAT1**, **FAT2**: coluna R = sim, W = **não** | "São os bits de proteção, leitura sim e escrita não, por faixa de setores. Um erro nessas áreas perde o disco inteiro, não um arquivo. Por isso a escrita nelas é recusada." |

### A9. Gravar no disco de verdade (o teste principal, slides 13, 15 e 16)

| Clique | O que aparece | O que falar |
|---|---|---|
| **Dispositivo** → **fechar alvo** → marque **liberar escrita** → **abrir** `PhysicalDrive1` → **montar** partição 1 | modo **ESCRITA LIBERADA**; a letra do pendrive **some do Explorer** | "Para escrever abaixo do sistema de arquivos, o programa **trava e desmonta** o volume. Senão o Windows e eu mexeríamos no mesmo disco ao mesmo tempo. É exclusão mútua." |
| **Hexadecimal** → campo **setor**: `8060728` + Enter | um setor zerado, perto do fim do disco | "Escolhi uma área livre." |
| Clique no **primeiro byte** e digite `A` `B` no teclado | o byte vira `AB`, em destaque e ainda só na memória, e a seleção pula para o byte seguinte | "Dois dígitos hexadecimais trocam o byte. **Tab** ou as setas pulam de casa sem precisar clicar." |
| (opcional) Clique numa **letra da coluna de texto** à direita e digite `FURB` | os bytes viram `46 55 52 42` e a coluna mostra "FURB" | "Não é preciso saber a tabela ASCII de cabeça: dá para editar pelas letras. O campo **novo valor (texto)** escreve uma palavra inteira." |
| **gravar no disco** | modal **confirmar gravacao**, com offset, antes `00`, depois `AB` | "Antes de gravar, o programa mostra o antes e o depois e pede confirmação." |
| **gravar** | o byte fica `AB`; no **Desfazer e protecao** aparece **1 anotação, verificada = sim** | "Ele guardou o conteúdo **antigo** num registro **antes** de escrever (o journal do slide). Depois gravou, **releu** o disco e conferiu. Por isso está 'verificada'." |
| **Desfazer e protecao** → **ver o arquivo do registro** | uma janela com o caminho `C:\ProgramData\DiskEditor\PhysicalDrive1.desfazer.txt` e o arquivo inteiro: `ANOTACAO 1`, `LBA 8060728`, os 512 bytes `ANTES` e `DEPOIS` | "Este é o journal, em texto. Ele fica numa pasta que **só administradores** acessam: o Bloco de notas, aberto sem elevação, recebe 'acesso negado'. Se ficasse na pasta do usuário, qualquer programa sem privilégio poderia trocar o registro, e o editor, como administrador, aplicaria a troca no disco." |

### A10. A proteção recusando

| Clique | O que aparece | O que falar |
|---|---|---|
| **Desfazer e protecao** → linha **FAT1** → **ver** | o Hexadecimal vai ao início da FAT1 | "Esta é a tabela que diz onde está cada arquivo." |
| Altere um byte → **gravar no disco** → **gravar** | **GRAVACAO RECUSADA - nada foi escrito no disco** | "Recusou **antes** de chegar ao disco. Um valor errado aqui faria um arquivo 'continuar' dentro de outro." |
| Botão **MBR** → altere um byte → gravar | recusado de novo: tabela de partições | "Mudar 1 byte do setor 0 regrava o setor inteiro, com a tabela junto. O setor todo é protegido." |

### A11. Desfazer

| Clique | O que aparece | O que falar |
|---|---|---|
| **Desfazer e protecao** → **desfazer a ultima** | modal **confirmar desfazer**: colunas "no disco agora" × "volta do registro" | "Antes de restaurar, ele **confere** se o disco ainda está como ele deixou. Se alguém tivesse escrito ali depois, ele não restauraria, para não destruir o trabalho de outro." |
| **restaurar** | a anotação vira **desfeita**; no Hexadecimal, o setor 8060728 volta a `00` | "Voltou, byte a byte. Nos testes, o SHA-256 do pendrive **inteiro** depois de desfazer é igual ao de antes." |

---

## PARTE B — VHD, NTFS sobre MBR: mesma tabela, outro sistema de arquivos (~4 min)

| Clique | O que aparece | O que falar |
|---|---|---|
| **Dispositivo** → **fechar alvo** → **desmarque liberar escrita** → **abrir** `PhysicalDrive2` | 512 MiB, somente leitura | "Este é um disco virtual: um arquivo `.vhd` que o Windows trata como disco. Para o programa, é igual a um disco físico." |
| **Particoes** | **MBR** de novo; **tipo declarado: NTFS / exFAT / HPFS**; **sist. arq. (pelo boot): NTFS** | "O MBR é o mesmo do pendrive. Mas o byte de tipo `0x07` serve para três sistemas diferentes: **o tipo declarado pode mentir**. Quem decide é o setor de boot." (passe o mouse no tipo e mostre a dica) |
| **Hexadecimal** → **p1** | o setor de boot começa com `NTFS` (bytes 3 a 10) | "No FAT estava escrito FAT32; aqui, NTFS." |
| **Dispositivo** → **montar** partição 1 → **Navegacao** | aparecem **`$MFT`, `$Bitmap`, `$LogFile`, `$Boot`**... além dos nossos arquivos | "No NTFS **tudo é arquivo**, inclusive a própria tabela de arquivos, a `$MFT`. O mapa de livres é o `$Bitmap`, e o journal do Windows é o `$LogFile`." |
| Repare no `LEIAME.TXT` | marcado **[residente]** | "Ele tem só 45 bytes: o NTFS guarda o conteúdo **dentro** do registro da MFT, sem gastar cluster. No FAT, esse mesmo arquivo ocupava um cluster inteiro." |
| Marque **incluir apagados** | **`SEGREDO.TXT`** [apagada], com o **nome inteiro** | "No FAT o nome perdeu a 1ª letra. No NTFS o registro só é marcado como livre, e o nome fica." |
| `PASTA` → `FRAGMENT.BIN` → **Clusters do arquivo** | os mesmos **5 fragmentos** | "O mesmo arquivo, fragmentado do mesmo jeito. Mas aqui a lista dos pedaços fica no próprio registro do arquivo, como *data runs*: alocação **indexada**. No FAT era **encadeada**, na FAT." |
| **Desfazer e protecao** → **Faixas protegidas** | agora **`$MFT`, `$MFTMirr`, `$Bitmap`, `$LogFile`** | "Cada sistema de arquivos declara o que é vital. A mesma regra de proteção vale para os dois." |

**Opcional (1 min):** repita a A9 neste disco. Feche, marque **liberar escrita**, abra, monte e grave `AB` no setor
`1048376`. Depois tente gravar na `$MFT`: **GRAVACAO RECUSADA**. Termine com **desfazer a ultima** → **restaurar**.

---

## PARTE C — VHD, NTFS sobre GPT: mesmo sistema de arquivos, outra tabela (~3 min)

| Clique | O que aparece | O que falar |
|---|---|---|
| **fechar alvo** → **abrir** `PhysicalDrive3` (só leitura) → **Particoes** | **GPT (com MBR protetor)**; texto "MBR PROTETOR presente (tipo 0xEE)" | "Discos GPT ainda têm um MBR no setor 0, o **MBR protetor**. Ele finge que o disco inteiro está ocupado, para um programa antigo não apagar nada. A tabela de verdade é a GPT." |
| Seção **GPT - cabecalho, CRC32 e copia de seguranca** | assinatura **EFI PART válida**; os **dois CRC32: confere**; cópia de segurança **presente e igual a primária (LBA 1048575)** | "A diferença grande para o MBR: a GPT **se confere sozinha**, com dois CRC32, e tem uma **cópia** no fim do disco. No MBR, um byte errado passa despercebido." |
| **ver o cabecalho primario** → olhe o Hexadecimal | LBA 1 começando com `EFI PART` | |
| **ver a copia no hexadecimal** | o último setor do disco, também com `EFI PART` | "Se o começo do disco estragar, a cópia salva a tabela." |
| Tabela **Particoes** | **2 partições**: 1 = **Microsoft Reserved (MSR)**, 16 MiB, "sem formatacao"; 2 = **Microsoft basic data**, **NTFS**, com **nome** "Basic data partition"; coluna 1 MiB: **sim** | "A GPT tem nomes e GUIDs, e o Windows cria uma partição reservada sozinho. A partição de dados está alinhada em 1 MiB." |
| **Achados na tabela** | avisos **[info]** sobre o MBR protetor e o valor `0xFFFFFFFF` | "Não é erro: a especificação UEFI permite esse valor." |
| **Dispositivo** → **montar** na partição **2** → **Navegacao** | **os mesmos arquivos** da parte B | "**O NTFS não sabe se está num disco MBR ou GPT.** A camada de arquivos só recebe um 'pedaço' do disco, que começa num LBA e tem um tamanho: é o par **base e limite** do slide de memória. Trocar a tabela não muda nada acima dela." |

---

## PARTE D — O disco do sistema é intocável (~1 min)

| Clique | O que aparece | O que falar |
|---|---|---|
| **fechar alvo** → marque **liberar escrita** → **abrir** `PhysicalDrive0` | abre, mas em **somente leitura**, com o aviso de disco do sistema | "Mesmo pedindo escrita, o disco do Windows nunca abre para escrita. O programa confere pela **identidade** do disco, não pelo nome." |
| **Particoes** | GPT com os dois CRC32 conferindo, 6 partições (EFI, MSR, `C:`, recuperação) | "Ler pode. Escrever, não." |
| Tente **gravar no disco** qualquer byte | recusado | |

---

## PARTE E — Concorrência e escalonamento (~3 min, slides 05, 09, 10, 12)

Feche o disco do sistema e reabra o pendrive só para leitura.

| Painel | Clique | O que mostrar / falar |
|---|---|---|
| **Cache de setores** | navegue no Hexadecimal e volte | acertos e faltas: "o cache **é** a memória virtual: molduras, falta de página e substituição." |
| **Escalonador de E/S** | **comparar politicas** | "O deslocamento do cabeçote em FCFS, SSTF, SCAN e C-SCAN: as políticas de escalonamento aplicadas ao disco." |
| **Escalonador de CPU** | troque a **politica** e o **quantum** | o Gantt e os tempos médios: "os exercícios do slide 10, resolvidos." |
| **Tarefas** | **gerar carga de leitura** (4 tarefas, 32 MiB cada; no pendrive duram alguns segundos) → clique numa linha → **suspender**, depois **retomar**; numa outra, **cancelar** | "Cada tarefa tem um descritor, o PCB: estado, prioridade, tempo de processador e de espera de E/S, setores lidos. São I/O-bound: passam o tempo esperando o disco. Suspensa, ela para no próximo ponto seguro; cancelada, termina sem acabar a leitura." |
| **Tarefas** | **limpar terminadas** | "O descritor é liberado no fim do processo, e as terminadas saem da lista." (**zerar medidas** zera só os números de ocupação) |
| **Travas e impasses** | **DESMARQUE** "prevenir por ordem total de aquisicao" (vem marcada) → aparece **impasse POSSIVEL** | "Com a prevenção ligada o impasse é impossível. Vou desligar para ele acontecer." |
| **Travas e impasses** | **provocar impasse (demonstracao)** → em meio segundo: **IMPASSE DETECTADO - 2 tarefa(s) presa(s)** | "Duas tarefas pegaram o volume e a área de dados em ordens opostas, e cada uma espera pelo recurso da outra. No **grafo**, o ciclo; nas **4 condições de Coffman**, as quatro em **sim**; na **redução de grafo**, o que sobra é irredutível: isso é o impasse." |
| **Travas e impasses** | **corrigir impasse** | "A vítima é a tarefa de menor custo. Ela perde os recursos, e a outra termina." (Se ninguém clicar, a detecção automática corrige sozinha depois de 60 s.) |
| **Travas e impasses** | **marque** de novo "prevenir..." → **provocar impasse** | "Com a ordem total, quem pede fora da ordem é recusado **antes** de bloquear, e o ciclo não se forma." No painel **Tarefas**, a tarefa mostra **prevencao recusou**. |
| **Travas e impasses** | **montar o cenario** | "O banqueiro: a tabela e o veredito, estado seguro ou não seguro." |
| **Vetor de eventos** | **demonstracao** | "Exceção × interrupção, com máscara e prioridade." |
| **Vetor de eventos** | marque **secao sem interrupcoes (CLI)** → **sinalizar** um evento → **fronteira de instrucao** | "Com as interrupções desligadas, o evento fica **pendente** e só é tratado na fronteira. É por isso que uma escrita no disco não é cortada ao meio." |

---

## Fechamento: o que cada disco mostrou (fale olhando esta tabela)

| | Pendrive | VHD 1 | VHD 2 |
|---|---|---|---|
| Tabela | MBR | MBR | **GPT** (CRC32 + cópia) |
| Sistema de arquivos | **FAT32** | NTFS | NTFS |
| Onde está a lista de clusters | na **FAT** (encadeada) | no registro da **MFT** (indexada) | igual ao VHD 1 |
| Arquivo apagado | `?EGREDO.TXT` (perde a 1ª letra) | `SEGREDO.TXT` (nome inteiro) | igual ao VHD 1 |
| Arquivo pequeno | ocupa 1 cluster (slack) | **residente** na MFT | igual ao VHD 1 |
| O que é protegido | MBR, boot, FAT1, FAT2 | MBR, boot, `$MFT`, `$Bitmap`, `$LogFile` | GPT + cópia, boot, `$MFT`... |

**Frase final:** "A mesma ferramenta lê os três, porque cada camada só conhece a de baixo. A tabela de partições
entrega um pedaço do disco; o sistema de arquivos interpreta esse pedaço; e toda escrita passa pela mesma
proteção e pelo mesmo journal."

---

## Versão curta (12 min)

A1, A2, A3, A5, A6 (só o `FRAGMENT.BIN`), **A9, A10 e A11 completas**, B (só Particoes, Navegação e
`[residente]`), C (só a seção GPT e "montar a partição 2"), D. Pule a parte E, ou mostre só **Travas**.

---

## Outros formatos (se pedirem)

Para mostrar exFAT, FAT16 ou FAT32 em GPT no pendrive: **feche a GUI** e rode, como administrador:

```powershell
.\scripts\formatar-pendrive.ps1 -Disco 1 -Modelo Kingston -Formato exfat-mbr
```

| `-Formato` | O que mostrar |
|---|---|
| `exfat-mbr` | **montar** é recusado com a explicação: o programa reconhece exFAT e diz **o que é**, em vez de dar erro |
| `fat16-mbr` | idem, com a explicação de FAT16 |
| `fat32-gpt` | FAT32 dentro de GPT: a terceira combinação |
| `fat32-mbr` | volta o pendrive ao padrão da demonstração |

---

## Plano B

| Problema | Saída |
|---|---|
| "acesso negado" ao abrir um disco | a GUI não está como administrador: a barra de estado diz `usuario comum`. Feche e abra com **Executar como administrador** |
| Os VHDs não aparecem na lista | o PC foi reiniciado: `.\scripts\preparar-demonstracao.ps1 -Anexar` (como administrador) e reabra a GUI |
| A abertura com escrita é recusada (volume em uso) | feche o Explorer na letra do pendrive e qualquer `disco-cli`, e tente de novo |
| Os números dos discos mudaram | use a lista do painel Dispositivo: o Kingston pelo modelo, os VHDs pelo tamanho de 512 MiB |
| O pendrive falhou | faça a parte A num VHD (`PhysicalDrive2`, setor livre `1048376`): funciona igual |
| Não há como elevar | **Alvo → Abrir imagem...** com `Documentos\diskeditor-demo-ntfs-mbr.vhd` (ou `-ntfs-gpt.vhd`), em somente leitura. Um `.vhd` fixo é um disco cru seguido de 512 bytes de rodapé: o programa o abre como imagem, **sem administrador**, e as partes B e C funcionam iguais. Não libere a escrita num `.vhd` que está anexado |
| Erro vermelho "a pasta do registro de desfazer nao esta protegida ... da direito de escrita a ...\henri" | alguém abriu `C:\ProgramData\DiskEditor` no Explorer e clicou em **Continuar**. Num terminal **de administrador**: `icacls C:\ProgramData\DiskEditor /remove:g henri`. Depois, na GUI: **fechar alvo** e abrir de novo. Dá para usar o erro na apresentação: "isto é a proteção funcionando" |
| Gravou e a GUI travou ou fechou | `disco-cli registro \\.\PhysicalDrive1` e `disco-cli desfazer \\.\PhysicalDrive1 --escrita --id=N`: o registro foi escrito **antes** do disco |
| "E se arrancar o pendrive no meio?" | o registro é gravado antes (write-ahead) e trocado de uma vez; isso foi testado por injeção de falha, não arrancando de verdade |

## Depois da apresentação

```powershell
.\scripts\preparar-demonstracao.ps1 -Remover
```

Esse comando desanexa e apaga os dois VHDs. O pendrive fica em FAT32/MBR.
