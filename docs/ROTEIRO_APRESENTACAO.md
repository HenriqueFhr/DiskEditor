# DiskEditor — Roteiro da apresentação (15 a 20 min)

As saídas esperadas abaixo foram obtidas rodando os comandos de verdade sobre
uma imagem recém-criada: as das partes 1 a 7 em 03/11/2026, e as das partes
6b, 8 e 10 (vetor de eventos, escalonamento de CPU e cartão do Raspberry Pi)
em 10/11/2026, no commit `317f99a`.

Duas coisas mudam a cada execução: o horário das anotações e os tempos em ms.
Todo o resto é determinístico, porque a fábrica grava sempre os mesmos bytes.
Explicação de fundo para cada tópico: `docs/GUIA_DO_PROJETO.md`.

---

## 0. Preparação (antes de entrar na sala)

```powershell
cd C:\Users\henri\Documents\diskeditor
.\compilar.ps1 -Testar                        # 22 executáveis OK, 437 casos
mkdir C:\Users\henri\demo -Force; cd C:\Users\henri\demo
Remove-Item demo.img, demo.img.desfazer.txt, rpi.img -ErrorAction SilentlyContinue
$C = "C:\Users\henri\Documents\diskeditor\build\disco-cli.exe"
& $C criar-imagem demo.img --tamanho=64
```

`criar-imagem` **recusa sobrescrever** um arquivo existente. Por isso o
`Remove-Item` acima: comece sempre com uma imagem limpa e sem
`demo.img.desfazer.txt`. Uma edição de ensaio esquecida muda o SHA-256.

**Plano B, preparado antes.** Grave as saídas num arquivo para mostrar caso a
demo falhe:

```powershell
& $C particoes demo.img > saidas.txt
& $C ls demo.img --particao=1 --apagados >> saidas.txt
& $C travas >> saidas.txt
& $C travas --prevencao >> saidas.txt
& $C banqueiro >> saidas.txt
& $C eventos --demonstrar >> saidas.txt
& $C cpu --comparar >> saidas.txt
& $C cpu --carga=starvation --politica=prioridade --envelhecimento --intervalo=3 >> saidas.txt
```

Deixe também abertos no editor: `docs/GUIA_DO_PROJETO.md`,
`src/nucleo/gerenciador_travas.cpp` (linha 471, `corrigir`),
`src/arquivos/ntfs/registro_mft.cpp` (linha 86, `aplicarFixup`) e o fim de
`include/disco/nucleo/vetor_de_eventos.hpp` (os limites da analogia).

Use fonte grande no terminal e uma janela larga: as tabelas têm até 110
colunas.

---

## Visão geral do tempo

**Proposta de 10/11/2026.** Os comandos novos (`eventos`, `cpu`,
`imagem-rpi`, `superbloco`) não cabem somados aos 20 minutos de antes; eles
entram **no lugar** de partes mais fracas. O escalonamento de CPU substitui o
antigo bloco opcional de cache e escalonamento de E/S, porque é o objeto que o
slide 10 de fato descreve; a interrupção entra logo depois da escrita segura,
reaproveitando a mesma imagem e o mesmo SHA-256; o cartão do Pi ocupa o lugar
da limitação "ext4 não existe". O tempo sai de cortes nas partes 2, 4, 5, 6 e
7, e a GUI passa a opcional.

| # | Parte | Tempo | Acumulado |
|---|---|---|---|
| 1 | Abertura: o problema e a tese | 1,5 min | 1,5 |
| 2 | Arquitetura em camadas | 1,5 min | 3 |
| 3 | Privilégio: modo usuário × núcleo | 1 min | 4 |
| 4 | Partições e o MBR em hexadecimal | 2 min | 6 |
| 5 | FAT32 lida do disco cru (`ls` + `clusters`) | 2 min | 8 |
| 6 | Escrita segura: journal e desfazer | 2,5 min | 10,5 |
| 6b | Interrupção: Ctrl-Break desfaz a escrita | 1,5 min | 12 |
| 7 | Deadlock e banqueiro | 2,5 min | 14,5 |
| 8 | Escalonamento de CPU | 2 min | 16,5 |
| 9 | (opcional) Interface gráfica | 0,5 min | 17 |
| 10 | O cartão SD do Raspberry Pi | 1,5 min | 18,5 |
| 11 | Limitações e fechamento | 1,5 min | 20 |

