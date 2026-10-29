# Ponto de retomada — 29/10/2026

Trabalho pausado por limite de uso. Este arquivo diz exatamente onde paramos e
o que fazer a seguir. Para retomar, basta pedir: **"continue de `docs/RETOMAR.md`"**.

---

## 1. Decisões já tomadas (não reabrir)

- **C++20**, GCC 14 portátil em `C:\Users\henri\devtools` (não instalado no
  sistema; para remover, apagar a pasta). Compila com `.\compilar.ps1`.
- **Dear ImGui 1.92.9b, branch `docking`**, em `external/imgui` — única
  dependência externa. Backends Win32 + OpenGL 3 (sem GLFW).
- **Ancoragem ligada, multi-viewport desligado** (ver comentário no topo de
  `src/ui/aplicativo.cpp`).
- **Ligação estática**: o trabalho é entregue como um `.exe` único.
- **Identificadores e comentários em português**; sem acentuação dentro de
  código C++, com acentuação nos arquivos Markdown.
- O protótipo em Python foi **abandonado** (fica em
  `..\diskeditor_backup_v1\`, apenas como referência de lógica).
- Contrato completo em **`docs/ARQUITETURA.md`** — camadas, regras invioláveis,
  propriedade de arquivos, convenções, vínculo com a ementa.
- Levantamento da ementa (~190 tópicos dos 17 PDFs) em
  **`docs/ementa/topicos-01-10.md`** e **`topicos-11-17.md`**.

## 2. Verificado funcionando

| O que | Como foi comprovado |
|---|---|
| Toolchain | GCC 14.2, CMake, Ninja 1.12.1, GDB 15.2 |
| Camada 0 (bytes, CRC32, GUID, UTF-16, datas) | `teste_bytes` — 8 casos passando |
| Camada 1 (imagem + disco físico) | `disco-cli info` e `hex` sobre imagem |
| Enumeração do disco real | `disco-cli discos` → `\\.\PhysicalDrive0`, WD SN740, 238,47 GiB, setor 512/4096, marcado como disco do sistema |
| Operação privilegiada | sem elevação, `ERROR_ACCESS_DENIED` com mensagem explicativa, código de saída 2 |
| Executável estático | roda sem DLL do MinGW no PATH |

## 3. Estado de cada módulo

| Módulo | Estado |
|---|---|
| Infraestrutura, camada 0, camada 1 | **pronto e testado** (commit `f0e6642`) |
| Documentação (`PROJETO_DISKEDITOR.md`, `README.md`) | **pronto** |
| Casca da GUI (`src/ui/aplicativo.cpp`, `sessao.cpp`) | **escrita, ainda não compilada com sucesso** — ver item 4.1 |
| Dispositivo (cache, escalonador, desfazer, pilha) | parcial no disco, agente interrompido |
| Partições (MBR, GPT) | parcial no disco, agente interrompido |
| FAT32 | cabeçalho pronto, fontes parciais |
| NTFS | cabeçalho pronto, fontes parciais |
| Concorrência (tarefas, travas, banqueiro) | **não começado** no disco |
| Painéis da GUI | **não começados** |
| Modo didático | **não começado** |

Tudo o que está no disco foi commitado, inclusive o parcial — nada se perdeu.

## 4. Próximos passos, em ordem

### 4.1 Primeiro de tudo: fechar o que ficou pela metade
Os cinco agentes de desenvolvimento foram interrompidos no meio. Antes de
qualquer coisa nova, **conferir arquivo por arquivo o que está completo** e
terminar o que falta. Verificar com:

```powershell
.\compilar.ps1 -Alvo disco          # a biblioteca precisa compilar
.\compilar.ps1 -Testar              # os testes existentes precisam passar
```

Uma correção já identificada e **já aplicada**: `GerenciadorDeTarefas` e
`GerenciadorDeTravas` passaram a ter dois construtores em vez de
`Config config = {}`, porque o GCC não aceita `{}` como argumento padrão de um
agregado aninhado enquanto a classe externa está incompleta. Quem implementar
esses dois precisa definir **as duas** sobrecargas.

### 4.2 Ordem de conclusão
1. **Concorrência** (`src/nucleo/gerenciador_tarefas.cpp`, `gerenciador_travas.cpp`,
   `banqueiro.cpp`) — é o que falta para a GUI linkar, porque a `Sessao` tem um
   `GerenciadorDeTarefas` e um `GerenciadorDeTravas` por valor.
2. **Dispositivo** — terminar cache, escalonador, desfazer e `montarPilha`.
3. **Partições** — MBR com cadeia estendida, GPT com os dois CRC32 e a cópia.
4. **FAT32** — inclusive a fábrica de imagem de teste, que é a base dos testes
   de todos os outros módulos.
5. **NTFS** — na ordem de prioridade do item 6.
6. **Painéis da GUI** — um arquivo por painel em `src/ui/`, registrando-se com
   `RegistraPainel<T>`; a casca já desenha tudo o que estiver registrado.
   Painéis previstos: discos e geometria; partições (MBR/GPT campo a campo);
   navegação em árvore; clusters de um arquivo (tabela cluster/LBA/offset);
   editor hexadecimal; mapa de ocupação; métricas do cache; métricas do
   escalonador; tarefas e estados; travas e grafo de impasse; modo didático.
7. **Comandos da CLI** em `src/cli/` — `abrirAlvo` e `montarDaLinhaDeComando`
   estão declarados em `include/disco/cli/comando.hpp` e ainda não
   implementados. Comandos previstos: `particoes`, `mapa`, `ls`, `cat`,
   `clusters`, `dono`, `alocacao`, `livres`, `slack`, `metadados`, `editar`,
   `tarefas`, `travas`, `banqueiro`, `bench`.
8. **Modo didático** (`src/didatico/`) — o conceito do slide ao lado do número
   medido, para a apresentação.
9. **Etapa opcional**: cartão SD de Raspberry Pi (boot FAT32 + rootfs ext4).

### 4.3 Teste no disco real — precisa de janela elevada
A leitura de setores do disco físico exige administrador, o que não é possível
de dentro desta sessão. Para conferir a GPT real deste computador, rodar numa
janela de terminal **como administrador**:

```powershell
cd C:\Users\henri\Documents\diskeditor
.\build\disco-cli.exe particoes \\.\PhysicalDrive0
.\build\disco-cli.exe hex \\.\PhysicalDrive0 1 -n 1    # cabecalho GPT: "EFI PART"
```

Esperado: GPT com 6 partições — EFI System (FAT32, ~0,3 GB), Microsoft
Reserved (~16 MB), `C:` (NTFS, 216,8 GB, cluster de 4 KiB) e três de
recuperação.

## 5. Avisos de segurança que continuam valendo

- Escrita **somente** em arquivos `.img`, discos virtuais VHD/VHDX e pendrives
  de teste. Nunca no `C:`.
- O disco do sistema é aberto em somente leitura mesmo que a escrita seja
  pedida (`Sessao::abrirDiscoFisico` força isso).
- As faixas vitais (tabela de partições, FAT, MFT, `$Bitmap`, setor de boot)
  são recusadas pelo `RegistroDeDesfazer`.
