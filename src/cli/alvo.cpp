// ---------------------------------------------------------------------------
// src/cli/alvo.cpp  -  abertura do alvo e montagem do volume, pela linha de comando
//
// Concentra num lugar so a traducao de opcoes de linha de comando para a pilha
// de dispositivos. Assim todo comando aceita as MESMAS opcoes de cache e de
// escalonamento, e a comparacao entre politicas pode ser feita sobre qualquer
// operacao:
//
//     disco-cli mapa disco.img --substituicao=fifo
//     disco-cli mapa disco.img --substituicao=lru
//
// Os dois comandos fazem o mesmo trabalho e so trocam a politica de
// substituicao do cache; a diferenca na taxa de acerto e o resultado do
// experimento.
// ---------------------------------------------------------------------------
#include "disco/cli/comando.hpp"

#include <stdexcept>
#include <string>
#include <utility>

namespace disco::cli {
namespace {

}  // namespace

PilhaDeDispositivos abrirAlvo(const Argumentos& args) {
    if (args.posicionais.empty()) {
        throw std::invalid_argument(
            "informe o alvo: um arquivo de imagem ou \\\\.\\PhysicalDriveN "
            "(use 'disco-cli discos' para ver os discos do computador)");
    }

    const std::string& alvo = args.posicionais[0];
    const bool escrita = args.temOpcao("escrita");

    DispositivoPtr meio;
    // A mesma regra da GUI e do registro de desfazer (dispositivo.hpp). Antes
    // a CLI so reconhecia \\.\ e //./, e \\?\PhysicalDrive2 caia no ramo da
    // imagem, por fora da recusa do disco do sistema.
    if (alvoEhDispositivo(alvo)) {
        // O disco que contem o volume de boot nunca tem a escrita liberada.
        // Nao e conservadorismo: o Windows recusaria a gravacao de todo modo, e
        // abrir com GENERIC_WRITE sem necessidade so aumenta o risco.
        if (escrita) {
            for (const auto& disc : listarDiscosDoSistema()) {
                if (disc.caminho == alvo && disc.ehDiscoDoSistema) {
                    throw EscritaNegada(
                        "'" + alvo +
                        "' e o disco do sistema: a escrita direta nele nao e "
                        "permitida por este programa. Use um arquivo de imagem, "
                        "um disco virtual VHD ou um pendrive de teste.");
                }
            }
        }
        meio = abrirDiscoFisico(alvo, escrita);
    } else {
        const auto setor = static_cast<std::size_t>(args.opcaoNumero("setor", 512));
        meio = abrirImagem(alvo, escrita, setor);
    }

    CacheDeSetores::Config cache;
    cache.molduras = static_cast<std::size_t>(args.opcaoNumero("cache", 1024));
    if (args.temOpcao("substituicao")) {
        cache.substituicao = politicaPorNome(args.opcao("substituicao"));
    }
    if (args.temOpcao("preguicosa")) {
        cache.escrita = PoliticaDeEscrita::Preguicosa;
    }

    EscalonadorDeIO::Config escalonamento;
    if (args.temOpcao("escalonador")) {
        escalonamento.politica = escalonamentoPorNome(args.opcao("escalonador"));
    }
    escalonamento.quantumEmSetores =
        static_cast<std::size_t>(args.opcaoNumero("quantum", 64));
    escalonamento.servidoras =
        static_cast<std::size_t>(args.opcaoNumero("servidoras", 1));

    RegistroDeDesfazer::Config desfazer;
    desfazer.arquivoDoRegistro = args.opcao("registro", "registro-desfazer.txt");
    // Disco fisico: o registro so e lido e gravado de pasta protegida, mesmo
    // que o caminho tenha vindo de --registro. O registro de um disco fisico e
    // aplicado por um processo elevado, e e isso que pede a protecao, nao o
    // lugar onde o arquivo esta.
    desfazer.exigirArquivoProtegido = alvoEhDispositivo(alvo);
    // Pela linha de comando a confirmacao interativa nao faz sentido em
    // script: quem passa --escrita ja declarou a intencao. A protecao que
    // continua valendo e a das faixas vitais, que recusa a escrita por si.
    desfazer.exigirConfirmacao = false;

    return montarPilha(std::move(meio), cache, escalonamento, desfazer);
}

VolumeAberto montarDaLinhaDeComando(const Argumentos& args,
                                    const PilhaDeDispositivos& pilha) {
    VolumeAberto aberto;
    aberto.numeroDaParticao = static_cast<int>(args.opcaoNumero(
        "particao", args.opcaoNumero("p", 0)));

    if (aberto.numeroDaParticao == 0) {
        // Sem --particao: tenta o alvo inteiro como volume unico, que e o caso
        // de uma imagem de volume solto ou de um pendrive sem tabela de
        // particoes ("superfloppy").
        aberto.dispositivo = pilha.topo;
        aberto.sistema = montar(aberto.dispositivo);
        if (!aberto.sistema &&
            palpitarSistemaDeArquivos(*aberto.dispositivo, 0) ==
                PalpiteDeSistemaDeArquivos::BitLocker) {
            throw ErroDeEstrutura("o alvo nao pode ser montado: " + explicacaoDoBitLocker());
        }
        if (!aberto.sistema) {
            throw ErroDeEstrutura(
                "nenhum sistema de arquivos reconhecido no inicio do alvo. "
                "Se o alvo for um disco particionado, informe a particao com "
                "--particao=N (veja 'particoes').");
        }
        return aberto;
    }

    const auto tabela = lerTabelaDeParticoes(*pilha.topo);
    const auto particao = tabela.particaoNumero(aberto.numeroDaParticao);
    if (!particao) {
        throw ErroDeEstrutura("a particao " + std::to_string(aberto.numeroDaParticao) +
                              " nao existe neste alvo (veja 'particoes')");
    }

    aberto.dispositivo = recortarVolume(
        pilha.topo, particao->primeiroSetor, particao->quantidadeDeSetores,
        "particao " + std::to_string(aberto.numeroDaParticao) + " (" +
            particao->tipoLegivel + ")",
        !pilha.topo->somenteLeitura());

    aberto.sistema = montar(aberto.dispositivo);
    if (!aberto.sistema) {
        if (particao->palpite == PalpiteDeSistemaDeArquivos::BitLocker) {
            throw ErroDeEstrutura("a particao " + std::to_string(aberto.numeroDaParticao) +
                                  " nao pode ser montada: " + explicacaoDoBitLocker());
        }
        // O ext2/3/4 e reconhecido (0xEF53 no byte 1024), mas o programa so le
        // o superbloco dele: dizer isso e mais honesto que "desconhecido".
        if (particao->palpite == PalpiteDeSistemaDeArquivos::Ext2Ext3Ext4) {
            throw ErroDeEstrutura(
                "a particao " + std::to_string(aberto.numeroDaParticao) +
                " e ext2/ext3/ext4 (0xEF53 no byte 1024). O DiskEditor le SOMENTE o "
                "superbloco do ext4 - nao percorre diretorios nem le arquivos. Use "
                "'superbloco <alvo> --particao=" +
                std::to_string(aberto.numeroDaParticao) + "'");
        }
        throw ErroDeEstrutura(
            "nenhum sistema de arquivos reconhecido na particao " +
            std::to_string(aberto.numeroDaParticao) +
            " - o setor de boot nao corresponde a FAT32 nem a NTFS (o tipo "
            "declarado na tabela de particoes era '" + particao->tipoLegivel +
            "', mas o tipo declarado nao e confiavel)");
    }

    // O sistema de arquivos sabe onde estao as suas estruturas vitais; a partir
    // daqui o registro de desfazer recusa escrita nelas. As faixas vem em LBA
    // do VOLUME e precisam ser transladadas para LBA do DISCO - a mesma
    // traducao de endereco logico para fisico que o recorte faz na leitura.
    if (pilha.desfazer != nullptr) {
        for (auto faixa : aberto.sistema->faixasVitais()) {
            faixa.primeiroSetor += particao->primeiroSetor;
            pilha.desfazer->protegerFaixa(faixa);
        }
    }
    return aberto;
}

}  // namespace disco::cli