**Se o tempo apertar:** corte a parte 9, reduza o banqueiro (parte 7) a uma
frase e, na parte 4, pule o `hex`. As partes 3, 6, 6b e 7 são as mais fortes.
O antigo bloco de cache e escalonamento de E/S (`bench`) ficou no fim, como
reserva para perguntas.

---

## 1. Abertura (1,5 min)

**O que falar:**

- "O DiskEditor acessa o disco **abaixo do sistema de arquivos**. Em vez de
  pedir ao Windows 'abra este arquivo', ele pede 'me dê o setor N' e interpreta
  os bytes sozinho: MBR, GPT, FAT32 e NTFS."
- "A tese é que os conceitos da disciplina não aparecem como exercícios
  soltos: são a infraestrutura que o programa usa. O cache de setores **é** a
  memória virtual, o escalonador de E/S **é** a fila de prontos, o registro de
  desfazer **é** um journal, e o deadlock acontece entre recursos reais do
  programa."
- "Os números: C++20, sem biblioteca além da de interface gráfica, dois executáveis estáticos,
  30 comandos e 437 casos de teste."

---

## 2. Arquitetura (1,5 min)

**O que mostrar:** o diagrama de camadas (seção 2 do guia), na tela ou num
slide.

**O que falar:**

- "São cinco camadas, e uma regra inviolável: **só a camada 1 toca o disco**.
  Acima dela só existem `lerSetores` e `escreverSetores`. É a independência de
  dispositivo: o FAT32 não sabe se a origem é um `.img` ou um SSD NVMe."
- "A camada 1 é a **máquina de níveis** do slide 01. Cada decorador envolve o
  de baixo com a mesma interface: o registro de desfazer, depois o cache,
  depois o escalonador, depois o meio. A ordem é deliberada: o journal precisa
  ver a escrita antes do cache, e o escalonador só vê o que o cache não
  atendeu."
- "Por que concorrência? A janela não pode travar enquanto varre 238 GB. Trabalho
  longo vira tarefa: a regra arquitetural obriga a ter um mini-núcleo."

---

## 3. Privilégio (1 min) — slide 06

```powershell
& $C discos
```

**Saída esperada:**

```
privilegio ............... usuario comum (a leitura de setores sera NEGADA)

dispositivo            modelo                              tamanho  set.log.  set.fis. observacao
\\.\PhysicalDrive0     WDSN740-SDDPNQD-256G-1004        238.47 GiB       512      4096 disco do sistema (somente leitura)
```

**O que falar:**

- "**Listar** os discos não é privilegiado: o programa abre o disco com acesso
  zero e só consulta a geometria."
- "**Ler** um setor é privilegiado. Sem elevação, o `CreateFileW` devolve
  `ERROR_ACCESS_DENIED`, erro 5. É a instrução privilegiada do slide 06: a
  operação existe, quem executa é o núcleo, e ele confere o direito."
- "Repare no setor de 512 lógicos e 4096 físicos: o disco finge ter 512."

**Não rode `hex \\.\PhysicalDrive0` ao vivo.** Basta contar que a tentativa
termina com código 2 e "Access is denied. (erro 5)", como registrado em
`PROJETO_DISKEDITOR.md` §9.1.

---

## 4. Partições e o MBR em hexadecimal (2 min) — slides 02, 14 e 16

```powershell
& $C particoes demo.img
```

**Saída esperada (trecho):**

