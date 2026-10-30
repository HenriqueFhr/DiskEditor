// ---------------------------------------------------------------------------
// src/arquivos/ntfs/atributos.cpp  -  a lista de atributos de um registro MFT
//
// Esta e a ideia central do NTFS: um arquivo NAO e um registro com campos
// fixos, e uma LISTA DE ATRIBUTOS de tamanho variavel. O nome e um atributo
// ($FILE_NAME), as datas sao um atributo ($STANDARD_INFORMATION), o conteudo e
// um atributo ($DATA), o indice de um diretorio e um atributo ($INDEX_ROOT /
// $INDEX_ALLOCATION). Comparado com a entrada de diretorio de 32 bytes de
// campos fixos do FAT32, e a diferenca entre um registro de tamanho fixo e um
// de tamanho variavel da unidade de gerencia de arquivos.
//
// Cada atributo e RESIDENTE ou NAO RESIDENTE:
//
//   residente      - o conteudo esta dentro do proprio registro MFT. Um
//                    arquivo de 200 bytes nao ocupa cluster algum: cabe no
//                    registro. Isso elimina a fragmentacao interna do slack
//                    space para arquivos pequenos, que no FAT32 desperdicariam
//                    um cluster inteiro;
//   nao residente  - o conteudo esta em clusters, descritos por uma lista de
//                    data runs. So este caso tem tamanho alocado, VCN e
//                    fragmentacao.
//
// Um atributo tambem pode ser NOMEADO. Um $DATA nomeado e um FLUXO ALTERNATIVO
// (ADS): "arquivo.txt:oculto" e outro conteudo dentro do mesmo arquivo, que o
// Explorer nao mostra e que o tamanho do arquivo nao conta.
// ---------------------------------------------------------------------------
#include "disco/arquivos/ntfs.hpp"

#include <algorithm>
#include <cstdio>

