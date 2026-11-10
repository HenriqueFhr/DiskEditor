#pragma once
// ---------------------------------------------------------------------------
// disco/dispositivo/dispositivo_observado.hpp  -  CAMADA 1
//
// Liga a camada 1 ao vetor de eventos (camada 0) sem mudar o que ela faz.
//
//  * `observarDispositivo` e mais um decorador da maquina de niveis: repassa
//    cada leitura e escrita ao dispositivo envolvido e, se a operacao falhar,
//    SINALIZA o evento correspondente e relanca a MESMA excecao. Quem chamava
//    continua recebendo exatamente o que recebia antes; o despachante apenas
//    passa a ver a falha.
//
//  * `escreverComInterrupcoes` e uma escrita em unidades com pontos de
//    atendimento entre elas, e e onde o mascaramento tem consequencia: a
//    escrita roda numa secao sem interrupcoes mascaraveis (o Ctrl-C espera ela
//    terminar) e, se um evento NAO mascaravel chegar, as unidades ja gravadas
//    sao desfeitas com o conteudo guardado antes de comecar. A escrita termina
//    inteira ou e desfeita inteira.
// ---------------------------------------------------------------------------

#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "disco/dispositivo/dispositivo.hpp"
#include "disco/nucleo/vetor_de_eventos.hpp"

namespace disco {

/// Causa de uma falha do dispositivo, deduzida do codigo do Windows que a
/// camada 1 poe no fim da mensagem (" (erro N)") ou do texto que ela mesma
/// produz para leitura fora do meio.
enum class CausaDaFalha {
    SetorIlegivel,       ///< ERROR_CRC (23), ERROR_SECTOR_NOT_FOUND (27), E/S (1117)
    FimDaMidia,          ///< ERROR_HANDLE_EOF (38), ERROR_END_OF_MEDIA (1100), fora do meio
    DispositivoAusente,  ///< ERROR_NOT_READY (21), ERROR_DEV_NOT_EXIST (55),
                         ///< ERROR_NO_SUCH_DEVICE (433), ERROR_DEVICE_NOT_CONNECTED (1167)
    Outra,
};

[[nodiscard]] const char* nomeDaCausa(CausaDaFalha causa);
/// O numero N de um " (erro N)" na mensagem, se houver.
[[nodiscard]] std::optional<unsigned long> codigoDoWindowsNaMensagem(const std::string& m);
[[nodiscard]] CausaDaFalha classificarFalha(const std::string& mensagem);

/// Decorador de observacao. O despachante precisa viver mais que o
/// dispositivo devolvido.
[[nodiscard]] DispositivoPtr observarDispositivo(DispositivoPtr envolvido,
                                                 DespachanteDeEventos& despachante);

struct OpcoesDaEscritaInterrompivel {
    /// Setores por unidade: a "instrucao" entre cujas fronteiras o despachante
    /// pode atender eventos. Uma unidade nunca e partida por um evento.
    std::size_t setoresPorUnidade{1};
    /// Chamado antes do ponto de atendimento de cada unidade, com o indice
    /// dela. E por aqui que o teste e a demonstracao injetam eventos em pontos
    /// exatos, sem depender de tempo.
    std::function<void(std::size_t unidade)> antesDaUnidade;
};

struct ResultadoDaEscritaInterrompivel {
    enum class Desfecho {
        Concluida,      ///< todas as unidades gravadas
        Desfeita,       ///< abortada e devolvida ao conteudo anterior
        NaoIniciada,    ///< nada foi gravado (o "antes" nao pode ser lido)
        Inconsistente,  ///< abortada e o desfazer TAMBEM falhou: ver setores
    };
    Desfecho desfecho{Desfecho::NaoIniciada};
    std::size_t unidadesPlanejadas{0};
    std::size_t unidadesGravadas{0};
    std::size_t unidadesDesfeitas{0};
    /// Setores que nao puderam ser restaurados (so em `Inconsistente`). Para
    /// eles vale o registro de desfazer em arquivo, se a pilha tiver um.
    std::vector<Lba> setoresNaoRestaurados;
    std::string motivo;
    /// Uma rotina pediu o fim da operacao (Ctrl-C atendido depois da escrita).
    bool encerramentoPedido{false};
};

[[nodiscard]] const char* nomeDoDesfecho(ResultadoDaEscritaInterrompivel::Desfecho d);

/// Grava `dados` a partir de `inicio`, unidade por unidade, com atendimento
/// de eventos entre as unidades. Ver o comentario do topo.
[[nodiscard]] ResultadoDaEscritaInterrompivel escreverComInterrupcoes(
    Dispositivo& destino, DespachanteDeEventos& despachante, Lba inicio,
    std::span<const std::byte> dados, const OpcoesDaEscritaInterrompivel& opcoes = {});

}  // namespace disco