```
particionamento ............ MBR
n     inicio (LBA)        setores      tamanho tipo                       sist.arq.
1             2048         129024    63.00 MiB FAT32 (LBA)                FAT32

espaco fora de qualquer particao (fragmentacao externa do meio)
  LBA            0          2048 setores    1.00 MiB  antes da primeira particao
```

```powershell
& $C hex demo.img 0 -n 1
```

Aponte as duas últimas linhas da saída:

```
00000001B0  00 00 00 00 00 00 00 00  00 00 00 00 00 00 80 20  |............... |
00000001C0  21 00 0C FE FF FF 00 08  00 00 00 F8 01 00 00 00  |!...............|
00000001F0  00 00 00 00 00 00 00 00  00 00 00 00 00 00 55 AA  |..............U.|
```

**O que falar:**

- "A entrada de partição começa em `0x1BE`:
  - `80` = ativa;
  - `0C` = tipo FAT32 LBA;
  - `00 08 00 00` = LBA 2048, em **little-endian**;
  - `00 F8 01 00` = 129 024 setores.
  No fim do setor, `55 AA`."
- "O programa lê por deslocamento explícito, byte a byte, nunca sobrepondo um
  `struct`: o LBA cai no offset 454, que não é alinhado."
- "O tipo `0C` **não é confiável**. O programa reconhece FAT32 pelo conteúdo do
  setor de boot, contando os clusters, como manda a especificação."
- "O 1 MiB antes da partição é fragmentação externa do meio, e o alinhamento a
  1 MiB importa para flash."
- "No disco real deste PC a tabela é GPT. O leitor de GPT confere dois CRC32 e a
  cópia de segurança no fim do disco, com 23 casos de teste. Mas ele **ainda
  não leu o disco real**, porque isso exige administrador."

---

## 5. FAT32 lida do disco cru (2 min) — slides 15 e 16

```powershell
& $C ls demo.img --particao=1 --apagados
```

**Saída esperada (trecho):**

```
----A                 204           42 ...            2048    Relatorio de Sistemas Operacionais.txt
D----                 512           43 ...            2048    SUBPASTA\
----A                 276           47 ...            2048 x  ?EGREDO.TXT
```

**O que falar:**

- "Isto não usa a API de arquivos do Windows: é a leitura das entradas de 32
  bytes do diretório."
- "O **nome longo** vem de entradas extras de atributo `0x0F`, em UTF-16 e em
  ordem inversa. Elas se ligam ao nome 8.3 por uma soma de verificação."
- "O apagado aparece como `?EGREDO.TXT`. Apagar só troca o primeiro byte por
  `0xE5` e libera a cadeia na FAT. O primeiro caractere se perdeu, e o
  programa mostra `?` em vez de inventar."

**Opcional (30 s), o conteúdo do apagado continua no disco:**

```powershell
& $C buscar demo.img --texto=CONFIDENCIAL --particao=1
```

**Saída esperada (trecho):**

```
#1  LBA 4141, byte 8 do setor  (offset absoluto 2120200 = 0x205A08)
    cluster 47: LIVRE - o dado esta num cluster que o sistema de arquivos nao usa (resto de arquivo apagado?)
```

**O que falar:** "A busca lê setores, sem montar nada. O texto do arquivo
apagado está num cluster que a FAT marca como livre: apagar não zera o
conteúdo. E a busca responde a pergunta inversa: de quem é este setor."

```powershell
& $C clusters demo.img "\RELATORI.TXT" --particao=1
```

**Saída esperada (trecho):**

```
  esquema de alocacao ...... encadeada
  fragmentos ............... 12  (arquivo FRAGMENTADO)
cluster        LBA              offset no arq.          bytes observacao
4              2050                          0            512
7              2053                        512            512 descontinuidade: salto no disco
...
  alocado - usado = 6144 - 6120 = 24 bytes (24 B)
```

**O que falar:**

- "Isto responde **como a FAT32 encadeia clusters**: a entrada do cluster 4 na
  FAT diz 7, a do 7 diz 10, e assim por diante até o fim de cadeia. É a
  alocação encadeada do slide 15."
