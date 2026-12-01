# DiskEditor — Roteiro da demonstração da interface gráfica

Complementa o [ROTEIRO_APRESENTACAO.md](ROTEIRO_APRESENTACAO.md), que é feito pela CLI. Aqui tudo acontece na
janela, sobre o **pendrive de teste** (Kingston, `\\.\PhysicalDrive1` nesta máquina). Duração: de 12 a 15 min.
Cada passo traz três coisas: **o que clicar**, **o que falar** e **o que deve aparecer**.

> O número do disco pode mudar se outro USB for plugado. Confira antes com `disco-cli discos`.

---

## 0. Preparação (antes de entrar na sala, ~5 min)

Abra o PowerShell **como administrador** na pasta do projeto.

1. Deixe o pendrive num estado conhecido (apaga tudo e grava os arquivos de demonstração):

   ```powershell
   .\scripts\formatar-pendrive.ps1 -Disco 1 -Modelo Kingston -Formato fat32-mbr
   ```

   O script cria `LEIAME.TXT`, um arquivo com nome longo, `PASTA\` com blocos e o `FRAGMENT.BIN` fragmentado. Também
   cria um `SEGREDO.TXT` e depois o **apaga**, de propósito.

2. Prove que o caminho de escrita da GUI funciona **hoje, neste hardware** (leva 10 s, grava 1 byte e desfaz):

   ```powershell
   .\scripts\teste-gui-disco-fisico.ps1 -Disco 1 -Modelo Kingston
   ```

   Precisa terminar com `== resultado: 0 falha(s)` e com `o disco voltou, bit a bit, ao que era`.

3. Anote o **setor de teste**, que é o total de setores menos 200. No Kingston de 4 GB é o **8060728**. O script do
   passo 2 o imprime na primeira linha (`LBA ...`).

4. Abra `build\diskeditor.exe` com **clique direito → Executar como administrador**. Maximize a janela. Feche
   qualquer `disco-cli` que estiver aberto.

---

## 1. Privilégio e abertura do disco (1,5 min) — slide 06

| Clique | O que deve aparecer |
|---|---|
| Olhe a **barra de estado** (rodapé) | `administrador` |
| Painel **Dispositivo** → lista de discos | o disco do sistema e o Kingston, com tamanho e barramento |
| **Deixe "liberar escrita" desmarcado** → **abrir** na linha do Kingston | geometria: 512 B/setor e o total de setores |

**Fale:** "Ler `\\.\PhysicalDrive1` exige administrador: é o sistema operacional protegendo o acesso ao meio cru.
O programa abre em **somente leitura** por padrão. Para escrever, é preciso marcar uma caixa de propósito."

---

## 2. Partições e o MBR em hexadecimal (2 min) — slides 02, 14 e 16

| Clique | O que deve aparecer |
|---|---|
| Painel **Partições** | MBR com 1 partição FAT32 (tipo 0x0C), início no LBA 128 |
| **ver** na linha da partição | o Hexadecimal salta para o setor de boot da partição |
| Hexadecimal → **MBR** | setor 0; os bytes `55 AA` no fim (offset 510) |

**Fale:** "A tabela de partições é só uma estrutura de 64 bytes no setor 0, começando no offset 446. Cada entrada
diz o tipo, o LBA inicial e o tamanho. O programa decodifica isso direto dos bytes, sem pedir nada ao Windows."

---

## 3. O sistema de arquivos lido do disco cru (3 min) — slides 15 e 16

| Clique | O que deve aparecer |
|---|---|
| **Dispositivo** → **montar** na partição 1 | o botão vira **montada**; aparece o resumo do volume |
| Painel **Navegação** | `LEIAME.TXT`, o nome longo, `PASTA` |
| Marque **incluir apagados** | aparece `?EGREDO.TXT` marcado como **apagado**: a 1ª letra se perdeu, trocada pela marca `E5` |
| Selecione o `SEGREDO.TXT` → **ver os bytes da entrada de diretorio** | o 1º byte da entrada é `E5`, a marca de apagado da FAT |
| Entre em `PASTA` → selecione `FRAGMENT.BIN` → painel **Clusters** | a cadeia de clusters em mais de um trecho: o arquivo está **fragmentado** |
| Painel **Mapa** → **construir o mapa** | clusters ocupados e livres; os buracos são os `BLOCO*.BIN` apagados |

**Fale:** "Apagar um arquivo na FAT só troca o primeiro byte do nome por `E5` e libera os clusters. O conteúdo
continua no disco até alguém escrever por cima. O `FRAGMENT.BIN` cresceu alternado com outro arquivo, que depois
foi apagado. Por isso ele ficou em pedaços, com buracos entre eles: é a fragmentação do slide."

**Prova de que o dado apagado continua lá (opcional, CLI, ~5 s):**

```powershell
.\build\disco-cli.exe buscar \\.\PhysicalDrive1 --texto=CONFIDENCIAL --particao=1 --max=1
```

O resultado diz `cluster 8: LIVRE ... resto de arquivo apagado?`. Sem `--max=1`, a busca varre os 4 GB inteiros, o que leva
cerca de 5 min. Se o pendrive já esteve em NTFS, ela acha também a sobra do formato antigo perto de 1 GB, porque a
formatação rápida não apaga os dados.

---

## 4. Escrita segura com desfazer — **o teste principal** (4 min) — slides 13, 15 e 16

### 4a. Abrir com escrita

| Clique | O que deve aparecer |
|---|---|
| **Dispositivo** → **fechar alvo** | a janela volta ao estado inicial |
| Marque **liberar escrita** → **abrir** o Kingston → **montar** a partição 1 | o alvo aberto **sem** o aviso de somente leitura |

**Fale:** "Ao abrir para escrita, o programa **trava e desmonta os volumes** desse disco (`FSCTL_LOCK_VOLUME`). Se o
Windows estiver usando o volume, a abertura é recusada. Repare: a letra do pendrive some do Explorer enquanto o
disco está aberto."

### 4b. Gravar 1 byte

| Clique | O que deve aparecer |
|---|---|
| **Hexadecimal** → campo **setor** → digite o setor de teste (ex.: `8060728`) → Enter | o setor, provavelmente zerado |
| Clique no **primeiro byte** (offset 0) | o byte fica selecionado |
| **novo valor (hex)**: `AB` → **alterar** | o byte em destaque, ainda só na memória |
| **gravar no disco** | abre o modal **confirmar gravacao**, com o setor e o byte antes/depois |
| **gravar** | o byte fica `AB`; o painel **Desfazer e proteção** ganha uma anotação **verificada** |

**Fale:** "Antes de escrever, o programa grava o conteúdo **antigo** num registro (write-ahead, o journal do slide).
Esse registro fica em `C:\ProgramData\DiskEditor`, numa pasta que só administradores acessam. Depois ele escreve,
relê o setor do meio físico e confere: daí vem o *verificada*."

### 4c. A proteção recusa estruturas vitais

| Clique | O que deve aparecer |
|---|---|
| **Hexadecimal** → **p1** (início da partição) → avance até a FAT1 (o painel **Desfazer e proteção** lista as faixas protegidas, com **ver**) | o setor da FAT |
| Altere qualquer byte → **gravar no disco** → **gravar** | **GRAVACAO RECUSADA**: a faixa pertence à FAT1 |
| **MBR** → altere um byte da tabela → gravar | recusado: é a tabela de partições |

**Fale:** "Um editor de disco que deixa estragar a FAT por um clique errado é um perigo. As faixas vitais (MBR,
GPT, setor de boot, FAT, MFT) ficam protegidas, e a recusa acontece **antes** de qualquer byte chegar ao disco."

### 4d. Desfazer

| Clique | O que deve aparecer |
|---|---|
| **Desfazer e proteção** → **desfazer a ultima** | o modal **confirmar desfazer**: mostra que o disco hoje está igual ao "depois" |
| **restaurar** | a anotação muda para **desfeita** |
| Volte ao **Hexadecimal**, no mesmo setor | o byte voltou ao valor original |

**Fale:** "Antes de restaurar, o programa confere se o disco ainda está como ele deixou. Se outra coisa tiver
escrito ali depois, restaurar destruiria esse trabalho, e então ele avisa e não restaura."

**Prova de fora (opcional, 20 s):** num PowerShell de administrador,

```powershell
.\build\disco-cli.exe registro \\.\PhysicalDrive1
```

A mesma anotação aparece como desfeita. GUI e CLI usam **o mesmo registro**.

---

## 5. O disco do sistema é intocável (1 min)

| Clique | O que deve aparecer |
|---|---|
| **fechar alvo** → com **liberar escrita** marcado → **abrir** o `PhysicalDrive0` | abre, mas **SOMENTE LEITURA**, com o aviso "disco do sistema" |
| Tente **gravar no disco** qualquer byte | recusado |

**Fale:** "Mesmo pedindo escrita, o disco onde está o Windows nunca abre para escrita. Ler pode; escrever, não."

---

## 6. Concorrência e escalonamento (3 min) — slides 05, 09, 10 e 12

Feche o disco do sistema e reabra o Kingston só para leitura.

| Painel | Clique | O que mostrar |
|---|---|---|
| **Cache** | navegue no Hexadecimal e volte | acertos e faltas, e as molduras ocupadas |
| **Escalonador E/S** | **comparar politicas** | o deslocamento do cabeçote em FCFS, SSTF, SCAN e C-SCAN |
| **Escalonador CPU** | troque **politica** e **quantum** | o Gantt e os tempos médios de espera e retorno |
| **Tarefas** | **gerar carga de leitura** → selecione uma → **suspender** / **retomar** | os estados do PCB mudando ao vivo |
| **Travas** | **provocar impasse (demonstracao)** → **corrigir impasse** | o grafo de alocação com o ciclo, e o ciclo quebrado |
| **Travas** | **montar o cenario** | o banqueiro: a tabela P/T/M e o veredito *seguro* ou *não seguro* |
| **Vetor de eventos** | **demonstracao** | exceção × interrupção, máscara e prioridade |
| **Vetor de eventos** | marque **secao sem interrupcoes (CLI)** → **sinalizar** um evento → **fronteira de instrucao** | o evento fica **pendente** e só é tratado na fronteira, depois da seção |

**Fale (vetor):** "Interrupção não é tratada no meio de uma instrução: fica pendente até a fronteira. Com as
interrupções mascaradas (o CLI do x86), ela espera a seção crítica acabar. É assim que a escrita no disco não é
cortada pela metade."

---

## 7. Outros formatos (opcional, ~1 min por formato)

Para trocar de formato: **feche a GUI** (com o disco aberto para escrita, ela segura a trava do volume) e rode,
como administrador:

```powershell
.\scripts\formatar-pendrive.ps1 -Disco 1 -Modelo Kingston -Formato ntfs-gpt
```

| `-Formato` | O que mostrar na GUI |
|---|---|
| `fat32-mbr` | o roteiro acima (é o formato padrão) |
| `fat32-gpt` | **Partições**: MBR protetor (tipo 0xEE), cabeçalho GPT com CRC32 conferido, **ver o cabecalho primario** e **ver a copia no hexadecimal** (no fim do disco) |
| `ntfs-mbr` | **Navegação**: a raiz lida pela MFT; os metadados `$MFT`, `$Bitmap` e `$LogFile` |
| `ntfs-gpt` | as duas coisas acima juntas: o formato de um Windows moderno |
| `exfat-mbr` | **montar** é recusado com a explicação: exFAT reconhecido, mas não implementado. O programa diz **o que é**, não "erro" |
| `fat16-mbr` | idem, com a explicação de FAT16 |

Ao final, volte ao padrão:

```powershell
.\scripts\formatar-pendrive.ps1 -Disco 1 -Modelo Kingston -Formato fat32-mbr
```

A matriz completa, com 6 formatos e 52 verificações, roda sozinha com `.\scripts\teste-formatos.ps1`. O log fica
em `docs/evidencias/`.

---

## Plano B

| Problema | Saída |
|---|---|
| "acesso negado" ao abrir o disco | a GUI não está como administrador: a barra de estado diz `usuario comum`. Feche e abra com **Executar como administrador** |
| A abertura com escrita é recusada (volume em uso) | feche o Explorer na letra do pendrive e qualquer `disco-cli`, e tente de novo |
| O pendrive mudou de número | `disco-cli discos` e use o número novo |
| O pendrive falhou ou não foi reconhecido | **Arquivo → Abrir imagem...** com uma imagem de `disco-cli criar-imagem demo.img`. Todos os passos de 2 a 4 funcionam igual sobre a imagem, e o registro de desfazer fica ao lado dela |
| Gravou e a GUI travou ou fechou | `disco-cli registro \\.\PhysicalDrive1` e `disco-cli desfazer \\.\PhysicalDrive1 --escrita --id=N`: o registro foi escrito **antes** do disco |
| Pergunta: "e se arrancar o pendrive no meio?" | o registro write-ahead garante o desfazer; a falha foi **simulada** nos testes, não em hardware |
