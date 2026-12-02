# Ponto de retomada — 01/12/2026

Estado exato do projeto e o que falta. Para retomar, peça:
**"continue de `docs/RETOMAR.md`"**.

Conferido originalmente no `master`, commit `317f99a` (10/11), compilado numa
*worktree* separada e com cada executável de teste rodado. Atualizado em
01/12/2026 depois do teste em hardware real: suíte recompilada e rodada (22 de
22) e contagem por executável refeita.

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

**437 casos de teste em 22 executáveis, todos passando** (`ctest`, 01/12), **zero avisos de compilação**, 30 comandos na CLI, 14
painéis na GUI e 117 tópicos no modo didático (106 dos slides, 11 de extensão).
Os 75 casos novos, os comandos `hash`, `buscar` e `gravar`, o painel do vetor
de eventos e os dois tópicos de 01/12 vieram das pendências P1 a P4
(`docs/PENDENCIAS.md`), do acabamento, das funcionalidades e do teste em
hardware (histórico, abaixo).

| Camada | Módulo | Casos |
|---|---|---|
| 0 | bytes: endianness, CRC32, GUID da UEFI, UTF-16, datas | 8 |
| 0 | tarefas: PCB, estados, FORK/JOIN, semáforos, produtor/consumidor | 19 |
| 0 | travas: grafo de alocação, Coffman, redução, prevenção, correção | 37 |
| 0 | banqueiro: tabela P/T/M, estado seguro, sequência segura | 17 |
| 0 | escalonador de CPU: 8 políticas, Gantt, turnaround, starvation | 28 |
| 0, 1, 3 | vetor de eventos: exceção × interrupção, máscara, prioridade, escrita interrompível, sondas | 40 |
| 1 | cache: 6 políticas de substituição, ETP, métricas | 14 |
| 1 | escalonador de E/S: 9 políticas, turnaround, deslocamento do cabeçote | 12 |
| 0 | SHA-256 (vetores do NIST) e detecção de BitLocker | 11 |
| 0, 1 | diário de operações (log da aplicação) | 6 |
| 1 | registro de desfazer (write-ahead, gravação atômica, bloqueio) e faixas protegidas | 38 |
| 1 | pasta protegida do registro de disco físico (ACL) e a regra única de "dispositivo" | 14 |
| 1 | busca de bytes: fronteira entre blocos, sobrepostas, UTF-16, faixa | 12 |
| 4 | `teste_cli`: o executável `disco-cli` de fora (códigos de saída, SHA-256, diário, `buscar`, `gravar`) | 26 |
| 2 | MBR com cadeia estendida, superfloppy e MBR protetor | 18 |
| 2 | GPT: dois CRC32, cópia de segurança, faixas protegidas, nome em ASCII | 24 |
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
  (commit `e2d8645`), e depois o de CPU, o de eventos e o modal de desfazer.

**Verificado em hardware real** (01/12/2026; logs em `docs/evidencias/`):

- pendrive Kingston 3,84 GiB formatado pelo Windows em seis formatos: 52/52;
- roteiro completo no pendrive (`-Rapido`, 17/17) e com o SHA-256 dos 3,84 GiB
  (0 falhas, `5708BC9A…43880370` original = desfeito);
- VHD de 256 MiB: 0 falhas, SHA-256 do disco inteiro `A273D597…DBA3E5`
  original = desfeito;
- disco do sistema lido em somente leitura (GPT, EFI, `C:`), e recusado para
  escrita;