- "A conta da tradução lógico → físico é a do relocador:
  LBA = 2048 + (cluster − 2) × 1."
- "Os 24 bytes no fim são o slack, a fragmentação interna do slide 16."

**Se sobrar tempo:**

```powershell
& $C livres demo.img --particao=1
```

Mostre que é o mesmo espaço livre nas três representações do slide 15
(bitmap, lista encadeada, tabela de segmentos), e que o maior contíguo livre
(61,98 MiB) é menor que o livre total (61,99 MiB).

---

## 6. Escrita segura: journal e desfazer (2,5 min) — slides 13, 15 e 16

**Atenção ao LBA.** `clusters` mostra o LBA **do volume** (2050). `editar` usa o
LBA **do disco**: 2048 + 2050 = **4098**.

```powershell
Get-FileHash demo.img -Algorithm SHA256        # 8316AF1D...E853
& $C editar demo.img 4098 0 4C494E4841
$LASTEXITCODE                                  # 2
```

**Saída esperada:**

```
erro: editar grava no alvo e exige --escrita. ...
```

"Somente leitura é o padrão."

```powershell
& $C editar demo.img 2048 0 00 --escrita --particao=1
$LASTEXITCODE                                  # 3
```

**Saída esperada:**

```
RECUSADO: os setores 2048 a 2048 sobrepoem a faixa protegida [2048, 2049)
  motivo ................... setor de boot (BPB)
```

**O que falar:** "É o bit W de uma página somente leitura (slide 13), aplicado a
uma faixa de LBA. A recusa vem da camada 1, antes de qualquer confirmação."

```powershell
& $C editar demo.img 4098 0 4C494E4841 --escrita --sim
```

**Saída esperada:**

```
  antes
  0000200400  4C 69 6E 68 61 20 30 30  31 3A 20 63 61 64 65 69  |Linha 001: cadei|
  depois
  0000200400  4C 49 4E 48 41 20 30 30  31 3A 20 63 61 64 65 69  |LINHA 001: cadei|
                 ^^ ^^ ^^ ^^
gravado.
  verificada pelo registro . sim (releitura confere)
  releitura do meio fisico . 512 bytes, 0 divergente(s)
```

```powershell
& $C cat demo.img "\RELATORI.TXT" --particao=1 | Select-Object -First 1   # LINHA 001: ...
Get-FileHash demo.img -Algorithm SHA256        # F08A0516...C235 (mudou)
& $C desfazer demo.img --tudo --escrita        # pergunta "confirma a restauracao...?": responda s
Get-FileHash demo.img -Algorithm SHA256        # 8316AF1D...E853 (idêntico ao original)
& $C hash demo.img                             # o mesmo SHA-256, calculado pelo próprio programa
```

**Saída esperada do `desfazer` (trecho):**

```
  confirma a restauracao desta anotacao? [s/N] s
  restaurado: 512 bytes conferidos no meio fisico, 0 divergente(s)
resumo: 1 de 1 desfeita(s), 0 cancelada(s); 512 bytes conferidos, 0 divergente(s)
```

**O que falar:**

- "Para trocar 5 bytes, o programa gravou o setor inteiro: o setor é a menor
  unidade de transferência."
- "Antes de gravar, o conteúdo anterior foi guardado em
  `demo.img.desfazer.txt`, que é um arquivo-texto legível. É journaling, a
  ideia do `$LogFile` do NTFS."
- "Depois de gravar, o programa relê **por baixo do cache**."
- "O desfazer devolve o SHA-256 idêntico ao original."
- "O desfazer também pede confirmação: o que ele grava vem de um **arquivo**,
  e um arquivo pode ter sido editado fora do programa. Ele confere que o
  disco ainda está como a escrita deixou, mostra o antes e depois e avisa se
  a restauração cai numa estrutura vital. No disco físico, o registro fica
  numa pasta que só administradores gravam." (É a resposta à pergunta da
  apresentação inicial; detalhes em `docs/PENDENCIAS.md`, P1.)
