// ---------------------------------------------------------------------------
// src/ui/aplicativo.cpp  -  CAMADA 4: a casca da interface grafica
//
// Este arquivo cria a janela, o contexto de OpenGL, o espaco de ancoragem
// (dock space) e o laco principal. Ele NAO sabe nada sobre discos: apenas
// desenha os paineis que se registraram.
//
// Decisao sobre o ImGui: ancoragem (docking) LIGADA, multi-viewport DESLIGADO.
// A ancoragem e o que da a organizacao de paineis do ImHex. O multi-viewport
// (arrastar um painel para fora da janela principal, virando janela do sistema
// operacional) exigiria ganchos de criacao de contexto WGL por janela, e e
// complexidade sem retorno para o que o trabalho precisa demonstrar.
//
// Backends: Win32 + OpenGL 3. Essa combinacao nao depende de GLFW nem de
// nenhuma biblioteca fora do Windows SDK, o que mantem a arvore de
// dependencias do trabalho em exatamente um item: o proprio ImGui.
// ---------------------------------------------------------------------------
#include "imgui.h"
// O DockBuilder, que monta o arranjo padrao de paineis, e API interna.
#include "imgui_internal.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_win32.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <GL/gl.h>

#include <algorithm>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <string>
#include <vector>

#include "disco/ui/painel.hpp"

