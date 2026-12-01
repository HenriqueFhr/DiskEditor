#pragma once
// ---------------------------------------------------------------------------
// disco/particao/tabela_particoes.hpp  -  CAMADA 2
//
// Tabela de particoes: onde cada volume comeca e termina.
//
// E a camada que realiza o conceito de PARTICAO / VOLUME / MINIDISK da unidade
// de gerencia de arquivos: um unico meio fisico dividido em volumes
// independentes, cada um com o seu proprio sistema de arquivos, possivelmente
// diferente dos demais - o que e literalmente o caso do disco deste
// computador, que tem FAT32 na particao EFI e NTFS no C:.
//
// Dois formatos:
//
//  * MBR - setor 0. Quatro entradas de 16 bytes, assinatura 0x55AA no fim.
//    Formato antigo, com o limite dos 2 TiB e os campos CHS herdados. Esta nos
//    slides, no tema de boot.
//  * GPT - LBA 1 em diante. Assinatura "EFI PART", CRC32 do cabecalho e do
//    vetor de entradas, copia de seguranca no fim do disco, nomes em UTF-16 e
//    GUID de tipo. Nao esta nos slides; e exigida pelo disco real e entra no
//    relatorio como extensao.
//
// O MBR PROTETOR (tipo 0xEE) existe em todo disco GPT para que ferramentas
// antigas vejam o disco como ocupado e nao o reparticionem. Reconhece-lo e
// obrigatorio: encontrar 0xEE no setor 0 significa "va ler a GPT".
// ---------------------------------------------------------------------------

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "disco/dispositivo/dispositivo.hpp"
#include "disco/dispositivo/registro_desfazer.hpp"

namespace disco {

enum class FormatoDeParticionamento {
    Nenhum,          ///< nem MBR valido nem GPT: midia sem particoes (superfloppy)
    Mbr,
    Gpt,
    GptComMbrProtetor,   ///< o caso normal de um disco GPT
    MbrHibrido,          ///< MBR e GPT descrevendo coisas diferentes: suspeito
};

[[nodiscard]] const char* nomeDoFormato(FormatoDeParticionamento f);

/// Palpite sobre o sistema de arquivos de um volume, obtido pela leitura do
/// primeiro setor dele. E um PALPITE: a confirmacao cabe a camada 3. O byte de
/// tipo do MBR e o GUID da GPT sao meramente declaratorios e sabidamente
/// mentem - o conteudo do setor de boot e que vale.
enum class PalpiteDeSistemaDeArquivos {
    Desconhecido,
    Fat12,
    Fat16,
    Fat32,
    ExFat,
    Ntfs,
    Ext2Ext3Ext4,
    LinuxSwap,
    SemFormatacao,
    /// Volume cifrado pelo BitLocker: o setor de boot se anuncia, mas o resto
    /// do volume e ilegivel sem a chave. Reconhecido para ser EXPLICADO, nao
    /// montado.
    BitLocker,
};

[[nodiscard]] const char* nomeDoPalpite(PalpiteDeSistemaDeArquivos p);

/// Por que um volume BitLocker nao e montado, para as duas portas (CLI e GUI)
/// dizerem o mesmo.
[[nodiscard]] std::string explicacaoDoBitLocker();

/// Por que um volume RECONHECIDO nao e montado (BitLocker, exFAT, FAT12/16,
/// ext, swap, sem formatacao). Vazio para FAT32, NTFS e o que nao foi
/// reconhecido. CLI e GUI usam o mesmo texto.
[[nodiscard]] std::string explicacaoDeNaoMontavel(PalpiteDeSistemaDeArquivos p);

/// Uma particao, no formato comum aos dois esquemas.
struct Particao {
    int numero{0};                  ///< 1 a 4 no MBR; 1 a N na GPT
    Lba primeiroSetor{0};
    Lba ultimoSetor{0};             ///< inclusive
    std::uint64_t quantidadeDeSetores{0};
    std::string nome;               ///< rotulo UTF-16 da GPT; vazio no MBR
    std::string tipoLegivel;        ///< "EFI System", "Microsoft basic data"
    PalpiteDeSistemaDeArquivos palpite{PalpiteDeSistemaDeArquivos::Desconhecido};

    // --- especificos do MBR ---
    std::uint8_t tipoMbr{0};
    bool ativa{false};              ///< flag de boot 0x80
    bool estendida{false};
    int numeroDoPaiEstendido{0};    ///< 0 se primaria

    // --- especificos da GPT ---
    Guid tipoGuid{};
    Guid guidUnico{};
    std::uint64_t atributosGpt{0};
    bool somenteLeituraPorAtributo{false};  ///< bit 60 da GPT
    bool ocultaPorAtributo{false};          ///< bit 62

    // --- analise ---
    /// Alinhamento ao bloco de apagamento da memoria flash. Um inicio que nao
    /// seja multiplo de 2048 setores (1 MiB) obriga o FTL a fazer leitura e
    /// regravacao extra em cada escrita. E a ligacao concreta entre a unidade
    /// de sistemas embarcados e a de gerencia de dispositivos.
    [[nodiscard]] bool alinhadaEm(std::uint64_t setoresPorBloco = 2048) const {
        return setoresPorBloco != 0 && primeiroSetor % setoresPorBloco == 0;
    }
    [[nodiscard]] std::uint64_t tamanhoEmBytes(std::size_t bytesPorSetor) const {
        return quantidadeDeSetores * static_cast<std::uint64_t>(bytesPorSetor);
    }
};

/// Problema encontrado na tabela. O programa NAO corrige nada por conta
/// propria: apenas relata, com a precisao suficiente para que o usuario decida.
struct AchadoDaTabela {
    enum class Gravidade { Informacao, Aviso, Erro };
    Gravidade gravidade{Gravidade::Informacao};
    std::string mensagem;
    Lba setorEnvolvido{0};
};

/// Estado dos dois CRC32 da GPT e da copia de seguranca.
struct ConferenciaDaGpt {
    bool assinaturaValida{false};           ///< "EFI PART"
    bool crcDoCabecalhoConfere{false};
    bool crcDasEntradasConfere{false};
    std::uint32_t crcDoCabecalhoLido{0};
    std::uint32_t crcDoCabecalhoCalculado{0};
    std::uint32_t crcDasEntradasLido{0};
    std::uint32_t crcDasEntradasCalculado{0};