- "Isto foi verificado em imagem, **num pendrive real** formatado pelo Windows
  em FAT32 e NTFS, sobre MBR e GPT, e num VHD. No pendrive e no VHD, o
  SHA-256 do **disco inteiro** voltou idêntico depois do desfazer
  (`docs/evidencias/`)."
- Se perguntarem por que o setor 0 ou a FAT são recusados: "São faixas
  protegidas: leitura sim, escrita não. Um erro ali perde o disco inteiro, não
  um arquivo. A recusa acontece antes de qualquer byte chegar ao disco."

---

## 6b. Interrupção: Ctrl-Break desfaz a escrita (1,5 min) — slide 05

Continue na mesma `demo.img`, logo depois do `desfazer` da parte 6 (SHA-256
de volta a `8316AF1D...`).

```powershell
& $C eventos --demonstrar | Select-Object -First 14
& $C eventos demo.img --escrita --escrever=6000 -n 8 --byte=0x55 --injetar=ctrl-break@3
$LASTEXITCODE                                  # 3: a escrita foi desfeita
Get-FileHash demo.img -Algorithm SHA256        # 8316AF1D...E853 (o original)
```

**Saída esperada (trechos, 10/11/2026):**

```
ordem de atendimento esperada: Ctrl-Break (na secao, porque e NMI);
depois remocao (15), Ctrl-C (8), Ctrl-C (8, empate por chegada) e
temporizador (4), embora o temporizador tenha chegado primeiro.

desfecho: desfeita  (3 de 8 unidades gravadas, 3 desfeitas)
motivo: evento nao mascaravel antes da unidade 3
      1 salva contexto: operacao 'escrita de 8 setores a partir do LBA 6000' na unidade 3 ...
      2 identifica a origem: evento 7 (Ctrl-Break), assincrono (interrupcao), NAO mascaravel ...
      3 obtem o endereco no vetor: vetor[7] -> tratarCtrlBreak
      4 trata: Ctrl-Break: a escrita em curso e abortada e desfeita ...
      5 restaura contexto: ...; mascara restaurada
```

**O que falar:**

- "É o vetor de interrupção do slide 05: o número do evento indexa a tabela,
  e a rotina está na posição. Os cinco passos aparecem na ordem do slide."
- "O Ctrl-C é mascarável: dentro da escrita ele **espera** ela terminar. O
  Ctrl-Break é não mascarável: aborta e **desfaz** o que já foi gravado. O
  SHA-256 continua o original."
- **Dizer sem ser perguntado:** "É uma analogia em modo usuário. Não toca a
  IDT, e a fronteira de instrução é um ponto que a operação chama. Aqui o
  evento foi injetado para caber no tempo, mas o Ctrl-C e o Ctrl-Break reais,
  entregues pelo Windows, também foram conferidos."

---

## 7. Deadlock e banqueiro (2,5 min) — slide 09

```powershell
& $C travas
```

**Saída esperada (trecho):**

```
  tarefa 101: volume depois area-de-dados
  tarefa 102: area-de-dados depois volume   <- ordem INVERTIDA, e a causa
GRAFO DE ALOCACAO (convencao do slide 09)
  volume -> tarefa 101         excl.  ALOCADO (sai do rec.)
  tarefa 102 -> volume         excl.  REQUISITADO (chega)
  area-de-dados -> tarefa 102  excl.  ALOCADO (sai do rec.)
  tarefa 101 -> area-de-dados  excl.  REQUISITADO (chega)
  ha impasse ............... SIM
    1. exclusao mutua ...... SIM
    2. posse e espera ...... SIM
    3. nao-preempcao ....... SIM
    4. espera circular ..... SIM
  REDUCAO DE GRAFO, passo a passo
     1. grafo irredutivel: 2 tarefa(s) em espera circular
CORRECAO
  vitima escolhida ......... tarefa 102
```

**O que falar:**

