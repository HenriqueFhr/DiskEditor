# Pendências

Problemas conhecidos e ainda não corrigidos, cada um com o contexto
necessário para ser retomado sem reabrir a investigação. Quando um item for
resolvido, mova-o para a seção "Resolvidas" com a data e o commit.

---

## Abertas

### P2 (resto). Integridade e sigilo do registro de desfazer

**Decidido em 01/12/2026 não fazer agora**, com o motivo registrado para não
reabrir sem fato novo:

- **CRC32 ou SHA-256 por anotação** detecta corrupção **acidental**, mas não
  adulteração (quem edita o arquivo recalcula o resumo). A corrupção
  acidental já é recusada pelo leitor (campo inválido, hexadecimal inválido,
  bloco truncado) e pela conferência do `DEPOIS` antes de restaurar. O ganho
  seria pequeno, e o risco é ele ser apresentado como proteção de segurança,
  que não é.
- **Cifrar o registro** (DPAPI, `CryptProtectData`) resolveria a exposição do
  conteúdo dos setores, mas tira a legibilidade, que foi uma escolha de
  projeto (o registro é anexável ao relatório). No disco físico, o caso que
  importa, o registro agora fica numa pasta que só administradores leem
  (P1), o que já cobre a exposição. Na imagem `.img`, o registro tem a mesma
  visibilidade da própria imagem.

Retomar só se o registro precisar sair da máquina (ser enviado, anexado em
lugar público) **com** dados sensíveis dentro.

---

## Resolvidas

### P4. Teste em alvo físico (pendrive e disco do sistema)

**Levantado em:** constava desde 05/11 no `RETOMAR.md` e no relatório
("PENDENTE: teste em alvo físico"). **Resolvido em 01/12/2026** num pendrive
real, num VHD e no disco do sistema (somente leitura), pela CLI e pela GUI.

**Alvos:** Kingston DataTraveler 2.0, 3,84 GiB, USB (PhysicalDrive1); um VHD de
256 MiB criado e formatado pelo Windows (PhysicalDrive2, apagado no fim); e o
disco do sistema (PhysicalDrive0) em somente leitura. Logs completos em
`docs/evidencias/`:

| Log | O que registra |
|---|---|
| `2026-12-01-matriz-de-formatos.log` | os seis formatos (`teste-formatos.ps1`) |
| `2026-12-01-teste-alvo-fisico-pendrive.log` | roteiro completo no pendrive, `-Rapido` |
| `2026-12-01-teste-alvo-fisico-vhd.log` | roteiro completo no VHD, SHA-256 do disco inteiro |
| `2026-12-01-teste-alvo-fisico-pendrive-sha-completo.log` | roteiro completo no pendrive, SHA-256 dos 3,84 GiB |
| `2026-12-01-teste-gui-disco-fisico.log` | a GUI (classe `Sessao`) gravando e desfazendo no pendrive |
| `2026-12-01-formatar-pendrive.log` | o `formatar-pendrive.ps1` em NTFS/GPT e FAT32/MBR, lido pela CLI |

**Resultados:**

