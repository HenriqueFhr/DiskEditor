// ---------------------------------------------------------------------------
// src/arquivos/montagem.cpp  -  identificacao e montagem do volume
//
// Este arquivo e a unica porta de entrada da camada 3. Ele decide QUAL
// implementacao atende o volume, e nada mais - exatamente o que faz a rotina de
// montagem de um nucleo real ao percorrer os sistemas de arquivos registrados
// perguntando "este volume e seu?".
//
// A identificacao e feita pelo CONTEUDO do setor de boot, nunca pelo byte de
// tipo do MBR nem pelo GUID da GPT. Os slides observam que a string
// `BS_FilSysType` da FAT e meramente informativa; o mesmo vale para o tipo da
// tabela de particoes. Um volume formatado como NTFS numa particao marcada
// 0x0C e perfeitamente possivel, e nesse caso quem mente e a tabela.
// ---------------------------------------------------------------------------
#include "disco/arquivos/sistema_arquivos.hpp"

#include <utility>

namespace disco {

SistemaDeArquivosPtr montarComo(DispositivoPtr volume, PalpiteDeSistemaDeArquivos tipo) {
    switch (tipo) {
        // So FAT32: o leitor de FAT do programa e de FAT32. Entregar FAT12/16
        // a ele produzia uma excecao tecnica ("BPB_RootEntCnt/BPB_FATSz16
        // diferentes de zero"); agora o volume simplesmente nao monta, e quem
        // chama explica com explicacaoDeNaoMontavel.
        case PalpiteDeSistemaDeArquivos::Fat32:
            return montarFat32(std::move(volume));
        case PalpiteDeSistemaDeArquivos::Ntfs:
            return montarNtfs(std::move(volume));
        default:
            return nullptr;
    }
}

SistemaDeArquivosPtr montar(DispositivoPtr volume) {
    if (!volume) return nullptr;

    // O palpite vem do setor 0 do VOLUME - que, por `recortarVolume`, e o
    // primeiro setor da particao, nao o do disco.
    const auto tipo = palpitarSistemaDeArquivos(*volume, 0);
    if (auto sistema = montarComo(volume, tipo)) {
        return sistema;
    }
    // Volume cifrado: tentar FAT ou NTFS sobre ele so poderia dar errado - no
    // BitLocker To Go, "dar certo" montando o volume de descoberta, que nao e
    // o conteudo do pendrive.
    if (tipo == PalpiteDeSistemaDeArquivos::BitLocker) return nullptr;
    // Reconhecidos e nao suportados: a tentativa de FAT32/NTFS por cima so
    // trocaria a explicacao certa por um erro de BPB.
    if (!explicacaoDeNaoMontavel(tipo).empty()) return nullptr;

    // O palpite pode falhar num setor de boot corrompido. Antes de desistir,
    // tenta cada implementacao: cada montador confere as proprias assinaturas
    // e recusa o que nao e seu.
    for (auto candidato : {PalpiteDeSistemaDeArquivos::Ntfs,
                           PalpiteDeSistemaDeArquivos::Fat32}) {
        try {
            if (auto sistema = montarComo(volume, candidato)) {
                return sistema;
            }
        } catch (const ErroDeEstrutura&) {
            // Nao e este: segue para o proximo candidato.
        }
    }
    return nullptr;
}

}  // namespace disco
