// ---------------------------------------------------------------------------
// src/cli/comandos_discos.cpp  -  enumeracao dos discos do computador
//
// Este comando e deliberadamente o unico que funciona SEM privilegio de
// administrador, e isso ensina algo: perguntar ao driver "que discos existem e
// qual a geometria deles" e uma operacao nao privilegiada; LER os setores e
// privilegiada. A fronteira entre os dois modos de execucao nao esta no
// dispositivo, esta na operacao.
// ---------------------------------------------------------------------------
#include <cstdio>

#include "disco/cli/comando.hpp"
#include "disco/dispositivo/dispositivo.hpp"

namespace disco::cli {
namespace {

int comandoDiscos(const Argumentos&) {
    const bool elevado = processoElevado();
    std::printf("privilegio ............... %s\n\n",
                elevado ? "administrador (leitura de setores liberada)"
                        : "usuario comum (a leitura de setores sera NEGADA)");

    const auto discos = listarDiscosDoSistema();
    if (discos.empty()) {
        std::printf("nenhum disco fisico encontrado.\n");
        return 1;
    }

    std::printf("%-22s %-30s %12s %9s %9s %s\n", "dispositivo", "modelo", "tamanho",
                "set.log.", "set.fis.", "observacao");
    std::printf("%-22s %-30s %12s %9s %9s %s\n", "----------------------",
                "------------------------------", "------------", "---------",
                "---------", "----------");

    for (const auto& d : discos) {
        std::string observacao;
        if (d.ehDiscoDoSistema) observacao = "disco do sistema (somente leitura)";
        else if (d.removivel) observacao = "removivel (alvo de teste de escrita)";

        std::printf("%-22s %-30s %12s %9zu %9zu %s\n", d.caminho.c_str(),
                    d.modelo.empty() ? "(sem identificacao)" : d.modelo.c_str(),
                    tamanhoLegivel(d.tamanhoEmBytes).c_str(), d.bytesPorSetorLogico,
                    d.bytesPorSetorFisico, observacao.c_str());
    }

    if (!elevado) {
        std::printf(
            "\n"
            "Para ler setores de um disco fisico, execute como administrador.\n"
            "Sem elevacao, o programa continua funcionando sobre arquivos de\n"
            "imagem, que e o alvo de todo teste de escrita de qualquer forma.\n");
    }
    return 0;
}

const RegistraComando regDiscos{{
    "discos",
    "lista os discos fisicos do computador e a geometria de cada um",
    "discos",
    comandoDiscos,
}};

}  // namespace
}  // namespace disco::cli
