# Parte I — Como o código funciona

Esta parte explica o DiskEditor **por dentro**: como o repositório está
organizado, quais são os tipos que todo o resto usa e, principalmente, o
**caminho que uma operação percorre** pelas camadas, do `main` até o byte no
disco. Os trechos de código são cópias do código atual, não pseudocódigo. A
Parte II detalha cada módulo; a Parte III traz as regras da arquitetura; o
Apêndice lista todos os arquivos com a descrição escrita no cabeçalho de cada
um.

---

## 1. O que o programa faz, em três frases

1. Ele lê um disco (ou uma imagem `.img`) **setor por setor**, sem pedir nada
   ao sistema de arquivos do Windows.
2. Ele **interpreta os bytes por conta própria**: tabela de partições (MBR e
   GPT), sistemas de arquivos (FAT32 e NTFS) e o superbloco do ext4.
3. Ele **edita setores com segurança**: cada escrita é anotada antes de
   acontecer, relida depois e pode ser desfeita.

Em volta disso, os conceitos da disciplina aparecem como a infraestrutura que o
programa usa: o cache de setores é a memória virtual, o escalonador de E/S é a
fila de prontos, o registro de desfazer é um journal, o recorte de partição é o
par base/limite, e há um deadlock real entre recursos do programa.

---

## 2. Organização do repositório

```
include/disco/      cabeçalhos públicos, um subdiretório por camada
  nucleo/             camada 0: bytes, tarefas, travas, banqueiro, CPU, eventos
  dispositivo/        camada 1: Dispositivo, cache, escalonador, desfazer
  particao/           camada 2: MBR, GPT, tabela de partições
  arquivos/           camada 3: interface comum, FAT32, NTFS, ext4, Pi
  cli/ ui/ didatico/  camada 4: linha de comando, janela, modo didático
src/                a implementação, com a mesma divisão
tests/              um executável de teste por módulo, sem framework
scripts/            teste em alvo físico (VHD / pendrive / disco real)
docs/               arquitetura, guia, relatório, roteiro, ementa
external/           a biblioteca de interface gráfica (única dependência)
```

**Build.** `CMakeLists.txt` coleta os fontes por *glob*: criar um `.cpp` novo
numa das pastas basta para ele entrar no build. Saem três tipos de alvo:

| Alvo | O que é |
|---|---|
| `libdisco.a` | as camadas 0 a 3 e o modo didático — tudo que não é interface |
| `disco-cli.exe` | a linha de comando (camada 4b) ligada à biblioteca |
| `diskeditor.exe` | a interface gráfica (camada 4a) ligada à biblioteca |
| `teste_*.exe` | um por arquivo `tests/teste_*.cpp`, registrados no `ctest` |

`compilar.ps1` prepara o PATH com o GCC 14 portátil e o Ninja e chama o CMake.
`.\compilar.ps1 -Testar` compila tudo e roda a suíte.

**Por que uma biblioteca separada.** Os testes e a CLI exercitam exatamente o
mesmo código que a janela usa. Se um teste passa, o que passou é o código que
o usuário roda, não uma cópia.

---

## 3. Os tipos que todo o resto usa

### 3.1 `Lba` e `Dispositivo` — a fronteira com o hardware

`Lba` é um número de setor (`std::uint64_t`). `Dispositivo`
(`include/disco/dispositivo/dispositivo.hpp`) é a **única** porta de entrada
aos dados do meio físico:

```cpp
class Dispositivo {
public:
    virtual ~Dispositivo() = default;
    [[nodiscard]] virtual const InfoDispositivo& info() const = 0;
    virtual void lerSetores(Lba inicio, std::size_t quantidade,
                            std::span<std::byte> destino, Prioridade prioridade) = 0;
    virtual void escreverSetores(Lba inicio, std::size_t quantidade,
                                 std::span<const std::byte> origem, Prioridade prioridade) = 0;
    virtual void sincronizar() {}
    // ... ler(), lerFaixa(), escreverFaixa(): auxiliares sobre as duas acima
};
```

Tudo acima da camada 1 só sabe pedir setores. FAT32 e NTFS não sabem se a
origem é um `.img` ou `\\.\PhysicalDrive0` — é a **independência de
dispositivo** do slide 01, e o papel do driver do slide 05.