| Formato (criado pelo Windows) | Conferências | Observação |
|---|---|---|
| FAT32 em MBR | 11/11 | leitura, busca, recusas, editar → desfazer com SHA-256 idêntico |
| NTFS em MBR | 11/11 | idem; primeiro NTFS real (antes, só a fábrica do projeto) |
| NTFS em GPT | 11/11 | idem |
| FAT32 em GPT | 11/11 | idem |
| exFAT em MBR | 4/4 | reconhecido; recusa montar e diz que é exFAT |
| FAT16 em MBR | 4/4 | reconhecido; recusa montar e diz que é FAT16 |
| FAT32 em MBR, roteiro completo (`-Rapido`) | 17/17 | inclui FAT1 recusada, disco do sistema recusado, registro com dono Administradores (S-1-5-32-544) e sem acesso para Usuários |
| Disco do sistema (GPT) | leitura | os dois CRC32 conferem, 6 partições, EFI (FAT32) e `C:` (NTFS) montados e listados |
| FAT32 superfloppy (sem tabela) | leitura | `volume`, `ls`, `cat`, `clusters`, `livres` OK no volume real; as recusas e o ciclo de escrita nesse layout ficaram só nos testes automatizados |
| VHD de 256 MiB, FAT32 em MBR | 0 falhas | recusas (sem `--escrita`, setor 0, setor de boot, FAT1, disco do sistema); SHA-256 do **disco inteiro** `A273D597…DBA3E5` antes e depois do desfazer, igual pelo `hash` e pelo `Get-FileHash` |
| Pendrive inteiro, FAT32 em MBR | 0 falhas | o mesmo roteiro com o SHA-256 dos **3,84 GiB**: `5708BC9A…43880370` original = desfeito, PowerShell e `hash` concordando |
| GUI no pendrive (`teste_gui_disco_fisico`) | 14/14 | abrir com escrita, montar, "gravar no disco" (1 anotação verificada), FAT1 e setor 0 recusados, modal de desfazer + "restaurar", setor de volta byte a byte, disco do sistema aberto só para leitura; conferido de fora pela CLI (SHA-256 da região e `registro`) |

**Defeitos que só o hardware revelou (corrigidos, cada um com teste):**

1. **Escrita negada em volume montado.** O Windows recusa escrita crua em
   setores de volume montado (e com ERROR_NOT_READY num volume offline). A
   camada 1 passou a travar e desmontar os volumes do disco ao abri-lo para
   escrita (`DiscoFisicoWindows::travarVolumesDoDisco`, FSCTL_LOCK_VOLUME +
   FSCTL_DISMOUNT_VOLUME), e solta ao fechar.
2. **Superfloppy do Windows lido como MBR.** O setor de boot do volume termina
   em 0x55AA, e o texto de boot nos bytes 446-509 virava uma "partição" de
   913 GiB; com o disco tido como particionado, a FAT ficava sem proteção. O
   leitor do MBR passou a reconhecer setor de boot de volume (BPB + entradas
   impossíveis).
3. **Sem `--particao`, o volume não protegia as próprias estruturas** (FAT,
   setor de boot): CLI (`protegerEstruturasVitais`) e GUI.
4. **MBR protetor com 0xFFFFFFFF setores** (valor permitido pela UEFI, e o que
   o Windows grava) saía como ERRO no disco do sistema.
5. **Nome de partição GPT em ASCII** ("Recovery Data", gravado pelo
   fabricante num campo UTF-16LE) saía ilegível; agora é lido e o achado
   aponta que está fora da especificação.
6. **exFAT e FAT16** davam erro técnico de BPB; agora dizem o que são.

**Defeitos dos scripts (corrigidos):** a função `Cli` colidia com o alias
`cli` do PowerShell (`Clear-Item`); `mountvol /p` deixava o volume offline; o
`diskpart` formatava antes de o volume GPT existir; o `Clear-Disk` não devolve
mídia removível a RAW (`Initialize-Disk` recusava). No modo VHD, o `diskpart`
passou a só criar e anexar o disco; tabela, partição e formatação vão por
cmdlets, esperando o volume existir. O SHA-256 do PowerShell quebrava acima de
2 GiB: `[Math]::Min(int, int64)` escolhia a sobrecarga de 32 bits.

**A GUI no disco físico.** A GUI precisa rodar como administrador para abrir
o disco, e o Windows (UIPI) não deixa um processo sem elevação mandar cliques
para uma janela elevada: a automação por cliques é impossível por desenho.
Por isso `tests/gui/teste_gui_disco_fisico.cpp` compila a **mesma** `Sessao`
da GUI (`src/ui/sessao.cpp`) e executa, em cada passo, o mesmo código que o
botão executa. A parte visual (botões e modais) foi conferida na tela sobre
`.img`. Não entra no `ctest`, porque exige administrador e um disco de teste:
roda por `scripts/teste-gui-disco-fisico.ps1`.

