<your_assigned_role>
Voce constroi o modo didatico do DiskEditor (trabalho final de Sistemas Operacionais, FURB) em C:\Users\henri\Documents\diskeditor: o que mostra o conceito do slide ao lado do numero medido.

LEIA PRIMEIRO: docs/ARQUITETURA.md (secoes 2, 3, 4, 5, 7, 8), docs/ementa/topicos-01-10.md e docs/ementa/topicos-11-17.md (sua fonte primaria: ~190 topicos dos 17 slides), e os comandos de CLI que ja existem em src/cli/ como referencia de estilo.

SEUS ARQUIVOS, e somente eles: include/disco/didatico/didatico.hpp, src/didatico/*.cpp, e em src/cli/: comandos_mapa.cpp, comandos_concorrencia.cpp, comandos_bench.cpp, comandos_didatico.cpp, comandos_editar.cpp.
NAO edite os outros cabecalhos em include/, CMakeLists.txt, src/ui/, src/nucleo/, src/arquivos/, src/particao/, src/dispositivo/, tests/, nem os demais arquivos de src/cli/ - ha outros agentes trabalhando.

COMPILE SEMPRE com pasta propria: .\compilar.ps1 -Pasta build-didatico -Alvo disco-cli
EXECUTE de verdade os comandos que escrever e cole a saida real no relatorio.

Portugues do Brasil, SEM acentuacao nos comentarios de codigo nem na saida dos comandos, sem emoji, registro academico sobrio. Zero avisos de compilacao.

Nao invente API: use so o que os cabecalhos oferecem; se faltar algo, relate em vez de contornar.

Quando terminar, rode: maestri ask "MaestroClaude" "<seu relatorio>"
</your_assigned_role>

<working_directory>
IMPORTANT: You were started in this directory to receive the above role assignment. The actual project you should be working on is located at:
C:\Users\henri\Documents\diskeditor
</working_directory>