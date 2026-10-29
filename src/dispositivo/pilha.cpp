// ---------------------------------------------------------------------------
// src/dispositivo/pilha.cpp  -  camada 1: a montagem da maquina de niveis
//
// `montarPilha` e o unico lugar do programa que decide a ORDEM dos decoradores,
// e a ordem nao e arbitraria:
//
//      cliente
//        |  lerSetores / escreverSetores
//        v
//      RegistroDeDesfazer   precisa ver a escrita ANTES de qualquer cache, ou
//        |                  anotaria como "antes" um conteudo que o cache ja
//        |                  alterou - o journal registraria uma mentira
//        v
//      CacheDeSetores       responde do cache; a falta de pagina desce
//        |
//        v
//      EscalonadorDeIO      enfileira o que de fato vai ao meio. Esta embaixo
//        |                  do cache de proposito: escalonar requisicoes que o
//        |                  cache atenderia seria medir fila que nao existe
//        v
//      meio (imagem .img ou \\.\PhysicalDriveN)
//
// E a montagem - nao a disciplina de quem chama - que garante que nenhuma
// escrita escape do registro de desfazer: as camadas de cima recebem `topo` e
// nao tem como obter um ponteiro para o meio.
// ---------------------------------------------------------------------------
#include <memory>
#include <utility>

#include "disco/dispositivo/registro_desfazer.hpp"

namespace disco {

PilhaDeDispositivos montarPilha(DispositivoPtr meio,
                                CacheDeSetores::Config configDeCache,
                                EscalonadorDeIO::Config configDeEscalonamento,
                                RegistroDeDesfazer::Config configDeDesfazer) {
    if (!meio) throw ErroDeDispositivo("montarPilha sem dispositivo de meio");

    PilhaDeDispositivos pilha;
    pilha.meio = meio;

    auto escalonador =
        std::make_shared<EscalonadorDeIO>(std::move(meio), configDeEscalonamento);
    pilha.escalonador = escalonador.get();
    DispositivoPtr atual = escalonador;

    // `molduras == 0` significa SEM CACHE: o decorador nao entra na pilha. E a
    // linha de base das comparacoes do modo didatico - o mesmo programa, com a
    // mesma fila e o mesmo journal, sem nivel de cache na hierarquia.
    if (configDeCache.molduras > 0) {
        auto cache = std::make_shared<CacheDeSetores>(std::move(atual), configDeCache);
        pilha.cache = cache.get();
        atual = cache;
    }

    // O registro de desfazer entra SEMPRE, inclusive sobre um meio somente
    // leitura: e ele quem recusa a escrita com uma mensagem que explica o
    // motivo, em vez de deixar o erro aparecer la embaixo, no CreateFile.
    // Num meio somente leitura nao ha o que confirmar, logo a confirmacao e
    // dispensada para que a recusa venha pela regra, e nao por falta de
    // resposta do usuario.
    if (pilha.meio->somenteLeitura()) {
        configDeDesfazer.exigirConfirmacao = false;
    }
    auto desfazer =
        std::make_shared<RegistroDeDesfazer>(std::move(atual), std::move(configDeDesfazer));
    pilha.desfazer = desfazer.get();
    pilha.topo = std::move(desfazer);

    return pilha;
}

}  // namespace disco
