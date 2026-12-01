// ---------------------------------------------------------------------------
// tests/teste_fat32.cpp  -  FAT32: BPB, FAT, diretorio, LFN, espaco livre
//
// Todo o teste roda sobre a imagem que a propria fabrica gera em memoria
// (`criarImagemFat32DeTeste`). Isso faz de cada caso uma CONFERENCIA CRUZADA:
// o gerador foi escrito a partir da especificacao e o leitor tambem, de forma
// independente, e so passam juntos se os dois interpretarem cada campo do mesmo
// jeito. Nenhum arquivo e criado no disco do hospedeiro e nenhum privilegio e
// exigido.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "disco/arquivos/fat32.hpp"
#include "disco/nucleo/bytes.hpp"
#include "prova.hpp"

using namespace disco;

namespace {

/// A imagem, o recorte do volume e o sistema de arquivos montado.
struct Montagem {
    RelatoDaImagemFat32 relato;
    DispositivoPtr disco;
    DispositivoPtr volume;
    std::unique_ptr<VolumeFAT32> fat;
};

Montagem montarImagem(const ParametrosDaImagemFat32& parametros = {}) {
    Montagem m;
    m.disco = criarImagemFat32DeTeste(parametros, &m.relato);
    // O volume NAO comeca no setor 0 do disco: passar por `recortarVolume` e o
    // que prova que o codigo de FAT32 nao supos nada sobre a posicao da
    // particao.
    m.volume = recortarVolume(m.disco, m.relato.primeiroSetorDaParticao,
                              m.relato.setoresDaParticao, "volume FAT32 de teste",
                              true);
    m.fat = std::make_unique<VolumeFAT32>(m.volume);
    return m;
}

const EntradaDeDiretorio* achar(const std::vector<EntradaDeDiretorio>& lista,
                                const std::string& nome) {
    for (const auto& e : lista) {
        if (e.nome == nome) return &e;
    }
    return nullptr;
}

const InfoVolume::Campo* campo(const InfoVolume& info, const std::string& nome) {
    for (const auto& c : info.camposDoSetorDeBoot) {
        if (c.nome == nome) return &c;
    }
    return nullptr;
}

const InfoVolume::Estrutura* estrutura(const InfoVolume& info,
                                       const std::string& nome) {
    for (const auto& e : info.estruturas) {
        if (e.nome == nome) return &e;
    }
    return nullptr;
}

std::vector<std::byte> bytesDe(const std::string& texto) {
    std::vector<std::byte> v(texto.size());
    for (std::size_t i = 0; i < texto.size(); ++i) {
        v[i] = static_cast<std::byte>(static_cast<unsigned char>(texto[i]));
    }
    return v;
}

/// Offset, em bytes do VOLUME, da entrada de um cluster na copia `copia` da FAT.
std::uint64_t offsetNaFat(const RelatoDaImagemFat32& r, Cluster c,
                          std::uint32_t copia = 0) {
    return (static_cast<std::uint64_t>(r.setoresReservados) +
            static_cast<std::uint64_t>(copia) * r.setoresPorFat) *
               r.bytesPorSetor +
           c * 4;
}

const char* const kNomeLongo = "Relatorio de Sistemas Operacionais.txt";

}  // namespace