**Scripts para a demonstração:** `scripts/formatar-pendrive.ps1` formata o
pendrive num de seis formatos pré-definidos (`fat32-mbr`, `fat32-gpt`,
`ntfs-mbr`, `ntfs-gpt`, `exfat-mbr`, `fat16-mbr`), com as mesmas travas (USB,
modelo, não ser o disco do sistema), e grava os arquivos de demonstração: nome
longo, `SEGREDO.TXT` apagado e um `FRAGMENT.BIN` em 5 fragmentos. O alocador
do Windows não reaproveita buracos, e o arquivo só fragmentou crescendo
alternado com outro. O roteiro da interface está em
`docs/ROTEIRO_DEMONSTRACAO_GUI.md`.

**Não feito:** arrancar o pendrive durante uma escrita (continua só simulado
por injeção); `formatar-pendrive.ps1` nos formatos exFAT e FAT16 (os mesmos
passos passaram no `teste-formatos.ps1`).

---

### P1. Registro de desfazer editado à mão era aceito sem verificação

**Levantado em:** 17/11/2026, depois da apresentação inicial. **Resolvido em
01/12/2026** (não commitado até o fechamento desta seção).

**O problema, em uma frase:** o desfazer aplica ao disco o conteúdo de um
arquivo de texto, passando por baixo das faixas protegidas e sem
confirmação; no disco físico, esse arquivo ficava em `%LOCALAPPDATA%`, que
qualquer processo do usuário grava **sem** elevação ("confused deputy").

**O que foi feito:**

1. **Confirmação no desfazer, nas duas portas.**
   - CLI (`src/cli/comandos_editar.cpp`): para cada anotação, mostra o antes
     e depois, **avisa se a restauração cai numa faixa protegida** (tabela
     de partições sempre; estruturas do sistema de arquivos com
     `--particao=N`) e pergunta `confirma a restauracao desta anotacao?
     [s/N]`. `--sim` responde sim, como no `editar`. Código de saída 1 quando
     tudo o que não foi feito foi cancelado.
   - GUI (`src/ui/painel_desfazer.cpp`): "desfazer a última" e "desfazer
     pelo id" abrem o modal **"confirmar desfazer"**, com as linhas que mudam
     (no disco agora × volta do registro), o aviso de faixa protegida e o
     botão "restaurar" **desabilitado** quando o disco não confere mais.
2. **Pasta protegida para o registro de disco físico.**
   - Novo módulo `include/disco/dispositivo/pasta_protegida.hpp` /
     `src/dispositivo/pasta_protegida.cpp`: cria a pasta com dono
     Administradores e DACL **protegida** (sem herança) que só dá acesso a
     Administradores e SYSTEM, mais uma entrada OWNER RIGHTS que tira do dono
     o direito implícito de trocar permissões; confere dono, entradas da DACL
     e ponto de reparse (junction) antes de usar.
   - O caminho passou a ser `%ProgramData%\DiskEditor\<disco>.desfazer.txt`
     (`caminhoPadraoDoRegistro`). O `%ProgramData%` deixa usuários criarem
     pastas, mas não mexer nas do administrador.
   - `RegistroDeDesfazer::Config::exigirArquivoProtegido` (ligado para todo
     alvo que é dispositivo, na CLI e na GUI): o registro **não é carregado**
     e **nenhuma escrita acontece** se a pasta ou o arquivo não estiverem
     protegidos. Pasta pré-criada por outro processo é **recusada, não
     consertada**, com a instrução de apagá-la como administrador.
   - Registros antigos em `%LOCALAPPDATA%\DiskEditor` são ignorados. Não há
     migração porque nenhuma escrita em disco físico chegou a ser feita (P4
     nunca rodou).

