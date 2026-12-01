// ---------------------------------------------------------------------------
// src/didatico/topicos_arquivos.cpp  -  unidades 14 a 17
//
// Sistema de arquivos I, II e III e sistemas embarcados.
//
// E o nucleo do trabalho: aqui o conceito do slide tem um endereco em bytes.
// "Diretorio e uma tabela de simbolos que traduz nome em posicao" deixa de ser
// frase e passa a ser a entrada de 32 bytes do FAT32, com o offset de onde ela
// foi lida. Por isso cada topico deste grupo lista as estruturas reais
// correspondentes com o nome que elas tem na especificacao.
// ---------------------------------------------------------------------------
#include "disco/didatico/didatico.hpp"

namespace disco::didatico {

std::vector<Topico> topicosDeArquivos() {
    return {
    // -- unidade 14 --------------------------------------------------------
    {
        .id = "diretorio-tabela-de-simbolos",
        .nome = "Diretorio como tabela de simbolos",
        .unidade = 14,
        .slide = "14-SistemaArquivosI",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Cada particao guarda a sua estrutura de diretorios, ou tabela de\n"
            "conteudo do volume, com nome, localizacao, tamanho e tipo de cada\n"
            "arquivo. A frase-chave do slide e que o diretorio pode ser visto como\n"
            "uma TABELA DE SIMBOLOS que traduz o nome do arquivo em posicao. A\n"
            "partir de dois niveis e preciso informar nome E diretorio - o path.",
        .ondeNoPrograma =
            "SistemaDeArquivos::localizar resolve o caminho um nivel por vez, lendo "
            "setores: parte da raiz, acha a entrada com aquele nome e extrai dela a "
            "posicao (cluster inicial no FAT32, numero de registro MFT no NTFS). Cada "
            "EntradaDeDiretorio carrega origemLba e origemOffset: de onde, no disco "
            "cru, ela foi lida.",
        .comoObservar = "disco-cli ls demo.img \\SUBPASTA --particao=1 --mostrar-passos",
        .estruturasReais = {"entrada de diretorio de 32 bytes (FAT32)",
                            "$FILE_NAME e indice $I30 (NTFS)",
                            "BPB_RootClus", "registro MFT 5 (raiz)"},
    },
    {
        .id = "metodos-de-acesso",
        .nome = "Metodos de acesso: sequencial, direto e indexado",
        .unidade = 14,
        .slide = "14-SistemaArquivosI",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Acesso sequencial: a informacao e processada um registro apos o outro,\n"
            "na ordem de gravacao - o modelo da fita. Acesso direto ou relativo: o\n"
            "arquivo e uma sequencia numerada de blocos de registros de tamanho fixo,\n"
            "e pode-se ler o bloco 14, depois o 53 e gravar o 7. Acesso por chave ou\n"
            "indexado: pesquisa-se um arquivo de indice e usa-se o apontador para\n"
            "fazer acesso direto.",
        .ondeNoPrograma =
            "Ler o cluster N de um arquivo FAT32 obriga a percorrer N entradas da FAT "
            "(sequencial); no NTFS basta somar comprimentos de data runs (direto). O "
            "comando alocacao imprime quantos saltos cada caminho custa. O indice $I30 "
            "do NTFS e o acesso por chave, indexado pelo nome.",
        .comoObservar = "disco-cli alocacao demo.img \"\\RELATORI.TXT\" --particao=1",
        .estruturasReais = {"cadeia da FAT", "data runs do $DATA", "$INDEX_ROOT / $INDEX_ALLOCATION"},
    },
    {
        .id = "atributos-de-arquivo",
        .nome = "Atributos de arquivo",
        .unidade = 14,
        .slide = "14-SistemaArquivosI",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Atributos sao as informacoes de controle do arquivo. Os slides separam\n"
            "os imutaveis por natureza (organizacao, data e hora de criacao), os\n"
            "alterados pelo sistema (tamanho, ultimo acesso, backup realizado) e os\n"
            "do usuario (protecao, tamanho maximo, senha). A tabela cobrada e\n"
            "TAMANHO, PROTECAO, DONO, CRIACAO, BACKUP, ORGANIZACAO, SENHA.",
        .ondeNoPrograma =
            "AtributosDeArquivo e os campos de data de EntradaDeDiretorio, lidos do "
            "DISCO e nao da API do Windows: byte de atributos e campos de data e hora "
            "da entrada de 32 bytes no FAT32; $STANDARD_INFORMATION (as quatro datas "
            "MACE) no NTFS.",
        .comoObservar = "disco-cli ls demo.img \\ --particao=1",
        .estruturasReais = {"byte de atributos (R/H/S/A/D/V)", "$STANDARD_INFORMATION"},
    },
    {
        .id = "particao-minidisk",
        .nome = "Particao, minidisk, volume",
        .unidade = 14,
        .slide = "14-SistemaArquivosI",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A particao - tambem chamada minidisk, volume ou disco virtual - e uma\n"
            "estrutura de BAIXO NIVEL em que arquivos e diretorios residem. Todo\n"
            "disco tem no minimo uma, cada uma e tratada como um disco separado, e\n"
            "particoes do mesmo disco podem ter sistemas de arquivos DIFERENTES.",
        .ondeNoPrograma =
            "A camada 2 (MBR e GPT) encontra as particoes e recortarVolume entrega "
            "cada uma como dispositivo independente com LBA recomecando em zero. A "
            "identificacao do sistema de arquivos vem sempre do conteudo do setor de "
            "boot: o byte de tipo do MBR e o GUID da GPT sao declaratorios e podem "
            "mentir.",
        .comoObservar = "disco-cli particoes demo.img",
        .estruturasReais = {"tipo 0x0C do MBR", "GUID de tipo de particao da GPT"},
    },
    {
        .id = "estrutura-de-diretorios",
        .nome = "Nivel unico, dois niveis (MFD/UFD) e arvore",
        .unidade = 14,
        .slide = "14-SistemaArquivosI",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Em nivel unico todos os arquivos ficam num so diretorio e nao pode haver\n"
            "nomes repetidos. Em dois niveis ha um UFD por usuario e um MFD acima,\n"
            "indexado pelo nome do usuario. Na arvore a raiz e o MFD, os galhos sao os\n"
            "UFD e as folhas sao os arquivos; diretorios tambem sao tratados como\n"
            "arquivos, com atributos.",
        .ondeNoPrograma =
            "A raiz plana de uma particao FAT32 pequena e o nivel unico; a imagem de "
            "demonstracao tem subdiretorios em dois niveis para exercitar a arvore. No "
            "FAT32 o subdiretorio e um arquivo com o bit ATTR_DIRECTORY (0x10) e sua "
            "propria cadeia de clusters; no NTFS e um registro MFT como qualquer outro.",
        .comoObservar = "disco-cli ls demo.img \\SUBPASTA\\NIVEL2 --particao=1",
        .estruturasReais = {"ATTR_DIRECTORY (0x10)", "entradas . e ..",
                            "referencia ao pai no $FILE_NAME"},
    },
    {
        .id = "organizacao-de-arquivo",
        .nome = "Organizacao: sequencia nao estruturada de bytes",
        .unidade = 14,
        .slide = "14-SistemaArquivosI",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A organizacao e o modo como os dados estao internamente armazenados, e e\n"
            "definida na criacao. A forma mais simples e a sequencia nao estruturada\n"
            "de bytes: o sistema operacional nao impoe estrutura logica alguma e a\n"
            "aplicacao define tudo. A alternativa e a organizacao indexada, com\n"
            "registros.",
        .ondeNoPrograma =
            "O atributo $DATA do NTFS e a cadeia de clusters do FAT32 nao interpretam "
            "o conteudo: SistemaDeArquivos::ler devolve bytes. Quem decide o que eles "
            "significam e o comando cat --hex, do lado de fora.",
        .comoObservar = "disco-cli cat demo.img \"\\LEIAME.TXT\" --particao=1 --hex",
        .estruturasReais = {"$DATA", "cadeia de clusters"},
    },
    {
        .id = "system-calls-de-arquivo",
        .nome = "System calls CREATE, OPEN, READ, WRITE, CLOSE, DELETE",
        .unidade = 14,
        .slide = "14-SistemaArquivosI",
        .procedencia = Procedencia::Slide,
        .conceito =
            "As operacoes de entrada e saida sobre arquivos sao oferecidas por system\n"
            "calls, que fazem a traducao de nomes em enderecos, a leitura e a gravacao\n"
            "dos dados e a criacao e eliminacao de arquivos, dando uma interface\n"
            "simples e uniforme entre a aplicacao e os dispositivos.",
        .ondeNoPrograma =
            "A interface SistemaDeArquivos e o LADO DE DENTRO dessas chamadas: "
            "localizar e o OPEN, ler e o READ, escrever e o WRITE, listar e a operacao "
            "de diretorio. A diferenca e que aqui a chamada e atendida pelo proprio "
            "programa, lendo o disco - e esse e o trabalho.",
        .comoObservar = "disco-cli ls demo.img \\ --particao=1",
        .estruturasReais = {"SistemaDeArquivos::localizar", "SistemaDeArquivos::ler"},
    },

    // -- unidade 15 --------------------------------------------------------
    {
        .id = "alocacao-contigua",
        .nome = "Alocacao contigua",
        .unidade = 15,
        .slide = "15-SistemaArquivosII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O arquivo e armazenado em blocos sequencialmente dispostos: um arquivo\n"
            "de n blocos exige uma cadeia de n blocos consecutivos, e o disco e visto\n"
            "como um grande vetor. O registro de diretorio e 'Arquivo | Bloco inicial\n"
            "| Extensao'. Problemas: a fragmentacao dos espacos livres e a dificuldade\n"
            "de saber o tamanho final na criacao; o remedio e a desfragmentacao.",
        .ondeNoPrograma =
            "Uma UNICA FaixaDeClusters e alocacao contigua. No NTFS, um arquivo nao "
            "fragmentado e um unico data run - e o data run E, literalmente, a tabela "
            "'Arquivo | Bloco | Extensao' do slide.",
        .comoObservar = "disco-cli alocacao demo.img \"\\BINARIO.DAT\" --particao=1",
        .estruturasReais = {"data run unico", "FaixaDeClusters"},
    },
    {
        .id = "alocacao-encadeada",
        .nome = "Alocacao encadeada e extents",
        .unidade = 15,
        .slide = "15-SistemaArquivosII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Os blocos sao ligados logicamente, independentemente da localizacao\n"
            "fisica: cada bloco guarda o ponteiro para o seguinte. A quebra do arquivo\n"
            "em varios pedacos chama-se extents. Problemas: a fragmentacao custa tempo\n"
            "de acesso, o endereco do proximo bloco gasta espaco, e o esquema SO\n"
            "permite acesso sequencial aos blocos.",
        .ondeNoPrograma =
            "A FAT32 e exatamente isso: cada entrada de 32 bits (28 uteis) contem o "
            "numero do PROXIMO cluster, e 0x0FFFFFF8 ou maior e fim de cadeia. O "
            "espaco gasto com o ponteiro e a propria FAT - e, como ha duas copias, e "
            "gasto duas vezes.",
        .comoObservar = "disco-cli alocacao demo.img \"\\RELATORI.TXT\" --particao=1",
        .estruturasReais = {"entrada da FAT de 28 bits", "EOC 0x0FFFFFF8", "FAT1 e FAT2"},
    },
    {
        .id = "alocacao-indexada",
        .nome = "Alocacao indexada e bloco de indice",
        .unidade = 15,
        .slide = "15-SistemaArquivosII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Os ponteiros de todos os blocos do arquivo ficam numa unica estrutura, o\n"
            "bloco de indice. Como nao se guarda o proximo bloco em cada bloco,\n"
            "ganha-se espaco, e o esquema PERMITE ACESSO DIRETO a qualquer bloco do\n"
            "arquivo.",
        .ondeNoPrograma =
            "No NTFS, a lista de data runs dentro do atributo $DATA do registro MFT e "
            "o bloco de indice; quando nao cabe no registro, ela transborda para um "
            "$ATTRIBUTE_LIST. No ext4, o bloco de indice tem nome proprio: o i-node, "
            "com 12 ponteiros diretos, um indireto, um duplo e um triplo.",
        .comoObservar = "disco-cli alocacao demo.img \"\\RELATORI.TXT\" --particao=1 --didatico",
        .estruturasReais = {"lista de data runs", "$ATTRIBUTE_LIST", "i_block[15] do ext4"},
    },
    {
        .id = "espaco-livre-bitmap",
        .nome = "Espaco livre: tabela de mapa de bits",
        .unidade = 15,
        .slide = "15-SistemaArquivosII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Cada entrada do bitmap esta associada a um bloco do disco e vale 0 para\n"
            "livre e 1 para ocupado. A desvantagem apontada e o gasto de memoria: cada\n"
            "bloco exige uma entrada, e o custo e constante, independente da ocupacao.",
        .ondeNoPrograma =
            "EspacoLivre::Representacao::Bitmap. No NTFS a estrutura e o arquivo de "
            "metadados $Bitmap (registro MFT 6), um bit por cluster, com a mesma "
            "convencao 0/1 do slide. O comando mapa imprime o tamanho da estrutura em "
            "bytes para o volume em questao.",
        .comoObservar = "disco-cli livres demo.img --particao=1",
        .estruturasReais = {"$Bitmap (registro MFT 6)", "block bitmap do ext4"},
    },
    {
        .id = "espaco-livre-lista-encadeada",
        .nome = "Espaco livre: lista encadeada de blocos livres",
        .unidade = 15,
        .slide = "15-SistemaArquivosII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Cada bloco livre reserva uma area para indicar o proximo bloco livre; a\n"
            "partir do primeiro encontra-se toda a sequencia. O custo cresce com o\n"
            "espaco LIVRE: achar n blocos exige percorrer n elos.",
        .ondeNoPrograma =
            "EspacoLivre::Representacao::ListaEncadeada. No FAT32 a ponta dessa lista "
            "e o campo FSI_Nxt_Free do setor FSInfo, e a travessia e a propria FAT, "
            "procurando entradas 0x00000000.",
        .comoObservar = "disco-cli livres demo.img --particao=1",
        .estruturasReais = {"FSInfo (setor 1)", "FSI_Nxt_Free", "FSI_Free_Count"},
    },
    {
        .id = "espaco-livre-tabela-de-segmentos",
        .nome = "Espaco livre: tabela de segmentos (endereco + contador)",
        .unidade = 15,
        .slide = "15-SistemaArquivosII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O disco e visto como um conjunto de segmentos de blocos livres, e a\n"
            "tabela guarda o endereco do segmento e a quantidade de blocos livres\n"
            "nele. E a forma mais economica quando os livres estao agrupados, porque o\n"
            "custo cresce com a FRAGMENTACAO do espaco livre e nao com o tamanho dele.",
        .ondeNoPrograma =
            "EspacoLivre::segmentosLivres. E tambem a forma nativa dos data runs do "
            "NTFS - pares (comprimento, deslocamento) - e da extent tree do ext4. O "
            "comando livres imprime as TRES representacoes sobre os MESMOS dados, o "
            "que mostra que sao representacoes e nao informacoes distintas.",
        .comoObservar = "disco-cli livres demo.img --particao=1 --segmentos",
        .estruturasReais = {"EspacoLivre::Segmento", "data runs"},
    },
    {
        .id = "desfragmentacao",
        .nome = "Fragmentacao de arquivo e desfragmentacao",
        .unidade = 15,
        .slide = "15-SistemaArquivosII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A fragmentacao do arquivo ocasiona perda de tempo no acesso, e o\n"
            "proposito da desfragmentacao e justamente ganho de desempenho: reunir os\n"
            "extents de cada arquivo em blocos consecutivos.",
        .ondeNoPrograma =
            "SistemaDeArquivos::quantidadeDeFragmentos conta as descontinuidades da "
            "cadeia ou do vetor de data runs, e o comando alocacao traduz isso no custo "
            "concreto: quantos saltos de cabecote a leitura do arquivo inteiro exige.",
        .comoObservar = "disco-cli alocacao demo.img \"\\RELATORI.TXT\" --particao=1",
        .estruturasReais = {"quantidadeDeFragmentos()"},
    },
    {
        .id = "buffer-cache",
        .nome = "Buffer cache de disco",
        .unidade = 15,
        .slide = "15-SistemaArquivosII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O acesso ao disco e lento comparado a memoria principal, por causa da\n"
            "arquitetura dos discos magneticos. O buffer cache e a area de memoria\n"
            "reservada pelo sistema operacional para as operacoes de acesso ao disco, e\n"
            "a regra e que o sistema SEMPRE verifica o buffer cache antes do disco. As\n"
            "politicas de substituicao de bloco citadas sao FIFO e LRU.",
        .ondeNoPrograma =
            "CacheDeSetores, posicionado na pilha ACIMA do escalonador de E/S: so "
            "chega a fila o que o cache nao atendeu. EstatisticasDeCache::taxaDeAcerto "
            "e a medida da regra 'verifica o cache antes do disco'.",
        .comoObservar = "disco-cli bench demo.img --particao=1 --substituicao=todas",
        .estruturasReais = {"CacheDeSetores", "EstatisticasDeCache"},
    },
    {
        .id = "write-through",
        .nome = "Write-through x atualizacao periodica",
        .unidade = 15,
        .slide = "15-SistemaArquivosII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Blocos que ficam muito tempo so na memoria podem ser perdidos numa falta\n"
            "de energia. As duas solucoes dos slides sao uma rotina periodica que\n"
            "atualiza os blocos no disco, que gera muita E/S, ou o write-through\n"
            "cache, que atualiza o disco imediatamente a cada modificacao.",
        .ondeNoPrograma =
            "PoliticaDeEscrita::WriteThrough (padrao) e Preguicosa. Alem disso, toda "
            "escrita e RELIDA e comparada depois de gravar "
            "(RegistroDeDesfazer::verificar), o que e write-through levado a sua "
            "consequencia: nao basta mandar gravar, e preciso conferir.",
        .comoObservar = "disco-cli editar demo.img 4098 0 4C494E4841 --escrita --sim",
        .estruturasReais = {"ResultadoDeVerificacao", "PoliticaDeEscrita"},
    },
    {
        .id = "protecao-de-arquivo",
        .nome = "Protecao: leitura, gravacao, execucao, eliminacao",
        .unidade = 15,
        .slide = "15-SistemaArquivosII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O acesso e controlado por tipo de operacao: leitura (qualquer operacao em\n"
            "que o arquivo possa ser visualizado, inclusive copia), gravacao (qualquer\n"
            "alteracao de conteudo), execucao e eliminacao. Senhas liberam o acesso em\n"
            "sua totalidade e nao por operacao; grupos distinguem Owner, Group e All; a\n"
            "lista de controle de acesso (ACL) e por arquivo e tem alto overhead,\n"
            "porque todo acesso precisa ser verificado.",
        .ondeNoPrograma =
            "AtributosDeArquivo::somenteLeitura vem do byte de atributos do FAT32. O "
            "argumento didatico mais forte, porem, e negativo: o DiskEditor PASSA POR "
            "CIMA de toda essa protecao, porque le o dispositivo cru. Protecao de "
            "arquivo nao e protecao de disco.",
        .comoObservar = "disco-cli ls demo.img \\ --particao=1 --apagados",
        .estruturasReais = {"byte de atributos (R/H/S/A)", "$Secure / $SDS (DACL e ACEs)",
                            "i_mode, i_uid, i_gid do ext4"},
    },
    {
        .id = "confiabilidade-x-seguranca",
        .nome = "Confiabilidade (fisico) x seguranca (acesso indevido)",
        .unidade = 15,
        .slide = "15-SistemaArquivosII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A protecao tem dois niveis distintos. Confiabilidade e protecao FISICA:\n"
            "duplicacao de arquivos e mecanismos de recuperacao contra queda do\n"
            "sistema. Seguranca e protecao contra ACESSO INDEVIDO: remocao de discos,\n"
            "atributos de arquivo, senhas e listas de acesso.",
        .ondeNoPrograma =
            "Confiabilidade: o RegistroDeDesfazer guarda o conteudo anterior de cada "
            "escrita em arquivo persistente (o mecanismo de recuperacao contra crash), e "
            "a FAT32 tem duas copias da propria FAT. Seguranca: o modo somente leitura "
            "por padrao e a recusa de escrita no disco do sistema.",
        .comoObservar = "disco-cli registro demo.img --id=1",
        .estruturasReais = {"AnotacaoDeEscrita", "FAT1 e FAT2", "$MFTMirr"},
    },
    {
        .id = "lista-de-controle-de-acesso",
        .nome = "Lista de controle de acesso (ACL), dono e grupos",
        .unidade = 15,
        .slide = "15-SistemaArquivosII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A lista de controle de acesso e associada a cada arquivo e diz quais\n"
            "usuarios podem fazer quais operacoes. Pode ser extensa e tem alto\n"
            "overhead, porque todo acesso precisa ser verificado contra ela. Alguns\n"
            "sistemas combinam ACL com grupos (Owner, Group, All). No Windows, cada\n"
            "objeto tem DONO e uma DACL: uma lista de entradas (ACEs), cada uma com um\n"
            "sujeito (SID) e uma mascara de direitos (ler, gravar, apagar, trocar\n"
            "permissoes).",
        .ondeNoPrograma =
            "src/dispositivo/pasta_protegida.cpp. O registro de desfazer de um disco "
            "fisico e aplicado ao disco por um processo ELEVADO; se ficasse numa pasta "
            "que qualquer processo do usuario grava, um programa sem privilegio poderia "
            "plantar um registro forjado (o 'confused deputy'). Por isso a pasta "
            "%ProgramData%\\DiskEditor nasce com dono Administradores e uma DACL "
            "PROTEGIDA (sem heranca) so com Administradores e SYSTEM, mais uma entrada "
            "OWNER RIGHTS que tira do dono o direito implicito de trocar permissoes. "
            "Antes de ler ou gravar, conferirProtecao percorre a DACL entrada por "
            "entrada - e o 'todo acesso verificado' do slide - e recusa se algum SID "
            "nao confiavel tiver direito de escrita.",
        .comoObservar = "build\\teste_pasta_protegida.exe  (sem administrador);  depois de "
                        "uma escrita em disco fisico: icacls \"%ProgramData%\\DiskEditor\"",
        .estruturasReais = {"descritor de seguranca (dono + DACL)", "ACE: SID + mascara",
                            "SDDL O:BAD:P(A;OICI;FA;;;BA)", "$Secure / $SDS no NTFS"},
    },
    {
        .id = "criptografia-de-volume-e-de-arquivo",
        .nome = "Criptografia de volume (BitLocker) x de arquivo (EFS); hash x CRC",
        .unidade = 15,
        .slide = "nao consta dos slides",
        .procedencia = Procedencia::Extensao,
        .conceito =
            "EXTENSAO: os slides tratam a seguranca por senha, grupos e ACL. A cifra e a\n"
            "camada seguinte. Cifrar o VOLUME (BitLocker) acontece abaixo do sistema de\n"
            "arquivos: setor de boot, FAT, MFT e dados ficam ilegiveis sem a chave.\n"
            "Cifrar o ARQUIVO (EFS do NTFS) deixa a estrutura legivel e so o conteudo\n"
            "daquele arquivo cifrado. E um hash criptografico (SHA-256) nao e cifra:\n"
            "resume o conteudo de forma que mudar um bit muda tudo, ao contrario do\n"
            "CRC, que so pega erro acidental.",
        .ondeNoPrograma =
            "analisaSetorDeBoot reconhece o BitLocker pelo OEM '-FVE-FS-' ou pelo GUID "
            "4967D63B-... (o BitLocker To Go mantem uma FAT plausivel, por isso o teste "
            "vem antes da FAT) e o volume e explicado, nao montado. O EFS e detectado "
            "pela flag do atributo $DATA, e a leitura daquele arquivo e recusada. O "
            "comando hash calcula o SHA-256 (src/nucleo/sha256.cpp) para provar que o "
            "desfazer devolveu o disco bit a bit.",
        .comoObservar = "disco-cli hash demo.img",
        .estruturasReais = {"OEM '-FVE-FS-' no setor de boot",
                            "GUID do BitLocker nos deslocamentos 160 e 424",
                            "flag de criptografado do atributo NTFS", "SHA-256 (FIPS 180-4)"},
    },

    // -- unidade 16 --------------------------------------------------------
    {
        .id = "setor-e-geometria",
        .nome = "Setor de 512 bytes e geometria do disco",
        .unidade = 16,
        .slide = "16-SistemaArquivosIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O disco e dividido em setores de 512 bytes, e a capacidade e o numero\n"
            "total de setores vezes 512. Com a geometria antiga a conta e\n"
            "cilindros x cabecas x setores por trilha x 512 - o exemplo do slide da\n"
            "2448 x 16 x 63 = 2.467.584 setores, ou cerca de 1,17 GB.",
        .ondeNoPrograma =
            "InfoDispositivo::bytesPorSetorLogico e bytesPorSetorFisico, "
            "totalDeSetores e tamanhoEmBytes(). O comando info refaz a conta no alvo "
            "real e explica por que um setor fisico de 4096 bytes obriga ao "
            "alinhamento.",
        .comoObservar = "disco-cli info demo.img",
        .estruturasReais = {"IOCTL_DISK_GET_DRIVE_GEOMETRY_EX", "setor logico x fisico"},
    },
    {
        .id = "chs-x-lba",
        .nome = "CHS x LBA",
        .unidade = 16,
        .slide = "16-SistemaArquivosIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O esquema CHS enderecava por cilindro, cabeca e setor, e nao passava de\n"
            "1024 cilindros. O LBA (Logical Block Addressing) deu a cada setor um\n"
            "numero unico fornecido pelo BIOS, resolvendo o limite; a FAT32X chegou a\n"
            "deslocar a tabela de alocacao para o fim do disco para burlar a\n"
            "limitacao antiga.",
        .ondeNoPrograma =
            "Todo o programa endereca por LBA. Os campos CHS das entradas de particao "
            "do MBR sao decodificados e aparecem SATURADOS (0xFEFFFF) nos discos "
            "atuais - a prova de que o esquema foi abandonado, nao de que o campo "
            "sumiu. A GPT usa StartingLBA e EndingLBA de 64 bits.",
        .comoObservar = "disco-cli particoes demo.img",
        .estruturasReais = {"campos CHS do MBR", "StartingLBA / EndingLBA da GPT"},
    },
    {
        .id = "cluster",
        .nome = "Cluster (unidade de alocacao)",
        .unidade = 16,
        .slide = "16-SistemaArquivosIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O cluster, ou agrupamento, e a menor parte reconhecida pelo sistema\n"
            "operacional, formado por varios setores. Um arquivo maior que o cluster e\n"
            "distribuido em varios clusters, e a regra inviolavel e que UM CLUSTER NAO\n"
            "PODE PERTENCER A MAIS DE UM ARQUIVO.",
        .ondeNoPrograma =
            "InfoVolume::setoresPorCluster e bytesPorCluster, lidos de BPB_SecPerClus "
            "(FAT32) ou do setor de boot do NTFS. A regra do cluster unico e "
            "verificavel: donoDoCluster varre a tabela de arquivos e responde de quem e "
            "cada cluster.",
        .comoObservar = "disco-cli dono demo.img 49 --particao=1",
        .estruturasReais = {"BPB_SecPerClus", "setores por cluster do NTFS"},
    },
    {
        .id = "slack-space",
        .nome = "Slack space (fragmentacao interna)",
        .unidade = 16,
        .slide = "16-SistemaArquivosIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Arquivos ocupam sempre um multiplo do cluster, e o desperdicio no ultimo\n"
            "cluster e o slack space - a fragmentacao interna. A conta do slide:\n"
            "clusters = teto(tamanho / tamanho_do_cluster) e\n"
            "slack = clusters * tamanho_do_cluster - tamanho. Um arquivo de 100 KB com\n"
            "cluster de 8 KB usa 13 clusters, 104 KB, e perde 4 KB; com 32 KB usa 4\n"
            "clusters, 128 KB, e perde 28 KB.",
        .ondeNoPrograma =
            "EntradaDeDiretorio::slack() = tamanhoAlocado - tamanho. O comando slack "
            "refaz a conta para um arquivo real e faz o HEXDUMP dos bytes de slack, que "
            "frequentemente contem residuos de conteudo anterior, e soma o desperdicio "
            "de todos os arquivos do volume.",
        .comoObservar = "disco-cli slack demo.img \"\\LEIAME.TXT\" --particao=1",
        .estruturasReais = {"DIR_FileSize", "bytes entre o fim do arquivo e o fim do cluster"},
    },
    {
        .id = "familias-fat",
        .nome = "FAT12, FAT16 e FAT32: 12, 16 e 28 bits",
        .unidade = 16,
        .slide = "16-SistemaArquivosIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A FAT12 usa 12 bits de endereco de cluster e serve a disquetes; a FAT16\n"
            "usa 16 bits, dando 65.536 posicoes, e por isso precisa de unidades de\n"
            "alocacao maiores, com a tabela de eficiencia que vai de 98% com cluster de\n"
            "2 KB a 56% com 64 KB; a FAT32 usa 28 BITS, nao 32, reconhece discos de ate\n"
            "2 TB, aloca o diretorio raiz em qualquer parte do disco, permite\n"
            "redimensionar a particao e mantem copia de seguranca da propria FAT.",
        .ondeNoPrograma =
            "O tipo e determinado pela CONTAGEM DE CLUSTERS, conforme a especificacao, e "
            "nao pela string BS_FilSysType, que os slides observam ser meramente "
            "informativa. A mascara de 28 bits esta em entradaDaFat: os quatro bits "
            "altos sao reservados e ignorar-los e obrigatorio.",
        .comoObservar = "disco-cli volume demo.img --particao=1",
        .estruturasReais = {"contagem de clusters", "BS_FilSysType (declaratorio)",
                            "mascara 0x0FFFFFFF"},
    },
    {
        .id = "fat1-fat2-fsinfo",
        .nome = "Copia de seguranca da FAT (FAT1 e FAT2) e FSInfo",
        .unidade = 16,
        .slide = "16-SistemaArquivosIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Entre as vantagens da FAT32 o slide lista 'possui copia de seguranca da\n"
            "propria FAT'. O campo BPB_NumFATs normalmente vale 2: FAT1 e FAT2 devem\n"
            "ter conteudo identico. O setor FSInfo guarda a contagem de clusters livres\n"
            "e a dica do proximo cluster livre, e ambas sao apenas DICAS: podem estar\n"
            "desatualizadas.",
        .ondeNoPrograma =
            "VolumeFAT32::compararFats le as duas copias e aponta divergencias entrada "
            "por entrada - verificacao executada, nao afirmacao. Os campos do FSInfo "
            "aparecem decodificados junto ao setor de boot.",
        .comoObservar = "disco-cli volume demo.img --particao=1",
        .estruturasReais = {"BPB_NumFATs", "FSI_Free_Count", "FSI_Nxt_Free"},
    },
    {
        .id = "vfat-nomes-longos",
        .nome = "VFAT: nomes 8.3 x nomes longos",
        .unidade = 16,
        .slide = "16-SistemaArquivosIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A FAT original so trabalha com nomes 8.3. O VFAT, do Windows 95,\n"
            "acrescentou nomes longos mantendo a mesma estrutura, e a FAT32 herdou\n"
            "todas as caracteristicas do VFAT.",
        .ondeNoPrograma =
            "src/arquivos/fat32/diretorio.cpp decodifica as entradas LFN: atributo "
            "0x0F, nome em UTF-16 partido em pedacos de 13 caracteres, encadeadas ANTES "
            "da entrada curta e em ordem inversa, com checksum do nome 8.3 para "
            "validar o encadeamento. EntradaDeDiretorio traz nome e nomeCurto.",
        .comoObservar = "disco-cli ls demo.img \\ --particao=1",
        .estruturasReais = {"entrada LFN com atributo 0x0F", "checksum do nome 8.3"},
    },
    {
        .id = "ntfs-mft",
        .nome = "NTFS: a MFT e o fixup",
        .unidade = 16,
        .slide = "16-SistemaArquivosIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O NTFS foi desenvolvido para servidores e implementa nocoes originadas no\n"
            "UNIX. Entre os recursos listados estao journaling, permissoes, compressao,\n"
            "encriptacao e quotas por usuario. O slide registra que ele transforma cada\n"
            "cluster em partes de 512 bytes e aponta 4 KB como a media ideal de\n"
            "cluster.",
        .ondeNoPrograma =
            "VolumeNTFS: registros MFT de 1 KiB com assinatura FILE e FIXUP (update "
            "sequence array) obrigatorio antes de qualquer leitura - os dois ultimos "
            "bytes de cada setor do registro sao substituidos e precisam ser "
            "restaurados. E esse mecanismo que torna visivel a divisao em partes de 512 "
            "bytes.",
        .comoObservar = "disco-cli metadados \\\\.\\PhysicalDrive0 --particao=3",
        .estruturasReais = {"assinatura FILE", "update sequence array (fixup)",
                            "registro MFT de 1024 bytes"},
    },
    {
        .id = "tudo-e-arquivo",
        .nome = "No NTFS, tudo e arquivo",
        .unidade = 16,
        .slide = "16-SistemaArquivosIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A consequencia de o NTFS guardar tudo em registros da MFT e que as\n"
            "proprias estruturas de controle sao arquivos, com nome, atributos e\n"
            "clusters - inclusive a tabela de arquivos, que se descreve a si mesma no\n"
            "registro 0.",
        .ondeNoPrograma =
            "SistemaDeArquivos::metadados lista os arquivos de metadados por numero de "
            "registro: $MFT 0, $MFTMirr 1, $LogFile 2, $Volume 3, $Bitmap 6, $Boot 7, "
            "$Secure 9, com tamanho e clusters de cada um.",
        .comoObservar = "disco-cli metadados \\\\.\\PhysicalDrive0 --particao=3",
        .estruturasReais = {"$MFT", "$MFTMirr", "$Volume", "$Boot"},
    },
    {
        .id = "journaling",
        .nome = "Journaling",
        .unidade = 16,
        .slide = "16-SistemaArquivosIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Journaling aparece nos slides UMA vez e so uma: como recurso do NTFS, que\n"
            "permite recuperacao rapida de problemas sem verificar a integridade de\n"
            "todo o sistema de arquivos. A ideia e anotar a intencao antes de alterar a\n"
            "estrutura, para que a recuperacao saiba o que refazer ou desfazer.",
        .ondeNoPrograma =
            "Duas vias. O programa INSPECIONA o journal do NTFS: $LogFile e o registro "
            "MFT 2, localizavel e mensuravel. E o programa USA a mesma tecnica: o "
            "RegistroDeDesfazer anota data, LBA, bytes antigos e bytes novos em arquivo "
            "persistente ANTES de gravar. O trabalho emprega a tecnica que estuda.",
        .comoObservar = "disco-cli registro demo.img --id=1",
        .estruturasReais = {"$LogFile (registro MFT 2)", "i-node 8 do ext4 (journal)",
                            "registro-desfazer.txt"},
    },
    {
        .id = "i-node",
        .nome = "I-node do ext",
        .unidade = 16,
        .slide = "16-SistemaArquivosIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O slide final do conjunto 16 mostra a estrutura de i-node do Linux: uma\n"
            "lista de nos que armazenam as informacoes do arquivo, com 12 ponteiros\n"
            "diretos, um indireto simples, um indireto duplo e um indireto triplo. E o\n"
            "bloco de indice da alocacao indexada com nome proprio.",
        .ondeNoPrograma =
            "NAO IMPLEMENTADO: o programa le FAT32 e NTFS. O i-node entra no relatorio "
            "como o terceiro termo da comparacao de esquemas de alocacao - encadeada "
            "(FAT), indexada por data runs (NTFS), indexada por ponteiros multinivel "
            "(ext) -, e como etapa opcional sobre o cartao SD de um Raspberry Pi.",
        .comoObservar = "disco-cli didatico i-node",
        .estruturasReais = {"i_block[15]", "i_mode", "i_size"},
    },
    {
        .id = "gpt",
        .nome = "GPT (GUID Partition Table)",
        .unidade = 16,
        .slide = "nao consta dos slides",
        .procedencia = Procedencia::Extensao,
        .conceito =
            "EXTENSAO: a GPT nao aparece em nenhum dos dezessete conjuntos de slides,\n"
            "que tratam apenas do MBR. Ela entra no trabalho por necessidade, nao por\n"
            "escolha: o disco de um computador atual e particionado em GPT, e sem "
            "decodifica-la\nnao ha como chegar as particoes. Traz cabecalho com CRC32,\n"
            "entradas de 128 bytes com GUID de tipo e de particao, e copia de seguranca\n"
            "no fim do disco.",
        .ondeNoPrograma =
            "src/particao/gpt.cpp: confere o CRC32 do cabecalho e do vetor de entradas, "
            "compara a copia primaria com a secundaria e decodifica o MBR protetor "
            "(tipo 0xEE). O endianness MISTO do GUID - tres primeiros campos em little "
            "endian, os dois ultimos em big endian - esta documentado no codigo porque e "
            "surpreendente.",
        .comoObservar = "disco-cli particoes \\\\.\\PhysicalDrive0",
        .estruturasReais = {"cabecalho GPT (LBA 1)", "CRC32", "MBR protetor 0xEE"},
    },

    // -- unidade 17 --------------------------------------------------------
    {
        .id = "sistema-embarcado",
        .nome = "Sistema embarcado e firmware",
        .unidade = 17,
        .slide = "17-SistemasEmbarcados",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Sistema embarcado e um sistema microprocessado em que o computador esta\n"
            "completamente encapsulado ou dedicado ao dispositivo que controla,\n"
            "realizando um conjunto de tarefas predefinidas - o oposto do proposito\n"
            "geral do PC. Firmware e o nome da coexistencia de hardware e software:\n"
            "'um hardware mais software produzidos com o proposito de ser uma\n"
            "aplicacao dedicada'.",
        .ondeNoPrograma =
            "O programa le o firmware como bytes: a particao EFI System de um PC e "
            "FAT32 e contem bootmgfw.efi; a particao de boot de um Raspberry Pi 4 "
            "tambem e FAT32 e contem start4.elf, config.txt e o kernel. Os dois sao "
            "carregados por firmware antes de existir sistema operacional. A imagem "
            "de imagem-rpi permite ve-lo sem hardware e sem administrador (os "
            "binarios de firmware dela sao stubs declarados).",
        .comoObservar = "disco-cli ls rpi.img --particao=1",
        .estruturasReais = {"particao EFI System (FAT32)", "bootmgfw.efi", "start4.elf", "config.txt"},
    },
    {
        .id = "restricao-de-recursos",
        .nome = "Restricao de recursos do embarcado",
        .unidade = 17,
        .slide = "17-SistemasEmbarcados",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O embarcado tem quantidade reduzida de recursos - memoria e poder de\n"
            "processamento -, consumo de energia limitado, tamanho e peso reduzidos, e\n"
            "exigencias de robustez e confianca. Por isso nao usa sistema operacional\n"
            "de computador pessoal, e sim um sistema de tempo real que consome muito\n"
            "menos memoria.",
        .ondeNoPrograma =
            "O programa NUNCA carrega o volume em memoria: le por setores, com cache de "
            "tamanho configuravel (--cache=N), FAT lida em blocos sob demanda e mapa "
            "resumido por faixas em volumes grandes. Com --cache=4 o programa roda com "
            "alguns kilobytes de dados em memoria.",
        .comoObservar = "disco-cli mapa demo.img --particao=1 --cache=4 --faixas=32",
        .estruturasReais = {"CacheDeSetores::Config::molduras"},
    },
    {
        .id = "bare-metal",
        .nome = "Bare metal e acesso direto ao dispositivo",
        .unidade = 17,
        .slide = "17-SistemasEmbarcados",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A abordagem bare metal dispensa sistema operacional: o programa e\n"
            "orientado a eventos (interrupcoes de hardware), tem arquitetura simples\n"
            "em laco infinito com n interrupcoes, e faz acesso direto a registradores\n"
            "da CPU e dos perifericos. Conforme o sistema cresce, cresce a\n"
            "complexidade de tratar os eventos.",
        .ondeNoPrograma =
            "A camada 1 conversa com \\\\.\\PhysicalDriveN por leitura e escrita de "
            "setores alinhados, SEM passar pelo driver de sistema de arquivos: o "
            "programa interpreta FAT32 e NTFS por conta propria. E a postura do bare "
            "metal em espaco de usuario, e deixa claro o contraste user space x kernel "
            "space x driver.",
        .comoObservar = "disco-cli hex demo.img 2048 -n 1",
        .estruturasReais = {"lerSetores / escreverSetores"},
    },
    {
        .id = "cartao-sd",
        .nome = "Cartao SD do Raspberry Pi como meio de armazenamento",
        .unidade = 17,
        .slide = "17-SistemasEmbarcados",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Entre as formas de comunicacao e armazenamento do embarcado os slides\n"
            "listam o cartao SD e o Compact Flash. O cartao de um Raspberry Pi reune,\n"
            "num unico meio removivel, MBR em vez de GPT, uma particao de boot FAT32 e\n"
            "uma rootfs ext4 - quase todo o conteudo das unidades 14 a 16 em um alvo\n"
            "de baixo custo.",
        .ondeNoPrograma =
            "Sem hardware: imagem-rpi gera, pela camada 1, o layout que o pi-gen (o "
            "gerador oficial) grava no cartao - MBR, bootfs FAT32 tipo 0x0C e rootfs "
            "ext4 tipo 0x83 - e o programa a le com os mesmos leitores. No Pi 4 quem "
            "le o cartao primeiro e a GPU: o carregador da EEPROM acha a FAT32, a GPU "
            "executa start4.elf, le config.txt, carrega o .dtb e o kernel8.img e so "
            "entao libera a CPU ARM; por isso a particao de boot e FAT32. Os binarios "
            "de firmware da imagem sao stubs; do ext4 so existe o superbloco, e a "
            "imagem nao monta no Linux. O mesmo comando particoes leria um cartao "
            "real por \\\\.\\PhysicalDriveN, o que nao foi feito.",
        .comoObservar = "disco-cli imagem-rpi rpi.img",
        .estruturasReais = {"MBR tipo 0x0C (FAT32 'bootfs')", "MBR tipo 0x83 (ext4 'rootfs')",
                            "start4.elf", "config.txt"},
    },
    {
        .id = "partuuid",
        .nome = "PARTUUID: como o nucleo acha a raiz no cartao",
        .unidade = 17,
        .slide = "17-SistemasEmbarcados (extensao)",
        .procedencia = Procedencia::Extensao,
        .conceito =
            "EXTENSAO: nao esta nos slides. O firmware entrega ao nucleo a linha de\n"
            "comando do cmdline.txt, e nela root=PARTUUID=... diz qual particao e a\n"
            "raiz. Num disco MBR o PARTUUID e a assinatura de disco do MBR (4 bytes\n"
            "no offset 440, lidos como inteiro little-endian) em hexadecimal, mais\n"
            "-01, -02 pelo numero da particao.",
        .ondeNoPrograma =
            "A fabrica do cartao (src/arquivos/raspberry/fabrica_rpi.cpp) grava a "
            "assinatura 0x5C3A91E4 no offset 440 (bytes e4 91 3a 5c) e um cmdline.txt "
            "com root=PARTUUID=5c3a91e4-02, coerentes entre si. particoes mostra a "
            "assinatura do disco, imagem-rpi o PARTUUID de cada particao, e cat le o "
            "cmdline.txt da FAT32.",
        .comoObservar = "disco-cli cat rpi.img \\cmdline.txt --particao=1",
        .estruturasReais = {"assinatura de disco do MBR (offset 440)", "cmdline.txt"},
    },
    {
        .id = "superbloco-ext4",
        .nome = "Superbloco do ext4 e as mascaras de caracteristicas",
        .unidade = 17,
        .slide = "17-SistemasEmbarcados (extensao)",
        .procedencia = Procedencia::Extensao,
        .conceito =
            "EXTENSAO: o ext4 nao esta nos slides; e o sistema de arquivos da rootfs\n"
            "do cartao. O superbloco fica no byte 1024 do volume, grava o EXPOENTE do\n"
            "bloco (2^(10 + s_log_block_size)) e declara as caracteristicas em tres\n"
            "mascaras: compat (quem nao conhece pode ignorar), incompat (quem nao\n"
            "conhece NAO pode montar) e ro_compat (quem nao conhece so monta para\n"
            "leitura). E assim que o formato evolui, e o que separa ext2, ext3 e\n"
            "ext4, que tem o mesmo numero magico 0xEF53.",
        .ondeNoPrograma =
            "include/disco/arquivos/ext4.hpp e src/arquivos/ext4/superbloco.cpp: so o "
            "superbloco e lido - campo a campo, com a soma crc32c conferida -, sem "
            "diretorios, i-nodes nem extents. Por isso o ext4 NAO implementa "
            "SistemaDeArquivos, e ls numa particao ext recusa e aponta este comando. "
            "O leitor foi conferido contra um superbloco real do mke2fs 1.47 "
            "(tests/teste_ext4.cpp).",
        .comoObservar = "disco-cli superbloco rpi.img --particao=2",
        .estruturasReais = {"s_feature_compat", "s_feature_incompat", "s_feature_ro_compat",
                            "s_log_block_size", "s_checksum (crc32c)"},
    },
    {
        .id = "uefi",
        .nome = "UEFI e a particao EFI System",
        .unidade = 17,
        .slide = "17-SistemasEmbarcados (extensao)",
        .procedencia = Procedencia::Extensao,
        .conceito =
            "EXTENSAO: UEFI e boot nao sao desenvolvidos no conjunto 17, que apenas\n"
            "menciona firmware. O ponto que vale e pratico: o firmware UEFI so sabe ler\n"
            "FAT, e e por isso que a particao de boot de um PC moderno, como a de um\n"
            "Raspberry Pi, e FAT32. A simplicidade da FAT e a razao de ela sobreviver\n"
            "justamente no boot.",
        .ondeNoPrograma =
            "A particao 1 de um disco GPT do Windows e uma EFI System Partition "
            "formatada em FAT32, identificada pelo GUID de tipo "
            "C12A7328-F81F-11D2-BA4B-00A0C93EC93B e montavel pelo mesmo VolumeFAT32 que "
            "le a imagem de demonstracao.",
        .comoObservar = "disco-cli particoes \\\\.\\PhysicalDrive0",
        .estruturasReais = {"GUID C12A7328-F81F-11D2-BA4B-00A0C93EC93B"},
    },
    {
        .id = "alinhamento-em-flash",
        .nome = "Alinhamento de particao em memoria flash",
        .unidade = 17,
        .slide = "17-SistemasEmbarcados (extensao)",
        .procedencia = Procedencia::Extensao,
        .conceito =
            "EXTENSAO: alinhamento nao e desenvolvido nos slides. A memoria flash\n"
            "apaga em blocos grandes; se a particao comeca em um LBA que nao e multiplo\n"
            "do bloco de apagamento, uma escrita logica cruza dois blocos fisicos e\n"
            "obriga o controlador a reescrever os dois - write amplification. O minimo\n"
            "usual e 1 MiB (2048 setores); cartoes maiores tem bloco de apagamento\n"
            "maior, e o pi-gen alinha a 8 MiB desde 03/2025 (antes, 4 MiB).",
        .ondeNoPrograma =
            "Particao::alinhadaEm e o relatorio de alinhamento a 1 MiB de particoes "
            "--detalhe (LBA % 2048). A imagem de demonstracao comeca no LBA 2048. A imagem do cartao do "
            "Raspberry Pi segue o pi-gen: bootfs no LBA 16384 (8 MiB, commit f621f9e "
            "do pi-gen, de 12/03/2025) e uma lacuna de 8 MiB antes dela que so existe "
            "para o alinhamento; imagem-rpi --alinhamento=4 reproduz as imagens "
            "anteriores, com a bootfs no LBA 8192. particoes --detalhe imprime o "
            "maior alinhamento de cada particao: 8 MiB aqui, 1 MiB na demo.img.",
        .comoObservar = "disco-cli particoes rpi.img --detalhe",
        .estruturasReais = {"LBA inicial mod 16384 (8 MiB)", "LBA inicial mod 2048 (1 MiB)"},
    },
    {
        .id = "wear-leveling",
        .nome = "Wear leveling e a camada de traducao de flash (FTL)",
        .unidade = 17,
        .slide = "17-SistemasEmbarcados (extensao)",
        .procedencia = Procedencia::Extensao,
        .conceito =
            "EXTENSAO: wear leveling nao esta nos slides. Cada celula de flash suporta\n"
            "um numero finito de apagamentos, e o controlador distribui o desgaste\n"
            "remapeando blocos logicos em blocos fisicos. A consequencia e importante\n"
            "para esta ferramenta: o LBA de um cartao SD ou de um SSD e VIRTUAL, e\n"
            "'editar o setor N' nao garante que a mesma celula fisica seja escrita.",
        .ondeNoPrograma =
            "Nao e observavel de fora: o FTL vive no controlador. O que o programa faz e "
            "declarar a limitacao - e e a mesma indirecao endereco logico para endereco "
            "fisico das unidades 12 e 13, agora dentro do dispositivo. E tambem a "
            "justificativa para nao usar pendrive do dia a dia como alvo de escrita.",
        .comoObservar = "disco-cli imagem-rpi rpi.img  (explica; nada mede o FTL)",
        .estruturasReais = {},
    },
    };
}

}  // namespace disco::didatico
