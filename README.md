# DiskEditor

Ferramenta que acessa o disco **abaixo do sistema de arquivos**. Em vez de pedir
ao sistema operacional "abra o arquivo X", ela pede "entregue o setor N" e
interpreta os bytes por conta própria — reimplementando em espaço de usuário o
trabalho que o driver de sistema de arquivos do núcleo faz internamente.

**Trabalho Final — Sistemas Operacionais (CMP.185.0.1) — 2026/2**
Universidade Regional de Blumenau — FURB · Prof. Danton Cavalcanti Franco Junior

---

## O que ela faz

- **Mapeia o disco**: tabela de partições MBR e GPT, com validação dos dois CRC32
  da GPT e comparação com a cópia de segurança; ocupação de cada volume.
- **Navega por caminhos** lendo as estruturas do sistema de arquivos direto do
  disco, em **FAT32** e **NTFS**, sem usar a API de arquivos do Windows.
- **Mostra os clusters** de cada arquivo, em ordem, com o LBA correspondente, as
  descontinuidades e o desperdício do último cluster.
- **Mostra o hexadecimal** de qualquer setor, cluster ou arquivo.
- **Edita bytes** direto no disco, com registro de desfazer, faixas protegidas,
  confirmação e verificação após gravar.
- **Torna executável** boa parte da ementa da disciplina — cache com políticas de
  substituição, escalonamento de E/S, processos e tarefas, produtor/consumidor,
  deadlock e banqueiro — medindo os números em vez de apenas descrevê-los.

Nenhuma biblioteca externa além da biblioteca de interface gráfica. Nenhuma ferramenta de terceiros é
invocada: até a imagem de teste é construída byte a byte pelo próprio projeto.

## Compilar

O toolchain é **portátil** e não é instalado no sistema: GCC 14, CMake, Ninja e
GDB ficam em `C:\Users\henri\devtools`. Para remover, apague a pasta.

```powershell
.\compilar.ps1                      # tudo
.\compilar.ps1 -Alvo disco-cli      # só a linha de comando
.\compilar.ps1 -Alvo teste_ntfs     # um teste
.\compilar.ps1 -Testar              # compila e roda os testes
.\compilar.ps1 -Limpar              # reconfigura do zero
```

Saem dois executáveis **estaticamente ligados**, que rodam em qualquer Windows
sem instalar nada:

| Executável | O que é |
|---|---|
| `build\diskeditor.exe` | Interface gráfica, com painéis ancoráveis |
| `build\disco-cli.exe` | Linha de comando — faz tudo o que a interface faz, e serve para teste e para copiar resultados |

## Começar

```powershell
# cria uma imagem FAT32 de demonstração, byte a byte
.\build\disco-cli.exe criar-imagem demo.img --tamanho=64

.\build\disco-cli.exe particoes demo.img
.\build\disco-cli.exe ls        demo.img --particao=1 --apagados
.\build\disco-cli.exe clusters  demo.img "\RELATORI.TXT" --particao=1
.\build\disco-cli.exe livres    demo.img --particao=1

# a interface gráfica abre direto num alvo
.\build\diskeditor.exe demo.img
```

A imagem de demonstração tem, de propósito: um arquivo **fragmentado** em 12
clusters, um com **nome longo**, um **apagado**, e subdiretórios em dois níveis.

## Comandos

### Dispositivo e partições

| Comando | O que faz |
|---|---|
| `discos` | Lista os discos físicos e a geometria de cada um. **Não exige administrador.** |
| `info <alvo>` | Geometria e identificação de um alvo. |
| `hex <alvo> <lba> [-n N]` | Hexdump de um ou mais setores. |
| `particoes <alvo> [--detalhe]` | MBR e GPT, com os CRC32, a cópia de segurança, as lacunas e o alinhamento de 1 MiB. |

### Sistema de arquivos

| Comando | O que faz |
|---|---|
| `volume <alvo>` | Resumo do volume e o setor de boot campo a campo. |
| `ls <alvo> [caminho] [--apagados]` | Lista um diretório lido do disco cru. |
| `cat <alvo> <caminho> [--hex]` | Conteúdo de um arquivo, seguindo a alocação. |
| `clusters <alvo> <caminho>` | Cluster / LBA / offset, fragmentação e slack. |
| `alocacao <alvo> <caminho>` | Os três esquemas dos slides sobre a estrutura real. |
| `slack <alvo> <caminho>` | Fragmentação interna, com hexdump dos bytes desperdiçados. |
| `dono <alvo> <cluster>` | De qual arquivo é um cluster (a pergunta inversa). |
| `livres <alvo>` | Espaço livre nas três representações dos slides. |
| `mapa <alvo>` | Mapa de ocupação de clusters. |
| `metadados <alvo>` | Os arquivos do próprio sistema de arquivos (`$MFT`, `$Bitmap`, FAT1...). |