**Testes:** `tests/teste_pasta_protegida.cpp`, 11 casos. Rodam **sem
elevação**, confiando só no usuário atual (os SIDs confiáveis são
parâmetro): pasta comum reprovada, pasta criada protegida aprovada, DACL
afrouxada (Todos com escrita) reprovada, leitura para todos aceita, pasta
pré-criada recusada sem ser alterada, junction recusada, registro gravado
com dono trocado e lido de volta, registro afrouxado depois de gravado **não
carregado e sem escrita nova**, pasta sem proteção impedindo a escrita com o
disco intacto, caminho padrão em `%ProgramData%`.

**Conferido na CLI (01/12, numa cópia da `demo.img`):** `editar` → `desfazer`
respondendo `n` (código 1, nada gravado) → `desfazer` respondendo `s`
(código 0, SHA-256 idêntico ao original). Com um registro **forjado à mão**
que zeraria o setor de boot da FAT32 (LBA 2048), o `desfazer --particao=1`
mostrou `ATENCAO: esta restauracao grava na faixa protegida [2048, 2049) -
setor de boot (BPB)`, e com `n` o setor ficou intacto.

**Conferido na GUI (01/12, numa `.img`):** "desfazer a última" abriu o modal
com o LBA e as colunas "no disco agora" × "volta do registro"; "cancelar"
mostrou "desfazer cancelado: nada foi gravado"; "restaurar" desfez a
anotação. (Uma nota anterior dizia que a GUI pede elevação: estava errada; o
manifesto é `asInvoker`.)

**Conferido em hardware (01/12, P4):** com processo elevado, a pasta
`%ProgramData%\DiskEditor` e o registro saíram com dono Administradores
(S-1-5-32-544) e sem acesso para o grupo Usuários.

**Resposta curta para a banca:**

> "Dá para editar, porque é texto puro, e isso foi uma escolha: o registro é
> legível e anexável ao relatório. Por isso o desfazer não confia nele às
> cegas: confere que o disco ainda está como a escrita deixou, mostra o
> antes e depois, avisa se a restauração cai numa estrutura vital e pede
> confirmação. No disco físico, o registro fica numa pasta que só
> administradores gravam, e o programa recusa o registro se o dono ou as
> permissões da pasta ou do arquivo estiverem errados. Antes ele ficava numa
> pasta que qualquer programa do usuário gravava, e um programa sem
> privilégio poderia plantar um registro para o editor elevado aplicar."

---

### P2. Módulo de criptografia (detecção de BitLocker e SHA-256)

**Levantado em:** 17/11/2026. **Resolvido em 01/12/2026** nas opções 1 e 2;
as opções 3 e 4 foram decididas como não fazer agora (ver "P2 (resto)" em
Abertas).

**O que foi feito:**

1. **Detecção de BitLocker** (`src/particao/tabela_particoes.cpp`,
   `analisaSetorDeBoot`): novo palpite `PalpiteDeSistemaDeArquivos::BitLocker`
   ("BitLocker (cifrado)"), reconhecido pelo OEM `-FVE-FS-` no setor de boot
   ou pelo GUID do BitLocker (`4967D63B-2E29-4AD8-8399-F6A339E3D001`) nos
   deslocamentos 160 (Windows 7) e 424 (BitLocker To Go). É testado **antes**
   da FAT, porque o BitLocker To Go mantém um BPB de FAT plausível (o do
   volume de descoberta). `montar()` não tenta FAT nem NTFS sobre um volume
   BitLocker, e a CLI e a GUI explicam por que não montam
   (`explicacaoDoBitLocker()`: criptografia em nível de volume × EFS em nível
   de arquivo). Decifrar continua fora de escopo.
2. **SHA-256 dentro do programa** (`include/disco/nucleo/sha256.hpp`,
   `src/nucleo/sha256.cpp`, FIPS 180-4, sem biblioteca externa) e o comando
   novo **`hash <alvo> [--particao=N] [--lba=N] [-n setores]`**
   (`src/cli/comandos_hash.cpp`), que lê direto do meio físico, por baixo do
   cache.