- "São duas threads reais, sobre recursos reais do programa, pedidos em ordens
  opostas. As quatro condições de Coffman são **conferidas** no estado das
  travas, e não declaradas."
- "As três primeiras valem em qualquer sistema com trava exclusiva; a quarta é
  a que decide."
- "A redução do grafo não consegue eliminar nenhum nó: é um ciclo puro."
- "A correção escolhe a vítima de menor custo, a que tem menos trabalho feito,
  e toma os recursos dela."

```powershell
& $C travas --prevencao
```

**Saída esperada (trecho):**

```
  ha impasse ............... nao
  tarefa 102 ............... OrdemDeTravasViolada: ... detem 'area-de-dados' (ordem 4) e pediu 'volume' (ordem 0); a aquisicao tem de ser em ordem crescente
```

**O que falar:** "A prevenção é uma **ordem total de aquisição**, que ataca a
espera circular: se todos pedem em ordem crescente, não pode haver ciclo. O
preço é uma obrigação de projeto."

```powershell
& $C banqueiro
```

**Saída esperada (trecho):**

```
  3    moldura-de-cache     2      recusado   NAO SEG. (nenhuma)
  - tarefa 3, moldura-de-cache: recusado: conceder 2 ... deixaria o saldo em (1, 5, 4) e o estado NAO seria SEGURO ... O recurso existe e esta livre
```

**O que falar:**

- "É a tabela P/T/M do exercício: processo, tem, máximo."
- "O banqueiro garante que o sistema nunca entra em estado inseguro."
- "Aqui ele recusa mesmo com unidades livres. É o caráter conservativo que o
  slide critica."

---

## 8. Escalonamento de CPU (2 min) — slide 10

```powershell
& $C cpu --comparar | Select-Object -Last 14
& $C cpu --carga=starvation --politica=prioridade | Select-String "GANTT" -Context 0,2
& $C cpu --carga=starvation --politica=prioridade --envelhecimento --intervalo=3 | Select-String "GANTT" -Context 0,2
```

**Saída esperada (trechos, 10/11/2026):**

```
  politica               preem. turnaround   espera  resposta espera max trocas
  fifo                   nao         17.00    11.40     11.40        22      4
  srtf                   sim         12.20     6.60      4.40        17      5
  circular               sim         18.60    13.00      6.00        14      8

  |H1      |H2      |H3      |H4      | ... |H10     |LOTE |      sem envelhecimento: LOTE espera 30
  |H1      |H2      |H3      |LOTE |H4      | ... |H10     |      com envelhecimento: LOTE roda em 9
```

**O que falar:**

- "São processos com rajadas de CPU e E/S disputando um processador, como nos
  exercícios. É uma simulação **de propósito**: o resultado precisa ser
  determinístico para bater com a conta feita à mão."
- "SRTF tem a menor média; o circular, a pior média mas a menor espera máxima.
  É o compromisso do quantum: justiça em troca de trocas de contexto."
- "Sem envelhecimento o processo de lote só roda quando a corrente de
  prioritários acaba: starvation. Com envelhecimento, a prioridade dele sobe
  enquanto espera, e ele roda no instante 9."
- Se perguntarem do programa real: "`cpu demo.img --medir` cronometra três
  tarefas reais, mas a medida é ruidosa nesta máquina; por isso o conceito é
  mostrado com cargas fixas."

---

## 9. (Opcional) Interface gráfica (0,5 min)

```powershell
& "C:\Users\henri\Documents\diskeditor\build\diskeditor.exe" demo.img
```

**O que mostrar:**

