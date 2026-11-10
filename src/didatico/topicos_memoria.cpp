// ---------------------------------------------------------------------------
// src/didatico/topicos_memoria.cpp  -  unidades 11 a 13
//
// Gerencia de memoria I, II e III.
//
// A correspondencia deste grupo e a mais produtiva do trabalho, porque o cache
// de setores E uma tabela de paginas: molduras de tamanho fixo, bit de
// validade, bit de modificacao, bit de referencia, falta de pagina e escolha
// de vitima por algoritmo de substituicao. Nada aqui e analogia: sao os mesmos
// campos, com os mesmos nomes.
// ---------------------------------------------------------------------------
#include "disco/didatico/didatico.hpp"

namespace disco::didatico {

std::vector<Topico> topicosDeMemoria() {
    return {
    // -- unidade 11 --------------------------------------------------------
    {
        .id = "lista-de-areas-livres",
        .nome = "Lista de areas livres",
        .unidade = 11,
        .slide = "11-GerenciaMemoriaI",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Toda estrategia de escolha de particao se apoia numa lista de areas\n"
            "livres com o endereco e o tamanho de cada lacuna. O detalhe que os\n"
            "slides cobram e a ORDENACAO: best-fit mantem a lista ordenada por\n"
            "tamanho, first-fit por endereco crescente.",
        .ondeNoPrograma =
            "EspacoLivre::segmentosLivres - pares (primeiroCluster, "
            "quantidadeDeClusters) - sao a lista de areas livres do disco, extraida "
            "da FAT (entradas 0x00000000) ou do $Bitmap do NTFS.",
        .comoObservar = "disco-cli mapa demo.img --particao=1",
        .estruturasReais = {"EspacoLivre::Segmento", "FAT1", "$Bitmap"},
    },
    {
        .id = "estrategias-de-alocacao",
        .nome = "Best-fit, worst-fit e first-fit",
        .unidade = 11,
        .slide = "11-GerenciaMemoriaI / 15-SistemaArquivosII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Best-fit escolhe a area de menor sobra, e tende a produzir muitas areas\n"
            "pequenas nao contiguas, agravando a fragmentacao. Worst-fit escolhe a de\n"
            "maior sobra, deixando espacos livres maiores. First-fit pega a primeira\n"
            "area suficiente e e a mais rapida, deixando uma grande area livre nos\n"
            "enderecos mais altos.",
        .ondeNoPrograma =
            "O comando mapa ordena os segmentos livres reais das duas formas do slide "
            "- por endereco (first-fit) e por tamanho (best-fit) - sobre os mesmos "
            "dados lidos do volume.",
        .comoObservar = "disco-cli mapa demo.img --particao=1 --didatico",
        .estruturasReais = {"EspacoLivre::segmentosLivres"},
    },
    {
        .id = "fragmentacao-externa",
        .nome = "Fragmentacao externa (espacos perdidos)",
        .unidade = 11,
        .slide = "11-GerenciaMemoriaI / 15-SistemaArquivosII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Na alocacao particionada dinamica, a saida dos programas deixa espacos\n"
            "livres cada vez menores: ha espaco total suficiente, mas nao em area\n"
            "contigua. Os remedios sao juntar areas adjacentes (coalescencia) e\n"
            "relocar os programas (compactacao), que consome muito recurso. O slide\n"
            "15 chama o mesmo fenomeno, no disco, de fragmentacao dos espacos livres.",
        .ondeNoPrograma =
            "EspacoLivre::maiorSegmentoLivre(): com alocacao contigua, e esse numero - "
            "e nao o espaco livre total - que limita o tamanho do proximo arquivo. O "
            "comando mapa imprime os dois lado a lado.",
        .comoObservar = "disco-cli mapa demo.img --particao=1",
        .estruturasReais = {"EspacoLivre::maiorSegmentoLivre()"},
    },
    {
        .id = "access-violation",
        .nome = "Protecao por registrador e access violation",
        .unidade = 11,
        .slide = "11-GerenciaMemoriaI",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Na alocacao contigua simples a memoria se divide em duas partes, a do\n"
            "sistema operacional e a do programa do usuario. Um registrador de\n"
            "protecao guarda a fronteira, e a referencia a area do sistema cancela o\n"
            "programa - o access violation.",
        .ondeNoPrograma =
            "FaixaProtegida: cada sistema de arquivos declara em faixasVitais() onde "
            "estao tabela de particoes, FAT, MFT, $Bitmap e setor de boot, e o "
            "RegistroDeDesfazer RECUSA a escrita nelas, lancando EscritaNegada com o "
            "motivo. A recusa e da camada 1, nao da interface.",
        .comoObservar = "disco-cli volume demo.img --particao=1",
        .estruturasReais = {"FaixaProtegida::motivo", "EscritaNegada"},
    },

    // -- unidade 12 --------------------------------------------------------
    {
        .id = "mmu-base-e-limite",
        .nome = "MMU: registrador de base e limite",
        .unidade = 12,
        .slide = "12-GerenciaMemoriaII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A MMU mapeia os enderecos logicos gerados pelo processo nos enderecos\n"
            "fisicos enviados a memoria. Com registrador de limite, o acesso fora do\n"
            "intervalo e endereco ilegal; com base e limite, testa-se o limite e\n"
            "soma-se a base: endereco fisico = base + endereco logico.",
        .ondeNoPrograma =
            "recortarVolume devolve um Dispositivo cujo LBA recomeca em zero: le "
            "base + endereco logico e recusa o que cai fora de [0, limite). O sistema "
            "de arquivos nao precisa saber onde o volume comeca no disco, e por isso "
            "as faixas vitais precisam ser transladadas antes de proteger.",
        .comoObservar = "disco-cli volume demo.img --particao=1",
        .estruturasReais = {"recortarVolume()", "StartingLBA da entrada de particao"},
    },
    {
        .id = "memoria-virtual",
        .nome = "Memoria virtual e mapeamento",
        .unidade = 12,
        .slide = "12-GerenciaMemoriaII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A memoria virtual combina memoria principal e secundaria para dar a\n"
            "ilusao de haver mais memoria do que a fisica, desvinculando o tamanho do\n"
            "programa do tamanho da memoria. O mapeamento traduz o endereco virtual\n"
            "em real no momento da execucao, e o programa NAO precisa estar contiguo\n"
            "na memoria real.",
        .ondeNoPrograma =
            "O CacheDeSetores mantem em memoria principal um numero fixo de molduras "
            "com blocos vindos da memoria secundaria. O volume inteiro nunca e "
            "carregado: um volume de 2 TB e inspecionado com alguns megabytes de "
            "cache, que e a propria definicao de memoria virtual.",
        .comoObservar = "disco-cli bench demo.img --particao=1 --cache=4,16,64,256",
        .estruturasReais = {"CacheDeSetores::Config::molduras"},
    },
    {
        .id = "etp-bit-de-validade",
        .nome = "Tabela de paginas, ETP e bit de validade",
        .unidade = 12,
        .slide = "12-GerenciaMemoriaII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Os espacos virtual e real sao divididos em blocos de mesmo tamanho: no\n"
            "virtual sao paginas, no real sao frames ou molduras. A entrada na tabela\n"
            "de paginas (ETP) guarda a localizacao da pagina - numero e deslocamento -\n"
            "e o bit de validade: 0 significa que a pagina nao esta na memoria\n"
            "fisica, 1 que esta.",
        .ondeNoPrograma =
            "MolduraDeCache e a ETP, com os mesmos campos: indice da moldura, bit "
            "`valida`, primeiroSetor (o numero da pagina residente), acessos (contador "
            "do LFU) e ultimoAcesso (marca de tempo do LRU).",
        .comoObservar = "disco-cli bench demo.img --particao=1 --cache=8,64",
        .estruturasReais = {"MolduraDeCache::valida", "MolduraDeCache::primeiroSetor"},
    },
    {
        .id = "dirty-bit",
        .nome = "Bit de modificacao (dirty bit) e page in / page out",
        .unidade = 12,
        .slide = "12-GerenciaMemoriaII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Na substituicao, o bit de modificacao evita perda de dados: se a pagina\n"
            "escolhida foi alterada, ela e gravada no arquivo de paginacao (page out)\n"
            "antes de a nova entrar (page in); se nao foi alterada, basta\n"
            "sobrescrever a moldura.",
        .ondeNoPrograma =
            "MolduraDeCache::modificada e "
            "EstatisticasDeCache::escritasDeVolta (o page out efetivamente realizado). "
            "PoliticaDeEscrita::WriteThrough grava junto; Preguicosa so grava na "
            "substituicao ou em sincronizar().",
        .comoObservar = "disco-cli editar demo.img 4098 0 4C494E4841 --escrita --sim --preguicosa",
        .estruturasReais = {"MolduraDeCache::modificada", "escritasDeVolta"},
    },
    {
        .id = "falta-de-pagina",
        .nome = "Falta de pagina (page fault) e paginacao por demanda",
        .unidade = 12,
        .slide = "12-GerenciaMemoriaII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A referencia a uma pagina com bit de validade zero provoca page fault, e\n"
            "cada page fault custa pelo menos uma operacao de entrada e saida. Na\n"
            "paginacao por demanda as paginas sao trazidas conforme referenciadas, e\n"
            "partes do programa podem nunca ser carregadas; na antecipada tenta-se\n"
            "prever, com perda de tempo e memoria quando a previsao erra.",
        .ondeNoPrograma =
            "EstatisticasDeCache::faltas e acertos, com taxaDeAcerto(). O carregamento "
            "e por demanda: a FAT tambem e lida em blocos sob demanda "
            "(VolumeFAT32::entradaDaFat), pelo mesmo motivo - a FAT de um volume de "
            "2 TB tem 512 MiB e nao cabe de uma vez.",
        .comoObservar = "disco-cli bench demo.img --particao=1 --cache=4,8,16,64,256,1024",
        .estruturasReais = {"EstatisticasDeCache::faltas"},
    },
    {
        .id = "substituicao-de-pagina",
        .nome = "Substituicao de pagina: Random, FIFO, LRU, NRU, LFU",
        .unidade = 12,
        .slide = "12-GerenciaMemoriaII / 15-SistemaArquivosII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Sem moldura livre, e preciso escolher uma vitima. Aleatoria nao usa\n"
            "criterio; FIFO tira a mais antiga a entrar, com uma fila simples; LRU\n"
            "tira a que esta mais tempo sem ser referenciada, ao custo de atualizar o\n"
            "ultimo acesso toda vez; NRU usa o flag de referencia 0/1; LFU tira a de\n"
            "menor contador de referencias, com o defeito de penalizar as paginas\n"
            "recem-carregadas. Para cache de disco, o slide 15 cita FIFO e LRU.",
        .ondeNoPrograma =
            "PoliticaDeSubstituicao, trocavel em tempo de execucao "
            "(CacheDeSetores::trocarPolitica), com o bit de referencia em "
            "MolduraDeCache::referenciada servindo ao NRU e a segunda chance (relogio).",
        .comoObservar = "disco-cli bench demo.img --particao=1 --substituicao=todas",
        .estruturasReais = {"PoliticaDeSubstituicao", "EstatisticasDeCache::substituicoes"},
    },
    {
        .id = "conjunto-de-trabalho",
        .nome = "Conjunto de trabalho (working set) e localidade",
        .unidade = 12,
        .slide = "12-GerenciaMemoriaII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O working set e o conjunto de paginas constantemente referenciadas que\n"
            "permanecem na memoria principal. Working set grande significa pouco page\n"
            "fault e poucos processos na memoria; pequeno, muito page fault e muitos\n"
            "processos. A localidade e a tendencia do programa a concentrar as\n"
            "referencias num mesmo conjunto, e nenhuma ferramenta preve qual sera a\n"
            "proxima pagina referenciada.",
        .ondeNoPrograma =
            "EstatisticasDeCache::blocosDistintosReferenciados estima o conjunto de "
            "trabalho da operacao em curso; comparado com Config::molduras, diz se o "
            "conjunto cabe no cache.",
        .comoObservar = "disco-cli bench demo.img --particao=1 --cache=4,16,64,256",
        .estruturasReais = {"blocosDistintosReferenciados"},
    },
    {
        .id = "tamanho-da-pagina",
        .nome = "Tamanho da pagina e seu compromisso",
        .unidade = 12,
        .slide = "12-GerenciaMemoriaII / 16-SistemaArquivosIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A fragmentacao tambem existe com paginacao, em menor escala, e e\n"
            "consequencia do tamanho da pagina: paginas pequenas dao tabelas de\n"
            "mapeamento grandes e mais acessos a memoria secundaria, mas menos\n"
            "desperdicio; paginas grandes, o inverso. O tamanho e associado ao\n"
            "hardware. O mesmo compromisso, no disco, e o do tamanho do cluster.",
        .ondeNoPrograma =
            "CacheDeSetores::Config::setoresPorBloco define o tamanho da pagina do "
            "cache; no disco deste computador, 8 setores de 512 bytes casam com o "
            "setor fisico de 4096 e com o cluster de 4 KiB do NTFS.",
        .comoObservar = "disco-cli bench demo.img --particao=1",
        .estruturasReais = {"setor logico 512 / fisico 4096", "BPB_SecPerClus"},
    },
    {
        .id = "swapping",
        .nome = "Swapping e arquivo de paginacao",
        .unidade = 12,
        .slide = "12-GerenciaMemoriaII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "O swapping resolve a insuficiencia de memoria levando um programa\n"
            "residente para o disco (swap out) e trazendo-o de volta (swap in) como\n"
            "se nada tivesse ocorrido, ao custo do tempo de carregamento e da\n"
            "relocacao dinamica.",
        .ondeNoPrograma =
            "No Windows, pagefile.sys e um arquivo NTFS comum: `clusters` mostra os "
            "clusters do arquivo de paginacao e `hex` mostra o conteudo paginado em "
            "cru. E o unico ponto do trabalho em que swap out e swap in aparecem como "
            "bytes reais.",
        .comoObservar = "disco-cli clusters \\\\.\\PhysicalDrive0 \"\\pagefile.sys\" --particao=3",
        .estruturasReais = {"pagefile.sys", "data runs do $DATA"},
    },
    {
        .id = "algoritmo-otimo",
        .nome = "Algoritmo otimo de substituicao",
        .unidade = 12,
        .slide = "nao consta dos slides",
        .procedencia = Procedencia::Extensao,
        .conceito =
            "EXTENSAO: o algoritmo otimo - substituir a pagina que sera referenciada\n"
            "mais tarde no futuro - NAO aparece nos slides da disciplina, que listam\n"
            "Aleatoria, FIFO, LRU, NRU e LFU. E complemento bibliografico\n"
            "(Tanenbaum), util como limite superior teorico porque exige conhecer o\n"
            "futuro e por isso nao e implementavel em tempo de execucao.",
        .ondeNoPrograma =
            "NAO IMPLEMENTADO como politica do cache. Seria possivel calcula-lo fora "
            "de linha sobre a sequencia de referencias ja registrada pelo bench, mas o "
            "resultado nao seria uma politica de cache: seria um limite de comparacao.",
        .comoObservar = "(sem comando: topico declarado como nao implementado)",
        .estruturasReais = {},
    },

    // -- unidade 13 --------------------------------------------------------
    {
        .id = "segmentacao",
        .nome = "Segmentacao e tabela de mapeamento de segmentos",
        .unidade = 13,
        .slide = "13-GerenciaMemoriaIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Enquanto a paginacao divide em partes de tamanho fixo, a segmentacao\n"
            "mantem a relacao com a logica do programa: cada segmento tem tamanho\n"
            "variavel e significado proprio. A TMS - tabela de mapeamento de\n"
            "segmentos - guarda o tamanho do segmento, se ele esta em memoria e a sua\n"
            "protecao. Endereco absoluto = endereco inicial do segmento +\n"
            "deslocamento, apos o teste contra o tamanho.",
        .ondeNoPrograma =
            "A particao e o melhor analogo real do segmento: tamanho variavel e "
            "significado logico (EFI, reservada, sistema, recuperacao). O comando "
            "particoes imprime a tabela no formato da TMS - numero, LBA inicial, "
            "tamanho, presenca, protecao.",
        .comoObservar = "disco-cli particoes demo.img",
        .estruturasReais = {"entrada GPT de 128 bytes", "entrada MBR de 16 bytes"},
    },
    {
        .id = "enderecamento-de-tres-partes",
        .nome = "Segmentacao com paginacao: (segmento, pagina, deslocamento)",
        .unidade = 13,
        .slide = "13-GerenciaMemoriaIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Na segmentacao com paginacao o espaco e dividido em segmentos e cada\n"
            "segmento em paginas; o endereco passa a ter tres partes: numero do\n"
            "segmento, numero da pagina dentro do segmento e deslocamento dentro da\n"
            "pagina.",
        .ondeNoPrograma =
            "(particao, cluster, offset) e exatamente (segmento, pagina, "
            "deslocamento). A traducao completa e particao -> LBA inicial, cluster -> "
            "LBA do cluster, offset -> byte dentro do setor, e o comando clusters "
            "imprime as tres colunas.",
        .comoObservar = "disco-cli clusters demo.img \"\\RELATORI.TXT\" --particao=1",
        .estruturasReais = {"lbaDoCluster()", "offsetNoArquivo"},
    },
    {
        .id = "bits-de-protecao-rw",
        .nome = "Bits de protecao R/W por pagina ou segmento",
        .unidade = 13,
        .slide = "13-GerenciaMemoriaIII / 15-SistemaArquivosII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "A protecao e implementada por bits em cada pagina ou segmento. Com dois\n"
            "bits R/W ha tres combinacoes validas: 0 0 sem acesso, 1 0 somente\n"
            "leitura, 1 1 leitura e gravacao. A entrada guarda os dois bits mais o\n"
            "endereco da pagina ou segmento.",
        .ondeNoPrograma =
            "FaixaProtegida tem exatamente os dois bits: leituraPermitida e "
            "escritaPermitida, mais a faixa de LBA e o motivo. Setor de boot, GPT, "
            "FAT, MFT e $Bitmap entram como 1 0; a area de dados de uma imagem de "
            "teste, como 1 1.",
        .comoObservar = "disco-cli editar demo.img 2048 0 00 --escrita --particao=1",
        .estruturasReais = {"FaixaProtegida::leituraPermitida", "escritaPermitida"},
    },
    {
        .id = "thrashing",
        .nome = "Thrashing (nos slides, 'Trashing')",
        .unidade = 13,
        .slide = "13-GerenciaMemoriaIII",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Thrashing e a transferencia excessiva de paginas entre memoria\n"
            "principal e secundaria. Os slides listam quatro causas, nesta ordem:\n"
            "page faults; mau dimensionamento do working set, por ser pequeno demais;\n"
            "acesso a paginas fora do working set; e muitos processos competindo pela\n"
            "memoria disponivel.",
        .ondeNoPrograma =
            "Com o cache deliberadamente subdimensionado (--cache=4), o conjunto de "
            "trabalho da varredura nao cabe e o numero de blocos lidos do meio "
            "explode. A curva de faltas contra numero de molduras do comando bench e "
            "thrashing medido, nao afirmado.",
        .comoObservar = "disco-cli bench demo.img --particao=1 --cache=2,4,8,16,64,256,1024",
        .estruturasReais = {"blocosLidosDoMeio", "blocosDistintosReferenciados"},
    },
    {
        .id = "compartilhamento-e-reentrancia",
        .nome = "Compartilhamento de memoria e reentrancia",
        .unidade = 13,
        .slide = "13-GerenciaMemoriaIII / 05-SistemasMultiprogramaveis",
        .procedencia = Procedencia::Slide,
        .conceito =
            "Para compartilhar memoria basta que entradas das tabelas de paginas de\n"
            "processos distintos apontem para as mesmas areas da memoria principal.\n"
            "Reentrancia e o codigo compartilhado por varios usuarios com uma unica\n"
            "copia na memoria, cada usuario em um ponto diferente do codigo e com sua\n"
            "propria area de dados.",
        .ondeNoPrograma =
            "Os decodificadores de FAT32 e NTFS sao funcoes sem estado global: uma "
            "copia do codigo serve a todas as threads, cada uma com o seu proprio "
            "buffer. No disco, o analogo do compartilhamento sao os hard links do "
            "NTFS - dois $FILE_NAME apontando para o mesmo registro MFT e, portanto, "
            "para os mesmos clusters.",
        .comoObservar = "disco-cli dono demo.img 4 --particao=1",
        .estruturasReais = {"$FILE_NAME", "contador de hard links do registro MFT"},
    },
    };
}

}  // namespace disco::didatico