**Testes:** `tests/teste_cripto.cpp`, 11 casos: os quatro vetores do NIST
(vazio, `abc`, 448 bits, um milhão de `a` entregue em pedaços irregulares),
reinício depois de `finalizar`, um bit muda o resumo, volume FAT32 válido
monta, `-FVE-FS-` é BitLocker, **BitLocker To Go (FAT válida + GUID no 424)
é BitLocker e não monta**, GUID no 160, e o texto da explicação.

**Conferido na CLI (01/12):** `disco-cli hash demo.img` deu
`8316AF1D...97F8E853`, igual ao `Get-FileHash` e ao SHA-256 original citado
no roteiro.

**Não conferido:** um volume BitLocker **real** (só fabricados nos testes).

---

### P3. Logs da aplicação (diário de operações)

**Levantado em:** 17/11/2026. **Resolvido em 01/12/2026.**

**O que foi feito:**

- Novo módulo `include/disco/nucleo/diario.hpp` / `src/nucleo/diario.cpp`
  (camada 0). Arquivo `%LOCALAPPDATA%\DiskEditor\diskeditor.log`, o mesmo
  para CLI e GUI, uma linha por evento:

  ```
  2026-12-01T00:42:59 cli 27044 INFO  desfazer   anotacao 1 desfeita: LBA 4098 + 1 setor(es) em copia.img
  ```

  Rotação em 1 MiB para `diskeditor.log.1`. A linha de comando entra sem
  os valores que podem ser conteúdo (corrigido na validação final de 01/12:
  antes ia inteira, com os bytes do `editar`). Quebras de linha e caracteres
  de controle na mensagem viram espaço (uma mensagem vinda do disco não
  forja linha). Nunca lança. **Nunca grava conteúdo de setor.**
- Desligado até o executável ligar: a CLI (`src/cli/main.cpp`) e a GUI
  (`src/ui/aplicativo.cpp`) ligam; os testes não, e não sujam o diário do
  usuário. `DISKEDITOR_DIARIO=0` desliga; outro valor troca o arquivo.
- O que é registrado, e onde:
  - **comando** (CLI): a linha de comando e o código de saída, com a
    mensagem de erro quando há exceção;
  - **abrir** (camada 1): imagem ou disco físico, modo (leitura ou escrita),
    tamanho; falha ao abrir disco físico (o acesso negado sem administrador);
  - **recusa**: somente leitura, faixa protegida, disco do sistema (camada 1
    e GUI), escrita cancelada, escrita não feita porque o registro de
    desfazer não pôde ser gravado;
  - **escrita**: anotação, LBA, setores, bytes alterados, se a releitura
    conferiu; falha e divergência como ERRO;
  - **desfazer**: feito, recusado (disco não confere), cancelado; **forçado
    ou sobre faixa protegida vai como AVISO**, porque é o que um registro
    adulterado faria;
  - **registro**: registro de desfazer recusado por falta de proteção (P1);
  - **estrutura**: achados de gravidade Erro da tabela de partições (CRC da
    GPT, cadeia de EBR circular...);
  - **eventos**: cada linha do registro do vetor de eventos, que antes só
    era impresso no console;
  - **hash**: o resumo calculado, para servir de prova depois;
  - **gui / sessao**: todo erro que a interface mostra, início e fim.

**Testes:** `tests/teste_diario.cpp`, 6 casos: desligado por padrão, formato
da linha, quebra de linha não forja linha nova, rotação, a camada 1
registrando escrita, recusa e desfazer **sem** hexdump de setor, caminho
padrão.

**Conferido na CLI (01/12):** o diário da sequência editar → desfazer
cancelado → desfazer feito → desfazer de registro forjado saiu com uma linha
por passo, sem bytes de setor.
