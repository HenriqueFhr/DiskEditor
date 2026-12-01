#pragma once
// ---------------------------------------------------------------------------
// disco/dispositivo/busca.hpp  -  CAMADA 1
//
// Busca de uma sequencia de bytes nos setores do dispositivo.
//
// E a funcao mais basica de um editor de disco, e a que mais mostra que o
// sistema de arquivos e so uma INTERPRETACAO: o texto de um arquivo, um nome
// apagado, uma assinatura ("NTFS    ", "FILE0", 55 AA) estao nos setores,
// quer o sistema de arquivos os reconheca, quer nao. A busca nao monta nada -
// le setores - e por isso acha tambem o que foi apagado e o que esta no
// slack de um cluster.
//
// Como funciona:
//
//  * a faixa e lida em blocos de setores (1 MiB com setor de 512 B);
//  * entre um bloco e o seguinte ficam guardados os ultimos (tamanho - 1)
//    bytes do bloco anterior. Sem essa SOBRA, uma ocorrencia que cruzasse a
//    fronteira entre dois blocos - metade no fim de um, metade no comeco do
//    outro - nunca seria encontrada;
//  * as ocorrencias que se sobrepoem sao todas relatadas ("AAA" em "AAAA"
//    aparece duas vezes);
//  * cada ocorrencia traz o LBA, o deslocamento no setor e alguns bytes de
//    contexto, para o relato mostrar ONDE e o que ha em volta.
// ---------------------------------------------------------------------------

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include "disco/dispositivo/dispositivo.hpp"

namespace disco {

struct OcorrenciaDaBusca {
    std::uint64_t offsetAbsoluto{0};   ///< em bytes, desde o setor 0 do dispositivo
    Lba setor{0};                      ///< LBA do primeiro byte encontrado
    std::size_t offsetNoSetor{0};
    /// Bytes em volta da ocorrencia, comecando em `inicioDoContexto`.
    std::vector<std::byte> contexto;
    std::uint64_t inicioDoContexto{0};
};

struct OpcoesDaBusca {
    Lba primeiroSetor{0};
    /// Quantos setores examinar a partir de `primeiroSetor`; zero = ate o fim.
    std::uint64_t setores{0};
    /// Para depois de tantas ocorrencias; zero = sem limite.
    std::size_t maximoDeOcorrencias{100};
    /// Letras ASCII sem distincao de maiusculas e minusculas.
    bool ignorarCaixa{false};
    /// Bytes de contexto de cada lado da ocorrencia.
    std::size_t bytesDeContexto{16};
    /// Chamada a cada bloco lido. Devolver `false` interrompe a busca.
    std::function<bool(std::uint64_t setoresFeitos, std::uint64_t setoresTotais)> progresso;
};

struct ResultadoDaBusca {
    std::vector<OcorrenciaDaBusca> ocorrencias;
    std::uint64_t setoresExaminados{0};
    bool chegouAoLimite{false};   ///< parou em `maximoDeOcorrencias`
    bool interrompida{false};     ///< `progresso` pediu para parar
};

/// Procura `padrao` na faixa pedida. Lanca `std::invalid_argument` se o padrao
/// for vazio e `ErroDeDispositivo` se a faixa passar do fim do dispositivo.
[[nodiscard]] ResultadoDaBusca buscarBytes(Dispositivo& dispositivo,
                                           std::span<const std::byte> padrao,
                                           const OpcoesDaBusca& opcoes = {});

/// Texto (UTF-8) como bytes UTF-16LE: e assim que NTFS, nomes longos de FAT e
/// nomes de particao da GPT guardam texto. Procurar "RELATORIO" em ASCII nao
/// acha o nome de um arquivo NTFS; em UTF-16LE acha.
[[nodiscard]] std::vector<std::byte> textoEmUtf16(const std::string& utf8);

/// Bytes a partir de texto hexadecimal: "4E 54 46 53", "4e544653", "0x4E,0x54".
/// Espacos, virgulas, dois-pontos e prefixos 0x sao ignorados. Lanca
/// `std::invalid_argument` com mensagem se houver digito invalido ou impar.
[[nodiscard]] std::vector<std::byte> bytesDoHexadecimal(const std::string& texto);

}  // namespace disco
