# Ponto de retomada — 10/11/2026

Estado exato do projeto e o que falta. Para retomar, peça:
**"continue de `docs/RETOMAR.md`"**.

Conferido no `master`, commit `317f99a`, compilado numa *worktree* separada
(sem alterações não commitadas) e com cada executável de teste rodado.

---

## 1. Decisões fechadas (não reabrir)

- **C++20**, GCC 14 portátil em `C:\Users\henri\devtools` (não instalado no
  sistema; para remover, apagar a pasta). Compila com `.\compilar.ps1`.
- **Biblioteca de interface vendorizada em `external/`** (versão fixada no
  `CMakeLists.txt`) — única dependência externa. Win32 + OpenGL 3, sem GLFW.
- Ancoragem ligada, multi-viewport desligado.
- **Ligação estática**: o trabalho é um `.exe` único.
- Identificadores e comentários em **português**; sem acentuação dentro de
  código C++ e na saída dos comandos, com acentuação nos arquivos Markdown.
- O protótipo em Python foi **abandonado** (fica fora do repositório, em
  `..\diskeditor_backup_v1\`, só como referência de lógica).
- Contrato completo em **`docs/ARQUITETURA.md`**. Ementa levantada
  (~190 tópicos) em **`docs/ementa/`**.
- **Commit por caminho**, nunca `git add -A` com trabalho em paralelo
  (`docs/ARQUITETURA.md` §4.1). Cada frente compila na própria pasta
  (`-Pasta build-<frente>`).
- **O escalonador de CPU é simulado**, em tempo discreto, para o resultado ser
  determinístico e conferível contra a conta do exercício. `cpu --medir` é a
  ponte com o programa real e é ruidoso por natureza.
- **Do ext4 só se lê o superbloco.** Um leitor completo (i-nodes, extents,
  diretórios) está fora do escopo; o ext4 não implementa `SistemaDeArquivos`.
- **O vetor de eventos é analogia em modo usuário**, com os limites escritos no
  fim de `include/disco/nucleo/vetor_de_eventos.hpp`.

## 2. O que está pronto e verificado

**435 casos de teste em 22 executáveis, todos passando** (`ctest`, 01/12), **zero avisos de compilação**, 30 comandos na CLI, 14
painéis na GUI e 117 tópicos no modo didático (106 dos slides, 11 de extensão).
Os 62 casos, os comandos `hash`, `buscar` e `gravar`, o painel do vetor de
eventos e os dois tópicos de 01/12 vieram das pendências P1 a P3
(`docs/PENDENCIAS.md`), do acabamento e das funcionalidades (histórico,
abaixo); **ainda não commitados** quando esta linha foi escrita.

| Camada | Módulo | Casos |
|---|---|---|
| 0 | bytes: endianness, CRC32, GUID da UEFI, UTF-16, datas | 8 |
| 0 | tarefas: PCB, estados, FORK/JOIN, semáforos, produtor/consumidor | 18 |
| 0 | travas: grafo de alocação, Coffman, redução, prevenção, correção | 37 |
| 0 | banqueiro: tabela P/T/M, estado seguro, sequência segura | 17 |
| 0 | escalonador de CPU: 8 políticas, Gantt, turnaround, starvation | 28 |
| 0, 1, 3 | vetor de eventos: exceção × interrupção, máscara, prioridade, escrita interrompível, sondas | 40 |
| 1 | cache: 6 políticas de substituição, ETP, métricas | 14 |
| 1 | escalonador de E/S: 9 políticas, turnaround, deslocamento do cabeçote | 12 |
| 0 | SHA-256 (vetores do NIST) e detecção de BitLocker | 11 |
| 0, 1 | diário de operações (log da aplicação) | 6 |
| 1 | registro de desfazer (write-ahead) e faixas protegidas | 35 |
| 1 | pasta protegida do registro de disco físico (ACL) e a regra única de "dispositivo" | 13 |
| 1 | busca de bytes: fronteira entre blocos, sobrepostas, UTF-16, faixa | 12 |
| 4 | `teste_cli`: o executável `disco-cli` de fora (códigos de saída, SHA-256, diário, `buscar`, `gravar`) | 20 |
| 2 | MBR com cadeia estendida | 15 |
| 2 | GPT: dois CRC32, cópia de segurança, faixas protegidas | 23 |
| 3 | FAT32 completo + fábrica de imagem byte a byte | 27 |
| 3 | NTFS: fixup, MFT, atributos, data runs, índices `$I30`, `$Bitmap` | 44 |
| 3 | superbloco ext4, contra um superbloco real do `mke2fs` | 15 |
| 3 | imagem do cartão SD do Raspberry Pi | 14 |
| — | segurança: um caso por defeito da revisão "a imagem é maliciosa" | 10 |
| — | fuzz: 3 casos, o do meio com 3000 imagens mutadas | 3 |

**Verificado na prática** (não só compilado), na CLI e sobre `.img`:

- a imagem da fábrica lida pelo próprio leitor: lacuna de 1 MiB, `?EGREDO.TXT`,
  nome longo de 38 caracteres, arquivo em 12 faixas, espaço livre nas três
  representações;
- o ciclo `editar` → `desfazer`: recusa sem `--escrita` (código 2), recusa no
  MBR e no boot da FAT32 (código 3), **SHA-256 idêntico ao original** depois de
  desfazer (03/11 e de novo em 10/11);
- o impasse com as quatro condições de Coffman em SIM e a prevenção recusando
  a ordem errada;
- o escalonamento de CPU: `cpu --comparar`, starvation com e sem
  envelhecimento (o `LOTE` espera 30 u.t. sem e roda no instante 9 com),
  `cpu --carga=cpu-io --comparar`;
- o vetor de eventos **por injeção**: `eventos`, `--demonstrar`, escrita com
  Ctrl-Break (desfeita, código 3, SHA original) e com Ctrl-C (adiado; depois
  `desfazer --tudo` devolve o SHA original);
- a imagem do Pi: `bootfs` no LBA 16384, `particoes --detalhe` com "maior
  alinhamento 8 MiB" (4 MiB com `--alinhamento=4`, 1 MiB na `demo.img`),
  PARTUUID coerente com o `cmdline.txt`, crc32c do superbloco conferindo;
- o fuzzer: 3000 casos, 0 falhas;
- a recusa de leitura do disco físico sem elevação ("Access is denied. (erro
  5)", código 2) e a enumeração dos discos sem privilégio;
- a **janela aberta e conferida na tela** com os doze painéis originais
  (commit `e2d8645`).

**Números que variam a cada execução** (cite como ordem de grandeza):

- ocupação monotarefa × multitarefa: o teste mostra ~30% × 85-100%; sobre a
  `demo.img` o número oscila muito (16,6% × 41,4% em 10/11; 4,7% × 90,5% em
  03/11);
- giros da espera ocupada do test-and-set: 84 067 em 03/11;
- `cpu --medir`: o CRC32 deu entre 46,9% e 73,3% de E/S em quatro execuções.

## 3. Histórico das sessões

- **31/10 — auditoria** (commit `a70d3a9`): cinco correções; duas afirmações
  falsas na documentação (E/S assíncrona com `OVERLAPPED`; os 440 bytes de boot
  "decodificados").
- **03/11** (commits `5c34042` a `2f54c62`): o mutante commitado por engano e a
  regra de commitar por caminho; varredura de mutação de
  `gerenciador_travas.cpp` refeita (48 mutantes, quatro casos novos); a CLI
  passou a proteger MBR e GPT; o journal da GUI passou a ser gravado em
  arquivo; `GUIA_DO_PROJETO.md` e `ROTEIRO_APRESENTACAO.md`.
- **05/11**: registro de desfazer **write-ahead** (`c3641ba`); script de teste
  em alvo físico (`2951ec9`).
- **10/11**: entraram o escalonamento de CPU (`1a18149`), o cartão SD do
  Raspberry Pi com o superbloco ext4 (`dfee2ae`), a revisão de segurança com o
  fuzzer e nove defeitos corrigidos (`b2ba751`) e o vetor de eventos
  (`70c348b`, ajustado em `7dc4fee`); o modo didático foi religado aos slides
  05, 10 e 17 (`aa87294`); `particoes --detalhe` passou a mostrar o maior
  alinhamento (`317f99a`); o rascunho do relatório final está em
  `docs/RELATORIO_FINAL.md`.
- **17/11**: `docs/PENDENCIAS.md` criado depois da apresentação inicial (a
  pergunta sobre editar à mão o registro de desfazer).
- **01/12**: pendências de desenvolvimento P1 a P3 resolvidas (detalhes,
  testes e o que não foi conferido em `docs/PENDENCIAS.md`): confirmação no
  desfazer (CLI e GUI) e registro de disco físico em pasta só de
  administrador; detecção de BitLocker, SHA-256 e comando `hash`; diário de
  operações em `%LOCALAPPDATA%\DiskEditor\diskeditor.log`. O script de teste
  em alvo físico foi atualizado para o novo caminho do registro, o `--sim`
  do desfazer e a conferência cruzada do SHA-256.
- **01/12, acabamento**: uma regra só para "isto é dispositivo"
  (`alvoEhDispositivo`, em `dispositivo.hpp`), usada pela CLI, pela GUI, pelo
  caminho do registro e pelo `abrirImagem`, que agora **recusa** dispositivo.
  Antes, `\\?\PhysicalDriveN` caía no ramo da imagem na CLI, por fora da
  recusa do disco do sistema, e `\\servidor\pasta\x.img` era tratado como
  dispositivo pelo registro. O `teste_cli` (novo: roda o `disco-cli` de fora)
  achou mais um defeito: o runtime do MinGW **expandia curingas no argv**
  (`\\?\C:\x.img` virava `\\x.img`, e `*` virava a lista da pasta atual);
  desligado com `_dowildcard = 0` na CLI e na GUI. Tópicos didáticos
  `lista-de-controle-de-acesso` e `criptografia-de-volume-e-de-arquivo`.
- **01/12, funcionalidades**: `buscar` (bytes ou texto, ASCII ou UTF-16LE,
  com o dono de cada setor achado: arquivo, livre ou estrutura, e o slack),
  `gravar` (num arquivo pelo caminho, no lugar, com confirmação e o mesmo
  journal do `editar`) e o painel "Vetor de eventos" na GUI. A GUI e o modal
  "confirmar desfazer" foram **conferidos na tela** numa `.img`: a GUI é
  `asInvoker` e não pede elevação (as notas de antes dizendo que pedia
  estavam erradas).
- **01/12, validação final** (depois do commit `e68c2ef`), quatro defeitos
  achados e corrigidos, cada um com teste:
  1. o registro de desfazer era regravado com `trunc` **sem conferir a
     escrita** (desde o write-ahead, `c3641ba`): com disco cheio, ficava
     cortado, `salvar()` terminava "bem" e o setor era gravado sem desfazer;
     uma queda no meio apagava também as anotações antigas. Agora é gravado
     em `<registro>.novo`, conferido e trocado de uma vez (`rename`);
  2. `gravar --offset=-2` dizia "gravado" sem gravar: o negativo virava
     2^64 - 2 e a soma `offset + tamanho` dava a volta. A CLI recusa
     negativo, e o `escrever` do FAT32 e do NTFS deixou de somar (no NTFS
     residente a soma calculava um destino errado dentro do registro MFT);
  3. o diário copiava a linha de comando inteira, com os bytes do `editar` e
     o texto do `gravar`/`buscar` - contra a regra do próprio diário. Agora
     vai o comando, o alvo, a contagem dos demais argumentos e o tamanho do
     `--texto`;
  4. o `gravar` sugeria `desfazer --tudo`, que desfaria também escritas
     antigas sem relação; agora sugere `--id=N` por anotação.
  Conferidos sem defeito: camadas (nenhum acesso ao alvo fora da camada 1),
  zero aviso, busca na fronteira entre blocos, ACL da pasta protegida,
  detecção de BitLocker. Exceção registrada: o estado do diário é global
  (`diario.hpp` explica por quê).
- **01/12, ressalvas da validação**:
  - registro de desfazer ilegível (malformado, truncado, sem proteção) não
    impede mais abrir o alvo: o `RegistroDeDesfazer` fica **bloqueado**
    (`bloqueio()`), toda escrita e todo desfazer são recusados, e o arquivo
    nunca é sobrescrito; a GUI abre a imagem e o painel de desfazer mostra
    "ESCRITA BLOQUEADA" com o motivo (conferido na tela). Antes, a GUI nem
    abria a imagem; e seguir com histórico vazio faria a próxima gravação
    apagar o arquivo. Junto: o leitor do registro deixou de reservar o
    tamanho declarado no arquivo antes de conferir (`ANTES 999999999999`);
  - a CLI distingue opção sem valor de valor "1" (`Argumentos::semValor`):
    `buscar --texto=1` procura "1", `--texto` sem valor é erro, e o
    `gravar --texto` sem valor não grava mais o caractere '1'. O diário
    mostra `--escrita`, e não `--escrita=1`.
- **01/12, TESTE EM HARDWARE REAL** (pendrive Kingston 3,84 GiB e o disco do
  sistema; logs em `docs/evidencias/`):
  - `scripts/teste-formatos.ps1` (novo) formatou o pendrive **pelo Windows**
    em FAT32 e NTFS, sobre MBR e GPT, e em exFAT e FAT16: **52/52 OK**.
    FAT32 e NTFS: leitura, busca, recusas e editar → desfazer com SHA-256
    idêntico; exFAT e FAT16: reconhecidos e recusados com explicação;
  - `scripts/teste-alvo-fisico.ps1 -Disco 1 -Rapido`: **17/17 OK**, incluindo
    a FAT1 recusada e o registro com dono Administradores; leu o disco do
    sistema (GPT, EFI, `C:`) em somente leitura;
  - defeitos que SÓ o hardware mostrou, corrigidos com teste: (1) escrita
    crua em volume montado é negada pelo Windows - a camada 1 passou a
    travar e desmontar os volumes do disco (`travarVolumesDoDisco`); (2) o
    setor de boot de um superfloppy do Windows era lido como MBR (texto de
    boot nos bytes 446-509 virava uma "partição" de 913 GiB) e a FAT ficava
    sem proteção; (3) sem `--particao`, as estruturas do volume não entravam
    na proteção (`protegerEstruturasVitais`, CLI e GUI); (4) MBR protetor com
    0xFFFFFFFF setores saía como ERRO; (5) nome de partição GPT gravado em
    ASCII pelo fabricante ("Recovery Data") saía ilegível; (6) exFAT e FAT16
    davam erro técnico em vez de dizer o que são;
  - defeitos dos scripts, também corrigidos: a função `Cli` colidia com o
    alias `cli` (`Clear-Item`); `mountvol /p` deixava o volume offline (erro
    21); o `diskpart` formatava antes de o volume GPT existir; `Clear-Disk`
    não devolve mídia removível a RAW.

## 4. O que falta

1. **Opcional: VHD.** O teste físico foi feito num pendrive; o modo VHD do
   `teste-alvo-fisico.ps1` não foi executado. Também não foram: o SHA-256 do
   pendrive inteiro (rodou com `-Rapido`, SHA da região editada) e arrancar
   o pendrive durante uma escrita.
2. **Revisar `docs/RELATORIO_FINAL.md` antes da entrega**: as contagens e as
   ressalvas (o PENDENTE do alvo físico já foi trocado pelo resultado).
3. **`docs/PENDENCIAS.md`**: P1 a P4 resolvidas; aberto só o resto da P2
   (integridade e sigilo do registro, decidido não fazer agora, com o motivo).
4. O PDF de estudo (`docs/DiskEditor_Estudo_Interno.pdf`) **não** foi
   regerado com as mudanças de 01/12.
5. Ensaiar o roteiro de 20 min, que foi reorganizado em 10/11 para incluir
   interrupção, escalonamento de CPU e o cartão do Pi
   (`docs/ROTEIRO_APRESENTACAO.md`).

## 5. Teste no disco real — precisa de janela elevada

A leitura de setores do disco físico exige administrador, o que **não é
possível de dentro de uma sessão do Claude Code**. O caminho preferido é o
script do item 4.1, que faz tudo e registra a saída. Para conferir à mão, numa
janela de terminal **como administrador**:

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
  pedida: `abrirAlvo` e a `Sessao` recusam antes de abrir, e desde `b2ba751` a
  própria camada 1 recusa pela **identidade** do disco físico, inclusive em
  grafias como `//./PhysicalDrive0`.
- Faixas vitais (tabela de partições, FAT, MFT, `$Bitmap`, setor de boot) são
  recusadas pelo `RegistroDeDesfazer`, e o registro é salvo **antes** de o
  setor mudar.
