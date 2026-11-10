// ---------------------------------------------------------------------------
// src/cli/comandos_particoes.cpp  -  comandos da camada 2
//
// `particoes` e o primeiro comando que entrega algo que nenhuma API de arquivo
// entrega: o mapa do disco inteiro, lido dos bytes da tabela de particoes, com
// a conferencia dos CRC32 da GPT e a comparacao com a copia de seguranca.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <cstdio>
#include <string>

#include "disco/cli/comando.hpp"

namespace disco::cli {
namespace {

const char* gravidadeEmTexto(AchadoDaTabela::Gravidade g) {
    switch (g) {
        case AchadoDaTabela::Gravidade::Informacao: return "info ";
        case AchadoDaTabela::Gravidade::Aviso:      return "AVISO";
        case AchadoDaTabela::Gravidade::Erro:       return "ERRO ";
    }
    return "     ";
}

void imprimirConferenciaDaGpt(const ConferenciaDaGpt& g) {
    std::printf("\nGPT - cabecalho e conferencia\n");
    std::printf("  assinatura 'EFI PART' ....... %s\n",
                g.assinaturaValida ? "valida" : "INVALIDA");
    std::printf("  revisao ..................... %u.%u\n", g.revisao >> 16,
                g.revisao & 0xFFFFu);
    std::printf("  tamanho do cabecalho ........ %u bytes\n", g.tamanhoDoCabecalho);
    std::printf("  GUID do disco ............... %s\n", g.guidDoDisco.texto().c_str());
    std::printf("  setores usaveis ............. %llu a %llu\n",
                static_cast<unsigned long long>(g.primeiroSetorUsavel),
                static_cast<unsigned long long>(g.ultimoSetorUsavel));
    std::printf("  entradas reservadas ......... %u de %u bytes cada\n",
                g.entradasReservadas, g.bytesPorEntrada);

    // Os dois CRC32 sao o que distingue a GPT do MBR: a tabela se autovalida.
    std::printf("  CRC32 do cabecalho .......... %s (lido %08X, calculado %08X)\n",
                g.crcDoCabecalhoConfere ? "confere" : "NAO CONFERE",
                g.crcDoCabecalhoLido, g.crcDoCabecalhoCalculado);
    std::printf("  CRC32 das entradas .......... %s (lido %08X, calculado %08X)\n",
                g.crcDasEntradasConfere ? "confere" : "NAO CONFERE",
                g.crcDasEntradasLido, g.crcDasEntradasCalculado);
    std::printf("  copia de seguranca .......... %s\n",
                !g.copiaDeSegurancaPresente
                    ? "ausente"
                    : (g.copiaDeSegurancaConfere ? "presente e igual a primaria"
                                                 : "presente, porem DIVERGENTE"));
    if (g.copiaDeSegurancaPresente) {
        std::printf("  LBA da copia ................ %llu\n",
                    static_cast<unsigned long long>(g.lbaDaCopia));
    }
}

int comandoParticoes(const Argumentos& args) {
    const auto pilha = abrirAlvo(args);
    auto& dispositivo = *pilha.topo;
    const auto bps = dispositivo.bytesPorSetor();
    const auto tabela = lerTabelaDeParticoes(dispositivo);

    std::printf("alvo ....................... %s\n", dispositivo.info().caminho.c_str());
    std::printf("tamanho .................... %s (%llu setores de %zu bytes)\n",
                tamanhoLegivel(dispositivo.info().tamanhoEmBytes()).c_str(),
                static_cast<unsigned long long>(dispositivo.totalDeSetores()), bps);
    std::printf("particionamento ............ %s\n", nomeDoFormato(tabela.formato));
    if (tabela.assinaturaMbrValida) {
        std::printf("assinatura do disco (MBR) .. %08X\n", tabela.assinaturaDoDisco);
    }
    if (tabela.temMbrProtetor) {
        std::printf("MBR protetor ............... presente (tipo 0xEE) - a tabela\n"
                    "                             verdadeira e a GPT\n");
    }

    if (tabela.gpt) imprimirConferenciaDaGpt(*tabela.gpt);

    // -- as particoes ------------------------------------------------------
    std::printf("\n%-3s %14s %14s %12s %-26s %-12s %s\n", "n", "inicio (LBA)",
                "setores", "tamanho", "tipo", "sist.arq.", "nome");
    std::printf("%-3s %14s %14s %12s %-26s %-12s %s\n", "---", "--------------",
                "--------------", "------------", "--------------------------",
                "------------", "----");

    for (const auto& p : tabela.particoes) {
        std::printf("%-3d %14llu %14llu %12s %-26.26s %-12s %s\n", p.numero,
                    static_cast<unsigned long long>(p.primeiroSetor),
                    static_cast<unsigned long long>(p.quantidadeDeSetores),
                    tamanhoLegivel(p.tamanhoEmBytes(bps)).c_str(),
                    p.tipoLegivel.c_str(), nomeDoPalpite(p.palpite), p.nome.c_str());
    }
    if (tabela.particoes.empty()) {
        std::printf("(nenhuma particao)\n");
    }

    // -- detalhes por particao ---------------------------------------------
    if (args.temOpcao("detalhe") || args.temOpcao("d")) {
        for (const auto& p : tabela.particoes) {
            std::printf("\nparticao %d\n", p.numero);
            std::printf("  faixa ..................... LBA %llu a %llu\n",
                        static_cast<unsigned long long>(p.primeiroSetor),
                        static_cast<unsigned long long>(p.ultimoSetor));
            std::printf("  tipo ...................... %s\n", p.tipoLegivel.c_str());
            if (!p.tipoGuid.nulo()) {
                std::printf("  GUID do tipo .............. %s\n", p.tipoGuid.texto().c_str());
                std::printf("  GUID unico ................ %s\n", p.guidUnico.texto().c_str());
                std::printf("  atributos ................. %016llX%s%s\n",
                            static_cast<unsigned long long>(p.atributosGpt),
                            p.somenteLeituraPorAtributo ? "  somente leitura" : "",
                            p.ocultaPorAtributo ? "  oculta" : "");
            } else {
                std::printf("  byte de tipo (MBR) ........ 0x%02X%s\n", p.tipoMbr,
                            p.ativa ? "  (ativa / bootavel)" : "");
                if (p.numeroDoPaiEstendido != 0) {
                    std::printf("  logica dentro da estendida  %d\n",
                                p.numeroDoPaiEstendido);
                }
            }
            std::printf("  sistema de arquivos ....... %s  (pelo conteudo do setor de\n"
                        "                              boot, nao pelo tipo declarado)\n",
                        nomeDoPalpite(p.palpite));

            // Alinhamento: um inicio que nao seja multiplo de 1 MiB obriga o
            // FTL da memoria flash a ler e regravar um bloco inteiro a cada
            // escrita. E a ligacao concreta entre a unidade de sistemas
            // embarcados e a de gerencia de dispositivos.
            // Quantos setores dao 1 MiB depende do tamanho do setor: 2048 com
            // setor de 512 bytes, 256 num disco de setor nativo de 4 KiB.
            const std::uint64_t setoresPorMiB =
                std::max<std::uint64_t>(1, (1024u * 1024u) / std::max<std::uint64_t>(1, bps));
            const bool alinhada = p.alinhadaEm(setoresPorMiB);
            std::printf("  alinhamento de 1 MiB ...... %s (LBA %% %llu = %llu)\n",
                        alinhada ? "sim" : "NAO",
                        static_cast<unsigned long long>(setoresPorMiB),
                        static_cast<unsigned long long>(p.primeiroSetor % setoresPorMiB));
            // O maior alinhamento em potencia de 2, ate 64 MiB: 1 MiB e o
            // padrao do Windows e do fdisk; o Raspberry Pi OS (pi-gen) alinha
            // a 4 MiB ate 03/2025 e a 8 MiB desde entao, para casar com blocos
            // de apagamento maiores dos cartoes SD.
            if (alinhada && p.primeiroSetor > 0) {
                std::uint64_t mib = 1;
                while (mib < 64 && p.alinhadaEm(setoresPorMiB * mib * 2)) mib *= 2;
                std::printf("  maior alinhamento ......... %llu MiB\n",
                            static_cast<unsigned long long>(mib));
            }
        }
    }

    // -- lacunas: a fragmentacao externa do meio ---------------------------
    if (!tabela.lacunas.empty()) {
        std::printf("\nespaco fora de qualquer particao (fragmentacao externa do meio)\n");
        for (const auto& l : tabela.lacunas) {
            std::printf("  LBA %12llu  %12llu setores  %10s  %s\n",
                        static_cast<unsigned long long>(l.primeiroSetor),
                        static_cast<unsigned long long>(l.quantidadeDeSetores),
                        tamanhoLegivel(l.quantidadeDeSetores *
                                       static_cast<std::uint64_t>(bps)).c_str(),
                        l.motivo.c_str());
        }
        std::printf("  total ..................... %s em %zu lacuna(s)\n",
                    tamanhoLegivel(tabela.setoresEmLacunas() *
                                   static_cast<std::uint64_t>(bps)).c_str(),
                    tabela.lacunas.size());
    }

    // -- achados ------------------------------------------------------------
    if (!tabela.achados.empty()) {
        std::printf("\nachados na tabela\n");
        for (const auto& a : tabela.achados) {
            std::printf("  [%s] LBA %llu: %s\n", gravidadeEmTexto(a.gravidade),
                        static_cast<unsigned long long>(a.setorEnvolvido),
                        a.mensagem.c_str());
        }
    }

    // -- resumo da ocupacao -------------------------------------------------
    const auto total = dispositivo.totalDeSetores();
    const auto ocupados = tabela.setoresOcupadosPorParticoes();
    if (total > 0) {
        std::printf("\nocupacao ................... %s de %s (%.2f%%) em %zu particao(oes)\n",
                    tamanhoLegivel(ocupados * static_cast<std::uint64_t>(bps)).c_str(),
                    tamanhoLegivel(total * static_cast<std::uint64_t>(bps)).c_str(),
                    100.0 * static_cast<double>(ocupados) / static_cast<double>(total),
                    tabela.particoes.size());
    }
    return 0;
}

const RegistraComando regParticoes{{
    "particoes",
    "tabela de particoes do alvo (MBR e GPT), com conferencia de CRC32",
    "particoes <alvo> [--detalhe]",
    comandoParticoes,
}};

}  // namespace
}  // namespace disco::cli