- a GUI (`Sessao`) gravando e desfazendo no pendrive: 14/14, conferido pela
  CLI.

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
- **01/12, VHD, SHA completo e GUI no disco físico**:
  - modo VHD do `teste-alvo-fisico.ps1` refeito: o `diskpart` só cria e anexa
    o VHD, e o resto vai por cmdlets, esperando o volume existir. 0 falhas,
    com o SHA-256 do disco inteiro;
  - SHA-256 dos 3,84 GiB do pendrive: o script quebrava acima de 2 GiB
    (`[Math]::Min(int, int64)` escolhia a sobrecarga de 32 bits). Corrigido;
    0 falhas;
  - `tests/gui/teste_gui_disco_fisico.cpp` (fora do `ctest`) e
    `scripts/teste-gui-disco-fisico.ps1`: a `Sessao` da GUI gravando no
    pendrive pelo mesmo código dos botões, 14/14. Os cliques não podem ser
    automatizados: o Windows (UIPI) não deixa um processo sem elevação mandar
    entrada para a janela elevada;
  - `scripts/formatar-pendrive.ps1`: seis formatos pré-definidos para a
    demonstração, com os arquivos de exemplo (apagado, nome longo,
    `FRAGMENT.BIN` em 5 fragmentos). Conferido em NTFS/GPT e FAT32/MBR;
  - `docs/ROTEIRO_DEMONSTRACAO_GUI.md`: o roteiro da interface, passo a passo;
  - documentação (relatório, guia, arquitetura, pendências) atualizada e PDF
    de estudo regerado.
- **01/12, ensaio da demonstração da GUI** (`scripts/preparar-demonstracao.ps1`:
  pendrive FAT32/MBR + VHDs NTFS/MBR e NTFS/GPT), defeitos achados na tela e
  corrigidos:
  1. desfazer com a pasta do registro afrouxada no meio da sessão (o
     "Continuar" do Explorer): o disco voltava e o registro não. Agora a pasta
     é conferida **antes** de restaurar (`teste_pasta_protegida`);
  2. painel Tarefas: carga de 1 MiB terminava antes de qualquer clique,
     "setores lidos" sempre 0, e não havia como limpar as terminadas
     (`teste_tarefas`);
  3. travas: a correção automática em 5 s sumia com o impasse antes de dar
     tempo de mostrar; na GUI o limite passou a 60 s;
  4. **reabrir o pendrive para escrita sem fechar antes**: o disco novo não
     conseguia travar o volume (o antigo ainda segurava a trava), pulava isso
     em silêncio, e a gravação saía "Access is denied". A `Sessao` solta o
     alvo antes de abrir outro, e a camada 1 recusa, com explicação, um volume
     do disco que não pode ser travado (`teste_gui_disco_fisico`, 16/16 nos
     dois VHDs).

## 4. O que falta

1. **Commit** do que foi feito em 01/12 depois de `6e87c39`. O repositório
   **não tem remoto**: o trabalho só existe nesta máquina.
2. **Ensaiar** a apresentação: o roteiro da CLI (`docs/ROTEIRO_APRESENTACAO.md`,
   20 min) e o da GUI (`docs/ROTEIRO_DEMONSTRACAO_GUI.md`, 12-15 min), este
   pelo menos uma vez no pendrive, como administrador, porque a parte na tela
   não pode ser automatizada.
3. **Revisar `docs/RELATORIO_FINAL.md` antes da entrega**: ainda tem o título
   "rascunho".
4. **`docs/PENDENCIAS.md`**: P1 a P4 resolvidas; aberto só o resto da P2
   (integridade e sigilo do registro, decidido não fazer agora, com o motivo).
5. Não feito, e declarado: arrancar o pendrive durante uma escrita (só
   simulado por injeção); `formatar-pendrive.ps1` em exFAT e FAT16 (os mesmos
   passos passaram no `teste-formatos.ps1`).

## 5. Teste no disco real — precisa de janela elevada

A leitura de setores do disco físico exige administrador. O caminho preferido
são os scripts de `scripts/` (`teste-alvo-fisico.ps1`, `teste-formatos.ps1`,
`teste-gui-disco-fisico.ps1`), que fazem tudo e registram a saída. Para
conferir à mão, numa janela de terminal **como administrador**:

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
- Os scripts que **apagam** um disco (`teste-formatos.ps1`,
  `formatar-pendrive.ps1`) recusam disco que não seja USB, que seja o do
  sistema ou cujo modelo não contenha `-Modelo`. Confira o número com
  `disco-cli discos` antes: ele muda quando outro USB é plugado.