- o painel de partições;
- o hexadecimal no setor 0 (a frase "DiskEditor FURB - imagem de teste - nao
  bootavel" aparece nos primeiros bytes);
- os painéis de cache e de tarefas.

**O que falar:** "São quatorze painéis ancoráveis. A navegação
não sabe se o volume é FAT32 ou NTFS: só chama a interface comum. A janela
abriu em somente leitura."

**Se editar pela GUI**, o journal vai para `<imagem>.desfazer.txt`, o mesmo
arquivo da CLI (corrigido em 03/11; veja a seção 12 do guia). O "desfazer"
do painel abre a confirmação com o antes e depois (conferida na tela em 01/12).

**Demonstração completa da GUI, no pendrive:** há um roteiro próprio, de 12 a
15 min, em `docs/ROTEIRO_DEMONSTRACAO_GUI.md`. Ele cobre a abertura como
administrador, partições, arquivos apagados e fragmentados, a gravação no
disco com as recusas e o desfazer, o disco do sistema e os painéis de
concorrência. Antes, rode `scripts/formatar-pendrive.ps1` e
`scripts/teste-gui-disco-fisico.ps1`, como o roteiro explica.

---

## 10. O cartão SD do Raspberry Pi, sem hardware (1,5 min) — slide 17

```powershell
Remove-Item rpi.img -ErrorAction SilentlyContinue
& $C imagem-rpi rpi.img | Select-Object -First 5
& $C particoes rpi.img --detalhe | Select-String "maior alinhamento"
& $C cat rpi.img \cmdline.txt --particao=1
& $C superbloco rpi.img --particao=2 | Select-Object -First 10
```

**Saída esperada (trechos, 10/11/2026):**

```
MBR no LBA 0: assinatura de disco 0x5C3A91E4, stub fa f4 eb fd
LBA 1..16383: lacuna de alinhamento (8.00 MiB) - nenhum dado, so alinhamento
particao 1: LBA 16384, 48.00 MiB, tipo 0x0C, FAT32 'bootfs', PARTUUID 5c3a91e4-01
  maior alinhamento ......... 8 MiB
console=serial0,115200 console=tty1 root=PARTUUID=5c3a91e4-02 rootfstype=ext4 fsck.repair=yes rootwait
sistema de arquivos ........ ext4 (pelas caracteristicas; 0xEF53 e comum a ext2/3/4)
soma de verificacao ........ confere (crc32c)
```

**O que falar:**

- "A imagem segue o gerador oficial, o pi-gen: MBR, partição de boot FAT32 e
  raiz ext4, alinhadas a 8 MiB, que é o valor desde 2025. Antes eram 4 MiB."
- "No Pi 4, quem lê o cartão primeiro é a GPU, não a CPU. Por isso o boot é
  FAT32: é simples o bastante para um firmware."
- "O PARTUUID do `cmdline.txt` é a assinatura do MBR mais o número da partição.
  É por ela que o Linux acha a raiz."
- **Dizer sem ser perguntado:** "Do ext4 só se lê o superbloco, conferido
  contra o `mke2fs` real. Os binários de firmware são stubs, e a imagem não
  monta no Linux."

---

## 11. Limitações e fechamento (1,5 min)

**O que falar, com franqueza:**

- "**O que não foi feito:**
  - a remoção do pendrive durante a escrita só foi simulada, por injeção (o
    pendrive real, um VHD e o disco do sistema foram testados em 01/12/2026);
  - a GUI no disco físico foi testada pela mesma `Sessao` dos botões, mas sem
    cliques automatizados: o Windows não deixa um programa comum clicar numa
    janela de administrador;
  - do ext4 só se lê o superbloco, e a imagem do Pi não monta no Linux;
  - a descompressão LZNT1 não existe: arquivo comprimido é reconhecido e a
    leitura é recusada, em vez de devolver bytes errados."
- "**Como sei que o leitor está certo?** Fabrico FAT32 e NTFS byte a byte, com
  casos difíceis: fixup, data run com deslocamento negativo, arquivo esparso,
  nome longo, apagado. E leio com o próprio leitor: são 437 casos. Depois
  conferi contra volumes formatados pelo próprio Windows, e o volume real achou
  seis defeitos que a fábrica não mostrava. Para o ext4, comparo com um superbloco gravado pelo `mke2fs` real. E
  um fuzzer muta as estruturas para provar que bytes forjados são recusados,
  e não derrubam o programa: ele achou nove defeitos, todos corrigidos."
- "**Testei os testes.** Com teste de mutação: injeta-se um defeito e vê-se se
  algum teste falha. Num desses, um mutante foi commitado por engano: a
  correção de impasse deixou de liberar a vítima. A suíte pegava o defeito, e a
  lição foi de versionamento: nunca `git add -A` com trabalho em paralelo."
- **Fechamento:** "O trabalho mede os conceitos em vez de descrevê-los. Cada
  número vem com o conceito do slide ao lado, e `disco-cli didatico --ementa`
  separa o que é ementa do que é extensão."

---

## Plano B

| Falha | Ação |
|---|---|
| `disco-cli.exe` não abre | Rode `.\compilar.ps1 -Alvo disco-cli`. Se o toolchain falhar, mostre `saidas.txt` |
| `criar-imagem` diz "ja existe" | `Remove-Item demo.img, demo.img.desfazer.txt` e repita |
| SHA não volta ao original | Havia um `demo.img.desfazer.txt` antigo ou uma edição anterior. Recrie a imagem (seção 0) e explique o porquê |
| `desfazer` diz RECUSADO | O disco mudou depois da escrita: é a proteção funcionando. Explique-a e use `--forcar` só se pedirem |
| `travas` sem impasse | Muito improvável: o cenário é armado com sincronização e foi estável em execuções repetidas. Rode de novo; se persistir, mostre o teste `.\build\teste_travas.exe` (37 casos, inclui o impasse de 2 e de 3 tarefas) |
| GUI não abre (OpenGL ou monitor) | Pule a parte 9 e cite a verificação na tela do commit `e2d8645` |
| Projetor corta colunas | Diminua a fonte ou use `| Select-Object -First 25` |
| Sem tempo | Corte a parte 9 e reduza a 7; mantenha 3, 6, 6b e 7, que são as mais fortes |
| `eventos` sai com código 3 | É o esperado: 3 significa "escrita desfeita". Confira o SHA-256 |
| `imagem-rpi` diz "ja existe" | `Remove-Item rpi.img` e repita |
| Perguntam do Ctrl-C de verdade | Foi conferido em 10/11: o Windows entregou `CTRL_C_EVENT` (adiado, escrita concluída) e `CTRL_BREAK_EVENT` (escrita desfeita, SHA-256 original) a um console próprio, por `GenerateConsoleCtrlEvent`. A demonstração injeta só para caber no tempo (seção 11 do guia) |
| Perguntam do disco real | Seja honesto: não foi lido. Mostre `RETOMAR.md` §5 com os comandos exatos e o resultado esperado (GPT com 6 partições, EFI FAT32, `C:` NTFS com cluster de 4 KiB) |

**Prova de que tudo passa, sem demo:**

```powershell
cd C:\Users\henri\Documents\diskeditor
Get-ChildItem build\teste_*.exe | ForEach-Object { & $_.FullName | Select-Object -Last 1 }
```

Saída esperada: dezessete linhas `OK  N casos`, somando 360.

---

## Reserva: cache e escalonamento de E/S (para perguntas) — slides 10 e 12

```powershell
& $C bench demo.img --particao=1
```

**O que mostrar na saída:**

- **Tabela de substituição:** FIFO, segunda chance, LRU, NRU, LFU e aleatória.
  Na demo LRU e FIFO empatam com 8,46%, porque a sequência é cíclica e maior
  que a memória: o pior caso dos dois.
- **Curva de faltas por molduras:** achata em 96 faltas, que são as faltas
  compulsórias. Diga: "é o working set".
- **Tabela B do escalonamento:** SJF e SSTF com espera média ~6 ms, contra
  FCFS com ~41 ms.

**O que falar:** "Os tempos do escalonamento vêm de um **modelo de custo
declarado**, e não de cronômetro, e a saída diz isso. SSTF, SCAN e C-SCAN são
extensão: não estão nos slides."

---
