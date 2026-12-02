# DiskEditor

Editor de disco que trabalha **abaixo do sistema de arquivos**. Em vez de pedir
ao Windows "abra o arquivo X", ele pede "me entregue o setor N" e interpreta os
bytes por conta prÃ³pria: **MBR, GPT, FAT32 e NTFS**.

Trabalho Final de Sistemas Operacionais (CMP.185.0.1), FURB, 2026/2.

- LÃª partiÃ§Ãµes (MBR e GPT, com os dois CRC32), navega pastas e arquivos em
  FAT32 e NTFS, mostra os clusters de cada arquivo, o espaÃ§o livre e os
  arquivos apagados.
- Edita bytes direto no disco **com seguranÃ§a**: somente leitura por padrÃ£o,
  estruturas vitais protegidas, registro de desfazer gravado **antes** de cada
  escrita e conferÃªncia depois.
- Torna executÃ¡veis os conceitos da disciplina: cache de setores como memÃ³ria
  virtual, escalonamento de E/S e de CPU, processos (PCB), deadlock, banqueiro
  e o vetor de interrupÃ§Ãµes.

Dois programas: **`diskeditor.exe`** (interface grÃ¡fica) e **`disco-cli.exe`**
(linha de comando, faz o mesmo que a interface e serve para testes).

---

## Rodar (sem instalar nada)

