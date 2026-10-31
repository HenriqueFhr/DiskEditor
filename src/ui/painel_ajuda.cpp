// ---------------------------------------------------------------------------
// src/ui/painel_ajuda.cpp  -  CAMADA 4
//
// A tela de ajuda. Curta de proposito: explica o que o programa e, como as
// camadas se dividem, por que a escrita e perigosa e por que a leitura de
// disco fisico exige administrador. Quem quiser o detalhe tem o painel de cada
// camada e o documento de arquitetura.
// ---------------------------------------------------------------------------
#include "imgui.h"

#include "disco/ui/painel.hpp"

namespace disco::ui {
namespace {

constexpr ImVec4 kCorAviso(0.95f, 0.70f, 0.30f, 1.0f);
constexpr ImVec4 kCorOk(0.45f, 0.85f, 0.45f, 1.0f);
constexpr ImVec4 kCorDestaque(0.55f, 0.75f, 0.95f, 1.0f);

constexpr ImGuiTableFlags kFlagsDeTabela = ImGuiTableFlags_Borders |
                                           ImGuiTableFlags_RowBg |
                                           ImGuiTableFlags_SizingStretchProp;

struct Camada {
    const char* numero;
    const char* nome;
    const char* o_que_faz;
};

/// As camadas na ordem de dependencia. Os grupos do menu seguem esta mesma
/// divisao, de modo que a propria interface ensine a arquitetura.
constexpr Camada kCamadas[] = {
    {"4", "Apresentacao",
     "paineis e comandos de linha. Chama a camada 3 e a 0; nunca le o disco"
     " diretamente."},
    {"3", "Sistema de arquivos",
     "FAT32 e NTFS atras de uma interface comum: listar, localizar, faixas de"
     " clusters, espaco livre. Nenhum painel sabe qual dos dois esta montado."},
    {"2", "Particionamento",
     "MBR e GPT, com os dois CRC32 da GPT conferidos e a copia de seguranca"
     " comparada."},
    {"1", "Dispositivo",
     "a unica porta de acesso aos bytes: imagem .img, disco fisico ou recorte"
     " de particao, com os decoradores de desfazer, cache e escalonamento."},
    {"0", "Nucleo de apoio",
     "gerenciador de tarefas, travas, banqueiro e interpretacao de bytes."
     " Sustenta as demais."},
};

class PainelDeAjuda final : public Painel {
public:
    [[nodiscard]] const char* titulo() const override { return "Ajuda"; }
    [[nodiscard]] GrupoDePainel grupo() const override { return GrupoDePainel::Ajuda; }

    void desenhar(Sessao& sessao) override {
        desenharApresentacao();
        ImGui::Separator();
        desenharCamadas();
        ImGui::Separator();
        desenharEscrita();
        ImGui::Separator();
        desenharPrivilegio(sessao);
        ImGui::Separator();
        desenharPrimeirosPassos();
    }

private:
    static void desenharApresentacao() {
        ImGui::SeparatorText("O que e o DiskEditor");
        ImGui::TextWrapped(
            "Um editor e inspetor de disco em nivel de setor, escrito para o "
            "trabalho final de Sistemas Operacionais (CMP.185.0.1 - FURB). Ele "
            "abre uma imagem de disco ou um disco fisico, le os setores crus e "
            "interpreta, com codigo proprio, a tabela de particoes (MBR e GPT) e "
            "o sistema de arquivos (FAT32 e NTFS).");
        ImGui::TextWrapped(
            "Nenhuma biblioteca de sistema de arquivos e usada, e nenhuma funcao "
            "de arquivo do Windows e chamada para ler o conteudo do alvo: tudo o "
            "que aparece na tela foi decodificado dos bytes. E isso que faz do "
            "programa uma demonstracao, e nao um visualizador.");
        ImGui::TextWrapped(
            "Cada numero mostrado nas telas de metricas corresponde a um conceito "
            "da disciplina, e a propria tela diz qual: a falta de pagina do cache, "
            "o turnaround do escalonador, o slack do cluster, a fragmentacao "
            "externa das lacunas entre particoes.");
    }

    static void desenharCamadas() {
        ImGui::SeparatorText("A arquitetura em camadas");
        ImGui::TextWrapped(
            "Cada camada so conhece a de baixo, e nunca pelo tipo concreto. E a "
            "maquina de niveis da primeira unidade: cada nivel oferece a mesma "
            "interface do nivel inferior, com mais servico.");

        if (ImGui::BeginTable("camadas", 3, kFlagsDeTabela)) {
            ImGui::TableSetupColumn("camada");
            ImGui::TableSetupColumn("nome");
            ImGui::TableSetupColumn("o que faz", ImGuiTableColumnFlags_WidthStretch,
                                    3.0f);
            ImGui::TableHeadersRow();

            for (const auto& c : kCamadas) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextColored(kCorDestaque, "%s", c.numero);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(c.nome);
                ImGui::TableNextColumn();
                ImGui::TextWrapped("%s", c.o_que_faz);
            }
            ImGui::EndTable();
        }