### Edição

| Comando | O que faz |
|---|---|
| `criar-imagem <saida> [--tamanho=MiB]` | Gera uma imagem FAT32 válida byte a byte. |
| `editar <alvo> <lba> <offset> <hex>` | Edita bytes de um setor. **Exige `--escrita`.** |
| `desfazer <alvo> [--tudo\|--id=N]` | Desfaz uma escrita, restaurando os bytes originais. |
| `registro <alvo>` | Lista as anotações do registro de desfazer. |

### Conceitos da disciplina, medidos

| Comando | O que faz |
|---|---|
| `bench <alvo>` | O experimento: políticas de substituição sobre a mesma sequência de referências, curva de faltas × molduras, e as nove políticas de escalonamento de E/S. |
| `tarefas <alvo> [--comparar]` | Varredura real com PCB, estados, transições e ocupação do pool; `--comparar` roda o mesmo trabalho em monotarefa e multitarefa. |
| `travas [--prevencao] [--grafo]` | Provoca um impasse real, mostra o grafo de alocação e as quatro condições de Coffman, e corrige. Com `--prevencao`, o impasse não ocorre. |
| `banqueiro` | Tabela P/T/M, estados seguro e não seguro, e a sequência segura. |
| `didatico [id] [--unidade=N]` | Liga cada conceito dos slides à estrutura real e ao comando que o demonstra. |

Opções aceitas por todos os comandos: `--escrita`, `--particao=N`, `--cache=N`,
`--substituicao=NOME`, `--escalonador=NOME`, `--quantum=N`, `--didatico`.

## Privilégio de administrador

A **enumeração** de discos e a consulta de geometria **não** são privilegiadas —
`discos` funciona com usuário comum. **Ler os setores** de um disco físico é, e
sem elevação o Windows devolve `ERROR_ACCESS_DENIED`.

O programa **não** pede elevação ao abrir, de propósito: a maior parte dele não
precisa, e um programa que escreve em setor cru não deve rodar elevado por
padrão. Para ler o disco físico, abra um terminal como administrador.

## Segurança da escrita

> **Editar o disco cru pode corromper o sistema de arquivos ou impedir o Windows
> de iniciar.** Faça edições apenas em arquivos de imagem, discos virtuais
> VHD/VHDX ou pendrives descartáveis. **Nunca no `C:`.**

As regras são aplicadas pela camada de dispositivo, não pela interface:

1. **Somente leitura por padrão** — a escrita exige `--escrita`.
2. **O disco do sistema é sempre somente leitura**, mesmo que a escrita seja
   pedida. O programa recusa antes de abrir.
3. **Faixas vitais protegidas** — tabela de partições, FAT, MFT, `$Bitmap` e
   setor de boot. A escrita nelas é recusada pela camada 1.
4. **Registro de desfazer** — o conteúdo anterior é guardado antes de gravar, em
   arquivo, ao lado do alvo. É a mesma técnica de *journaling* que o programa
   inspeciona no `$LogFile`.
5. **Verificação após gravar** — o setor é relido e comparado.

Verificado: criar imagem, editar, e `desfazer --tudo` devolve a imagem com
**SHA-256 idêntico** ao original.

## Estrutura

```
include/disco/     contratos: as interfaces de cada camada
src/nucleo/        camada 0  tarefas, travas, banqueiro, interpretação de bytes
src/dispositivo/   camada 1  imagem, disco físico, cache, escalonador, desfazer
src/particao/      camada 2  MBR, GPT
src/arquivos/      camada 3  FAT32, NTFS
src/didatico/      base que liga conceito do slide ↔ estrutura real ↔ medida
src/cli/           camada 4  linha de comando
src/ui/            camada 4  interface gráfica
tests/             240 casos de teste
docs/              ARQUITETURA.md (o contrato) e ementa/ (os 17 slides mapeados)
external/          única dependência externa (interface gráfica)
```

A arquitetura, as regras e a divisão em camadas estão em
[`docs/ARQUITETURA.md`](docs/ARQUITETURA.md). O documento do projeto, com o
vínculo ao plano de ensino, está em
[`PROJETO_DISKEDITOR.md`](PROJETO_DISKEDITOR.md).

## Testes

```powershell
.\compilar.ps1 -Testar
```

240 casos, sem framework externo. As estruturas de disco são fabricadas byte a
byte nos próprios testes — inclusive um volume NTFS mínimo mas válido, com
*fixup* aplicado, já que o `C:` exige administrador e não serve de alvo de teste.
