# DiskEditor

Editor de disco que trabalha **abaixo do sistema de arquivos**. Em vez de pedir
ao Windows "abra o arquivo X", ele pede "me entregue o setor N" e interpreta os
bytes por conta própria: **MBR, GPT, FAT32 e NTFS**.

Trabalho Final de Sistemas Operacionais (CMP.185.0.1), FURB, 2026/2.

- Lê partições (MBR e GPT, com os dois CRC32), navega pastas e arquivos em
  FAT32 e NTFS, mostra os clusters de cada arquivo, o espaço livre e os
  arquivos apagados.
- Edita bytes direto no disco **com segurança**: somente leitura por padrão,
  estruturas vitais protegidas, registro de desfazer gravado **antes** de cada
  escrita e conferência depois.
- Torna executáveis os conceitos da disciplina: cache de setores como memória
  virtual, escalonamento de E/S e de CPU, processos (PCB), deadlock, banqueiro
  e o vetor de interrupções.

Dois programas: **`diskeditor.exe`** (interface gráfica) e **`disco-cli.exe`**
(linha de comando, faz o mesmo que a interface e serve para testes).

---

## Rodar (sem instalar nada)

Os executáveis prontos estão em `bin\`. Eles são **estáticos**: rodam em
qualquer Windows 10 ou 11 sem instalar compilador nem bibliotecas.

```powershell
git clone https://github.com/HenriqueFhr/DiskEditor.git
cd DiskEditor
.\bin\diskeditor.exe          # interface gráfica
.\bin\disco-cli.exe           # linha de comando (lista os comandos)
```

Também dá para abrir a interface com **duplo clique** em `bin\diskeditor.exe`.
Para ler um **disco físico** (pendrive, disco virtual), use **clique direito →
Executar como administrador**.

> Se o projeto for baixado como ZIP pelo site (e não com `git clone`), o Windows
> pode mostrar "O Windows protegeu o computador", porque os executáveis não são
> assinados. Clique em **Mais informações → Executar assim mesmo**.

Nos exemplos abaixo, os executáveis estão em `bin\`. Quem compilar terá os
mesmos em `build\`.

---

## Compilar (opcional)

Só é preciso para alterar o código. Requisitos: **GCC 14 (MinGW-w64)**, **CMake
3.25+** e **Ninja**; a biblioteca de interface já vem no repositório.

```powershell
.\compilar.ps1 -Testar        # compila em build\ e roda os testes
.\compilar.ps1 -Publicar      # compila e atualiza os executáveis prontos de bin\
```

O script acha as ferramentas no `PATH` (ou numa pasta indicada com
`-Ferramentas <pasta>`). Outras opções: `-Alvo diskeditor` (só a GUI),
`-Alvo disco-cli` (só a CLI), `-Limpar` (reconfigura do zero).

---

## Primeiros passos: uma imagem de teste

Para experimentar sem tocar em nenhum disco real, crie uma imagem FAT32 de
64 MiB, construída byte a byte pelo próprio programa:

```powershell
.\bin\disco-cli.exe criar-imagem demo.img --tamanho=64
```

Ela tem de propósito um arquivo fragmentado, um com nome longo, um apagado e
subpastas. Uma imagem **não exige administrador**.

---

## Usar a interface gráfica

```powershell
.\bin\diskeditor.exe demo.img          # abre a imagem, somente leitura
.\bin\diskeditor.exe                   # abre vazia; escolha o alvo no painel Dispositivo
```

**Abrir um alvo (painel Dispositivo)**
- **Imagem:** digite o caminho ou use **procurar...**, e clique em **abrir**.
- **Disco físico** (pendrive, disco virtual VHD): abra o programa com **clique
  direito → Executar como administrador** e clique em **abrir** na linha do
  disco. A barra de estado mostra `administrador` ou `usuario comum`.
- Para **editar**, marque **liberar escrita** **antes** de clicar em abrir. O
  disco do sistema abre sempre somente para leitura.
- Para ver arquivos, clique em **montar** na partição.

**Os painéis** (menu **Paineis**)

| Grupo | Painéis | Para quê |
|---|---|---|
| 1. Dispositivo | Dispositivo, Desfazer e protecao, Cache de setores, Escalonador de E/S | abrir o alvo, o registro de desfazer e as áreas protegidas, o cache e a fila de E/S |
| 2. Particoes | Particoes | MBR/GPT, CRC32, cópia de segurança, alinhamento |
| 3. Arquivos | Navegacao, Clusters do arquivo, Mapa de ocupacao | pastas e arquivos (com **incluir apagados**), clusters e fragmentação, mapa do volume |
| 4. Hexadecimal | Hexadecimal | os bytes de qualquer setor, e a edição |
| 0. Concorrencia | Escalonador de CPU, Tarefas, Travas e impasses, Vetor de eventos | processos, deadlock e banqueiro, interrupções |

**Editar bytes (painel Hexadecimal)**
1. Vá ao setor (campo **setor** + Enter, ou os botões **MBR**, **GPT**, **p1**...).
2. Clique num byte e digite **dois dígitos hexadecimais**; ou clique numa
   **letra da coluna de texto** e digite as **letras**. O campo **novo valor
   (texto)** escreve uma palavra inteira.
3. **Tab** e as setas pulam de byte; **Esc** solta a seleção.
4. As alterações ficam em laranja até **gravar no disco**, que mostra o antes e
   o depois e pede confirmação.
5. Para voltar atrás: painel **Desfazer e protecao** → **desfazer a ultima** →
   **restaurar**. O botão **ver o arquivo do registro** mostra o journal.

A escrita em estruturas vitais (tabela de partições, setor de boot, FAT, MFT,
`$Bitmap`, `$LogFile`) é **recusada** antes de chegar ao disco.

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
& $C cat demo.img "\LEIAME.TXT" --particao=1     # conteúdo de um arquivo
& $C hex demo.img 0 -n 1                          # setor 0 em hexadecimal
& $C livres demo.img --particao=1                # espaço livre (3 representações)
& $C buscar demo.img --texto=Linha --particao=1  # procura texto nos setores
& $C hash demo.img                               # SHA-256 do alvo
```