Implementações concretas (todas são `Dispositivo`):

| Classe | Onde | O que faz |
|---|---|---|
| imagem | `src/dispositivo/imagem.cpp` | lê e grava um arquivo `.img` |
| disco físico | `src/dispositivo/disco_fisico_windows.cpp` | `CreateFileW` + `ReadFile` sobre `\\.\PhysicalDriveN` |
| `DispositivoDeVolume` | `src/dispositivo/imagem.cpp` | recorte de uma partição: base + limite |
| `EscalonadorDeIO` | `src/dispositivo/escalonador_io.cpp` | fila de requisições com política |
| `CacheDeSetores` | `src/dispositivo/cache_setores.cpp` | molduras, falta de página, substituição |
| `RegistroDeDesfazer` | `src/dispositivo/registro_desfazer.cpp` | journal e faixas protegidas |
| observador | `src/dispositivo/dispositivo_observado.cpp` | sinaliza falhas ao vetor de eventos |

As quatro últimas são **decoradores**: cada uma é um `Dispositivo` que envolve
outro `Dispositivo` e oferece a mesma interface com mais serviço.

`Prioridade` (`Interativa`, `Normal`, `Lote`) acompanha cada pedido e alimenta
o escalonador de E/S: a navegação do usuário é `Interativa`, uma varredura de
fundo é `Lote`.

### 3.2 As três exceções

| Exceção | Quando | Exemplo |
|---|---|---|
| `ErroDeDispositivo` | o meio falhou ou o pedido não cabe nele | setor ilegível, LBA além do fim |
| `ErroDeEstrutura` | os bytes não formam a estrutura esperada | campo fora de faixa, assinatura errada |
| `EscritaNegada` | uma regra de proteção recusou a escrita | faixa vital, meio somente leitura, disco do sistema |

A regra 4 da arquitetura diz que **estrutura inválida não lança, relata**: um
disco corrompido também precisa ser inspecionável. Por isso as estruturas
decodificadas têm um vetor `achados` (com gravidade e LBA), e `ErroDeEstrutura`
fica reservado para o que impede continuar.

### 3.3 `SistemaDeArquivos` — o contrato da camada 3

`include/disco/arquivos/sistema_arquivos.hpp` define as perguntas que qualquer
sistema de arquivos responde:

| Método | Pergunta | Equivale a |
|---|---|---|
| `listar(dir)` | que arquivos há neste diretório? | leitura de diretório |
| `localizar(caminho)` | onde está este arquivo? | OPEN |
| `faixasDe(entrada)` | que clusters ele ocupa, em que ordem? | alocação |
| `ler(entrada, offset, n)` | qual o conteúdo? | READ |
| `escrever(...)` | grava conteúdo existente | WRITE |
| `clusterLivre`, `espacoLivre` | o que está livre, e como isso é anotado? | gerência de espaço livre |
| `donoDoCluster` | de quem é este cluster? | a pergunta inversa |
| `faixasVitais` | o que não pode ser escrito? | proteção |

`VolumeFAT32` e `VolumeNTFS` implementam essa interface. Por isso a navegação,
o mapa e o editor hexadecimal funcionam igual nos dois sem uma linha de
condicional — é a camada de sistema de arquivos virtual de um núcleo real.

---

## 4. Fluxo 1 — `disco-cli ls t.img --particao=1`

Este é o caminho completo de um comando de leitura. Vale a pena segui-lo com o
código aberto ao lado.

### 4.1 `main` escolhe o comando

`src/cli/main.cpp`. O primeiro argumento é o nome do comando; o resto é
separado em posicionais e opções (`--chave=valor`, `--chave`, `-n 4`).

```cpp
const Comando* comando = RegistroDeComandos::instancia().encontrar(nome);
...
try {
    return comando->executar(separarArgumentos(argc, argv, 2));
} catch (const std::exception& e) {
    std::fprintf(stderr, "erro: %s\n", e.what());
    return 2;
}
```

Toda exceção do programa termina aqui, com uma linha de erro e código 2. Alguns
comandos devolvem 3 de propósito (escrita recusada por proteção).