int main() {
    // -----------------------------------------------------------------------
    // A fabrica e a geometria
    // -----------------------------------------------------------------------
    PROVA("a fabrica gera uma imagem que e FAT32 pela contagem de clusters") {
        auto m = montarImagem();
        // E a CONTAGEM DE CLUSTERS que decide o tipo, nunca a string
        // BS_FilSysType. Aqui ela esta acima de 65524, logo FAT32.
        CONFERE(m.relato.totalDeClusters > kMaxClustersFat16);
        CONFERE_IGUAL(m.fat->bpb().contagemDeClusters(), m.relato.totalDeClusters);
        CONFERE(m.fat->bpb().tipo() == TipoDeFat::Fat32);
        CONFERE_IGUAL(m.fat->info().sistemaDeArquivos, std::string("FAT32"));
        CONFERE(m.fat->info().esquema == EsquemaDeAlocacao::Encadeada);
    }

    PROVA("o BPB lido confere campo a campo com o que a fabrica gravou") {
        auto m = montarImagem();
        const auto& b = m.fat->bpb();
        const auto& r = m.relato;
        CONFERE_IGUAL(static_cast<std::size_t>(b.bytesPorSetor), r.bytesPorSetor);
        CONFERE_IGUAL(static_cast<std::uint32_t>(b.setoresPorCluster),
                      r.setoresPorCluster);
        CONFERE_IGUAL(b.setoresReservados, r.setoresReservados);
        CONFERE_IGUAL(b.numeroDeFats, r.numeroDeFats);
        CONFERE_IGUAL(b.totalDeSetores(), r.setoresDaParticao);
        CONFERE_IGUAL(b.setoresPorFat32, r.setoresPorFat);
        CONFERE_IGUAL(b.clusterDaRaiz, static_cast<std::uint32_t>(r.clusterDaRaiz));
        CONFERE_IGUAL(b.setorDoFsInfo, r.setorDoFsInfo);
        CONFERE_IGUAL(b.setorDeBootDeReserva, r.setorDeBootDeReserva);
        CONFERE_IGUAL(b.numeroDeSerie, r.numeroDeSerie);
        CONFERE_IGUAL(b.primeiroSetorDeDados(), r.primeiroSetorDeDadosRelativo);
        CONFERE_IGUAL(b.setoresOcultos,
                      static_cast<std::uint32_t>(r.primeiroSetorDaParticao));
        // Os tres campos que a FAT32 obriga a ser zero, porque foram
        // substituidos pelas versoes de 32 bits.
        CONFERE_IGUAL(b.entradasDaRaizFat16, std::uint16_t{0});
        CONFERE_IGUAL(b.totalDeSetores16, std::uint16_t{0});
        CONFERE_IGUAL(b.setoresPorFat16, std::uint16_t{0});
        CONFERE_IGUAL(b.assinatura, std::uint16_t{0xAA55});
    }

    PROVA("a tabela de campos do setor de boot traz nome, offset e valor") {
        auto m = montarImagem();
        const auto& info = m.fat->info();
        struct Esperado { const char* nome; std::uint32_t offset; std::uint32_t tam; };
        const Esperado esperados[] = {
            {"BPB_BytsPerSec", 11, 2}, {"BPB_SecPerClus", 13, 1},
            {"BPB_RsvdSecCnt", 14, 2}, {"BPB_NumFATs", 16, 1},
            {"BPB_TotSec32", 32, 4},   {"BPB_FATSz32", 36, 4},
            {"BPB_RootClus", 44, 4},   {"BPB_FSInfo", 48, 2},
            {"BS_VolLab", 71, 11},     {"BS_FilSysType", 82, 8},
        };
        for (const auto& esp : esperados) {
            const auto* c = campo(info, esp.nome);
            CONFERE(c != nullptr);
            if (c == nullptr) continue;
            CONFERE_IGUAL(c->offset, esp.offset);
            CONFERE_IGUAL(c->tamanho, esp.tam);
            CONFERE(!c->valor.empty());
            CONFERE(!c->observacao.empty());
        }
        const auto* bytesPorSetor = campo(info, "BPB_BytsPerSec");
        CONFERE(bytesPorSetor != nullptr);
        if (bytesPorSetor != nullptr) {
            CONFERE_IGUAL(bytesPorSetor->valor,
                          std::to_string(m.relato.bytesPorSetor));
        }
        const auto* numFats = campo(info, "BPB_NumFATs");
        if (numFats != nullptr) CONFERE_IGUAL(numFats->valor, std::string("2"));
    }

    PROVA("as estruturas do volume ficam localizadas, com o vital protegido") {
        auto m = montarImagem();
        const auto& info = m.fat->info();
        const auto* fat1 = estrutura(info, "FAT1");
        const auto* fat2 = estrutura(info, "FAT2");
        const auto* boot = estrutura(info, "setor de boot");
        const auto* fsinfo = estrutura(info, "FSInfo");
        const auto* dados = estrutura(info, "area de dados");
        const auto* raiz = estrutura(info, "diretorio raiz");
        CONFERE(fat1 != nullptr && fat2 != nullptr && boot != nullptr);
        CONFERE(fsinfo != nullptr && dados != nullptr && raiz != nullptr);
        if (fat1 != nullptr) {
            CONFERE_IGUAL(fat1->primeiroSetor,
                          static_cast<Lba>(m.relato.setoresReservados));
            CONFERE_IGUAL(fat1->quantidadeDeSetores,
                          static_cast<std::uint64_t>(m.relato.setoresPorFat));
            CONFERE(fat1->vital);
        }
        if (fat2 != nullptr) {
            CONFERE_IGUAL(fat2->primeiroSetor,
                          static_cast<Lba>(m.relato.setoresReservados +
                                           m.relato.setoresPorFat));
            CONFERE(fat2->vital);
        }
        if (boot != nullptr) CONFERE(boot->vital);
        if (fsinfo != nullptr) CONFERE_IGUAL(fsinfo->primeiroSetor, Lba{1});
        // A area de dados NAO e vital: e exatamente ali que o editor
        // hexadecimal pode trabalhar.
        if (dados != nullptr) CONFERE(!dados->vital);
        CONFERE(!m.fat->faixasVitais().empty());
    }

    PROVA("o rotulo vem da entrada do diretorio raiz, nao do BS_VolLab") {
        ParametrosDaImagemFat32 p;
        p.rotulo = "PROVAROTUL";
        auto m = montarImagem(p);
        CONFERE_IGUAL(m.fat->info().rotulo, std::string("PROVAROTUL"));
        // A entrada de rotulo nao e arquivo: nao aparece na listagem.
        CONFERE(achar(m.fat->listar("\\"), "PROVAROTUL") == nullptr);
    }

    PROVA("o tipo vem da contagem de clusters mesmo com BS_FilSysType mentindo") {
        // Volumes FAT32 reais trazem "FAT16   " nesse campo. A especificacao
        // diz que a string e informativa; o programa tem de ignora-la.
        auto m = montarImagem();
        const auto mentira = bytesDe("FAT16   ");
        m.volume->escreverFaixa(82, mentira);
        VolumeFAT32 outro(m.volume);
        CONFERE_IGUAL(outro.bpb().tipoDeclarado, std::string("FAT16"));
        CONFERE(outro.bpb().tipo() == TipoDeFat::Fat32);
        CONFERE_IGUAL(outro.info().sistemaDeArquivos, std::string("FAT32"));
    }

    PROVA("contagem de clusters de FAT16 faz a montagem recusar o volume") {
        auto m = montarImagem();
        // Encolhe BPB_TotSec32 ate que a area de dados caiba em menos de
        // 65525 clusters: pela especificacao isso deixa de ser FAT32.
        const std::uint32_t poucos =
            m.relato.primeiroSetorDeDadosRelativo + 60000u;
        std::vector<std::byte> quatro(4);
        escreveLe<std::uint32_t>(quatro, 0, poucos);
        m.volume->escreverFaixa(32, quatro);
        CONFERE_LANCA(VolumeFAT32(m.volume), ErroDeEstrutura);
    }

    // -----------------------------------------------------------------------
    // Traducao de endereco
    // -----------------------------------------------------------------------
    PROVA("lbaDoCluster e clusterDoLba sao inversos") {
        auto m = montarImagem();
        const Cluster ultimo = m.fat->bpb().ultimoCluster();
        for (const Cluster c : {Cluster{2}, Cluster{3}, Cluster{100},
                                Cluster{1000}, ultimo}) {
            const Lba lba = m.fat->lbaDoCluster(c);
            CONFERE_IGUAL(m.fat->clusterDoLba(lba), c);
        }
        // A conta e a do relocador da MMU: base + indice x tamanho.
        CONFERE_IGUAL(m.fat->lbaDoCluster(2),
                      static_cast<Lba>(m.relato.primeiroSetorDeDadosRelativo));
        CONFERE_IGUAL(m.fat->lbaDoCluster(3),
                      static_cast<Lba>(m.relato.primeiroSetorDeDadosRelativo +
                                       m.relato.setoresPorCluster));
        // Fora da area de dados o cluster nao existe: 0 e a resposta, e pedir
        // o LBA de um cluster invalido lanca.
        CONFERE_IGUAL(m.fat->clusterDoLba(0), Cluster{0});
        CONFERE_LANCA(m.fat->lbaDoCluster(ultimo + 1), ErroDeEstrutura);
    }

    // -----------------------------------------------------------------------
    // Diretorio, atributos, datas, 0xE5 e nome longo
    // -----------------------------------------------------------------------
    PROVA("listar a raiz traz os arquivos com tamanho, data e atributos") {
        auto m = montarImagem();
        const auto raiz = m.fat->listar("\\");
        CONFERE_IGUAL(raiz.size(), std::size_t{5});

        const auto* leiame = achar(raiz, "LEIAME.TXT");
        CONFERE(leiame != nullptr);
        if (leiame != nullptr) {
            const auto* gravado = m.relato.porCaminho("\\LEIAME.TXT");
            CONFERE(gravado != nullptr);
            if (gravado != nullptr) {
                CONFERE_IGUAL(leiame->tamanhoEmBytes, gravado->tamanho);
                CONFERE_IGUAL(leiame->primeiroCluster, gravado->clusters.front());
            }
            CONFERE_IGUAL(leiame->nomeCurto, std::string("LEIAME.TXT"));
            CONFERE(!leiame->ehDiretorio);
            CONFERE(leiame->atributos.arquivado);
            CONFERE(!leiame->atributos.oculto);
            CONFERE(!leiame->atributos.somenteLeitura);
            CONFERE_IGUAL(leiame->atributos.texto(), std::string("----A"));
            CONFERE_IGUAL(leiame->ultimaModificacao, m.relato.dataHoraDasEntradas);
            CONFERE_IGUAL(leiame->criacao, m.relato.dataHoraDasEntradas);
            CONFERE_IGUAL(leiame->caminho, std::string("\\LEIAME.TXT"));
            CONFERE(!leiame->apagada);
            // ORIGEM NO DISCO CRU: e o que o editor hexadecimal usa para pular
            // para os 32 bytes que descrevem o arquivo.
            CONFERE_IGUAL(leiame->tamanhoDaEntrada, std::uint32_t{32});
            CONFERE(leiame->origemLba >= m.fat->lbaDoCluster(2));
            CONFERE(leiame->origemOffset % 32 == 0);
            CONFERE(leiame->idDoPai == m.relato.clusterDaRaiz);
        }

        const auto* subpasta = achar(raiz, "SUBPASTA");
        CONFERE(subpasta != nullptr);
        if (subpasta != nullptr) {
            CONFERE(subpasta->ehDiretorio);
            CONFERE(subpasta->atributos.diretorio);
            // Um diretorio nao tem fragmentacao interna: usa o cluster inteiro
            // como tabela de simbolos.
            CONFERE_IGUAL(subpasta->slack(), std::uint64_t{0});
        }
        // "." e ".." nao entram na listagem: sao aliases dos mesmos clusters.
        CONFERE(achar(raiz, ".") == nullptr);
        CONFERE(achar(raiz, "..") == nullptr);
    }

    PROVA("a entrada apagada so aparece com incluirApagados") {
        auto m = montarImagem();
        const auto sem = m.fat->listar("\\", false);
        const auto com = m.fat->listar("\\", true);
        CONFERE_IGUAL(com.size(), sem.size() + 1);

        // O primeiro caractere do nome foi SOBRESCRITO por 0xE5 e nao existe
        // mais em lugar algum do disco: o programa mostra '?' em vez de
        // inventa-lo.
        const auto* apagado = achar(com, "?EGREDO.TXT");
        CONFERE(apagado != nullptr);
        CONFERE(achar(sem, "?EGREDO.TXT") == nullptr);
        if (apagado != nullptr) {
            CONFERE(apagado->apagada);
            const auto* gravado = m.relato.porCaminho("\\SEGREDO.TXT");
            CONFERE(gravado != nullptr);
            if (gravado != nullptr) {
                CONFERE_IGUAL(apagado->tamanhoEmBytes, gravado->tamanho);
                CONFERE_IGUAL(apagado->primeiroCluster, gravado->clusters.front());
                // A exclusao LIBEROU a cadeia: a entrada da FAT voltou a zero.
                CONFERE_IGUAL(m.fat->entradaDaFat(gravado->clusters.front()),
                              kFatEntradaLivre);
                CONFERE(m.fat->clusterLivre(gravado->clusters.front()));
                // ... e os dados continuam la, que e o que permite recuperar.
                const auto recuperado = m.fat->ler(*apagado);
                CONFERE_IGUAL(recuperado.size(), gravado->conteudo.size());
                CONFERE(recuperado == gravado->conteudo);
            }
        }
    }

    PROVA("o nome longo e remontado a partir de varias entradas LFN") {
        auto m = montarImagem();
        const auto raiz = m.fat->listar("\\");
        const auto* longo = achar(raiz, kNomeLongo);
        CONFERE(longo != nullptr);
        if (longo == nullptr) return 1;
        // 38 caracteres: nao cabem nos 13 de uma entrada LFN, logo foram
        // necessarias tres entradas de atributo 0x0F, em ordem inversa.
        CONFERE(std::string(kNomeLongo).size() > kCaracteresPorEntradaLfn);
        CONFERE_IGUAL(longo->nome, std::string(kNomeLongo));
        CONFERE_IGUAL(longo->nomeCurto, std::string("RELATO~1.TXT"));
        CONFERE_IGUAL(longo->caminho, std::string("\\") + kNomeLongo);
        // A soma de verificacao fechou: nenhum aviso de LFN orfao.
        for (const auto& aviso : m.fat->avisos()) {
            CONFERE(aviso.find("ORFAO") == std::string::npos);
        }
    }

    PROVA("um LFN com soma de verificacao errada e relatado como orfao") {
        auto m = montarImagem();
        // A lista PRECISA ter nome: `achar` devolve um ponteiro para dentro
        // dela. Com `achar(m.fat->listar("\\"), ...)` o vetor temporario morria
        // no fim da linha e `longo` apontava para memoria liberada - o caso
        // passava ou quebrava conforme o heap fosse reaproveitado (falhava sob
        // `ctest -j 8`, passava sozinho).
        const auto raizAntes = m.fat->listar("\\");
        const auto* longo = achar(raizAntes, kNomeLongo);
        CONFERE(longo != nullptr);
        if (longo == nullptr) return 1;
        // Estraga a soma de verificacao da primeira entrada LFN do grupo. Ela
        // fica imediatamente antes da entrada curta, no disco.
        const std::uint64_t offsetDoLfn =
            longo->origemLba * m.relato.bytesPorSetor + longo->origemOffset - 32;
        const std::vector<std::byte> lixo{std::byte{0x00}};
        m.volume->escreverFaixa(offsetDoLfn + 13, lixo);

        VolumeFAT32 outro(m.volume);
        const auto raiz = outro.listar("\\");
        // Sem a soma, o nome longo nao pode ser atribuido a este arquivo: o
        // programa descarta o nome e usa o 8.3, relatando o orfao. Confiar nele
        // daria o nome de um arquivo a outro.
        CONFERE(achar(raiz, kNomeLongo) == nullptr);
        CONFERE(achar(raiz, "RELATO~1.TXT") != nullptr);
        bool relatou = false;
        for (const auto& aviso : outro.avisos()) {
            if (aviso.find("ORFAO") != std::string::npos) relatou = true;
        }
        CONFERE(relatou);
    }

    // -----------------------------------------------------------------------
    // Resolucao de caminho
    // -----------------------------------------------------------------------
    PROVA("localizar resolve subdiretorio, aceita / e ignora maiusculas") {
        auto m = montarImagem();
        const auto raiz = m.fat->localizar("\\");
        CONFERE(raiz.has_value());
        if (raiz) {
            CONFERE(raiz->ehDiretorio);
            CONFERE_IGUAL(raiz->primeiroCluster, m.relato.clusterDaRaiz);
        }

        const auto fundo = m.fat->localizar("\\SUBPASTA\\NIVEL2\\FUNDO.TXT");
        CONFERE(fundo.has_value());
        if (fundo) {
            CONFERE_IGUAL(fundo->nome, std::string("FUNDO.TXT"));
            CONFERE_IGUAL(fundo->caminho,
                          std::string("\\SUBPASTA\\NIVEL2\\FUNDO.TXT"));
        }
        // Barra normal e caixa diferente: o mesmo arquivo.
        const auto mesmo = m.fat->localizar("/subpasta/nivel2/fundo.txt");
        CONFERE(mesmo.has_value());
        if (mesmo && fundo) {
            CONFERE_IGUAL(mesmo->primeiroCluster, fundo->primeiroCluster);
        }
        // Navegacao por ".." - que nao se le do campo cru da entrada, porque o
        // ".." de um subdiretorio da raiz guarda cluster zero.
        const auto porCima = m.fat->localizar("\\SUBPASTA\\NIVEL2\\..\\ANINHADO.TXT");
        CONFERE(porCima.has_value());

        // Caminho inexistente devolve nulo - nao lanca.
        CONFERE(!m.fat->localizar("\\NAOEXISTE.TXT").has_value());
        CONFERE(!m.fat->localizar("\\SUBPASTA\\NADA\\NINGUEM.TXT").has_value());
        CONFERE(m.fat->listar("\\NAOEXISTE").empty());

        const auto sub = m.fat->listar("\\SUBPASTA");
        CONFERE_IGUAL(sub.size(), std::size_t{2});
        CONFERE(achar(sub, "ANINHADO.TXT") != nullptr);
        CONFERE(achar(sub, "NIVEL2") != nullptr);
    }

    // -----------------------------------------------------------------------
    // Alocacao: faixas, fragmentacao e leitura
    // -----------------------------------------------------------------------
    PROVA("faixasDe da uma faixa no contiguo e varias no fragmentado") {
        auto m = montarImagem();
        const auto raiz = m.fat->listar("\\");

        const auto* binario = achar(raiz, "BINARIO.DAT");
        const auto* gravadoBin = m.relato.porCaminho("\\BINARIO.DAT");
        CONFERE(binario != nullptr && gravadoBin != nullptr);
        if (binario != nullptr && gravadoBin != nullptr) {
            const auto faixas = m.fat->faixasDe(*binario);
            // Alocacao CONTIGUA: uma faixa so.
            CONFERE_IGUAL(faixas.size(), std::size_t{1});
            CONFERE_IGUAL(m.fat->quantidadeDeFragmentos(*binario), std::size_t{1});
            CONFERE(!m.fat->fragmentado(*binario));
            CONFERE(m.fat->clustersDe(*binario) == gravadoBin->clusters);
            CONFERE_IGUAL(faixas.front().offsetNoArquivo, std::uint64_t{0});
        }

        const auto* relatorio = achar(raiz, "RELATORI.TXT");
        const auto* gravadoRel = m.relato.porCaminho("\\RELATORI.TXT");
        CONFERE(relatorio != nullptr && gravadoRel != nullptr);
        if (relatorio != nullptr && gravadoRel != nullptr) {
            CONFERE(gravadoRel->fragmentado);
            const auto faixas = m.fat->faixasDe(*relatorio);
            // Alocacao ENCADEADA fragmentada: cada salto na cadeia e uma faixa
            // nova, e cada faixa e uma busca a mais do braco do disco.
            CONFERE(faixas.size() > 1);
            CONFERE_IGUAL(faixas.size(), gravadoRel->clusters.size());
            CONFERE_IGUAL(m.fat->quantidadeDeFragmentos(*relatorio), faixas.size());
            CONFERE(m.fat->fragmentado(*relatorio));
            CONFERE(m.fat->clustersDe(*relatorio) == gravadoRel->clusters);
            CONFERE_IGUAL(m.fat->lbasDe(*relatorio).size(),
                          gravadoRel->clusters.size());
            // Os offsets das faixas tem de cobrir o arquivo em ordem, sem
            // buraco: e o que garante que `ler` monta o conteudo certo.
            std::uint64_t esperado = 0;
            for (const auto& f : faixas) {
                CONFERE_IGUAL(f.offsetNoArquivo, esperado);
                esperado += f.quantidadeDeClusters *
                            m.fat->info().bytesPorCluster;
            }
        }
    }

    PROVA("ler devolve o conteudo exato, inclusive leitura parcial desalinhada") {
        auto m = montarImagem();
        const auto raiz = m.fat->listar("\\");
        const auto bytesPorCluster = m.fat->info().bytesPorCluster;

        for (const char* caminho : {"\\LEIAME.TXT", "\\BINARIO.DAT",
                                    "\\RELATORI.TXT"}) {
            const auto* gravado = m.relato.porCaminho(caminho);
            CONFERE(gravado != nullptr);
            if (gravado == nullptr) continue;
            const auto entrada = m.fat->localizar(caminho);
            CONFERE(entrada.has_value());
            if (!entrada) continue;
            const auto lido = m.fat->ler(*entrada);
            CONFERE_IGUAL(lido.size(), gravado->conteudo.size());
            CONFERE(lido == gravado->conteudo);
        }

        // Leitura PARCIAL com offset no MEIO de um cluster: e o unico caso que
        // exige recortar setor, e o que `lerFaixa` resolve.
        const auto* binario = achar(raiz, "BINARIO.DAT");
        const auto* gravadoBin = m.relato.porCaminho("\\BINARIO.DAT");
        CONFERE(binario != nullptr && gravadoBin != nullptr);
        if (binario != nullptr && gravadoBin != nullptr) {
            const std::uint64_t offset = bytesPorCluster + 137;
            const std::uint64_t quanto = 300;
            CONFERE(offset % bytesPorCluster != 0);
            CONFERE(offset + quanto < gravadoBin->conteudo.size());
            const auto pedaco = m.fat->ler(*binario, offset, quanto);
            CONFERE_IGUAL(pedaco.size(), static_cast<std::size_t>(quanto));
            const std::vector<std::byte> esperado(
                gravadoBin->conteudo.begin() + static_cast<std::ptrdiff_t>(offset),
                gravadoBin->conteudo.begin() +
                    static_cast<std::ptrdiff_t>(offset + quanto));
            CONFERE(pedaco == esperado);
        }

        // Mesma coisa num arquivo FRAGMENTADO, atravessando um salto da cadeia:
        // se a leitura supusesse contiguidade, este caso devolveria lixo.
        const auto* relatorio = achar(raiz, "RELATORI.TXT");
        const auto* gravadoRel = m.relato.porCaminho("\\RELATORI.TXT");
        if (relatorio != nullptr && gravadoRel != nullptr) {
            const std::uint64_t offset = bytesPorCluster - 10;
            const auto pedaco = m.fat->ler(*relatorio, offset, 50);
            CONFERE_IGUAL(pedaco.size(), std::size_t{50});
            const std::vector<std::byte> esperado(
                gravadoRel->conteudo.begin() + static_cast<std::ptrdiff_t>(offset),
                gravadoRel->conteudo.begin() + static_cast<std::ptrdiff_t>(offset + 50));
            CONFERE(pedaco == esperado);
        }

        // Offset alem do fim nao lanca: devolve vazio.
        if (binario != nullptr) {
            CONFERE(m.fat->ler(*binario, 1ull << 40, 10).empty());
        }
    }

    PROVA("slack mede a fragmentacao interna do ultimo cluster") {
        auto m = montarImagem();
        const auto bytesPorCluster = m.fat->info().bytesPorCluster;
        for (const char* caminho : {"\\LEIAME.TXT", "\\RELATORI.TXT",
                                    "\\BINARIO.DAT"}) {
            const auto* gravado = m.relato.porCaminho(caminho);
            const auto entrada = m.fat->localizar(caminho);
            CONFERE(gravado != nullptr && entrada.has_value());
            if (gravado == nullptr || !entrada) continue;
            const std::uint64_t alocado =
                gravado->clusters.size() * bytesPorCluster;
            CONFERE_IGUAL(entrada->tamanhoAlocadoEmBytes, alocado);
            CONFERE_IGUAL(entrada->slack(), alocado - gravado->tamanho);
            CONFERE(entrada->slack() < bytesPorCluster);
        }
    }

    // -----------------------------------------------------------------------
    // A tabela de alocacao
    // -----------------------------------------------------------------------
    PROVA("a FAT e lida com mascara de 28 bits e as duas copias conferem") {
        auto m = montarImagem();
        const auto* gravado = m.relato.porCaminho("\\RELATORI.TXT");
        CONFERE(gravado != nullptr);
        if (gravado != nullptr) {
            // A cadeia na FAT tem de reproduzir exatamente a lista de clusters
            // que a fabrica encadeou.
            const auto cadeia = m.fat->cadeiaDe(gravado->clusters.front());
            CONFERE(cadeia.clusters == gravado->clusters);
            CONFERE(cadeia.terminouEmFimDeCadeia);
            CONFERE(!cadeia.circular);
            CONFERE(!cadeia.foraDeFaixa);
            // A ultima entrada da cadeia e EOC: compara-se por >=, nunca por
            // igualdade, porque a faixa 0x0FFFFFF8..0x0FFFFFFF toda vale.
            CONFERE(m.fat->entradaDaFat(gravado->clusters.back()) >=
                    kFatFimDeCadeia);
            for (std::size_t i = 0; i + 1 < gravado->clusters.size(); ++i) {
                CONFERE_IGUAL(m.fat->entradaDaFat(gravado->clusters[i]),
                              static_cast<std::uint32_t>(gravado->clusters[i + 1]));
            }
            // Nenhuma entrada lida pode ter bit acima do 28: a mascara e o que
            // garante isso, e os 4 bits altos sao reservados.
            CONFERE_IGUAL(m.fat->entradaDaFat(gravado->clusters.front()) &
                              ~kFatMascara28Bits,
                          std::uint32_t{0});
        }
        const auto comparacao = m.fat->compararFats();
        CONFERE(comparacao.comparada);
        CONFERE(comparacao.iguais);
        CONFERE_IGUAL(comparacao.entradasDivergentes, std::uint64_t{0});

        CONFERE_IGUAL(m.fat->lbaDaEntradaDaFat(2, 0),
                      static_cast<Lba>(m.relato.setoresReservados));
        CONFERE_IGUAL(m.fat->lbaDaEntradaDaFat(2, 1),
                      static_cast<Lba>(m.relato.setoresReservados +
                                       m.relato.setoresPorFat));
        CONFERE_IGUAL(VolumeFAT32::descricaoDaEntradaDaFat(0),
                      std::string("LIVRE"));
        CONFERE(VolumeFAT32::descricaoDaEntradaDaFat(kFatClusterDefeituoso)
                    .find("DEFEITUOSO") != std::string::npos);
    }

    PROVA("cadeia CIRCULAR fabricada a mao nao trava o programa") {
        auto m = montarImagem();
        const auto* gravado = m.relato.porCaminho("\\RELATORI.TXT");
        CONFERE(gravado != nullptr);
        if (gravado == nullptr) return 1;

        // Faz a ultima entrada da cadeia apontar de volta para o primeiro
        // cluster. E o defeito que o chkdsk chama de "circular chain": sem o
        // conjunto de visitados, o percurso giraria para sempre.
        std::vector<std::byte> ponteiro(4);
        escreveLe<std::uint32_t>(ponteiro, 0,
                                 static_cast<std::uint32_t>(gravado->clusters.front()));
        m.volume->escreverFaixa(offsetNaFat(m.relato, gravado->clusters.back()),
                                ponteiro);

        VolumeFAT32 corrompido(m.volume);
        const auto cadeia = corrompido.cadeiaDe(gravado->clusters.front());
        CONFERE(cadeia.circular);
        CONFERE(!cadeia.terminouEmFimDeCadeia);
        CONFERE_IGUAL(cadeia.clusters.size(), gravado->clusters.size());

        // E a leitura tambem termina: devolve o que a cadeia truncada da.
        const auto entrada = corrompido.localizar("\\RELATORI.TXT");
        CONFERE(entrada.has_value());
        if (entrada) {
            const auto lido = corrompido.ler(*entrada);
            CONFERE(lido.size() <= gravado->conteudo.size());
            CONFERE(!corrompido.faixasDe(*entrada).empty());
        }
        // A FAT2 nao foi tocada: a comparacao acusa a divergencia, que e para
        // isso que a copia existe.
        const auto comparacao = corrompido.compararFats();
        CONFERE(comparacao.comparada);
        CONFERE(!comparacao.iguais);
        CONFERE_IGUAL(comparacao.primeiraDivergencia, gravado->clusters.back());
    }

    PROVA("ponteiro para cluster inexistente e relatado, nao seguido") {
        auto m = montarImagem();
        const auto* gravado = m.relato.porCaminho("\\RELATORI.TXT");
        CONFERE(gravado != nullptr);
        if (gravado == nullptr) return 1;
        std::vector<std::byte> ponteiro(4);
        escreveLe<std::uint32_t>(ponteiro, 0, 0x0A000000u);   // muito acima do fim
        m.volume->escreverFaixa(offsetNaFat(m.relato, gravado->clusters.front()),
                                ponteiro);
        VolumeFAT32 corrompido(m.volume);
        const auto cadeia = corrompido.cadeiaDe(gravado->clusters.front());
        CONFERE(cadeia.foraDeFaixa);
        CONFERE_IGUAL(cadeia.clusters.size(), std::size_t{1});
    }

    // -----------------------------------------------------------------------
    // Espaco livre: as tres representacoes sobre os mesmos dados
    // -----------------------------------------------------------------------
    PROVA("espacoLivre e coerente e converte a lista encadeada em segmentos") {
        auto m = montarImagem();
        const auto livres = m.fat->espacoLivre();
        CONFERE_IGUAL(livres.totalDeClusters, m.relato.totalDeClusters);
        // A FAT32 anota o espaco livre na PROPRIA FAT - entrada zero significa
        // livre -, que e a lista encadeada dos slides, nao um bitmap.
        CONFERE(livres.nativa == EspacoLivre::Representacao::ListaEncadeada);
        CONFERE(livres.onde.find("FAT1") != std::string::npos);
        CONFERE(livres.clustersLivres > 0);
        CONFERE(livres.clustersOcupados > 0);
        CONFERE_IGUAL(livres.clustersDefeituosos, std::uint64_t{0});
        CONFERE_IGUAL(livres.clustersLivres + livres.clustersOcupados + livres.clustersDefeituosos,
                      livres.totalDeClusters);

        // A CONVERSAO para tabela de segmentos tem de descrever exatamente os
        // mesmos clusters livres - nem um a mais, nem um a menos.
        std::uint64_t soma = 0;
        for (const auto& s : livres.segmentosLivres) soma += s.quantidadeDeClusters;
        CONFERE_IGUAL(soma, livres.clustersLivres);
        // O arquivo fragmentado deixou buracos: ha mais de um segmento livre, e
        // e isso que faz um arquivo grande novo nascer fragmentado.
        CONFERE(livres.segmentosLivres.size() > 1);
        CONFERE(livres.maiorSegmentoLivre() > 0);
        CONFERE(livres.maiorSegmentoLivre() <= livres.clustersLivres);
        CONFERE(livres.fracaoLivre() > 0.0 && livres.fracaoLivre() < 1.0);
        // Os segmentos vem em ordem e nao se encostam (senao seriam um so).
        for (std::size_t i = 1; i < livres.segmentosLivres.size(); ++i) {
            CONFERE(livres.segmentosLivres[i].primeiroCluster >
                    livres.segmentosLivres[i - 1].primeiroCluster +
                        livres.segmentosLivres[i - 1].quantidadeDeClusters);
        }

        // O FSInfo e um CACHE; aqui ele foi gravado em dia, e tem de conferir.
        CONFERE(m.fat->fsinfo().presente);
        CONFERE(m.fat->fsinfo().assinaturasValidas);
        CONFERE_IGUAL(static_cast<std::uint64_t>(m.fat->fsinfo().clustersLivres),
                      livres.clustersLivres);
        CONFERE_IGUAL(m.fat->fsinfo().clustersLivres, m.relato.clustersLivresNoFsInfo);
        CONFERE(livres.onde.find("confere") != std::string::npos);
        CONFERE(!m.fat->camposDoFsInfo().empty());
    }

    PROVA("divergencia do FSInfo e relatada, nao aceita calada") {
        auto m = montarImagem();
        // Estraga o CACHE de clusters livres. A especificacao admite que ele
        // esteja errado: a FAT e quem manda, e o programa relata a diferenca.
        std::vector<std::byte> quatro(4);
        escreveLe<std::uint32_t>(quatro, 0, 7u);
        m.volume->escreverFaixa(
            static_cast<std::uint64_t>(m.relato.setorDoFsInfo) *
                    m.relato.bytesPorSetor + 488,
            quatro);
        VolumeFAT32 outro(m.volume);
        const auto livres = outro.espacoLivre();
        CONFERE(livres.onde.find("DIVERGENCIA") != std::string::npos);
        CONFERE(livres.clustersLivres != 7);
        bool relatou = false;
        for (const auto& aviso : outro.avisos()) {
            if (aviso.find("FSI_Free_Count") != std::string::npos) relatou = true;
        }
        CONFERE(relatou);
    }

    // -----------------------------------------------------------------------
    // A pergunta inversa
    // -----------------------------------------------------------------------
    PROVA("donoDoCluster acha o arquivo, relata progresso e respeita cancelamento") {
        auto m = montarImagem();
        const auto* gravado = m.relato.porCaminho("\\BINARIO.DAT");
        CONFERE(gravado != nullptr);
        if (gravado == nullptr) return 1;
        CONFERE(gravado->clusters.size() > 1);

        std::uint64_t chamadas = 0;
        const auto dono = m.fat->donoDoCluster(
            gravado->clusters[1],
            [&](std::uint64_t feitos, std::uint64_t totais) {
                ++chamadas;
                CONFERE(feitos <= totais);
                return true;
            });
        CONFERE(!dono.livre);
        CONFERE(dono.arquivo.has_value());
        if (dono.arquivo) {
            CONFERE_IGUAL(dono.arquivo->nome, std::string("BINARIO.DAT"));
            CONFERE_IGUAL(dono.offsetNoArquivo,
                          static_cast<std::uint64_t>(m.fat->info().bytesPorCluster));
        }

        // Cluster LIVRE: a FAT responde em O(1), sem varrer nada.
        const auto livre = m.fat->donoDoCluster(m.relato.clusterLivreConhecido);
        CONFERE(livre.livre);
        CONFERE(!livre.arquivo.has_value());
        CONFERE(m.fat->clusterLivre(m.relato.clusterLivreConhecido));

        // O cluster do diretorio raiz e estrutura, nao arquivo de usuario.
        const auto raiz = m.fat->donoDoCluster(m.relato.clusterDaRaiz);
        CONFERE(raiz.reservado);
        CONFERE(raiz.estrutura.find("raiz") != std::string::npos);

        // Fora da area de dados: setor de boot, FSInfo ou FAT.
        const auto fora = m.fat->donoDoCluster(0);
        CONFERE(fora.reservado);

        // CANCELAMENTO: devolver false na funcao de progresso interrompe a
        // varredura, que e o que a tarefa concorrente precisa para parar.
        const auto* ultimo = m.relato.porCaminho("\\SUBPASTA\\NIVEL2\\FUNDO.TXT");
        CONFERE(ultimo != nullptr);
        if (ultimo != nullptr) {
            const auto cancelado = m.fat->donoDoCluster(
                ultimo->clusters.front(),
                [](std::uint64_t, std::uint64_t) { return false; });
            CONFERE(!cancelado.arquivo.has_value());
            CONFERE(!cancelado.livre);
        }
    }

    PROVA("percorrerTudo visita todos os arquivos e para quando pedido") {
        auto m = montarImagem();
        std::vector<std::string> vistos;
        m.fat->percorrerTudo([&](const EntradaDeDiretorio& e) {
            vistos.push_back(e.caminho);
            return true;
        });
        for (const char* caminho : {"\\LEIAME.TXT", "\\RELATORI.TXT",
                                    "\\BINARIO.DAT", "\\SUBPASTA",
                                    "\\SUBPASTA\\ANINHADO.TXT",
                                    "\\SUBPASTA\\NIVEL2",
                                    "\\SUBPASTA\\NIVEL2\\FUNDO.TXT"}) {
            CONFERE(std::find(vistos.begin(), vistos.end(), caminho) != vistos.end());
        }
        // Cada caminho aparece UMA vez: "." e ".." nao sao percorridos, senao a
        // travessia contaria os mesmos clusters duas vezes.
        auto ordenados = vistos;
        std::sort(ordenados.begin(), ordenados.end());
        CONFERE(std::adjacent_find(ordenados.begin(), ordenados.end()) ==
                ordenados.end());

        std::size_t quantos = 0;
        m.fat->percorrerTudo([&](const EntradaDeDiretorio&) {
            ++quantos;
            return false;
        });
        CONFERE_IGUAL(quantos, std::size_t{1});
    }

    PROVA("metadados mostra FAT1, FAT2, FSInfo, setor de boot e a raiz") {
        auto m = montarImagem();
        const auto lista = m.fat->metadados();
        for (const char* nome : {"setor de boot", "FAT1", "FAT2", "FSInfo"}) {
            CONFERE(achar(lista, nome) != nullptr);
        }
        const auto* fat1 = achar(lista, "FAT1");
        if (fat1 != nullptr) {
            CONFERE_IGUAL(fat1->origemLba,
                          static_cast<Lba>(m.relato.setoresReservados));
            CONFERE_IGUAL(fat1->tamanhoEmBytes,
                          static_cast<std::uint64_t>(m.relato.setoresPorFat) *
                              m.relato.bytesPorSetor);
            CONFERE(fat1->atributos.deSistema);
        }
        const auto* raiz = achar(lista, "\\");
        CONFERE(raiz != nullptr);
        if (raiz != nullptr) {
            CONFERE(raiz->ehDiretorio);
            CONFERE_IGUAL(raiz->primeiroCluster, m.relato.clusterDaRaiz);
            CONFERE(raiz->tamanhoAlocadoEmBytes > 0);
        }
    }

    // -----------------------------------------------------------------------
    // Escrita no lugar
    // -----------------------------------------------------------------------
    PROVA("escrever no lugar funciona e passar do alocado lanca EscritaNegada") {
        auto m = montarImagem();
        const auto entrada = m.fat->localizar("\\LEIAME.TXT");
        CONFERE(entrada.has_value());
        if (!entrada) return 1;

        const auto novos = bytesDe("ESCRITA");
        m.fat->escrever(*entrada, 10, novos);
        const auto lido = m.fat->ler(*entrada, 10, novos.size());
        CONFERE(lido == novos);
        // O resto do arquivo nao foi tocado.
        const auto* gravado = m.relato.porCaminho("\\LEIAME.TXT");
        CONFERE(gravado != nullptr);
        if (gravado != nullptr) {
            const auto depois = m.fat->ler(*entrada, 10 + novos.size(), 20);
            const std::vector<std::byte> esperado(
                gravado->conteudo.begin() +
                    static_cast<std::ptrdiff_t>(10 + novos.size()),
                gravado->conteudo.begin() +
                    static_cast<std::ptrdiff_t>(30 + novos.size()));
            CONFERE(depois == esperado);
        }

        // Escrever no SLACK e legitimo: o espaco esta alocado, so nao esta em
        // uso pelo arquivo.
        CONFERE(entrada->slack() > 8);
        m.fat->escrever(*entrada, entrada->tamanhoEmBytes, novos);

        // Passar do ESPACO ALOCADO exige alocar cluster novo, e isso esta fora
        // do escopo: a FAT, as duas copias dela, o FSInfo e a entrada de
        // diretorio teriam de ser atualizados numa transacao.
        CONFERE_LANCA(
            m.fat->escrever(*entrada, entrada->tamanhoAlocadoEmBytes - 2, novos),
            EscritaNegada);
        CONFERE_LANCA(
            m.fat->escrever(*entrada, entrada->tamanhoAlocadoEmBytes, novos),
            EscritaNegada);
        // Offset perto de 2^64: a soma offset + tamanho dava a volta, passava
        // pela conferencia e a escrita era descartada em silencio (o `gravar`
        // da CLI dizia "gravado"). Agora e recusada como as outras.
        CONFERE_LANCA(m.fat->escrever(*entrada, ~std::uint64_t{0} - 1, novos), EscritaNegada);
    }

    // -----------------------------------------------------------------------
    // A fabrica e parametrizavel
    // -----------------------------------------------------------------------
    PROVA("a fabrica aceita outro tamanho, cluster e rotulo") {
        ParametrosDaImagemFat32 p;
        // 256 MiB com cluster de 2 KiB: 130560 clusters, ainda acima do limite
        // da FAT16. Com 128 MiB o mesmo cluster daria 64762 clusters e a
        // propria fabrica recusaria - a contagem de clusters manda tambem na
        // hora de FORMATAR, nao so na de ler.
        p.tamanhoEmBytes = 256ull * 1024 * 1024;
        p.setoresPorCluster = 4;
        p.rotulo = "OUTRO";
        auto m = montarImagem(p);
        CONFERE_IGUAL(static_cast<std::uint32_t>(m.fat->bpb().setoresPorCluster), 4u);
        CONFERE_IGUAL(m.fat->info().bytesPorCluster, 4u * 512u);
        CONFERE_IGUAL(m.fat->info().rotulo, std::string("OUTRO"));
        CONFERE(m.fat->bpb().tipo() == TipoDeFat::Fat32);
        CONFERE(m.relato.totalDeClusters > kMaxClustersFat16);
        // Com cluster de 2 KiB os arquivos ocupam menos clusters, e o conteudo
        // continua saindo inteiro - o que prova que nada supos cluster de um
        // setor.
        const auto entrada = m.fat->localizar("\\RELATORI.TXT");
        const auto* gravado = m.relato.porCaminho("\\RELATORI.TXT");
        CONFERE(entrada.has_value() && gravado != nullptr);
        if (entrada && gravado != nullptr) {
            CONFERE(m.fat->ler(*entrada) == gravado->conteudo);
            CONFERE(m.fat->fragmentado(*entrada));
        }
        CONFERE(!m.relato.descricao.empty());
    }

    PROVA("uma imagem pequena demais e recusada pela contagem de clusters") {
        // 16 MiB com cluster de 4 KiB dao poucos clusters: pela especificacao
        // isso seria FAT16, e a fabrica se recusa a gravar um volume que o
        // leitor corretamente nao aceitaria como FAT32.
        ParametrosDaImagemFat32 p;
        p.tamanhoEmBytes = 16ull * 1024 * 1024;
        p.setoresPorCluster = 8;
        RelatoDaImagemFat32 r;
        CONFERE_LANCA(gerarImagemFat32(p, &r), ErroDeEstrutura);
    }

    return prova::resultado();
}
