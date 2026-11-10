#pragma once
// ---------------------------------------------------------------------------
// disco/arquivos/sondas_de_eventos.hpp  -  CAMADA 3 (usa as camadas 2, 1 e 0)
//
// As SONDAS ligam os defeitos que o programa ja detecta ao vetor de eventos.
// Elas nao detectam nada novo e nao mudam o tratamento: chamam as mesmas
// funcoes que a CLI e a GUI ja chamam (lerTabelaDeParticoes, montar,
// VolumeNTFS::registro, listar) e, para cada defeito que essas funcoes
// relatam em `achados` ou em campos de conferencia, sinalizam o evento
// sincrono correspondente:
//
//   ConferenciaDaGpt::crc...Confere == false    -> CrcDaGptInvalido
//   ResultadoDeFixup::setoresInconsistentes     -> FixupIncorreto (MFT)
//   achado "INDX: setor ... termina em ..."     -> FixupIncorreto (INDX)
//   0x55AA ausente no setor 0 ou no 1o do volume-> AssinaturaDeBootAusente
//   ErroDeDispositivo numa leitura              -> FalhaDeLeitura (pelo
//                                                  decorador da camada 1)
//
// Entre uma estrutura e a seguinte ha um PONTO DE ATENDIMENTO: e ali que um
// Ctrl-C ou o temporizador encerram a varredura de forma limpa.
// ---------------------------------------------------------------------------

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "disco/dispositivo/dispositivo.hpp"
#include "disco/nucleo/vetor_de_eventos.hpp"

namespace disco {

struct OpcoesDaVarredura {
    /// Quantos registros MFT examinar por volume NTFS.
    std::size_t limiteDeRegistrosMft{256};
    /// Chamado antes do ponto de atendimento da estrutura de indice dado. E
    /// por onde o teste e a demonstracao injetam eventos em pontos exatos.
    std::function<void(std::size_t estrutura)> antesDaEstrutura;
};

struct RelatoDaVarredura {
    std::vector<std::string> passos;    ///< o que foi examinado, em ordem
    std::size_t estruturasExaminadas{0};
    bool interrompida{false};
    std::string motivoDaInterrupcao;
};

/// Percorre o alvo e sinaliza um evento para cada defeito ja relatado pelas
/// camadas 2 e 3. Para que as falhas de leitura tambem virem eventos, passe
/// um alvo envolvido por `observarDispositivo`.
[[nodiscard]] RelatoDaVarredura varrerComEventos(DispositivoPtr alvo,
                                                 DespachanteDeEventos& despachante,
                                                 const OpcoesDaVarredura& opcoes = {});

/// Defeitos que a fabrica sabe produzir de proposito, um por alvo.
enum class DefeitoFabricado {
    Nenhum,              ///< imagem FAT32 de demonstracao, intacta
    CrcDaGpt,            ///< disco GPT com o CRC32 do cabecalho primario errado
    AssinaturaDoMbr,     ///< imagem FAT32 com o 0x55AA do setor 0 apagado
    AssinaturaDoVolume,  ///< imagem FAT32 com o 0x55AA do setor de boot apagado
    FixupDoMft,          ///< volume NTFS com o fim de um setor de registro trocado
    FixupDoIndx,         ///< volume NTFS com o fim de um setor do bloco INDX trocado
};

[[nodiscard]] const char* nomeDoDefeito(DefeitoFabricado d);
[[nodiscard]] std::optional<DefeitoFabricado> defeitoPorNome(const std::string& nome);

/// O alvo inteiro, em memoria, com o defeito pedido. `descricao` recebe uma
/// linha dizendo onde o defeito foi posto (LBA e deslocamento).
[[nodiscard]] std::vector<std::byte> fabricarAlvoComDefeito(DefeitoFabricado defeito,
                                                            std::string* descricao = nullptr);

}  // namespace disco