**Como os comandos se registram.** Cada arquivo `src/cli/comandos_*.cpp` cria
objetos estáticos `RegistraComando`; o construtor insere o comando no registro
antes de `main` começar:

```cpp
const RegistraComando regLs{{
    "ls",
    "lista um diretorio lendo as estruturas direto do disco",
    "ls <alvo> [caminho] [--particao=N] [--apagados] [--mostrar-passos]",
    comandoLs,
}};
```

Acrescentar um comando não exige mexer no `main`. A interface gráfica faz o
mesmo com os painéis (`RegistroDePaineis`).

### 4.2 `abrirAlvo` monta a pilha de dispositivos

`src/cli/alvo.cpp`. Decide se o alvo é disco físico ou imagem, abre o meio e
lê as opções de cache, escalonador e registro de desfazer:

```cpp
DispositivoPtr meio;
if (pareceDispositivo(alvo)) {
    meio = abrirDiscoFisico(alvo, escrita);   // recusa o disco do sistema
} else {
    meio = abrirImagem(alvo, escrita, setor);
}
...
return montarPilha(std::move(meio), cache, escalonamento, desfazer);
```

`abrirDiscoFisico` pergunta ao próprio dispositivo a que disco ele pertence
(`IOCTL_STORAGE_GET_DEVICE_NUMBER`) e recusa a escrita se for o disco do
sistema — por identidade, não pelo texto do caminho.

### 4.3 `montarPilha` empilha os decoradores

`src/dispositivo/pilha.cpp`. A ordem é decidida num lugar só:

```cpp
auto escalonador = std::make_shared<EscalonadorDeIO>(std::move(meio), configDeEscalonamento);
DispositivoPtr atual = escalonador;
if (configDeCache.molduras > 0) {                 // --cache=0 tira o cache
    auto cache = std::make_shared<CacheDeSetores>(std::move(atual), configDeCache);
    atual = cache;
}
auto desfazer = std::make_shared<RegistroDeDesfazer>(std::move(atual), std::move(configDeDesfazer));
pilha.topo = std::move(desfazer);
```

Resultado:

```
cliente → RegistroDeDesfazer → CacheDeSetores → EscalonadorDeIO → meio
```

- O **desfazer fica no topo** para ver a escrita antes de qualquer cache — senão
  anotaria como "antes" um conteúdo que o cache já alterou.
- O **escalonador fica embaixo do cache**: escalonar pedidos que o cache
  atenderia seria medir uma fila que não existe.
- Quem está em cima recebe **só `topo`**. Não há como obter o meio: é a
  montagem, e não a disciplina de quem chama, que garante que nenhuma escrita
  escapa do journal.

### 4.4 `montarDaLinhaDeComando` acha a partição e monta o volume

```cpp
const auto tabela = lerTabelaDeParticoes(*pilha.topo);
const auto particao = tabela.particaoNumero(aberto.numeroDaParticao);
aberto.dispositivo = recortarVolume(pilha.topo, particao->primeiroSetor,
                                    particao->quantidadeDeSetores, ...);
aberto.sistema = montar(aberto.dispositivo);
...
for (auto faixa : aberto.sistema->faixasVitais()) {
    faixa.primeiroSetor += particao->primeiroSetor;   // LBA do volume -> LBA do disco
    pilha.desfazer->protegerFaixa(faixa);
}
```

Três coisas acontecem aqui:

1. **`lerTabelaDeParticoes`** (`src/particao/tabela_particoes.cpp`) lê o MBR
   no setor 0. Se encontrar o MBR protetor (tipo `0xEE`), ou se o setor 0 não
   descrever partição real, lê a GPT e confere os dois CRC32. Também reconhece
   o MBR híbrido e preenche as **lacunas** (espaço entre partições), que são a
   fragmentação externa do meio.
2. **`recortarVolume`** devolve um `DispositivoDeVolume`: o par base/limite.
3. **`montar`** (`src/arquivos/montagem.cpp`) identifica o sistema de arquivos
   pelo **conteúdo** do setor de boot, nunca pelo byte de tipo da tabela, que
   pode mentir. Se o palpite falhar, tenta cada implementação, e cada uma
   confere as próprias assinaturas.

