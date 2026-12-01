#pragma once
// ---------------------------------------------------------------------------
// disco/nucleo/diario.hpp  -  CAMADA 0
//
// Diario de operacoes: o log da aplicacao, gravado em arquivo.
//
// O programa ja tinha um registro persistente - o de desfazer -, mas ele so
// cobre o que foi ALTERADO, e guarda bytes. O diario cobre o que o programa
// FEZ: qual alvo abriu e em que modo, por qual porta (CLI ou GUI), o que foi
// recusado e por que, que erros apareceram, que escritas e desfazer
// aconteceram. E o log de AUDITORIA que a ementa cita entre as vantagens de
// separar o sistema em processos (slide 06): saber, depois, quem fez o que.
//
// Regras:
//
//  * NUNCA grava conteudo de setor. O diario diz "anotacao 3, LBA 2048, 1
//    setor"; os bytes ficam so no registro de desfazer. Um log e copiado,
//    anexado e lido por mais gente que um journal.
//  * Uma linha por evento, com data e hora, porta, processo, nivel e
//    categoria. Quebras de linha na mensagem viram espaco: uma mensagem que
//    venha do disco (um nome de arquivo, um texto de erro) nao pode forjar
//    uma linha nova no diario.
//  * Desligado ate alguem chamar `iniciar`. A biblioteca chama `registrar`
//    das camadas de baixo sem saber se ha diario; os executaveis (CLI e GUI)
//    ligam, os testes nao - e nenhum teste suja o diario do usuario.
//  * Nunca lanca. Falhar ao registrar nao pode derrubar a operacao que esta
//    sendo registrada.
//  * EXCECAO DECLARADA a convencao "sem variavel global mutavel"
//    (ARQUITETURA.md, secao 8): o estado do diario (arquivo, porta, limite)
//    e global ao processo, atras de uma trava. A alternativa - passar um
//    diario por parametro da camada 4 ate a 1 - mudaria a assinatura de
//    toda a pilha de dispositivos so para registrar texto. O estado e
//    escrito uma vez, em `iniciar`, pelo executavel; a biblioteca so le.
//  * Rotacao por tamanho: passando do limite, o arquivo vira "<nome>.1" (o
//    anterior e descartado) e um novo comeca. CLI e GUI podem escrever ao
//    mesmo tempo: cada linha e acrescentada com o arquivo aberto e fechado na
//    hora, em modo de acrescimo.
// ---------------------------------------------------------------------------

#include <cstdint>
#include <string>
#include <string_view>

namespace disco::diario {

enum class Nivel { Info, Aviso, Erro };

/// Liga o diario. `porta` identifica quem escreve ("cli", "gui").
void iniciar(std::string caminhoDoArquivo, std::string porta,
             std::uint64_t limiteEmBytes = 1024 * 1024);

/// Desliga. Usado pelos testes; os executaveis simplesmente terminam.
void encerrar();

[[nodiscard]] bool ativo();

/// Onde o diario esta sendo gravado (vazio se desligado).
[[nodiscard]] std::string caminho();

/// Uma linha no diario. Sem efeito se desligado.
void registrar(Nivel nivel, std::string_view categoria, std::string_view mensagem);

inline void info(std::string_view categoria, std::string_view mensagem) {
    registrar(Nivel::Info, categoria, mensagem);
}
inline void aviso(std::string_view categoria, std::string_view mensagem) {
    registrar(Nivel::Aviso, categoria, mensagem);
}
inline void erro(std::string_view categoria, std::string_view mensagem) {
    registrar(Nivel::Erro, categoria, mensagem);
}

/// "%LOCALAPPDATA%\DiskEditor\diskeditor.log" (ou "diskeditor.log" na pasta
/// atual, se a variavel nao existir). O mesmo arquivo para CLI e GUI.
[[nodiscard]] std::string caminhoPadrao();

}  // namespace disco::diario
