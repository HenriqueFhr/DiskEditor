# DiskEditor — Roteiro da apresentação (15 a 20 min)

As saídas esperadas abaixo foram obtidas rodando os comandos de verdade em
03/11/2026, com `build\disco-cli.exe`, sobre uma imagem recém-criada.

Duas coisas mudam a cada execução: o horário das anotações e os tempos em ms.
Todo o resto é determinístico, porque a fábrica grava sempre os mesmos bytes.
Explicação de fundo para cada tópico: `docs/GUIA_DO_PROJETO.md`.

---

## 0. Preparação (antes de entrar na sala)

```powershell
cd C:\Users\henri\Documents\diskeditor
.\compilar.ps1 -Testar                        # 11 executáveis OK, 245 casos
mkdir C:\Users\henri\demo -Force; cd C:\Users\henri\demo
Remove-Item demo.img, demo.img.desfazer.txt -ErrorAction SilentlyContinue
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
```

Deixe também abertos no editor: `docs/GUIA_DO_PROJETO.md`,
`src/nucleo/gerenciador_travas.cpp` (linha 466, `corrigir`) e
`src/arquivos/ntfs/registro_mft.cpp` (linha 86, `aplicarFixup`).

Use fonte grande no terminal e uma janela larga: as tabelas têm até 110
colunas.

---

## Visão geral do tempo

| # | Parte | Tempo | Acumulado |
|---|---|---|---|
| 1 | Abertura: o problema e a tese | 1,5 min | 1,5 |
| 2 | Arquitetura em camadas | 2 min | 3,5 |
| 3 | Privilégio: modo usuário × núcleo | 1 min | 4,5 |
| 4 | Partições e o MBR em hexadecimal | 2,5 min | 7 |
| 5 | FAT32 lida do disco cru | 3 min | 10 |
| 6 | Escrita segura: journal e desfazer | 3 min | 13 |
| 7 | Deadlock e banqueiro | 3 min | 16 |
| 8 | (opcional) Cache e escalonamento | 1,5 min | 17,5 |
| 9 | Interface gráfica | 1 min | 18,5 |
| 10 | Limitações e fechamento | 1,5 min | 20 |

**Se o tempo apertar:** corte a parte 8 e reduza a 5 a `ls` + `clusters`.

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
- "Os números: C++20, sem biblioteca além do ImGui, dois executáveis estáticos
  e 245 casos de teste."

---

## 2. Arquitetura (2 min)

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

## 4. Partições e o MBR em hexadecimal (2,5 min) — slides 02, 14 e 16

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
  cópia de segurança no fim do disco, com 22 casos de teste. Mas ele **ainda
  não leu o disco real**, porque isso exige administrador."

---

## 5. FAT32 lida do disco cru (3 min) — slides 15 e 16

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

## 6. Escrita segura: journal e desfazer (3 min) — slides 13, 15 e 16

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
& $C desfazer demo.img --tudo --escrita
Get-FileHash demo.img -Algorithm SHA256        # 8316AF1D...E853 (idêntico ao original)
```

**Saída esperada do `desfazer` (trecho):**

```
  restaurado: 512 bytes conferidos no meio fisico, 0 divergente(s)
resumo: 1 de 1 desfeita(s); 512 bytes conferidos, 0 divergente(s)
```

**O que falar:**

- "Para trocar 5 bytes, o programa gravou o setor inteiro: o setor é a menor
  unidade de transferência."
- "Antes de gravar, o conteúdo anterior foi guardado em
  `demo.img.desfazer.txt`, que é um arquivo-texto legível. É journaling, a
  ideia do `$LogFile` do NTFS."
- "Depois de gravar, o programa relê **por baixo do cache**."
- "O desfazer devolve o SHA-256 idêntico ao original."
- "Isto foi verificado **em imagem**. Num pendrive ou VHD ainda não."

---

## 7. Deadlock e banqueiro (3 min) — slide 09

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

## 8. (Opcional) Cache e escalonamento (1,5 min) — slides 10 e 12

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

## 9. Interface gráfica (1 min)

```powershell
& "C:\Users\henri\Documents\diskeditor\build\diskeditor.exe" demo.img
```

**O que mostrar:**

- o painel de partições;
- o hexadecimal no setor 0 (a frase "DiskEditor FURB - imagem de teste - nao
  bootavel" aparece nos primeiros bytes);
- os painéis de cache e de tarefas.

**O que falar:** "São doze painéis ancoráveis no modelo do ImHex. A navegação
não sabe se o volume é FAT32 ou NTFS: só chama a interface comum. A janela
abriu em somente leitura."

**Se editar pela GUI**, o journal vai para `<imagem>.desfazer.txt`, o mesmo
arquivo da CLI (corrigido em 03/11; veja a seção 12 do guia). Mesmo assim, a
demonstração de edição é mais segura pela CLI, que mostra cada passo no terminal.

---

## 10. Limitações e fechamento (1,5 min)

**O que falar, com franqueza:**

- "**O que não foi feito:**
  - o programa nunca leu o disco real deste PC, porque precisa de administrador;
    o roteiro de teste está pronto em `RETOMAR.md` §5;
  - nunca escreveu em pendrive ou VHD;
  - ext4 não existe, então o cartão SD do Raspberry Pi do slide 17 ficou de
    fora;
  - a descompressão LZNT1 não existe: arquivo comprimido é reconhecido e a
    leitura é recusada, em vez de devolver bytes errados."
- "**Como sei que o leitor está certo sem o disco real?** Fabrico FAT32 e NTFS
  byte a byte, com casos difíceis: fixup, data run com deslocamento negativo,
  arquivo esparso, nome longo, apagado. E leio com o próprio leitor: são 245
  casos."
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
| `travas` sem impasse | Muito improvável: o cenário é armado com sincronização e foi estável em execuções repetidas. Rode de novo; se persistir, mostre o teste `.\build\teste_travas.exe` (33 casos, inclui o impasse de 2 e de 3 tarefas) |
| GUI não abre (OpenGL ou monitor) | Pule a parte 9 e cite a verificação na tela do commit `e2d8645` |
| Projetor corta colunas | Diminua a fonte ou use `| Select-Object -First 25` |
| Sem tempo | Corte as partes 8 e 9; mantenha 3, 6 e 7, que são as mais fortes |
| Perguntam do disco real | Seja honesto: não foi lido. Mostre `RETOMAR.md` §5 com os comandos exatos e o resultado esperado (GPT com 6 partições, EFI FAT32, `C:` NTFS com cluster de 4 KiB) |

**Prova de que tudo passa, sem demo:**

```powershell
cd C:\Users\henri\Documents\diskeditor
Get-ChildItem build\teste_*.exe | ForEach-Object { & $_.FullName | Select-Object -Last 1 }
```

Saída esperada: onze linhas `OK  N casos`, somando 245.
