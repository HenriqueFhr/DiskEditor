// ---------------------------------------------------------------------------
// src/arquivos/sistema_arquivos.cpp  -  parte comum da camada 3
//
// As conveniencias que valem para qualquer sistema de arquivos, escritas uma
// unica vez em termos dos metodos virtuais. FAT32 e NTFS herdam tudo isto de
// graca, e nenhuma das duas implementacoes pode divergir no comportamento.
// ---------------------------------------------------------------------------
#include "disco/arquivos/sistema_arquivos.hpp"

#include <algorithm>

namespace disco {

std::string AtributosDeArquivo::texto() const {
    std::string s;
    s += diretorio ? 'D' : '-';
    s += oculto ? 'H' : '-';
    s += deSistema ? 'S' : '-';
    s += somenteLeitura ? 'R' : '-';
    s += arquivado ? 'A' : '-';
    if (comprimido) s += 'C';
    if (esparso) s += 'E';
    if (criptografado) s += 'X';
    if (ponteiroDeReanalise) s += 'L';
    return s;
}

const char* nomeDoEsquema(EsquemaDeAlocacao e) {
    switch (e) {
        case EsquemaDeAlocacao::Contigua:     return "contigua";
        case EsquemaDeAlocacao::Encadeada:    return "encadeada";
        case EsquemaDeAlocacao::Indexada:     return "indexada";
        case EsquemaDeAlocacao::PorExtensoes: return "por extensoes";
        case EsquemaDeAlocacao::Desconhecido: break;
    }
    return "desconhecido";
}

std::uint64_t EspacoLivre::maiorSegmentoLivre() const {
    std::uint64_t maior = 0;
    for (const auto& s : segmentosLivres) {
        maior = std::max(maior, s.quantidadeDeClusters);
    }
    return maior;
}

std::vector<Cluster> SistemaDeArquivos::clustersDe(const EntradaDeDiretorio& entrada) {
    std::vector<Cluster> clusters;
    for (const auto& faixa : faixasDe(entrada)) {
        if (faixa.esparsa) continue;   // buraco: nao ocupa cluster algum
        for (std::uint64_t i = 0; i < faixa.quantidadeDeClusters; ++i) {
            clusters.push_back(faixa.primeiroCluster + i);
        }
    }
    return clusters;
}

std::size_t SistemaDeArquivos::quantidadeDeFragmentos(const EntradaDeDiretorio& entrada) {
    const auto faixas = faixasDe(entrada);
    if (faixas.empty()) return 0;

    // Duas faixas que se encostam contam como um fragmento so: o que importa
    // para o desempenho e a DESCONTINUIDADE, nao como a estrutura de disco
    // resolveu registrar a alocacao.
    std::size_t fragmentos = 1;
    for (std::size_t i = 1; i < faixas.size(); ++i) {
        if (faixas[i].esparsa || faixas[i - 1].esparsa) {
            ++fragmentos;
            continue;
        }
        if (faixas[i].primeiroCluster != faixas[i - 1].ultimoCluster() + 1) {
            ++fragmentos;
        }
    }
    return fragmentos;
}

bool SistemaDeArquivos::fragmentado(const EntradaDeDiretorio& entrada) {
    return quantidadeDeFragmentos(entrada) > 1;
}

std::vector<Lba> SistemaDeArquivos::lbasDe(const EntradaDeDiretorio& entrada) {
    std::vector<Lba> lbas;
    for (Cluster c : clustersDe(entrada)) {
        lbas.push_back(lbaDoCluster(c));
    }
    return lbas;
}

}  // namespace disco