// Declarado em imgui_impl_win32.cpp.
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace disco::ui {

// ---------------------------------------------------------------------------
// Registro de paineis
// ---------------------------------------------------------------------------
RegistroDePaineis& RegistroDePaineis::instancia() {
    static RegistroDePaineis r;
    return r;
}

void RegistroDePaineis::registrar(PainelPtr painel) {
    if (painel) {
        painel->visivel() = painel->visivelPorPadrao();
        paineis_.push_back(std::move(painel));
    }
}

const std::vector<PainelPtr>& RegistroDePaineis::paineis() const { return paineis_; }

const char* nomeDoGrupo(GrupoDePainel g) {
    switch (g) {
        case GrupoDePainel::Dispositivo:  return "1. Dispositivo";
        case GrupoDePainel::Particoes:    return "2. Particoes";
        case GrupoDePainel::Arquivos:     return "3. Arquivos";
        case GrupoDePainel::Hexadecimal:  return "4. Hexadecimal";
        case GrupoDePainel::Concorrencia: return "0. Concorrencia";
        case GrupoDePainel::Didatico:     return "Didatico";
        case GrupoDePainel::Ajuda:        return "Ajuda";
    }
    return "Outros";
}

namespace {

// ---------------------------------------------------------------------------
// Estado da plataforma
// ---------------------------------------------------------------------------
HGLRC gContexto = nullptr;
HDC gDispositivoDeDesenho = nullptr;
int gLargura = 1600;
int gAltura = 950;
bool gEncerrar = false;

bool criarContextoWgl(HWND janela) {
    HDC dc = ::GetDC(janela);

    PIXELFORMATDESCRIPTOR pfd{};
    pfd.nSize = sizeof pfd;
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;

    const int formato = ::ChoosePixelFormat(dc, &pfd);
    if (formato == 0 || ::SetPixelFormat(dc, formato, &pfd) == FALSE) {
        ::ReleaseDC(janela, dc);
        return false;
    }
    ::ReleaseDC(janela, dc);

    gDispositivoDeDesenho = ::GetDC(janela);
    gContexto = ::wglCreateContext(gDispositivoDeDesenho);
    return gContexto != nullptr;
}

LRESULT WINAPI tratarMensagem(HWND janela, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(janela, msg, wParam, lParam)) return 1;

    switch (msg) {
        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED) {
                gLargura = LOWORD(lParam);
                gAltura = HIWORD(lParam);
            }
            return 0;
        case WM_SYSCOMMAND:
            // Desliga o menu de sistema pelo ALT, que atrapalha os atalhos.
            if ((wParam & 0xFFF0) == SC_KEYMENU) return 0;
            break;
        case WM_DESTROY:
            ::PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return ::DefWindowProcW(janela, msg, wParam, lParam);
}

// ---------------------------------------------------------------------------
// Aparencia
// ---------------------------------------------------------------------------
void aplicarEstilo() {
    ImGui::StyleColorsDark();
    ImGuiStyle& estilo = ImGui::GetStyle();

    // Cantos retos e espacamento apertado: a tela mostra tabelas densas de
    // numeros e hexadecimal, e arredondamento rouba espaco util.
    estilo.WindowRounding = 0.0f;
    estilo.ChildRounding = 0.0f;
    estilo.FrameRounding = 2.0f;
    estilo.TabRounding = 0.0f;
    estilo.ScrollbarRounding = 0.0f;
    estilo.WindowPadding = ImVec2(8.0f, 8.0f);
    estilo.FramePadding = ImVec2(6.0f, 3.0f);
    estilo.ItemSpacing = ImVec2(8.0f, 5.0f);
    estilo.WindowBorderSize = 1.0f;
    estilo.SeparatorTextBorderSize = 1.0f;
}

void carregarFonte() {
    ImGuiIO& io = ImGui::GetIO();

    // O editor hexadecimal exige largura fixa: as colunas de bytes so se
    // alinham com fonte monoespacada. Consolas existe em todo Windows; se
    // faltar, a fonte embutida do ImGui tambem e monoespacada.
    const char* const candidatas[] = {
        "C:\\Windows\\Fonts\\consola.ttf",
        "C:\\Windows\\Fonts\\lucon.ttf",
        "C:\\Windows\\Fonts\\cour.ttf",
    };
    for (const char* caminho : candidatas) {
        if (io.Fonts->AddFontFromFileTTF(caminho, 16.0f) != nullptr) return;
    }
    io.Fonts->AddFontDefault();
}

// ---------------------------------------------------------------------------
// Barras de menu e de estado
// ---------------------------------------------------------------------------
void desenharMenu(Sessao& sessao, bool& mostrarDemonstracaoDoImGui) {
    if (!ImGui::BeginMainMenuBar()) return;

    if (ImGui::BeginMenu("Alvo")) {
        if (ImGui::MenuItem("Abrir imagem...")) {
            // O painel de dispositivo cuida da escolha do arquivo; aqui so o
            // tornamos visivel, para nao duplicar logica de interface.
            for (const auto& p : RegistroDePaineis::instancia().paineis()) {
                if (p->grupo() == GrupoDePainel::Dispositivo) p->visivel() = true;
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Fechar alvo", nullptr, false, sessao.abertoAlgumAlvo())) {
            sessao.fechar();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Sair")) gEncerrar = true;
        ImGui::EndMenu();
    }

    // Um submenu por CAMADA, para que a propria interface ensine a
    // arquitetura do programa.
    constexpr GrupoDePainel kGrupos[] = {
        GrupoDePainel::Dispositivo, GrupoDePainel::Particoes,
        GrupoDePainel::Arquivos,    GrupoDePainel::Hexadecimal,
        GrupoDePainel::Concorrencia, GrupoDePainel::Didatico,
        GrupoDePainel::Ajuda,
    };

    if (ImGui::BeginMenu("Paineis")) {
        for (GrupoDePainel grupo : kGrupos) {
            bool algum = false;
            for (const auto& p : RegistroDePaineis::instancia().paineis()) {
                if (p->grupo() == grupo) { algum = true; break; }
            }
            if (!algum) continue;

            if (ImGui::BeginMenu(nomeDoGrupo(grupo))) {
                for (const auto& p : RegistroDePaineis::instancia().paineis()) {
                    if (p->grupo() != grupo) continue;
                    const bool disponivel = p->disponivel(sessao);
                    ImGui::MenuItem(p->titulo(), nullptr, &p->visivel(), disponivel);
                }
                ImGui::EndMenu();
            }
        }
        ImGui::Separator();
        ImGui::MenuItem("Demonstracao do Dear ImGui", nullptr, &mostrarDemonstracaoDoImGui);
        ImGui::EndMenu();
    }

    // Indicador de privilegio, sempre a vista: sem elevacao, nenhuma leitura
    // de disco fisico funciona, e o usuario precisa saber disso antes de
    // tentar.
    const float largura = ImGui::GetWindowWidth();
    static const bool elevado = processoElevado();
    const char* texto = elevado ? "administrador" : "usuario comum";
    const float larguraDoTexto = ImGui::CalcTextSize(texto).x;
    ImGui::SameLine(largura - larguraDoTexto - 16.0f);
    ImGui::TextColored(elevado ? ImVec4(0.45f, 0.85f, 0.45f, 1.0f)
                               : ImVec4(0.95f, 0.70f, 0.30f, 1.0f),
                       "%s", texto);

    ImGui::EndMainMenuBar();
}

void desenharBarraDeEstado(Sessao& sessao) {
    // Uma janela sem decoracao ancorada no rodape do viewport.
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float altura = ImGui::GetFrameHeight();

    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x,
                                   viewport->WorkPos.y + viewport->WorkSize.y - altura));
    ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x, altura));

    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav;

    if (ImGui::Begin("##barra-de-estado", nullptr, kFlags)) {
        const auto info = sessao.infoDoAlvo();
        if (info) {
            ImGui::Text("%s  |  %s  |  setor %zu/%zu  |  %s", info->descricao.c_str(),
                        tamanhoLegivel(info->tamanhoEmBytes()).c_str(),
                        info->bytesPorSetorLogico, info->bytesPorSetorFisico,
                        info->somenteLeitura ? "somente leitura" : "ESCRITA LIBERADA");

            if (const auto volume = sessao.infoDoVolume()) {
                ImGui::SameLine();
                ImGui::Text("  |  particao %d: %s", sessao.particaoMontada(),
                            volume->sistemaDeArquivos.c_str());
            }
        } else {
            ImGui::TextDisabled("nenhum alvo aberto - menu Alvo, ou o painel de dispositivo");
        }

        // Erros aparecem aqui, em vez de em janela modal: a ferramenta e de
        // inspecao, e interromper o trabalho a cada setor ilegivel seria
        // insuportavel.
        static std::string ultimoErro;
        if (auto erro = sessao.consumirErro(); !erro.empty()) ultimoErro = std::move(erro);
        if (!ultimoErro.empty()) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.40f, 1.0f), "  |  %s",
                               ultimoErro.c_str());
        }
    }
    ImGui::End();
}