Ao final, as estruturas vitais do volume (setor de boot, FAT, MFT, `$Bitmap`)
viram faixas protegidas no registro de desfazer.

### 4.5 O recorte: base e limite (slides 11 e 13)

```cpp
void lerSetores(Lba inicio, std::size_t quantidade, std::span<std::byte> destino,
                Prioridade prioridade) override {
    exigeSetoresValidos(inicio, quantidade);        // confere o LIMITE
    exigeBufferDeSetores(destino.size(), quantidade);
    disco_->lerSetores(base_ + inicio, quantidade, destino, prioridade);  // soma a BASE
}
```

O volume enxerga seus setores a partir de 0. Endereço físico = base + lógico;
acesso fora de `[0, limite)` é recusado. É exatamente o par de registradores da
MMU, e a violação de limites dos slides.

### 4.6 FAT32: percorrer a cadeia de clusters

`ls` chama `listar` no `VolumeFAT32`. Um diretório FAT é um arquivo comum cujo
conteúdo é um vetor de entradas de 32 bytes; para lê-lo é preciso seguir a
**cadeia** do diretório na FAT. O coração disso é `cadeiaDe`
(`src/arquivos/fat32/volume_fat32.cpp`):

```cpp
std::unordered_set<Cluster> visitados;
const std::uint64_t limite = bpb_.contagemDeClusters() + 1;
Cluster atual = primeiro;
while (true) {
    if (!visitados.insert(atual).second || r.clusters.size() > limite) {
        r.circular = true;             // cadeia circular: volume corrompido
        break;
    }
    r.clusters.push_back(atual);
    std::uint32_t proximo = entradaDaFat(atual);   // a entrada guarda o PRÓXIMO
    if (proximo >= kFatFimDeCadeia) { r.terminouEmFimDeCadeia = true; break; }
    ...
    atual = proximo;
}
```

É a **alocação encadeada** do slide 15, literal: a entrada do cluster N guarda
o número do próximo. O conjunto `visitados` impede que um volume malicioso com
cadeia circular trave o programa.

Depois, `diretorio.cpp` decodifica as entradas: o fim do diretório é o
primeiro byte `0x00`; um arquivo apagado tem o primeiro byte trocado por `0xE5`
(o programa mostra `?`); o nome longo vem em entradas extras de atributo
`0x0F`, em UTF-16 e em ordem inversa, amarradas ao nome 8.3 por uma soma de
verificação.

### 4.7 E no NTFS?

O mesmo `listar`, implementado por `VolumeNTFS`. Lá, um diretório é um registro
da MFT cujo atributo `$INDEX_ROOT` (e, se grande, `$INDEX_ALLOCATION` em blocos
`INDX`) guarda uma árvore B+ de nomes. Antes de interpretar qualquer registro
MFT ou bloco INDX, o código **desfaz o fixup**: os 2 últimos bytes de cada
setor são uma cópia do número de sequência, e os bytes verdadeiros estão num
vetor no cabeçalho. O conteúdo de um arquivo não residente é descrito por
**data runs**: pares (comprimento, deslocamento com sinal) — a alocação
indexada do slide 15 na forma mais econômica.

---

## 5. Fluxo 2 — uma leitura descendo a pilha

Quando `VolumeFAT32` pede um setor, o pedido desce:

```
VolumeFAT32 ─ lerSetores ─▶ DispositivoDeVolume (soma a base)
            ─▶ RegistroDeDesfazer (confere se a faixa permite leitura)
            ─▶ CacheDeSetores (acerto? devolve da moldura; falta? carrega)
            ─▶ EscalonadorDeIO (enfileira; a thread servidora atende pela política)
            ─▶ meio (.img ou PhysicalDrive)
```

### 5.1 O cache: falta de página e substituição (slide 12)

`src/dispositivo/cache_setores.cpp`, função `residir`:

