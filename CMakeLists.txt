# ---------------------------------------------------------------------------
# DiskEditor - Trabalho Final de Sistemas Operacionais (CMP.185.0.1)
# Universidade Regional de Blumenau - FURB
#
# Dependencia externa unica: Dear ImGui, em external/imgui (vendorizado).
# Nada mais e baixado em tempo de configuracao.
#
# Os fontes sao coletados por GLOB com CONFIGURE_DEPENDS: basta criar um .cpp
# dentro de src/ para que ele entre na compilacao, sem editar este arquivo.
# ---------------------------------------------------------------------------
cmake_minimum_required(VERSION 3.25)
project(diskeditor LANGUAGES CXX VERSION 2.0)

# RC para embutir o manifesto do executavel (ver dist/diskeditor.rc).
if(WIN32)
    enable_language(RC)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

# ---------------------------------------------------------------------------
# Avisos. Tratados a serio: este codigo interpreta bytes crus, e um aviso de
# conversao implicita ou de campo nao inicializado aqui costuma ser um erro de
# decodificacao de estrutura de disco.
# ---------------------------------------------------------------------------
# ---------------------------------------------------------------------------
# Ligacao estatica com o GCC. O trabalho e entregue como um executavel unico,
# que roda em qualquer Windows sem instalar compilador nem DLL de tempo de
# execucao. Tambem evita o erro classico de "DLL nao encontrada" ao executar
# fora da pasta do toolchain.
# ---------------------------------------------------------------------------
add_library(disco_ligacao INTERFACE)
if(MINGW)
    target_link_options(disco_ligacao INTERFACE -static -static-libgcc -static-libstdc++)
endif()

add_library(disco_avisos INTERFACE)
if(MSVC)
    target_compile_options(disco_avisos INTERFACE /W4 /permissive- /utf-8 /Zc:__cplusplus)
else()
    target_compile_options(disco_avisos INTERFACE
        -Wall -Wextra -Wpedantic
        -Wshadow -Wconversion -Wsign-conversion
        -Wcast-qual -Wdouble-promotion
        -Wnon-virtual-dtor -Woverloaded-virtual
        -Wmissing-declarations)
endif()