void desenharPaineis(Sessao& sessao) {
    for (const auto& painel : RegistroDePaineis::instancia().paineis()) {
        if (!painel->visivel()) continue;
        if (!painel->disponivel(sessao)) continue;

        if (ImGui::Begin(painel->titulo(), &painel->visivel())) {
            // Um painel com defeito nao pode derrubar o programa inteiro: a
            // excecao e contida aqui e relatada na barra de estado.
            try {
                painel->desenhar(sessao);
            } catch (const std::exception& e) {
                ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.40f, 1.0f), "erro: %s", e.what());
                sessao.relatarErro(std::string(painel->titulo()) + ": " + e.what());
            }
        }
        ImGui::End();
    }
}

/// Monta o arranjo padrao de paineis na primeira execucao.
///
/// Sem isto o ImGui abre cada painel como janela solta sobre o espaco de
/// ancoragem, empilhadas na mesma posicao - o usuario recebe um amontoado e
/// tem de arrastar tudo. O arranjo abaixo segue as CAMADAS, da esquerda para a
/// direita: o alvo e as particoes a esquerda, a visao crua no centro, a
/// navegacao do sistema de arquivos a direita, e as metricas embaixo.
///
/// So e chamado quando nao ha layout gravado: a partir dai o arquivo .ini
/// manda, e o que o usuario arrumou e respeitado.
void montarArranjoPadrao(ImGuiID raiz) {
    ImGui::DockBuilderRemoveNode(raiz);
    ImGui::DockBuilderAddNode(raiz, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(raiz, ImGui::GetMainViewport()->WorkSize);

    ImGuiID centro = raiz;
    const ImGuiID esquerda = ImGui::DockBuilderSplitNode(centro, ImGuiDir_Left, 0.26f,
                                                         nullptr, &centro);
    const ImGuiID direita = ImGui::DockBuilderSplitNode(centro, ImGuiDir_Right, 0.34f,
                                                        nullptr, &centro);
    const ImGuiID abaixo = ImGui::DockBuilderSplitNode(centro, ImGuiDir_Down, 0.34f,
                                                       nullptr, &centro);
    const ImGuiID direitaBaixo = ImGui::DockBuilderSplitNode(direita, ImGuiDir_Down, 0.45f,
                                                             nullptr, nullptr);

    // Camada 1 e 2 a esquerda: de onde vem o byte.
    ImGui::DockBuilderDockWindow("Dispositivo", esquerda);
    ImGui::DockBuilderDockWindow("Particoes", esquerda);
    ImGui::DockBuilderDockWindow("Ajuda", esquerda);

    // Camada 4 no centro: a visao crua, que e o centro de um disk editor.
    ImGui::DockBuilderDockWindow("Hexadecimal", centro);

    // Camada 3 a direita: navegacao em cima, detalhe do arquivo embaixo.
    ImGui::DockBuilderDockWindow("Navegacao", direita);
    ImGui::DockBuilderDockWindow("Clusters do arquivo", direitaBaixo);
    ImGui::DockBuilderDockWindow("Mapa de ocupacao", direitaBaixo);

    // Camadas 0 e 1 embaixo: as metricas, em abas.
    ImGui::DockBuilderDockWindow("Cache de setores", abaixo);
    ImGui::DockBuilderDockWindow("Escalonador de E/S", abaixo);
    ImGui::DockBuilderDockWindow("Tarefas", abaixo);
    ImGui::DockBuilderDockWindow("Travas e impasses", abaixo);
    ImGui::DockBuilderDockWindow("Desfazer e protecao", abaixo);

    ImGui::DockBuilderFinish(raiz);
}

}  // namespace