**Editar e desfazer** (exige `--escrita`; pede confirmação, ou use `--sim`)

```powershell
& $C editar demo.img 3000 0 41 42 43 --escrita    # LBA 3000, offset 0: bytes 41 42 43
& $C registro demo.img                            # o journal e o estado do disco
& $C desfazer demo.img --escrita --id=1           # devolve o conteúdo anterior
& $C gravar demo.img "\LEIAME.TXT" --texto="ola" --particao=1 --escrita
```

**Disco físico** (terminal como administrador)

```powershell
& $C discos                                       # lista os discos (não exige administrador)
& $C particoes \\.\PhysicalDrive1
& $C ls \\.\PhysicalDrive1 --particao=1
```

**Conceitos da disciplina**

```powershell
& $C cpu --comparar                # escalonamento de CPU: Gantt e médias
& $C travas                        # deadlock real, grafo e condições de Coffman
& $C travas --prevencao            # o mesmo, com prevenção
& $C banqueiro                     # estado seguro e sequência segura
& $C eventos --demonstrar          # vetor de interrupções
& $C tarefas demo.img --particao=1 --comparar   # monotarefa x multitarefa
& $C bench demo.img --particao=1   # políticas de cache e de escalonamento de E/S
& $C didatico --ementa             # cada conceito, o código e o comando que o mede
```

Opções aceitas por todos: `--escrita`, `--particao=N`, `--cache=N`,
`--substituicao=NOME`, `--escalonador=NOME`, `--quantum=N`, `--didatico`.

---

## Segurança

> Editar o disco cru pode corromper o sistema de arquivos. Edite **imagens**,
> **discos virtuais** ou **pendrives de teste**. Nunca o `C:`.

1. **Somente leitura por padrão.**
2. **O disco do sistema nunca abre para escrita**, conferido pela identidade do
   disco, não pelo nome.
3. **Estruturas vitais protegidas** (leitura sim, escrita não).
4. **Registro de desfazer gravado antes da escrita** (write-ahead). Numa imagem,
   fica ao lado dela (`demo.img.desfazer.txt`); num disco físico, em
   `C:\ProgramData\DiskEditor`, numa pasta que só administradores acessam. Não
   abra essa pasta no Explorer com "Continuar": isso dá acesso ao seu usuário,
   e o programa passa a recusar a escrita.
5. **Releitura depois de gravar.**
6. **Trava do volume:** para escrever num pendrive, os volumes dele são travados
   e desmontados enquanto o disco está aberto.

---

## Testes

```powershell
.\compilar.ps1 -Testar
```

437 casos em 22 executáveis, sem framework externo. FAT32 e NTFS são fabricados
byte a byte nos testes, e um fuzzer muta 3000 imagens.

Em `scripts\`, os testes em hardware real (exigem administrador):

| Script | O que faz |
|---|---|
| `teste-alvo-fisico.ps1` | cria um VHD, formata pelo Windows e roda o ciclo completo |
| `teste-gui-disco-fisico.ps1 -Disco N -Modelo X` | a escrita da interface num disco físico |
| `teste-formatos.ps1 -Disco N -Modelo X` | **apaga o pendrive** e testa 6 formatos |
| `formatar-pendrive.ps1 -Disco N -Modelo X -Formato ntfs-gpt` | **apaga o pendrive** e deixa num formato, com arquivos de exemplo |
| `preparar-demonstracao.ps1 -Disco N -Modelo X` | **apaga o pendrive** e cria dois VHDs: FAT32/MBR, NTFS/MBR e NTFS/GPT |

Os scripts que apagam recusam um disco que não seja USB, que seja o do sistema
ou cujo modelo não contenha o nome passado em `-Modelo`. Confira o número com
`disco-cli discos`.

---

## Estrutura

```
bin/               os executáveis prontos (diskeditor.exe e disco-cli.exe)
src/nucleo/        camada 0  tarefas, travas, banqueiro, escalonador de CPU, eventos, SHA-256
src/dispositivo/   camada 1  imagem, disco físico, cache, escalonador de E/S, desfazer
src/particao/      camada 2  MBR, GPT
src/arquivos/      camada 3  FAT32, NTFS, superbloco ext4
src/cli/           camada 4  linha de comando
src/ui/            camada 4  interface gráfica (painéis, sessão)
src/didatico/      base que liga conceito ↔ código ↔ medida
include/disco/     as interfaces de cada camada
tests/             testes automatizados
scripts/           testes em hardware real
external/imgui/    biblioteca de interface gráfica (Dear ImGui, MIT, com a licença)
docs/ARQUITETURA.md  camadas, regras e contratos do código
```