    bool copiaDeSegurancaPresente{false};
    bool copiaDeSegurancaConfere{false};    ///< igual a primaria, entrada por entrada
    Lba lbaDaCopia{0};

    /// Onde os vetores de entradas ESTAO, segundo os cabecalhos lidos (zero se
    /// o cabecalho nao foi lido ou declara tamanho absurdo). A protecao contra
    /// escrita usa estes valores, e nao a posicao convencional (LBA 2 a 33).
    Lba lbaDasEntradas{0};
    std::uint64_t setoresDasEntradas{0};
    Lba lbaDasEntradasDaCopia{0};
    std::uint64_t setoresDasEntradasDaCopia{0};

    std::uint32_t revisao{0};
    std::uint32_t tamanhoDoCabecalho{0};
    std::uint32_t entradasReservadas{0};
    std::uint32_t bytesPorEntrada{0};
    Lba primeiroSetorUsavel{0};
    Lba ultimoSetorUsavel{0};
    Guid guidDoDisco{};
};

/// O resultado completo da leitura da camada 2.
struct TabelaDeParticoes {
    FormatoDeParticionamento formato{FormatoDeParticionamento::Nenhum};
    std::vector<Particao> particoes;
    std::vector<AchadoDaTabela> achados;

    // MBR
    bool assinaturaMbrValida{false};        ///< 0x55AA no deslocamento 510
    std::uint32_t assinaturaDoDisco{0};     ///< NT disk signature
    bool temMbrProtetor{false};
    /// Os 440 bytes de codigo de inicializacao. O "boot" da unidade de revisao
    /// de hardware: o firmware carrega este setor em 0x7C00 e salta para ele.
    std::vector<std::byte> codigoDeInicializacao;

    // GPT
    std::optional<ConferenciaDaGpt> gpt;

    /// Setores que nao pertencem a nenhuma particao, na ordem do disco. Sao a
    /// FRAGMENTACAO EXTERNA do meio - os "espacos perdidos" dos slides de
    /// gerencia de memoria, aqui aplicados ao disco.
    struct Lacuna {
        Lba primeiroSetor{0};
        std::uint64_t quantidadeDeSetores{0};
        std::string motivo;     ///< "antes da primeira particao", "folga final"
    };
    std::vector<Lacuna> lacunas;

    [[nodiscard]] std::optional<Particao> particaoNumero(int n) const;
    /// A qual particao pertence este setor, se a alguma.
    [[nodiscard]] std::optional<Particao> particaoDoSetor(Lba lba) const;
    [[nodiscard]] std::uint64_t setoresOcupadosPorParticoes() const;
    [[nodiscard]] std::uint64_t setoresEmLacunas() const;
};

/// Le a tabela de particoes do dispositivo. Nunca lanca por tabela invalida:
/// um disco corrompido tambem precisa ser inspecionavel - o relato vai em
/// `achados`. Lanca somente se o dispositivo falhar.
[[nodiscard]] TabelaDeParticoes lerTabelaDeParticoes(Dispositivo& dispositivo);

/// Le somente o MBR, mesmo num disco GPT (para ver o protetor).
[[nodiscard]] TabelaDeParticoes lerMbr(Dispositivo& dispositivo);

/// Le somente a GPT, usando a copia de seguranca se a primaria estiver
/// corrompida (e registrando isso em `achados`).
[[nodiscard]] TabelaDeParticoes lerGpt(Dispositivo& dispositivo);

/// As faixas do PARTICIONAMENTO que nenhuma escrita pode tocar: o setor 0
/// (MBR, ou o setor de boot de uma midia sem particoes) e, num disco GPT, o
/// cabecalho primario, o vetor de entradas e a copia de seguranca do fim do
/// disco. Valem para qualquer alvo, antes de o sistema de arquivos declarar as
/// suas em `faixasVitais()`. Um byte errado aqui torna o disco inteiro
/// inacessivel. Usada pela GUI (Sessao) e pela CLI (editar), para que as duas
/// portas de escrita protejam exatamente o mesmo.
[[nodiscard]] std::vector<FaixaProtegida> faixasDoParticionamento(
    const TabelaDeParticoes& tabela, std::uint64_t totalDeSetores);

/// Identifica o provavel sistema de arquivos pelo primeiro setor do volume.
[[nodiscard]] PalpiteDeSistemaDeArquivos palpitarSistemaDeArquivos(
    Dispositivo& dispositivo, Lba primeiroSetorDoVolume);

/// Descricao legivel de um GUID de tipo de particao da GPT.
[[nodiscard]] std::string nomeDoTipoGpt(const Guid& tipo);
/// Descricao legivel de um byte de tipo do MBR.
[[nodiscard]] std::string nomeDoTipoMbr(std::uint8_t tipo);

}  // namespace disco