// ---------------------------------------------------------------------------
// Laco principal
// ---------------------------------------------------------------------------
int executarAplicativo(int argc, char** argv) {
    ImGui_ImplWin32_EnableDpiAwareness();

    WNDCLASSEXW classe{};
    classe.cbSize = sizeof classe;
    classe.style = CS_OWNDC;
    classe.lpfnWndProc = tratarMensagem;
    classe.hInstance = ::GetModuleHandleW(nullptr);
    classe.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    classe.lpszClassName = L"DiskEditorFURB";
    ::RegisterClassExW(&classe);

    HWND janela = ::CreateWindowW(
        classe.lpszClassName, L"DiskEditor - Sistemas Operacionais - FURB",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, gLargura, gAltura, nullptr,
        nullptr, classe.hInstance, nullptr);
    if (janela == nullptr) {
        std::fprintf(stderr, "erro: nao foi possivel criar a janela\n");
        return 1;
    }

    if (!criarContextoWgl(janela)) {
        std::fprintf(stderr, "erro: nao foi possivel criar o contexto de OpenGL\n");
        ::DestroyWindow(janela);
        ::UnregisterClassW(classe.lpszClassName, classe.hInstance);
        return 1;
    }
    ::wglMakeCurrent(gDispositivoDeDesenho, gContexto);

    ::ShowWindow(janela, SW_SHOWDEFAULT);
    ::UpdateWindow(janela);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.IniFilename = "diskeditor-layout.ini";   // a posicao dos paineis persiste

    // Precisa ser conferido ANTES de o ImGui carregar o arquivo: se ja existe
    // layout gravado, o arranjo padrao nao deve sobrescrever o que o usuario
    // arrumou.
    const bool havaLayoutGravado = std::filesystem::exists(io.IniFilename);

    carregarFonte();
    aplicarEstilo();

    ImGui_ImplWin32_InitForOpenGL(janela);
    ImGui_ImplOpenGL3_Init();

    Sessao sessao;

    // Um alvo passado na linha de comando abre direto, o que torna a
    // demonstracao reproduzivel: diskeditor.exe teste.img
    if (argc > 1) {
        const std::string alvo = argv[1];
        try {
            if (alvo.rfind("\\\\.\\", 0) == 0) {
                sessao.abrirDiscoFisico(alvo, false);
            } else {
                sessao.abrirImagem(alvo, false);
            }
        } catch (const std::exception& e) {
            sessao.relatarErro(e.what());
        }
    }

    bool mostrarDemonstracaoDoImGui = false;
    bool primeiroQuadro = true;
    constexpr ImVec4 kCorDeFundo(0.09f, 0.10f, 0.12f, 1.00f);

    while (!gEncerrar) {
        MSG msg;
        while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) gEncerrar = true;
        }
        if (gEncerrar) break;

        // Minimizada: nao desenha, e devolve o processador. Sem isto o
        // programa queima uma thread inteira a 100% sem produzir nada - o
        // oposto do que a disciplina ensina sobre ocupacao de processador.
        if (::IsIconic(janela)) {
            ::Sleep(10);
            continue;
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        // O espaco de ancoragem ocupa a janela inteira; os paineis se
        // encaixam nele. E o equivalente do arranjo do ImHex.
        const ImGuiID raizDaAncoragem = ImGui::DockSpaceOverViewport(
            0, nullptr, ImGuiDockNodeFlags_PassthruCentralNode);
        if (primeiroQuadro) {
            primeiroQuadro = false;
            if (!havaLayoutGravado) montarArranjoPadrao(raizDaAncoragem);
        }

        desenharMenu(sessao, mostrarDemonstracaoDoImGui);
        desenharPaineis(sessao);
        desenharBarraDeEstado(sessao);
        if (mostrarDemonstracaoDoImGui) ImGui::ShowDemoWindow(&mostrarDemonstracaoDoImGui);

        ImGui::Render();
        ::glViewport(0, 0, gLargura, gAltura);
        ::glClearColor(kCorDeFundo.x, kCorDeFundo.y, kCorDeFundo.z, kCorDeFundo.w);
        ::glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        ::SwapBuffers(gDispositivoDeDesenho);
    }

    // As tarefas em andamento precisam terminar ANTES de a sessao morrer: uma
    // varredura em curso ainda tem ponteiro para o dispositivo.
    sessao.tarefas().cancelarTudo();
    sessao.tarefas().aguardarTodas();

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();

    ::wglMakeCurrent(nullptr, nullptr);
    if (gContexto != nullptr) ::wglDeleteContext(gContexto);
    if (gDispositivoDeDesenho != nullptr) ::ReleaseDC(janela, gDispositivoDeDesenho);
    ::DestroyWindow(janela);
    ::UnregisterClassW(classe.lpszClassName, classe.hInstance);
    return 0;
}

}  // namespace disco::ui

int main(int argc, char** argv) {
    try {
        return disco::ui::executarAplicativo(argc, argv);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "erro fatal: %s\n", e.what());
        ::MessageBoxA(nullptr, e.what(), "DiskEditor - erro fatal", MB_ICONERROR | MB_OK);
        return 2;
    }
}