# ---------------------------------------------------------------------------
# CAMADAS 0 a 3 - a biblioteca. Nao conhece interface grafica alguma: tudo
# aqui e testavel sem abrir janela, e e o que a CLI e os testes usam.
# ---------------------------------------------------------------------------
file(GLOB_RECURSE DISCO_FONTES CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/nucleo/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/dispositivo/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/particao/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/arquivos/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/didatico/*.cpp")

add_library(disco STATIC ${DISCO_FONTES})
target_include_directories(disco PUBLIC "${CMAKE_SOURCE_DIR}/include")
target_link_libraries(disco PUBLIC disco_avisos disco_ligacao)

find_package(Threads REQUIRED)
target_link_libraries(disco PUBLIC Threads::Threads)

if(WIN32)
    # Acesso ao disco fisico e enumeracao de volumes; advapi32 para as ACLs da
    # pasta protegida do registro de desfazer de disco fisico.
    target_link_libraries(disco PUBLIC setupapi advapi32)
    target_compile_definitions(disco PUBLIC
        UNICODE _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX)
endif()

# ---------------------------------------------------------------------------
# Dear ImGui (external/imgui), com os backends Win32 + OpenGL 3.
# Essa combinacao nao exige GLFW nem biblioteca alguma fora do Windows SDK.
# ---------------------------------------------------------------------------
set(IMGUI_DIR "${CMAKE_SOURCE_DIR}/external/imgui")
if(EXISTS "${IMGUI_DIR}/imgui.cpp")
    add_library(imgui STATIC
        "${IMGUI_DIR}/imgui.cpp"
        "${IMGUI_DIR}/imgui_draw.cpp"
        "${IMGUI_DIR}/imgui_tables.cpp"
        "${IMGUI_DIR}/imgui_widgets.cpp"
        "${IMGUI_DIR}/backends/imgui_impl_win32.cpp"
        "${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp")
    # SYSTEM: o ImGui e codigo de terceiros, e os avisos dele nao sao nossos
    # para corrigir. Sem isto, incluir imgui_internal.h (necessario para o
    # DockBuilder) despeja dezenas de avisos de conversao que escondem os
    # avisos reais do projeto.
    target_include_directories(imgui SYSTEM PUBLIC "${IMGUI_DIR}" "${IMGUI_DIR}/backends")
    target_compile_definitions(imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
    if(WIN32)
        target_link_libraries(imgui PUBLIC opengl32 gdi32 dwmapi user32 imm32 shell32 ole32)
    endif()
    set(DISCO_TEM_IMGUI TRUE)
else()
    message(WARNING
        "external/imgui nao encontrado - a interface grafica nao sera compilada. "
        "Rode: git clone --depth 1 --branch v1.92.9b-docking https://github.com/ocornut/imgui external/imgui")
    set(DISCO_TEM_IMGUI FALSE)
endif()

# ---------------------------------------------------------------------------
# CAMADA 4a - interface grafica
# ---------------------------------------------------------------------------
if(DISCO_TEM_IMGUI)
    file(GLOB_RECURSE DISCO_FONTES_UI CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/ui/*.cpp")
    if(DISCO_FONTES_UI)
        # Pede elevacao ao abrir: a leitura de \.\PhysicalDriveN exige
        # privilegio de administrador. O manifesto deixa isso explicito em vez
        # de falhar com "acesso negado" depois de o usuario escolher um disco.
        #
        # O manifesto entra como RECURSO (dist/diskeditor.rc), nao por opcao de
        # linker: o GNU ld nao tem a opcao --manifest do linker da Microsoft.
        set(DISCO_RECURSOS "")
        if(WIN32 AND EXISTS "${CMAKE_SOURCE_DIR}/dist/diskeditor.rc")
            set(DISCO_RECURSOS "${CMAKE_SOURCE_DIR}/dist/diskeditor.rc")
        endif()

        add_executable(diskeditor ${DISCO_FONTES_UI} ${DISCO_RECURSOS})
        target_link_libraries(diskeditor PRIVATE disco imgui)
    endif()
endif()

# ---------------------------------------------------------------------------
# CAMADA 4b - interface de linha de comando.
# Existe por dois motivos: permite demonstrar e testar tudo sem janela (em
# maquina sem placa grafica, por SSH, em teste automatizado), e torna os
# resultados copiaveis para o relatorio.
# ---------------------------------------------------------------------------
file(GLOB_RECURSE DISCO_FONTES_CLI CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/cli/*.cpp")
if(DISCO_FONTES_CLI)
    add_executable(disco-cli ${DISCO_FONTES_CLI})
    target_link_libraries(disco-cli PRIVATE disco)
endif()

# ---------------------------------------------------------------------------
# Testes. Sem framework externo: um cabecalho de asserts proprio
# (tests/prova.hpp) e um executavel por arquivo de teste.
# ---------------------------------------------------------------------------
enable_testing()
file(GLOB DISCO_FONTES_TESTE CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/tests/teste_*.cpp")
foreach(arquivo ${DISCO_FONTES_TESTE})
    get_filename_component(nome ${arquivo} NAME_WE)
    add_executable(${nome} ${arquivo})
    target_link_libraries(${nome} PRIVATE disco)
    target_include_directories(${nome} PRIVATE "${CMAKE_SOURCE_DIR}/tests")
    add_test(NAME ${nome} COMMAND ${nome})
endforeach()

# Teste do EXECUTAVEL disco-cli, de fora: codigos de saida, SHA-256 e diario,
# que e o que o roteiro e o script de teste em alvo fisico usam. Recebe o
# caminho do disco-cli compilado; fica em tests/cli/ para nao entrar no
# GLOB acima, que nao passa argumento.
if(TARGET disco-cli)
    add_executable(teste_cli "${CMAKE_SOURCE_DIR}/tests/cli/teste_cli.cpp")
    target_link_libraries(teste_cli PRIVATE disco)
    target_include_directories(teste_cli PRIVATE "${CMAKE_SOURCE_DIR}/tests")
    add_dependencies(teste_cli disco-cli)
    add_test(NAME teste_cli COMMAND teste_cli $<TARGET_FILE:disco-cli>)
endif()

# A Sessao da GUI escrevendo num disco FISICO (sem a interface: o Windows nao
# deixa automatizar cliques numa janela elevada). Exige administrador e um
# disco de teste, e por isso NAO entra no ctest: roda pelo
# scripts/teste-gui-disco-fisico.ps1.
add_executable(teste_gui_disco_fisico
    "${CMAKE_SOURCE_DIR}/tests/gui/teste_gui_disco_fisico.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/sessao.cpp")
target_link_libraries(teste_gui_disco_fisico PRIVATE disco)

# ---------------------------------------------------------------------------
message(STATUS "DiskEditor ${PROJECT_VERSION}")
message(STATUS "  compilador ...... ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "  tipo de build ... ${CMAKE_BUILD_TYPE}")
message(STATUS "  ImGui ........... ${DISCO_TEM_IMGUI}")
list(LENGTH DISCO_FONTES DISCO_N_FONTES)
message(STATUS "  fontes da lib ... ${DISCO_N_FONTES}")