        ImGui::TextWrapped(
            "A pilha de dispositivos da camada 1 e montada nesta ordem: registro "
            "de desfazer, cache de setores, escalonador de E/S e, por fim, o meio "
            "fisico. E a montagem - e nao a disciplina de quem chama - que "
            "garante que nenhuma escrita escape do registro de desfazer e que "
            "nenhuma leitura deixe de passar pelo cache.");
        ImGui::TextWrapped(
            "Os grupos do menu seguem as camadas de proposito: o numero antes do "
            "nome do grupo e o numero da camada que aquele painel observa.");
    }

    static void desenharEscrita() {
        ImGui::SeparatorText("Aviso de seguranca sobre a escrita");
        ImGui::TextColored(kCorAviso,
                           "Editar o disco cru pode corromper o sistema de arquivos"
                           " e impedir o Windows de iniciar.");
        ImGui::TextWrapped(
            "Por isso as regras abaixo sao aplicadas pela camada 1, e nao pela "
            "interface - nao ha caminho na tela que as contorne:");
        ImGui::BulletText("somente leitura e o padrao; a escrita exige liberacao"
                          " explicita na abertura do alvo;");
        ImGui::BulletText("o disco que contem o volume de boot e somente leitura,"
                          " sempre, mesmo que a liberacao seja pedida;");
        ImGui::BulletText("as faixas vitais (tabela de particoes, FAT, MFT,"
                          " $Bitmap, setor de boot) sao RECUSADAS para escrita;");
        ImGui::BulletText("antes de cada escrita, o conteudo original e lido e"
                          " guardado no registro de desfazer, com data e LBA;");
        ImGui::BulletText("a gravacao pede confirmacao, com hexdump de antes e"
                          " depois;");
        ImGui::BulletText("depois de gravar, o setor e relido e comparado.");
        ImGui::TextWrapped(
            "Alvos adequados para testar escrita: arquivos .img, discos virtuais "
            "VHD/VHDX e pendrives descartaveis. Nunca o disco do sistema.");
    }

    static void desenharPrivilegio(Sessao& sessao) {
        ImGui::SeparatorText("Por que ler disco fisico exige administrador");

        const bool elevado = processoElevado();
        ImGui::TextUnformatted("este processo esta como");
        ImGui::SameLine();
        ImGui::TextColored(elevado ? kCorOk : kCorAviso, "%s",
                           elevado ? "administrador" : "usuario comum");

        ImGui::TextWrapped(
            "Abrir \\\\.\\PhysicalDriveN da acesso aos bytes do disco INTEIRO, "
            "passando por cima de qualquer permissao de arquivo: quem le setores "
            "crus le os arquivos de todos os usuarios. Por isso o Windows exige "
            "privilegio de administrador para essa operacao e devolve "
            "ERROR_ACCESS_DENIED sem ele.");
        ImGui::TextWrapped(
            "A fronteira entre modo usuario e modo nucleo esta na OPERACAO, nao no "
            "dispositivo: enumerar os discos e consultar a geometria nao sao "
            "privilegiados, e por isso a lista do painel Dispositivo funciona sem "
            "elevacao - so a leitura dos setores e negada. E um exemplo concreto "
            "de instrucao privilegiada e de chamada de sistema recusada por falta "
            "de privilegio.");
        ImGui::TextWrapped(
            "Imagens de disco (.img) nao exigem privilegio algum: sao arquivos "
            "comuns, e sao o alvo recomendado para estudo e para teste de escrita.");

        if (!sessao.abertoAlgumAlvo()) {
            ImGui::TextDisabled("nenhum alvo aberto no momento");
        }
    }

    static void desenharPrimeirosPassos() {
        ImGui::SeparatorText("Primeiros passos");
        ImGui::BulletText("painel Dispositivo: abra uma imagem .img ou escolha um"
                          " disco, e monte uma particao;");
        ImGui::BulletText("painel Particoes: confira os CRC32 da GPT, as lacunas e"
                          " o alinhamento de 1 MiB;");
        ImGui::BulletText("painel Navegacao: clique num arquivo - o editor"
                          " hexadecimal pula para os bytes da entrada de"
                          " diretorio dele;");
        ImGui::BulletText("painel Clusters do arquivo: veja cluster, LBA e offset"
                          " lado a lado, com a fragmentacao e o slack;");
        ImGui::BulletText("painel Mapa de ocupacao: construa o mapa - e uma tarefa"
                          " concorrente, com progresso e cancelamento;");
        ImGui::BulletText("paineis Cache e Escalonador de E/S: veja o efeito dessa"
                          " varredura nas metricas, e compare as politicas.");
        ImGui::TextDisabled("a posicao dos paineis e gravada em"
                            " diskeditor-layout.ini, ao lado do executavel");
    }
};

const RegistraPainel<PainelDeAjuda> registro;

}  // namespace
}  // namespace disco::ui