Os executÃ¡veis prontos estÃ£o em `bin\`. Eles sÃ£o **estÃ¡ticos**: rodam em
qualquer Windows 10 ou 11 sem instalar compilador nem bibliotecas.

```powershell
git clone https://github.com/HenriqueFhr/DiskEditor.git
cd DiskEditor
.\bin\diskeditor.exe          # interface grÃ¡fica
.\bin\disco-cli.exe           # linha de comando (lista os comandos)
```

TambÃ©m dÃ¡ para abrir a interface com **duplo clique** em `bin\diskeditor.exe`.
Para ler um **disco fÃ­sico** (pendrive, disco virtual), use **clique direito â†’
Executar como administrador**.

> Se o projeto for baixado como ZIP pelo site (e nÃ£o com `git clone`), o Windows
> pode mostrar "O Windows protegeu o computador", porque os executÃ¡veis nÃ£o sÃ£o
> assinados. Clique em **Mais informaÃ§Ãµes â†’ Executar assim mesmo**.

Nos exemplos abaixo, os executÃ¡veis estÃ£o em `bin\`. Quem compilar terÃ¡ os
mesmos em `build\`.

---

## Compilar (opcional)

SÃ³ Ã© preciso para alterar o cÃ³digo. Requisitos: **GCC 14 (MinGW-w64)**, **CMake
3.25+** e **Ninja**; a biblioteca de interface jÃ¡ vem no repositÃ³rio.

```powershell
.\compilar.ps1 -Testar        # compila em build\ e roda os testes
.\compilar.ps1 -Publicar      # compila e atualiza os executÃ¡veis prontos de bin\
```

O script acha as ferramentas no `PATH` (ou numa pasta indicada com
`-Ferramentas <pasta>`). Outras opÃ§Ãµes: `-Alvo diskeditor` (sÃ³ a GUI),
`-Alvo disco-cli` (sÃ³ a CLI), `-Limpar` (reconfigura do zero).

---

## Primeiros passos: uma imagem de teste

Para experimentar sem tocar em nenhum disco real, crie uma imagem FAT32 de
64 MiB, construÃ­da byte a byte pelo prÃ³prio programa:

```powershell
.\bin\disco-cli.exe criar-imagem demo.img --tamanho=64
```

Ela tem de propÃ³sito um arquivo fragmentado, um com nome longo, um apagado e
subpastas. Uma imagem **nÃ£o exige administrador**.

---

## Usar a interface grÃ¡fica

```powershell
.\bin\diskeditor.exe demo.img          # abre a imagem, somente leitura
.\bin\diskeditor.exe                   # abre vazia; escolha o alvo no painel Dispositivo
```

**Abrir um alvo (painel Dispositivo)**
- **Imagem:** digite o caminho ou use **procurar...**, e clique em **abrir**.
- **Disco fÃ­sico** (pendrive, disco virtual VHD): abra o programa com **clique
  direito â†’ Executar como administrador** e clique em **abrir** na linha do
  disco. A barra de estado mostra `administrador` ou `usuario comum`.
- Para **editar**, marque **liberar escrita** **antes** de clicar em abrir. O
  disco do sistema abre sempre somente para leitura.
- Para ver arquivos, clique em **montar** na partiÃ§Ã£o.

**Os painÃ©is** (menu **Paineis**)

| Grupo | PainÃ©is | Para quÃª |
|---|---|---|
| 1. Dispositivo | Dispositivo, Desfazer e protecao, Cache de setores, Escalonador de E/S | abrir o alvo, o registro de desfazer e as Ã¡reas protegidas, o cache e a fila de E/S |
| 2. Particoes | Particoes | MBR/GPT, CRC32, cÃ³pia de seguranÃ§a, alinhamento |
| 3. Arquivos | Navegacao, Clusters do arquivo, Mapa de ocupacao | pastas e arquivos (com **incluir apagados**), clusters e fragmentaÃ§Ã£o, mapa do volume |
| 4. Hexadecimal | Hexadecimal | os bytes de qualquer setor, e a ediÃ§Ã£o |
| 0. Concorrencia | Escalonador de CPU, Tarefas, Travas e impasses, Vetor de eventos | processos, deadlock e banqueiro, interrupÃ§Ãµes |

**Editar bytes (painel Hexadecimal)**
1. VÃ¡ ao setor (campo **setor** + Enter, ou os botÃµes **MBR**, **GPT**, **p1**...).
2. Clique num byte e digite **dois dÃ­gitos hexadecimais**; ou clique numa
   **letra da coluna de texto** e digite as **letras**. O campo **novo valor
   (texto)** escreve uma palavra inteira.
3. **Tab** e as setas pulam de byte; **Esc** solta a seleÃ§Ã£o.
4. As alteraÃ§Ãµes ficam em laranja atÃ© **gravar no disco**, que mostra o antes e
   o depois e pede confirmaÃ§Ã£o.
5. Para voltar atrÃ¡s: painel **Desfazer e protecao** â†’ **desfazer a ultima** â†’
   **restaurar**. O botÃ£o **ver o arquivo do registro** mostra o journal.

A escrita em estruturas vitais (tabela de partiÃ§Ãµes, setor de boot, FAT, MFT,
`$Bitmap`, `$LogFile`) Ã© **recusada** antes de chegar ao disco.

---

## Usar a linha de comando

```powershell
$C = ".\bin\disco-cli.exe"
& $C                                   # lista todos os comandos
```

**Ler**

```powershell
& $C particoes demo.img                          # MBR/GPT, lacunas, alinhamento
& $C ls demo.img --particao=1 --apagados         # pasta raiz, com os apagados
& $C clusters demo.img "\RELATORI.TXT" --particao=1   # clusters, LBA, fragmentos
& $C cat demo.img "\LEIAME.TXT" --particao=1     # conteÃºdo de um arquivo
& $C hex demo.img 0 -n 1                          # setor 0 em hexadecimal
& $C livres demo.img --particao=1                # espaÃ§o livre (3 representaÃ§Ãµes)
& $C buscar demo.img --texto=Linha --particao=1  # procura texto nos setores
& $C hash demo.img                               # SHA-256 do alvo
```

**Editar e desfazer** (exige `--escrita`; pede confirmaÃ§Ã£o, ou use `--sim`)

```powershell
& $C editar demo.img 3000 0 41 42 43 --escrita    # LBA 3000, offset 0: bytes 41 42 43
& $C registro demo.img                            # o journal e o estado do disco
& $C desfazer demo.img --escrita --id=1           # devolve o conteÃºdo anterior
& $C gravar demo.img "\LEIAME.TXT" --texto="ola" --particao=1 --escrita
```

**Disco fÃ­sico** (terminal como administrador)

```powershell
& $C discos                                       # lista os discos (nÃ£o exige administrador)
& $C particoes \\.\PhysicalDrive1
& $C ls \\.\PhysicalDrive1 --particao=1
```

**Conceitos da disciplina**

```powershell
& $C cpu --comparar                # escalonamento de CPU: Gantt e mÃ©dias
& $C travas                        # deadlock real, grafo e condiÃ§Ãµes de Coffman
& $C travas --prevencao            # o mesmo, com prevenÃ§Ã£o
& $C banqueiro                     # estado seguro e sequÃªncia segura
& $C eventos --demonstrar          # vetor de interrupÃ§Ãµes
& $C tarefas demo.img --particao=1 --comparar   # monotarefa x multitarefa
& $C bench demo.img --particao=1   # polÃ­ticas de cache e de escalonamento de E/S
& $C didatico --ementa             # cada conceito, o cÃ³digo e o comando que o mede
```

OpÃ§Ãµes aceitas por todos: `--escrita`, `--particao=N`, `--cache=N`,
`--substituicao=NOME`, `--escalonador=NOME`, `--quantum=N`, `--didatico`.

---

## SeguranÃ§a

> Editar o disco cru pode corromper o sistema de arquivos. Edite **imagens**,
> **discos virtuais** ou **pendrives de teste**. Nunca o `C:`.

1. **Somente leitura por padrÃ£o.**
2. **O disco do sistema nunca abre para escrita**, conferido pela identidade do
   disco, nÃ£o pelo nome.
3. **Estruturas vitais protegidas** (leitura sim, escrita nÃ£o).
4. **Registro de desfazer gravado antes da escrita** (write-ahead). Numa imagem,
   fica ao lado dela (`demo.img.desfazer.txt`); num disco fÃ­sico, em
   `C:\ProgramData\DiskEditor`, numa pasta que sÃ³ administradores acessam. NÃ£o
   abra essa pasta no Explorer com "Continuar": isso dÃ¡ acesso ao seu usuÃ¡rio,
   e o programa passa a recusar a escrita.
5. **Releitura depois de gravar.**
6. **Trava do volume:** para escrever num pendrive, os volumes dele sÃ£o travados
   e desmontados enquanto o disco estÃ¡ aberto.

---

## Testes

```powershell
.\compilar.ps1 -Testar
```

437 casos em 22 executÃ¡veis, sem framework externo. FAT32 e NTFS sÃ£o fabricados
byte a byte nos testes, e um fuzzer muta 3000 imagens.

Em `scripts\`, os testes em hardware real (exigem administrador):

| Script | O que faz |
|---|---|
| `teste-alvo-fisico.ps1` | cria um VHD, formata pelo Windows e roda o ciclo completo |
| `teste-gui-disco-fisico.ps1 -Disco N -Modelo X` | a escrita da interface num disco fÃ­sico |
| `teste-formatos.ps1 -Disco N -Modelo X` | **apaga o pendrive** e testa 6 formatos |
| `formatar-pendrive.ps1 -Disco N -Modelo X -Formato ntfs-gpt` | **apaga o pendrive** e deixa num formato, com arquivos de exemplo |
| `preparar-demonstracao.ps1 -Disco N -Modelo X` | **apaga o pendrive** e cria dois VHDs: FAT32/MBR, NTFS/MBR e NTFS/GPT |

Os scripts que apagam recusam um disco que nÃ£o seja USB, que seja o do sistema
ou cujo modelo nÃ£o contenha o nome passado em `-Modelo`. Confira o nÃºmero com
`disco-cli discos`.

---

## Estrutura

```
bin/               os executáveis prontos (diskeditor.exe e disco-cli.exe)
src/nucleo/        camada 0  tarefas, travas, banqueiro, escalonador de CPU, eventos, SHA-256
src/dispositivo/   camada 1  imagem, disco fÃ­sico, cache, escalonador de E/S, desfazer
src/particao/      camada 2  MBR, GPT
src/arquivos/      camada 3  FAT32, NTFS, superbloco ext4
src/cli/           camada 4  linha de comando
src/ui/            camada 4  interface grÃ¡fica (painÃ©is, sessÃ£o)
src/didatico/      base que liga conceito â†” cÃ³digo â†” medida
include/disco/     as interfaces de cada camada
tests/             testes automatizados
scripts/           testes em hardware real
external/imgui/    biblioteca de interface grÃ¡fica (Dear ImGui, MIT, com a licenÃ§a)
docs/ARQUITETURA.md  camadas, regras e contratos do cÃ³digo
```
