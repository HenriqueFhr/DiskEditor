# Ponto de retomada — 31/10/2026

Estado exato do projeto e o que falta. Para retomar, peça:
**"continue de `docs/RETOMAR.md`"**.

---

## 1. Decisões fechadas (não reabrir)

- **C++20**, GCC 14 portátil em `C:\Users\henri\devtools` (não instalado no
  sistema; para remover, apagar a pasta). Compila com `.\compilar.ps1`.
- **Dear ImGui 1.92.9b, branch `docking`**, em `external/imgui` — única
  dependência externa. Backends Win32 + OpenGL 3, sem GLFW.
- Ancoragem ligada, multi-viewport desligado.
- **Ligação estática**: o trabalho é um `.exe` único.
- Identificadores e comentários em **português**; sem acentuação dentro de
  código C++, com acentuação nos arquivos Markdown.
- O protótipo em Python foi **abandonado** (fica fora do repositório, em
  `..\diskeditor_backup_v1\`, só como referência de lógica).
- Contrato completo em **`docs/ARQUITETURA.md`**. Ementa levantada
  (~190 tópicos) em **`docs/ementa/`**.

## 2. O que está pronto e verificado

**190 casos de teste passando, zero avisos de compilação.** Os dois
executáveis compilam e linkam: `diskeditor.exe` (27,3 MB) e
`disco-cli.exe` (17,9 MB), estáticos.

| Camada | Módulo | Testes |
|---|---|---|
| 0 | bytes: endianness, CRC32, GUID da UEFI, UTF-16, datas | 8 |
| 0 | gerenciador de tarefas: PCB, estados, FORK/JOIN, semáforos, produtor/consumidor | 18 |
| 1 | imagem, disco físico Windows, recorte de volume (base+limite) | — |
| 1 | cache de setores: 6 políticas de substituição, ETP, métricas | 14 |
| 1 | escalonador de E/S: 9 políticas, turnaround, deslocamento do cabeçote | 12 |
| 1 | registro de desfazer e faixas protegidas | 30 |
| 2 | MBR, cadeia estendida | 15 |
| 2 | GPT, dois CRC32, cópia de segurança | 22 |
| 3 | FAT32 completo + fábrica de imagem byte a byte | 27 |
| 3 | NTFS: fixup, MFT, atributos, data runs, índices `$I30`, `$Bitmap` | 44 |
| 4 | CLI: `discos`, `info`, `hex`, `particoes`, `volume`, `ls`, `clusters`, `cat`, `dono`, `livres`, `metadados`, `criar-imagem` | — |
| 4 | GUI: casca (janela, dock space, menu por camada, barra de estado), painel de dispositivo, editor hexadecimal | — |

**Verificado de ponta a ponta** sobre a imagem gerada pela fábrica: tabela de
partições com a lacuna de 1 MiB relatada; `ls` com o arquivo apagado aparecendo
como `?EGREDO.TXT`; nome longo de 38 caracteres remontado; o arquivo
fragmentado com as 12 descontinuidades e o slack de 24 bytes; o espaço livre
nas três representações dos slides com o custo de cada uma.

**Números que os testes já medem**, para o relatório:
- ocupação monotarefa ~31% × multitarefa ~81–96% (slide 05)
- ~125 mil giros queimados na espera ocupada do test-and-set (slide 09)
- gargalo produtor/consumidor contado nos dois sentidos (slide 08)

## 3. Em andamento (três agentes, 30/10)

| Frente | Entrega |
|---|---|
| Testes de sincronização | `tests/teste_travas.cpp`, `teste_banqueiro.cpp` — os dois módulos (711 + 274 linhas) **nunca foram executados** |
| Painéis da GUI | partições, navegação, clusters, mapa, cache, escalonador, tarefas, travas, desfazer, ajuda |
| Modo didático | `src/didatico/` + comandos `mapa`, `alocacao`, `slack`, `tarefas`, `travas`, `banqueiro`, `bench`, `editar`, `didatico` |

Se algum deles for interrompido: o trabalho parcial fica em disco e é
commitado. Audite o que existe antes de reescrever — foi assim que os módulos
anteriores foram recuperados.

## 4. O que falta

1. **Escrita em alvo fisico.** O ciclo `editar` - `desfazer` foi exercitado e
   verificado sobre imagem (SHA-256 identico ao original depois de desfazer),
   mas **nunca** sobre um pendrive ou disco virtual VHD.
2. **Ler o disco real.** A GPT, a particao EFI e o `C:` deste computador nunca
   foram lidos: exige janela elevada (secao 5). E o teste que falta para o
   trabalho afirmar que funciona no disco do PC, e nao so em imagens.
3. **Reaplicar os mutantes sobreviventes** da varredura de
   `gerenciador_travas.cpp` contra os casos escritos para cobri-los. Cobrir um
   buraco sem reverificar deixa a correcao sem prova.
4. **Relatorio final** e roteiro de apresentacao, puxando dos comentarios do
   codigo (foram escritos para virar texto) e das saidas reais dos comandos.
5. **Etapa opcional**: cartao SD de Raspberry Pi (boot FAT32 + rootfs ext4),
   que exigiria um leitor de ext4, inexistente no projeto.

## 5. Teste no disco real — precisa de janela elevada

A leitura de setores do disco físico exige administrador, o que **não é
possível de dentro de uma sessão do Claude Code**. Numa janela de terminal
**como administrador**:

```powershell
cd C:\Users\henri\Documents\diskeditor
.\build\disco-cli.exe discos
.\build\disco-cli.exe particoes \\.\PhysicalDrive0 --detalhe
.\build\disco-cli.exe hex \\.\PhysicalDrive0 1 -n 1      # deve comecar com "EFI PART"
.\build\disco-cli.exe volume \\.\PhysicalDrive0 --particao=1   # EFI System, FAT32
.\build\disco-cli.exe ls \\.\PhysicalDrive0 --particao=3        # C:, NTFS
```

Esperado: GPT com 6 partições — EFI System (FAT32, ~0,3 GB), Microsoft
Reserved (~16 MB), `C:` (NTFS, 216,8 GB, cluster de 4 KiB) e três de
recuperação. Sem elevação, `CreateFileW` devolve `ERROR_ACCESS_DENIED` com a
explicação do programa, e isso é usado no trabalho como caso concreto de
instrução privilegiada.

## 6. Avisos de segurança

- Escrita **somente** em `.img`, discos virtuais VHD/VHDX e pendrives de
  teste. Nunca no `C:`.
- O disco do sistema é aberto em somente leitura mesmo que a escrita seja
  pedida — `abrirAlvo` recusa antes de abrir, e a `Sessao` força o mesmo.
- Faixas vitais (tabela de partições, FAT, MFT, `$Bitmap`, setor de boot) são
  recusadas pelo `RegistroDeDesfazer`.