```cpp
const std::size_t achado = localizar(inicioDeBloco);
if (achado != quadros.size()) {
    ++est.acertos;
    q.meta.referenciada = true;         // bit de referência (NRU/relógio)
    ++q.meta.acessos;                   // contador do LFU
    q.meta.ultimoAcesso = ++relogioLogico;  // marca de tempo do LRU
    return achado;
}
++est.faltas;                           // page fault
const std::size_t vitima = escolherVitima();
if (q.meta.valida) {
    ++est.substituicoes;
    gravarQuadro(q);                    // page out, se estava suja
}
abaixo->lerSetores(inicioDeBloco, setores, q.dados, Prioridade::Normal);  // page in
```

| Memória virtual | Cache de setores |
|---|---|
| página | bloco de setores |
| moldura | quadro do cache |
| ETP com bits V, M, R | metadados do quadro: `valida`, `modificada`, `referenciada` |
| falta de página | bloco ausente, contado em `faltas` |
| page out | quadro sujo gravado na substituição |

As seis políticas de substituição (FIFO, LRU, NRU, LFU, segunda chance,
aleatória) diferem só em `escolherVitima`. Com escrita preguiçosa
(`--preguicosa`), um bloco modificado só vai ao meio na substituição ou em
`sincronizar()` — é o *dirty bit* em ação.

### 5.2 O escalonador de E/S (slide 10, aplicado ao disco)

`EscalonadorDeIO` não atende o pedido na hora: põe a requisição numa fila, e
uma thread servidora a retira segundo a política (FCFS, SJF, circular com
quantum, prioridade, múltiplas filas, SSTF, SCAN, C-SCAN). Quem pediu espera
numa variável de condição até a requisição ser atendida. Mede turnaround,
espera e deslocamento do "cabeçote" (o LBA corrente).

---

## 6. Fluxo 3 — `editar` e `desfazer`

```
disco-cli editar t.img 3000 0 DEADBEEF --escrita --sim
```

`src/cli/comandos_editar.cpp`:

1. abre o alvo com escrita liberada (sem `--escrita`, o meio é somente leitura
   e a recusa vem pela regra — código 2);
2. protege as faixas do particionamento (MBR, cabeçalhos e vetores da GPT) e,
   com `--particao`, as estruturas vitais do sistema de arquivos;
3. carrega o registro existente (`<alvo>.desfazer.txt`, ou
   `%ProgramData%\DiskEditor\PhysicalDriveN.desfazer.txt` para disco físico, numa
   pasta que só administradores gravam e que é conferida antes de ler);
4. calcula os setores afetados, lê o "antes", monta o "depois" e grava pelo
   `topo` da pilha.

A gravação passa pelo `RegistroDeDesfazer::escreverSetores`
(`src/dispositivo/registro_desfazer.cpp`), que tem sete passos:

| Passo | O que faz |
|---|---|
| 1 | confere os **bits de proteção** da faixa; se sobrepõe faixa vital, `EscritaNegada` (código 3) |
| 2 | lê o conteúdo anterior: o registro de undo propriamente dito |
| 3 | pede confirmação (na GUI; na CLI, `--sim`) |
| 4 | **anota e salva o registro em arquivo ANTES de gravar** (write-ahead) |
| 5 | grava; se a gravação falhar, retira a anotação |
| 6 | **relê e compara** o que foi gravado |
| 7 | marca a anotação como verificada |

O passo 4 é a regra do journaling (slide 16): o registro vai para o disco antes
do dado. Se o registro não puder ser salvo, a escrita não acontece — antes desta
regra, num disco físico, a escrita acontecia e o registro se perdia.

`desfazer` lê o arquivo de registro, confere que o disco ainda contém o
"depois" de cada anotação e regrava o "antes". A conferência fica no próprio
`RegistroDeDesfazer::desfazer`, na camada 1, e vale para a CLI e para a GUI: se
o disco mudou por fora, ou se o registro é de outro disco que recebeu o mesmo
número `PhysicalDriveN`, a restauração é recusada com `EscritaNegada`, salvo
com `--forcar`. O teste de ponta a ponta é: SHA-256 da imagem
antes de editar = SHA-256 depois de desfazer.