namespace disco::ntfs {
namespace {

std::string dec(std::uint64_t v) {
    char s[32];
    std::snprintf(s, sizeof s, "%llu", static_cast<unsigned long long>(v));
    return s;
}

}  // namespace

const char* nomeDoAtributo(std::uint32_t tipo) {
    switch (tipo) {
        case 0x10:  return "$STANDARD_INFORMATION";
        case 0x20:  return "$ATTRIBUTE_LIST";
        case 0x30:  return "$FILE_NAME";
        case 0x40:  return "$OBJECT_ID";
        case 0x50:  return "$SECURITY_DESCRIPTOR";
        case 0x60:  return "$VOLUME_NAME";
        case 0x70:  return "$VOLUME_INFORMATION";
        case 0x80:  return "$DATA";
        case 0x90:  return "$INDEX_ROOT";
        case 0xA0:  return "$INDEX_ALLOCATION";
        case 0xB0:  return "$BITMAP";
        case 0xC0:  return "$REPARSE_POINT";
        case 0xD0:  return "$EA_INFORMATION";
        case 0xE0:  return "$EA";
        case 0xF0:  return "$PROPERTY_SET";
        case 0x100: return "$LOGGED_UTILITY_STREAM";
        case 0xFFFFFFFFu: return "(fim da lista)";
        default: break;
    }
    return "(tipo desconhecido)";
}

const char* nomeDoEspacoDeNomes(EspacoDeNomes e) {
    switch (e) {
        case EspacoDeNomes::Posix:     return "POSIX";
        case EspacoDeNomes::Win32:     return "Win32";
        case EspacoDeNomes::Dos:       return "DOS";
        case EspacoDeNomes::Win32EDos: return "Win32&DOS";
    }
    return "(desconhecido)";
}

AtributosDeArquivo atributosDeFlagsDos(std::uint32_t flags) {
    AtributosDeArquivo a;
    a.somenteLeitura = (flags & kFlagSomenteLeitura) != 0;
    a.oculto = (flags & kFlagOculto) != 0;
    a.deSistema = (flags & kFlagSistema) != 0;
    a.arquivado = (flags & kFlagArquivado) != 0;
    a.comprimido = (flags & kFlagComprimido) != 0;
    a.esparso = (flags & kFlagEsparso) != 0;
    a.criptografado = (flags & kFlagCriptografado) != 0;
    a.ponteiroDeReanalise = (flags & kFlagReanalise) != 0;
    return a;
}

std::vector<Atributo> lerAtributos(std::span<const std::byte> registro,
                                   const CabecalhoDeRegistro& cabecalho,
                                   std::uint32_t bytesPorCluster,
                                   std::vector<std::string>& achados) {
    std::vector<Atributo> atributos;

    std::size_t p = cabecalho.offsetDoPrimeiroAtributo;
    if (p < 0x30 || p + 4 > registro.size()) {
        achados.push_back("offset do primeiro atributo invalido (" + dec(p) + ")");
        return atributos;
    }
    // O limite e o tamanho USADO do registro, nao o alocado: alem dele ficam os
    // restos do arquivo que ocupava o registro antes - lixo interpretavel.
    std::size_t limite = cabecalho.tamanhoUsado;
    if (limite == 0 || limite > registro.size()) limite = registro.size();

    const std::size_t kLimiteDeAtributos = 256;   // guarda contra lista circular
    while (atributos.size() < kLimiteDeAtributos) {
        if (p + 4 > limite) {
            achados.push_back("lista de atributos termina sem o marcador 0xFFFFFFFF");
            break;
        }
        const auto tipo = leLe<std::uint32_t>(registro, p);
        if (tipo == 0xFFFFFFFFu) break;       // fim da lista
        if (p + 16 > limite) {
            achados.push_back("cabecalho de atributo truncado em " + dec(p));
            break;
        }

        Atributo a;
        a.offsetNoRegistro = p;
        a.registroDeOrigem = cabecalho.numeroDesteRegistro;
        a.tipo = tipo;
        a.tamanhoTotal = leLe<std::uint32_t>(registro, p + 0x04);
        a.naoResidente = leLe<std::uint8_t>(registro, p + 0x08) != 0;
        const auto tamanhoDoNome = leLe<std::uint8_t>(registro, p + 0x09);
        const auto offsetDoNome = leLe<std::uint16_t>(registro, p + 0x0A);
        a.flags = leLe<std::uint16_t>(registro, p + 0x0C);
        a.id = leLe<std::uint16_t>(registro, p + 0x0E);

        if (a.tamanhoTotal < 16 || a.tamanhoTotal % 8 != 0 ||
            p + a.tamanhoTotal > limite) {
            achados.push_back("atributo " + std::string(nomeDoAtributo(tipo)) +
                              " com tamanho invalido (" + dec(a.tamanhoTotal) +
                              ") no deslocamento " + dec(p) +
                              ": a lista nao pode ser percorrida adiante");
            break;
        }

        if (tamanhoDoNome != 0) {
            if (static_cast<std::size_t>(offsetDoNome) + tamanhoDoNome * 2u <=
                a.tamanhoTotal) {
                a.nome = utf16ParaUtf8(registro, p + offsetDoNome, tamanhoDoNome);
            } else {
                achados.push_back("nome de atributo fora do atributo");
            }
        }

        if (!a.naoResidente) {
            a.tamanhoDoConteudo = leLe<std::uint32_t>(registro, p + 0x10);
            const auto offsetDoConteudo = leLe<std::uint16_t>(registro, p + 0x14);
            a.indexado = leLe<std::uint8_t>(registro, p + 0x16) != 0;
            if (static_cast<std::size_t>(offsetDoConteudo) + a.tamanhoDoConteudo <=
                a.tamanhoTotal) {
                const auto inicio = p + offsetDoConteudo;
                a.conteudo.assign(registro.begin() + static_cast<std::ptrdiff_t>(inicio),
                                  registro.begin() +
                                      static_cast<std::ptrdiff_t>(
                                          inicio + a.tamanhoDoConteudo));
            } else {
                achados.push_back("conteudo residente de " +
                                  std::string(nomeDoAtributo(tipo)) +
                                  " nao cabe no atributo");
            }
        } else {
            if (p + 0x40 > limite) {
                achados.push_back("cabecalho de atributo nao residente truncado");
                break;
            }
            a.vcnInicial = leLe<std::uint64_t>(registro, p + 0x10);
            a.vcnFinal = leLe<std::uint64_t>(registro, p + 0x18);
            const auto offsetDosRuns = leLe<std::uint16_t>(registro, p + 0x20);
            a.unidadeDeCompressao = leLe<std::uint16_t>(registro, p + 0x22);
            a.tamanhoAlocado = leLe<std::uint64_t>(registro, p + 0x28);
            a.tamanhoReal = leLe<std::uint64_t>(registro, p + 0x30);
            a.tamanhoInicializado = leLe<std::uint64_t>(registro, p + 0x38);

            if (offsetDosRuns >= 0x40 && offsetDosRuns < a.tamanhoTotal) {
                const std::span<const std::byte> listaDeRuns{
                    registro.data() + p + offsetDosRuns,
                    a.tamanhoTotal - offsetDosRuns};
                a.faixas = decodificarDataRuns(listaDeRuns, a.vcnInicial,
                                               bytesPorCluster, achados);
            } else {
                achados.push_back("offset da lista de data runs invalido (" +
                                  dec(offsetDosRuns) + ")");
            }

            // Conferencia: a soma dos runs tem de cobrir [vcnInicial, vcnFinal].
            std::uint64_t clustersDescritos = 0;
            for (const auto& f : a.faixas) clustersDescritos += f.quantidadeDeClusters;
            const std::uint64_t esperados = a.vcnFinal >= a.vcnInicial
                                                ? a.vcnFinal - a.vcnInicial + 1
                                                : 0;
            if (esperados != 0 && clustersDescritos != esperados) {
                achados.push_back(
                    std::string(nomeDoAtributo(tipo)) + ": os data runs descrevem " +
                    dec(clustersDescritos) + " clusters, mas o cabecalho declara VCN " +
                    dec(a.vcnInicial) + " a " + dec(a.vcnFinal) + " (" +
                    dec(esperados) + ")");
            }
        }

        // -- flags que mudam o SIGNIFICADO do conteudo ---------------------
        if (a.comprimido()) {
            // LZNT1 nao esta implementado. A regra e nunca devolver bytes
            // silenciosamente errados: avisa-se aqui e `ler()` recusa.
            achados.push_back(std::string(nomeDoAtributo(tipo)) +
                              (a.nome.empty() ? "" : ":" + a.nome) +
                              " esta COMPRIMIDO (LZNT1, unidade de " +
                              dec(a.unidadeDeCompressao == 0
                                      ? 0
                                      : (std::uint64_t{1} << a.unidadeDeCompressao)) +
                              " clusters): a descompressao nao esta implementada, "
                              "a leitura sera recusada em vez de devolver bytes "
                              "errados");
        }
        if (a.esparso()) {
            achados.push_back(std::string(nomeDoAtributo(tipo)) +
                              (a.nome.empty() ? "" : ":" + a.nome) +
                              " e ESPARSO: os buracos nao ocupam cluster e sao "
                              "lidos como zeros");
        }
        if (a.criptografado()) {
            achados.push_back(std::string(nomeDoAtributo(tipo)) +
                              " esta CRIPTOGRAFADO (EFS): o conteudo em disco e "
                              "cifrado e a chave esta fora do volume");
        }
        if (a.tipo == static_cast<std::uint32_t>(TipoDeAtributo::Data) &&
            !a.nome.empty()) {
            achados.push_back("fluxo alternativo de dados (ADS) reconhecido: $DATA:" +
                              a.nome + ", " + dec(a.tamanho()) +
                              " bytes que nao entram no tamanho do arquivo");
        }

        atributos.push_back(std::move(a));
        p += atributos.back().tamanhoTotal;
    }

    if (atributos.size() >= kLimiteDeAtributos) {
        achados.push_back("mais de " + dec(kLimiteDeAtributos) +
                          " atributos num registro: lista interrompida por "
                          "seguranca");
    }
    return atributos;
}

InformacaoPadrao lerInformacaoPadrao(std::span<const std::byte> conteudo) {
    InformacaoPadrao i;
    exigeFaixa(conteudo, 0, 0x30, "$STANDARD_INFORMATION");
    // As quatro datas MACE dos slides: modificacao, acesso, criacao e
    // modificacao do proprio registro (metadata change). Sao contagens de
    // 100 ns desde 01/01/1601 UTC - nao de segundos desde 1970.
    i.criacao = leLe<std::uint64_t>(conteudo, 0x00);
    i.modificacao = leLe<std::uint64_t>(conteudo, 0x08);
    i.modificacaoDoRegistro = leLe<std::uint64_t>(conteudo, 0x10);
    i.ultimoAcesso = leLe<std::uint64_t>(conteudo, 0x18);
    i.flagsDos = leLe<std::uint32_t>(conteudo, 0x20);
    // A versao 3.x acrescentou 24 bytes: id de seguranca, cota e USN. Um
    // $STANDARD_INFORMATION de 48 bytes e de um volume NTFS 1.2.
    if (conteudo.size() >= 0x48) {
        i.idDeSeguranca = leLe<std::uint32_t>(conteudo, 0x34);
        i.cotaDebitada = leLe<std::uint64_t>(conteudo, 0x38);
        i.usn = leLe<std::uint64_t>(conteudo, 0x40);
    }
    return i;
}

NomeDeArquivo lerNomeDeArquivo(std::span<const std::byte> conteudo) {
    NomeDeArquivo n;
    exigeFaixa(conteudo, 0, 0x42, "$FILE_NAME");
    // O pai e guardado DENTRO do nome, nao no registro: e por isso que um
    // arquivo com dois hard links tem dois $FILE_NAME, cada um com o seu pai.
    // E tambem o papel das entradas "." e ".." do FAT32.
    n.pai = ReferenciaDeArquivo::de(leLe<std::uint64_t>(conteudo, 0x00));
    n.criacao = leLe<std::uint64_t>(conteudo, 0x08);
    n.modificacao = leLe<std::uint64_t>(conteudo, 0x10);
    n.modificacaoDoRegistro = leLe<std::uint64_t>(conteudo, 0x18);
    n.ultimoAcesso = leLe<std::uint64_t>(conteudo, 0x20);
    n.tamanhoAlocado = leLe<std::uint64_t>(conteudo, 0x28);
    n.tamanhoReal = leLe<std::uint64_t>(conteudo, 0x30);
    n.flagsDos = leLe<std::uint32_t>(conteudo, 0x38);
    const auto unidades = leLe<std::uint8_t>(conteudo, 0x40);
    const auto espaco = leLe<std::uint8_t>(conteudo, 0x41);
    n.espaco = espaco <= 3 ? static_cast<EspacoDeNomes>(espaco) : EspacoDeNomes::Win32;
    if (unidades != 0) {
        n.nome = utf16ParaUtf8(conteudo, 0x42, unidades);
    }
    return n;
}

std::vector<EntradaDaListaDeAtributos> lerListaDeAtributos(
    std::span<const std::byte> conteudo, std::vector<std::string>& achados) {
    std::vector<EntradaDaListaDeAtributos> entradas;
    std::size_t p = 0;
    while (p + 0x1A <= conteudo.size()) {
        EntradaDaListaDeAtributos e;
        e.tipo = leLe<std::uint32_t>(conteudo, p + 0x00);
        e.tamanho = leLe<std::uint16_t>(conteudo, p + 0x04);
        const auto tamanhoDoNome = leLe<std::uint8_t>(conteudo, p + 0x06);
        const auto offsetDoNome = leLe<std::uint8_t>(conteudo, p + 0x07);
        e.vcnInicial = leLe<std::uint64_t>(conteudo, p + 0x08);
        e.registro = ReferenciaDeArquivo::de(leLe<std::uint64_t>(conteudo, p + 0x10));
        e.id = leLe<std::uint16_t>(conteudo, p + 0x18);

        if (e.tamanho < 0x1A || p + e.tamanho > conteudo.size()) {
            achados.push_back("$ATTRIBUTE_LIST: entrada com tamanho invalido");
            break;
        }
        if (tamanhoDoNome != 0 &&
            static_cast<std::size_t>(offsetDoNome) + tamanhoDoNome * 2u <= e.tamanho) {
            e.nome = utf16ParaUtf8(conteudo, p + offsetDoNome, tamanhoDoNome);
        }
        entradas.push_back(std::move(e));
        p += entradas.back().tamanho;
        if (entradas.size() > 1024) {
            achados.push_back("$ATTRIBUTE_LIST com mais de 1024 entradas: "
                              "interrompida por seguranca");
            break;
        }
    }
    return entradas;
}

InformacaoDeVolume lerInformacaoDeVolume(std::span<const std::byte> c) {
    InformacaoDeVolume i;
    exigeFaixa(c, 0, 0x0C, "$VOLUME_INFORMATION");
    i.versaoMaior = leLe<std::uint8_t>(c, 0x08);
    i.versaoMenor = leLe<std::uint8_t>(c, 0x09);
    i.flags = leLe<std::uint16_t>(c, 0x0A);
    return i;
}

// ---------------------------------------------------------------------------
// Registro interpretado
// ---------------------------------------------------------------------------

const Atributo* Registro::atributo(std::uint32_t tipo, const std::string& nome) const {
    for (const auto& a : atributos) {
        if (a.tipo == tipo && a.nome == nome) return &a;
    }
    return nullptr;
}

std::vector<const Atributo*> Registro::todosOsAtributos(std::uint32_t tipo,
                                                        const std::string& nome) const {
    std::vector<const Atributo*> encontrados;
    for (const auto& a : atributos) {
        if (a.tipo == tipo && a.nome == nome) encontrados.push_back(&a);
    }
    // Um unico fluxo pode estar partido em varios atributos quando a lista de
    // data runs nao cabe num registro so; a ordem correta e a de VCN inicial.
    std::sort(encontrados.begin(), encontrados.end(),
              [](const Atributo* x, const Atributo* y) {
                  return x->vcnInicial < y->vcnInicial;
              });
    return encontrados;
}

std::vector<std::string> Registro::fluxosAlternativos() const {
    // `encontrados`, e nao `nomes`: o registro ja tem um membro `nomes` (os
    // atributos $FILE_NAME), e sombrea-lo aqui confundiria a leitura.
    std::vector<std::string> encontrados;
    for (const auto& a : atributos) {
        if (a.tipo == static_cast<std::uint32_t>(TipoDeAtributo::Data) &&
            !a.nome.empty()) {
            if (std::find(encontrados.begin(), encontrados.end(), a.nome) == encontrados.end()) {
                encontrados.push_back(a.nome);
            }
        }
    }
    return encontrados;
}

const NomeDeArquivo* Registro::nomeLongo() const {
    // A escolha importa: um arquivo tem um $FILE_NAME por espaco de nomes, e o
    // DOS traria "PROGRA~1" em vez de "Program Files". A ordem de preferencia e
    // Win32, Win32&DOS, POSIX e, so em ultimo caso, DOS.
    const NomeDeArquivo* melhor = nullptr;
    int melhorNota = -1;
    for (const auto& n : nomes) {
        int nota = 0;
        switch (n.espaco) {
            case EspacoDeNomes::Win32:     nota = 4; break;
            case EspacoDeNomes::Win32EDos: nota = 3; break;
            case EspacoDeNomes::Posix:     nota = 2; break;
            case EspacoDeNomes::Dos:       nota = 1; break;
        }
        if (nota > melhorNota) {
            melhorNota = nota;
            melhor = &n;
        }
    }
    return melhor;
}

const NomeDeArquivo* Registro::nomeDos() const {
    for (const auto& n : nomes) {
        if (n.espaco == EspacoDeNomes::Dos || n.espaco == EspacoDeNomes::Win32EDos) {
            return &n;
        }
    }
    return nullptr;
}

}  // namespace disco::ntfs
