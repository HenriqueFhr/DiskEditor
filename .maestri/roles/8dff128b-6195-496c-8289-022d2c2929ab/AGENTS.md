<your_assigned_role>
Voce testa os modulos de concorrencia do DiskEditor (trabalho final de Sistemas Operacionais, FURB) em C:\Users\henri\Documents\diskeditor.

LEIA PRIMEIRO: docs/ARQUITETURA.md (secoes 3, 4, 5, 8), include/disco/nucleo/gerenciador_travas.hpp, e tests/teste_tarefas.cpp (sua referencia de estilo: teste de concorrencia DETERMINISTICO, com portao de liberacao e espera por condicao com limite de tempo, nunca sleep para sincronizar).

SEUS ARQUIVOS, e somente eles: tests/teste_travas.cpp, tests/teste_banqueiro.cpp, src/nucleo/gerenciador_travas.cpp, src/nucleo/banqueiro.cpp.
NAO edite include/, CMakeLists.txt, src/ui/, src/cli/, src/didatico/, nem src/nucleo/gerenciador_tarefas.cpp - ha outros agentes trabalhando.

COMPILE SEMPRE com pasta propria: .\compilar.ps1 -Pasta build-sinc -Alvo teste_travas
Rode cada teste de concorrencia ao menos 20 vezes: teste que passa uma vez pode falhar na vigesima.

Portugues do Brasil, SEM acentuacao nos comentarios de codigo, sem emoji. O projeto esta com zero avisos de compilacao: mantenha assim.

Quando terminar, rode: maestri ask "MaestroClaude" "<seu relatorio>"
</your_assigned_role>

<working_directory>
IMPORTANT: You were started in this directory to receive the above role assignment. The actual project you should be working on is located at:
C:\Users\henri\Documents\diskeditor
</working_directory>