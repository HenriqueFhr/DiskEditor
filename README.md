# DiskEditor

**Trabalho Final — Sistemas Operacionais (CMP.185.0.1) — 2026/2**
Universidade Regional de Blumenau — FURB
Prof. Danton Cavalcanti Franco Junior

---

## 1. O que é

O DiskEditor acessa o disco **abaixo do sistema de arquivos**: em vez de pedir
ao sistema operacional "abra o arquivo X", ele pede "entregue o setor N" e
interpreta os bytes por conta própria — MBR, GPT, FAT32, NTFS — reimplementando
em espaço de usuário o trabalho que o driver de sistema de arquivos do núcleo
faz internamente.

Escrito em **C++20**, com interface gráfica de painéis dockáveis (Dear ImGui,
no modelo do ImHex) e uma interface de linha de comando que exercita a mesma
lógica sem abrir janela. A única dependência externa é o próprio Dear ImGui,
vendorizada no repositório; nenhuma biblioteca de sistema de arquivos de
terceiros é usada.

Para o propósito acadêmico do trabalho — o que mudou, a cobertura da ementa e
as decisões de arquitetura — ver `PROJETO_DISKEDITOR.md` e
`docs/ARQUITETURA.md`. Este documento é só o "como rodar".

---

## 2. Como compilar

O projeto usa um toolchain **portátil**, instalado em `C:\Users\henri\devtools`
(GCC 14.2.0 MinGW-w64 UCRT, CMake, Ninja, GDB), **sem privilégio de
administrador e sem instalar nada no sistema**. Para remover o toolchain,
basta apagar essa pasta; nada fica registrado fora dela.

Compila-se com o script `compilar.ps1`, na raiz do repositório:

```powershell
.\compilar.ps1                      # compila tudo em build\
.\compilar.ps1 -Alvo disco          # só a biblioteca (camadas 0 a 3)
.\compilar.ps1 -Alvo teste_bytes    # um executável de teste só
.\compilar.ps1 -Pasta build-ntfs    # usa uma pasta de build separada
.\compilar.ps1 -Testar              # compila e roda todos os testes (ctest)
.\compilar.ps1 -Limpar              # reconfigura do zero
```

O executável final é **ligado estaticamente**: roda em qualquer Windows, sem
precisar instalar o compilador nem DLLs de tempo de execução.

Se `external/imgui` não estiver presente, a biblioteca e a linha de comando
compilam normalmente; só a interface gráfica (`diskeditor.exe`) fica de fora,
com um aviso do CMake.

---

## 3. Como executar

Dois executáveis saem da compilação:

| Executável | O que é |
|---|---|
| `build\disco-cli.exe` | Interface de linha de comando. Funciona em qualquer máquina, inclusive sem placa de vídeo, e é a forma de testar e demonstrar o projeto. |
| `build\diskeditor.exe` | Interface gráfica, com painéis dockáveis. Só é gerado se `external/imgui` estiver presente. |

Exemplo:

```powershell
.\build\disco-cli.exe discos
.\build\disco-cli.exe info \\.\PhysicalDrive0
.\build\disco-cli.exe hex \\.\PhysicalDrive0 0 -n 1
```

### Comandos já disponíveis na CLI

| Comando | Função |
|---|---|
| `discos` | Lista os discos físicos do computador e a geometria de cada um (modelo, tamanho, setor lógico/físico). Não exige administrador. |
| `info <alvo>` | Geometria e identificação de um alvo (disco físico ou arquivo de imagem). |
| `hex <alvo> <lba> [-n quantidade]` | Hexdump de um ou mais setores. |

`<alvo>` é um caminho `\\.\PhysicalDriveN` (disco físico do Windows) ou o
caminho de um arquivo de imagem (`.img`, `.vhd`). Ler setores de um disco
físico **exige executar como administrador** — sem elevação, a abertura falha
com `ERROR_ACCESS_DENIED`. A enumeração em `discos` funciona sem elevação.

Os demais comandos descritos em `PROJETO_DISKEDITOR.md` (`particoes`, `mapa`,
navegação em FAT32/NTFS, edição) estão em desenvolvimento; a lista acima é a
que já existe no código hoje.

---

## 4. Estrutura de diretórios

```
include/disco/          cabeçalhos públicos (o contrato entre camadas)
src/
  nucleo/                camada 0 — bytes, gerenciador de tarefas, travas, banqueiro
  dispositivo/           camada 1 — imagem, disco físico Windows, cache, escalonador, undo
  particao/              camada 2 — MBR, GPT
  arquivos/              camada 3 — interface comum, FAT32, NTFS
  didatico/              modo didático (conceito ao lado do número medido)
  ui/                    camada 4 — painéis ImGui (diskeditor.exe)
  cli/                   camada 4 — comandos da linha de comando (disco-cli.exe)
tests/                   um executável de teste por arquivo teste_*.cpp
external/imgui/          Dear ImGui vendorizado (única dependência externa)
docs/
  ARQUITETURA.md          decisões de arquitetura e regras de desenvolvimento
  ementa/                 levantamento dos tópicos do plano de ensino
PROJETO_DISKEDITOR.md     documento do projeto (o que o professor lê)
compilar.ps1              script de build com o toolchain portátil
```

Um arquivo `.cpp` novo dentro de `src/<módulo>/` entra na compilação
automaticamente (`GLOB_RECURSE CONFIGURE_DEPENDS`); não é preciso editar o
`CMakeLists.txt`. O mesmo vale para um `tests/teste_*.cpp` novo, que vira um
executável de teste por si só.

---

## 5. Segurança: escrita em disco

O DiskEditor lê e, eventualmente, **grava** diretamente em setores de disco.
Isso pode corromper um sistema de arquivos ou impedir o Windows de iniciar.
Regras aplicadas pelo próprio programa, na camada de dispositivo:

- **Somente leitura por padrão.** A escrita exige liberação explícita
  (`--escrita`).
- **O disco do sistema é sempre somente leitura.** O programa identifica qual
  disco contém o volume de boot e nunca libera escrita nele; o próprio Windows
  também recusa escrita direta em setores de um volume montado.
- **Faixas vitais protegidas**, declaradas por cada sistema de arquivos
  (tabela de partições, FAT, MFT, `$Bitmap`, setor de boot): a camada de
  dispositivo recusa escrita nelas, mesmo que solicitada.
- **Registro de desfazer** antes de cada escrita, com o conteúdo original, e
  **verificação** por releitura depois de gravar.

**Toda edição real deve ser feita em arquivos de imagem, discos virtuais
(VHD/VHDX) ou pendrives descartáveis — nunca no disco do sistema.** Os
detalhes completos estão em `docs/ARQUITETURA.md`, seção 6.

---

## 6. Referências

- `PROJETO_DISKEDITOR.md` — o documento do projeto: o que mudou, os conceitos,
  requisitos, cronograma.
- `docs/ARQUITETURA.md` — as decisões de arquitetura e as regras de
  desenvolvimento.
- `docs/ementa/` — o levantamento completo dos tópicos do plano de ensino e
  onde cada um aparece no código.