**No disco físico**, o passo 1 do fluxo (abrir com escrita) faz mais uma coisa,
dentro de `DiscoFisicoWindows` (`src/dispositivo/disco_fisico_windows.cpp`). O
Windows nega escrita crua em setores de um volume montado, então a camada 1
procura os volumes que ficam naquele disco, **trava** cada um
(`FSCTL_LOCK_VOLUME`) e o **desmonta** (`FSCTL_DISMOUNT_VOLUME`). A trava fica
com o processo enquanto o disco estiver aberto. Se um volume estiver em uso, a
abertura é recusada com a explicação. Esse caminho foi descoberto no primeiro
teste em hardware real (01/12/2026): sem ele, nenhuma escrita em pendrive
formatado funcionava. Com ele, o mesmo fluxo de `editar` → `desfazer` devolveu
o SHA-256 do pendrive inteiro (3,84 GiB) e o de um VHD idênticos ao original.

---

## 7. Fluxo 4 — a interface gráfica

`src/ui/aplicativo.cpp` cria a janela Win32 com contexto OpenGL 3 e roda o laço
de quadros. A cada quadro, cada painel registrado em `RegistroDePaineis` tem o
seu `desenhar(Sessao&)` chamado.

- **`Sessao`** (`include/disco/ui/painel.hpp`, `src/ui/sessao.cpp`) é o estado
  compartilhado: a pilha aberta, a tabela de partições, o volume montado, o
  caminho e o setor em foco, e o `GerenciadorDeTarefas`.
- **Um painel não decodifica nada.** Ele lê a `Sessao` e chama a camada 3.
- **Regra:** nenhum trabalho ilimitado em `desenhar()`. Varrer a tabela de
  arquivos ou montar o mapa de ocupação vira **tarefa** do
  `GerenciadorDeTarefas`; o painel desenha o resultado quando ele chega. É essa
  regra que torna a concorrência necessária.

Os 14 painéis: navegação, partições, hexadecimal, mapa de clusters, clusters
de um arquivo, dispositivo, cache, escalonador de E/S, escalonador de CPU,
tarefas, travas, desfazer, vetor de eventos e ajuda.

**A escrita pela GUI** segue o mesmo caminho da CLI. O botão "gravar no disco"
do painel hexadecimal pega a trava da `Sessao`, lê o setor pela pilha, altera
os bytes e chama `escreverSetores` no `topo`. A gravação passa, portanto, pelo
mesmo `RegistroDeDesfazer`, com as mesmas faixas protegidas e o mesmo arquivo
de registro da CLI. Uma recusa vira a mensagem "GRAVACAO RECUSADA - nada foi
escrito no disco". O "restaurar" do modal de desfazer chama
`RegistroDeDesfazer::desfazer(id)` depois de conferir o disco contra o
"depois". Como a GUI precisa estar elevada para abrir um disco físico, e o
Windows não deixa automatizar cliques numa janela elevada, esse caminho foi
testado no pendrive por `tests/gui/teste_gui_disco_fisico.cpp`. O teste
compila a mesma `Sessao` e chama o mesmo código de cada botão.

---

## 8. Fluxo 5 — `eventos --escrever` com Ctrl-Break

```
disco-cli eventos t.img --escrita --escrever=4096 -n 6 --byte=0x77 --injetar=ctrl-break@3
```

1. O `DespachanteDeEventos` (`src/nucleo/vetor_de_eventos.cpp`) tem um vetor
   de 10 entradas indexado por `TipoDeEvento`. Cada entrada diz a classe
   (síncrono = exceção, assíncrono = interrupção), se é mascarável, a
   prioridade e a rotina.
2. `escreverComInterrupcoes` (`src/dispositivo/dispositivo_observado.cpp`) lê
   o "antes", entra numa `SecaoSemInterrupcoes` (o equivalente a CLI/STI) e
   grava unidade por unidade, com um **ponto de atendimento** entre elas.
3. Um Ctrl-C (mascarável) que chega no meio fica **pendente**: a escrita termina
   e o Ctrl-C é atendido depois.
4. Um Ctrl-Break (**não mascarável**) passa sempre: as unidades já gravadas são
   desfeitas, da última para a primeira, com o "antes". A escrita termina
   inteira ou é desfeita inteira.
