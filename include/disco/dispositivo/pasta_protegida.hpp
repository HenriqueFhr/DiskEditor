#pragma once
// ---------------------------------------------------------------------------
// disco/dispositivo/pasta_protegida.hpp  -  CAMADA 1 (apoio ao registro)
//
// Pasta e arquivo que so administradores gravam.
//
// O registro de desfazer de um DISCO FISICO e um arquivo que o programa le e
// depois aplica ao disco. Gravar em \\.\PhysicalDriveN exige administrador;
// se o registro ficasse numa pasta que qualquer processo do usuario grava
// (%LOCALAPPDATA%), um programa SEM privilegio poderia deixar ali um registro
// forjado e esperar o DiskEditor, elevado, aplica-lo. Quem faria a gravacao
// seria o proprio editor, em nome de quem nao tinha esse poder: o "confused
// deputy" (delegado confuso).
//
// A defesa tem duas partes:
//
//  * criar: a pasta nasce com dono "Administradores" e uma DACL PROTEGIDA (sem
//    heranca da pasta de cima) que da acesso so a Administradores e SYSTEM;
//  * conferir: antes de LER ou GRAVAR o registro, o dono da pasta e do arquivo
//    tem de ser confiavel e nenhuma entrada da DACL pode dar direito de
//    escrita, de apagar ou de trocar permissoes a outra conta. Uma pasta
//    pre-criada por outro processo, ou cujas permissoes foram afrouxadas, e
//    RECUSADA, nao "consertada": consertar exigiria confiar no que ja esta la.
//
// E a matriz de protecao da unidade de gerencia de memoria (bits R/W por
// pagina) aplicada ao sistema de arquivos do Windows: a ACL e a lista de
// controle de acesso dos slides, por objeto, com sujeito e direito.
//
// Os SIDs confiaveis sao parametro, e nao constantes, para que os testes -
// que rodam SEM elevacao - possam exercitar a mesma logica confiando so no
// usuario atual. O padrao de producao e `sidsConfiaveisPadrao()`.
// ---------------------------------------------------------------------------

#include <filesystem>
#include <string>
#include <vector>

namespace disco {

/// Veredito da conferencia de uma pasta ou arquivo.
struct ConferenciaDeProtecao {
    bool protegida{false};
    std::string motivo;   ///< por que NAO esta protegida (vazio se esta)
};

/// Administradores (S-1-5-32-544) e SYSTEM (S-1-5-18).
[[nodiscard]] std::vector<std::string> sidsConfiaveisPadrao();

/// SID, em texto, da conta que executa o processo. Usado pelos testes.
[[nodiscard]] std::string sidDoUsuarioAtual();

/// Confere dono e DACL de `caminho` (pasta ou arquivo). Um caminho que nao
/// existe NAO esta protegido. Um ponto de reparse (junction, link simbolico)
/// tambem nao: ele poderia apontar para outro lugar entre a conferencia e o
/// uso.
[[nodiscard]] ConferenciaDeProtecao conferirProtecao(
    const std::filesystem::path& caminho, const std::vector<std::string>& sidsConfiaveis);

/// Garante que `pasta` existe e esta protegida. Se nao existe, cria com dono
/// `sidsConfiaveis[0]` e DACL protegida so com os SIDs confiaveis. Se existe,
/// confere; se nao estiver protegida, lanca EscritaNegada com o motivo e o
/// que fazer. Lanca ErroDeDispositivo se a criacao falhar (sem elevacao, o
/// Windows recusa o dono "Administradores").
void garantirPastaProtegida(const std::filesystem::path& pasta,
                            const std::vector<std::string>& sidsConfiaveis);

/// Aplica a `arquivo`, que ja existe, o mesmo dono e a mesma DACL protegida.
/// Chamado logo depois de o registro ser criado: o arquivo herdaria a DACL da
/// pasta, mas o DONO seria a conta que o criou, e o dono pode sempre trocar
/// as permissoes do que e seu.
void protegerArquivo(const std::filesystem::path& arquivo,
                     const std::vector<std::string>& sidsConfiaveis);

}  // namespace disco
