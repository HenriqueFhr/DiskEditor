# Ponto de retomada — 03/11/2026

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

## 2. O que esta pronto e verificado

**245 casos de teste passando** (sequencialmente e com `ctest -j 8`, dez rodadas seguidas), **zero
avisos de compilacao**, 23 comandos exercitados sem queda. Os dois executaveis
sao estaticos: `diskeditor.exe` e `disco-cli.exe`.

| Camada | Modulo | Casos |
|---|---|---|
| 0 | bytes: endianness, CRC32, GUID da UEFI, UTF-16, datas | 8 |
| 0 | tarefas: PCB, estados, FORK/JOIN, semaforos, produtor/consumidor | 18 |
| 0 | travas: grafo de alocacao, Coffman, reducao, prevencao, correcao | 37 |
| 0 | banqueiro: tabela P/T/M, estado seguro, sequencia segura | 17 |
| 1 | imagem, disco fisico Windows, recorte de volume (base+limite) | - |
| 1 | cache: 6 politicas de substituicao, ETP, metricas | 14 |
| 1 | escalonador: 9 politicas, turnaround, deslocamento do cabecote | 12 |
| 1 | registro de desfazer e faixas protegidas | 30 |
| 2 | MBR com cadeia estendida | 15 |
| 2 | GPT: dois CRC32, copia de seguranca, faixas protegidas | 23 |
| 3 | FAT32 completo + fabrica de imagem byte a byte | 27 |
| 3 | NTFS: fixup, MFT, atributos, data runs, indices $I30, $Bitmap | 44 |
| 4 | CLI: 23 comandos | - |
| 4 | GUI: 12 paineis, arranjo padrao de ancoragem | - |

**Verificado na pratica** (nao so compilado):
- a imagem gerada pela fabrica, lida pelo proprio leitor: particoes com a lacuna
  de 1 MiB, `ls` mostrando o apagado como `?EGREDO.TXT`, nome longo de 38
  caracteres remontado, arquivo fragmentado com 12 descontinuidades, espaco
  livre nas tres representacoes;
- o ciclo `editar` -> `desfazer`: recusa sem `--escrita` (codigo 2), recusa na
  faixa vital (codigo 3), e **SHA-256 identico ao original** depois de desfazer;
- o impasse: as quatro condicoes de Coffman em SIM, estavel em tres execucoes,
  e `--prevencao` recusando a aquisicao fora de ordem;
- a **janela aberta e conferida na tela** (commit e2d8645).

**Numeros que os testes ja medem**, para o relatorio:
- ocupacao monotarefa ~31% x multitarefa ~81-96% (slide 05)
- ~125 mil giros queimados na espera ocupada do test-and-set (slide 09)
- gargalo produtor/consumidor contado nos dois sentidos (slide 08)

Ressalva: sobre a imagem de 64 MiB o `tarefas --comparar` dura microssegundos e
a ocupacao oscila muito entre execucoes. Para o numero do slide 05, use um
volume grande.

## 3. Auditoria de 31/10

Varreu as regras da arquitetura, os 23 comandos, a densidade dos testes e a
consistencia entre documento e codigo. Cinco correcoes, registradas no commit
a70d3a9. Duas afirmacoes FALSAS foram encontradas na documentacao (E/S
assincrona com OVERLAPPED, que nao existe; e os 440 bytes de boot
"decodificados", quando sao apenas exibidos).

## 3.1 Sessão de 03/11

Feito sem elevação, tudo verificado:

- **Varredura de mutação de `gerenciador_travas.cpp` refeita do zero**, numa
  worktree separada (`..\diskeditor-mutacao`), para que nenhum mutante pudesse
  chegar à cópia de trabalho. Foram 48 mutantes mais uma combinação. Quatro
  buracos reais viraram quatro casos novos, e cada mutante foi **reaplicado**
  contra o seu caso e morreu. Os sobreviventes restantes foram analisados um a
  um: todos são equivalentes. Detalhes em `docs/GUIA_DO_PROJETO.md` §8.3.
- **Defeito de segurança corrigido:** a CLI não protegia a tabela de partições.
  `editar x.img 0 0 FF --escrita --sim` gravava no MBR e devolvia 0. Agora as
  faixas de MBR e GPT vêm da camada 2 (`faixasDoParticionamento`), e a GUI e a
  CLI aplicam a mesma lista. A recusa foi conferida com código 3, e o ciclo
  editar → desfazer continua devolvendo o SHA-256 original.
- **GUI:** o registro de desfazer passa a ser gravado em `<imagem>.desfazer.txt`,
  o mesmo arquivo da CLI. Antes o botão "salvar" anunciava sucesso sem gravar
  nada. Isto foi **compilado, mas não exercitado na janela**.
- **Teste instável corrigido:** `teste_fat32` caía (SEGFAULT) sob `ctest -j 8`
  por um use-after-free no próprio teste, com um ponteiro para um vetor
  temporário de `listar()`.
- Comentários corrigidos: notação P/T/M, slide 08 → 09, "quarta via",
  FilaLimitada.
- **Agente professor:** `docs/GUIA_DO_PROJETO.md` (explicação completa e
  perguntas prováveis) e `docs/ROTEIRO_APRESENTACAO.md` (20 min, com os
  comandos).

## 4. O que falta

1. **Escrita em alvo fisico.** O ciclo `editar` - `desfazer` foi exercitado e
   verificado sobre imagem (SHA-256 identico ao original depois de desfazer),
   mas **nunca** sobre um pendrive ou disco virtual VHD.
2. **Ler o disco real.** A GPT, a particao EFI e o `C:` deste computador nunca
   foram lidos: exige janela elevada (secao 5). E o teste que falta para o
   trabalho afirmar que funciona no disco do PC, e nao so em imagens.
3. **Relatorio final escrito.** O guia e o roteiro de apresentacao ja existem
   (`docs/GUIA_DO_PROJETO.md` e `docs/ROTEIRO_APRESENTACAO.md`) e servem de base.
4. **Exercitar na janela** o journal da GUI: editar, fechar, reabrir e desfazer.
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