5. O despacho registra os cinco passos do slide: salva contexto, identifica a
   origem, obtém a rotina no vetor, trata, restaura.

As escritas passam pela mesma pilha (com journal em arquivo), então uma escrita
concluída pode ser desfeita com `desfazer --tudo`.

**Onde a analogia não vale:** nada roda em modo núcleo, não há IDT nem desvio
da CPU; a "fronteira de instrução" é um ponto que o código chama
explicitamente; o "contexto" é o nome da operação e a máscara, não
registradores.

---

## 9. Fluxo 6 — `cpu --comparar`

`src/nucleo/escalonador_cpu.cpp` é uma **simulação determinística** em
unidades de tempo inteiras. `escalonarCpu(carga, configuração)` avança o
relógio, move processos entre as filas (Nova → Pronta → Execução → Espera →
Pronta → … → Terminada) e grava cada fatia de CPU num diagrama de Gantt. No
fim, calcula por processo:

- turnaround = término − chegada;
- espera = turnaround − CPU − E/S;
- resposta = primeiro dispatch − chegada;

e, no total, utilização, throughput e trocas de contexto. `--comparar` roda a
mesma carga em todas as políticas. As convenções que mudam o resultado de um
exercício (ordem de entrada na fila num mesmo instante, empate, preempção só
por desigualdade estrita) estão fixadas no cabeçalho, para a conta bater com a
feita à mão.

---

## 10. Como os testes funcionam

- **Sem framework.** `tests/prova.hpp` define `PROVA("nome") { ... }`,
  `CONFERE`, `CONFERE_IGUAL` e `CONFERE_LANCA`. Uma falha não interrompe os
  outros casos; o executável devolve 0 só se tudo passou, e é isso que o
  `ctest` observa.
- **Fábricas.** `src/arquivos/fat32/fabrica.cpp`,
  `src/arquivos/ntfs/fabrica.cpp` e `src/arquivos/raspberry/fabrica_rpi.cpp`
  geram imagens **byte a byte** a partir da especificação. O leitor e o
  escritor foram escritos de forma independente: cada teste que passa é uma
  conferência cruzada. Nenhuma imagem binária está versionada.
- **Fuzzer.** `tests/teste_fuzz.cpp` parte das imagens das fábricas, troca bytes
  ao acaso com semente fixa (reprodutível) e roda todos os leitores. Critério:
  nunca cair, nunca travar, só recusar com mensagem.
- **Segurança.** `tests/teste_seguranca.cpp` tem um caso mínimo para cada
  defeito achado na revisão "a imagem é maliciosa", cada um falhando no código
  anterior à correção.
- **Mutação.** Os testes de travas e de eventos foram conferidos aplicando
  defeitos de propósito no código e verificando que algum caso falha.

---

## 11. Roteiro de leitura sugerido

Para estudar o código do zero, nesta ordem:

1. `include/disco/dispositivo/dispositivo.hpp` — a fronteira.
2. `src/dispositivo/pilha.cpp` — como os níveis se empilham.
3. `src/cli/main.cpp` e `src/cli/alvo.cpp` — a entrada de um comando.
4. `src/particao/mbr.cpp` e `src/particao/tabela_particoes.cpp`.
5. `include/disco/arquivos/sistema_arquivos.hpp` e `src/arquivos/montagem.cpp`.
6. `src/arquivos/fat32/bpb.cpp`, `volume_fat32.cpp`, `diretorio.cpp`.
7. `src/dispositivo/cache_setores.cpp` e `registro_desfazer.cpp`.
8. `src/nucleo/gerenciador_tarefas.cpp` e `gerenciador_travas.cpp`.
9. NTFS: `setor_de_boot.cpp`, `registro_mft.cpp`, `atributos.cpp`,
   `data_runs.cpp`, `indice.cpp`, `volume_ntfs.cpp`.
10. Os módulos novos: `escalonador_cpu.cpp`, `vetor_de_eventos.cpp`,
    `ext4/superbloco.cpp`.

Em cada arquivo, leia primeiro o comentário de cabeçalho (reproduzido no
Apêndice): ele diz o que o arquivo faz, a que slide corresponde e quais são as
armadilhas da estrutura.
