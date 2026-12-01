// ---------------------------------------------------------------------------
// src/dispositivo/imagem.cpp  -  camada 1: arquivo de imagem e recorte de volume
//
// `DispositivoImagem` e o alvo de desenvolvimento e de todo teste de ESCRITA:
// funciona sem privilegio algum e um erro so estraga um arquivo descartavel.
//
// `DispositivoDeVolume` e o recorte de uma particao. Vale notar o que ele e,
// em termos da ementa: um par (base, limite). Toda leitura soma a base e toda
// leitura fora do limite e recusada - exatamente o registrador de base e
// limite da MMU, e a protecao por violacao de limites, da unidade de gerencia
// de memoria. E por causa dele que o codigo de FAT32 e de NTFS pode supor que
// o volume comeca no LBA 0.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <utility>

#include "disco/dispositivo/dispositivo.hpp"
#include "disco/nucleo/diario.hpp"

namespace disco {
namespace {

class DispositivoImagem final : public Dispositivo {
public:
    DispositivoImagem(const std::string& caminho, bool permitirEscrita,
                      std::size_t bytesPorSetor) {
        namespace fs = std::filesystem;
        std::error_code ec;
        const auto tamanho = fs::file_size(fs::path(caminho), ec);
        if (ec) {
            throw ErroDeDispositivo("nao foi possivel abrir a imagem '" + caminho +
                                    "': " + ec.message());
        }

        const auto modo = std::ios::binary | std::ios::in |
                          (permitirEscrita ? std::ios::out : std::ios::openmode{});
        arquivo_.open(caminho, modo);
        if (!arquivo_.is_open()) {
            throw ErroDeDispositivo("nao foi possivel abrir a imagem '" + caminho +
                                    "' para " +
                                    (permitirEscrita ? "leitura e escrita" : "leitura"));
        }

        info_.descricao = fs::path(caminho).filename().string();
        info_.caminho = caminho;
        info_.bytesPorSetorLogico = bytesPorSetor;
        info_.bytesPorSetorFisico = bytesPorSetor;
        info_.totalDeSetores = tamanho / bytesPorSetor;
        info_.removivel = false;
        info_.somenteLeitura = !permitirEscrita;

        if (info_.totalDeSetores == 0) {
            throw ErroDeDispositivo("a imagem '" + caminho + "' tem menos de um setor");
        }
    }

    [[nodiscard]] const InfoDispositivo& info() const override { return info_; }

    void lerSetores(Lba inicio, std::size_t quantidade, std::span<std::byte> destino,
                    Prioridade) override {
        exigeSetoresValidos(inicio, quantidade);
        exigeBufferDeSetores(destino.size(), quantidade);

        // O acesso ao arquivo e sequencial por natureza (posicao corrente),
        // logo e REGIAO CRITICA: varias tarefas leem o mesmo dispositivo.
        std::lock_guard<std::mutex> trava(mutex_);
        const auto posicao = static_cast<std::streamoff>(
            inicio * static_cast<std::uint64_t>(info_.bytesPorSetorLogico));
        arquivo_.clear();
        arquivo_.seekg(posicao, std::ios::beg);
        arquivo_.read(reinterpret_cast<char*>(destino.data()),
                      static_cast<std::streamsize>(destino.size()));
        if (arquivo_.gcount() != static_cast<std::streamsize>(destino.size())) {
            char msg[160];
            std::snprintf(msg, sizeof msg,
                          "leitura curta na imagem: LBA %llu, pedidos %zu bytes, "
                          "lidos %lld",
                          static_cast<unsigned long long>(inicio), destino.size(),
                          static_cast<long long>(arquivo_.gcount()));
            throw ErroDeDispositivo(msg);
        }
    }

    void escreverSetores(Lba inicio, std::size_t quantidade,
                         std::span<const std::byte> origem, Prioridade) override {
        exigePermissaoDeEscrita();
        exigeSetoresValidos(inicio, quantidade);
        exigeBufferDeSetores(origem.size(), quantidade);

        std::lock_guard<std::mutex> trava(mutex_);
        const auto posicao = static_cast<std::streamoff>(
            inicio * static_cast<std::uint64_t>(info_.bytesPorSetorLogico));
        arquivo_.clear();
        arquivo_.seekp(posicao, std::ios::beg);
        arquivo_.write(reinterpret_cast<const char*>(origem.data()),
                       static_cast<std::streamsize>(origem.size()));
        if (!arquivo_) {
            throw ErroDeDispositivo("falha ao gravar na imagem");
        }
        arquivo_.flush();
    }

    void sincronizar() override {
        std::lock_guard<std::mutex> trava(mutex_);
        arquivo_.flush();
    }

private:
    InfoDispositivo info_;
    std::fstream arquivo_;
    std::mutex mutex_;
};

/// Recorte de uma particao: o par (base, limite).
class DispositivoDeVolume final : public Dispositivo {
public:
    DispositivoDeVolume(DispositivoPtr disco, Lba base, std::uint64_t limite,
                        std::string descricao, bool permitirEscrita)
        : disco_(std::move(disco)), base_(base) {
        if (limite == 0) {
            throw ErroDeDispositivo("volume de zero setores");
        }
        const std::uint64_t totalDoDisco = disco_->totalDeSetores();
        if (base >= totalDoDisco || limite > totalDoDisco - base) {
            char msg[200];
            std::snprintf(msg, sizeof msg,
                          "o volume (LBA %llu + %llu setores) nao cabe no disco, "
                          "que tem %llu setores",
                          static_cast<unsigned long long>(base),
                          static_cast<unsigned long long>(limite),
                          static_cast<unsigned long long>(totalDoDisco));
            throw ErroDeDispositivo(msg);
        }

        info_ = disco_->info();
        info_.descricao = std::move(descricao);
        info_.totalDeSetores = limite;
        // A escrita no volume so e possivel se tambem o for no disco de baixo.
        info_.somenteLeitura = disco_->somenteLeitura() || !permitirEscrita;
    }

    [[nodiscard]] const InfoDispositivo& info() const override { return info_; }

    void lerSetores(Lba inicio, std::size_t quantidade, std::span<std::byte> destino,
                    Prioridade prioridade) override {
        exigeSetoresValidos(inicio, quantidade);        // confere o LIMITE
        exigeBufferDeSetores(destino.size(), quantidade);
        disco_->lerSetores(base_ + inicio, quantidade, destino, prioridade);  // soma a BASE
    }

    void escreverSetores(Lba inicio, std::size_t quantidade,
                         std::span<const std::byte> origem,
                         Prioridade prioridade) override {
        exigePermissaoDeEscrita();
        exigeSetoresValidos(inicio, quantidade);
        exigeBufferDeSetores(origem.size(), quantidade);
        disco_->escreverSetores(base_ + inicio, quantidade, origem, prioridade);
    }

    void sincronizar() override { disco_->sincronizar(); }

private:
    DispositivoPtr disco_;
    Lba base_;
    InfoDispositivo info_;
};

}  // namespace

DispositivoPtr abrirImagem(const std::string& caminho, bool permitirEscrita,
                           std::size_t bytesPorSetor) {
    if (bytesPorSetor == 0 || (bytesPorSetor & (bytesPorSetor - 1)) != 0) {
        throw ErroDeDispositivo("o tamanho de setor precisa ser potencia de dois");
    }
    // Um dispositivo aberto como "imagem" passaria por fora da recusa do disco
    // do sistema, que so abrirDiscoFisico faz. A recusa e aqui, na camada 1,
    // e nao em quem chama: o campo "imagem" da GUI aceita texto livre.
    if (alvoEhDispositivo(caminho)) {
        throw ErroDeDispositivo("'" + caminho +
                                "' e um dispositivo, nao um arquivo de imagem: ele e "
                                "aberto como disco fisico (com as protecoes do disco do "
                                "sistema), nunca como imagem");
    }
    auto imagem = std::make_shared<DispositivoImagem>(caminho, permitirEscrita, bytesPorSetor);
    diario::info("abrir", "imagem '" + caminho + "' aberta para " +
                              (permitirEscrita ? "LEITURA E ESCRITA" : "leitura") + ", " +
                              std::to_string(imagem->totalDeSetores()) + " setores de " +
                              std::to_string(bytesPorSetor) + " B");
    return imagem;
}

DispositivoPtr criarImagem(const std::string& caminho, std::uint64_t tamanhoEmBytes,
                           std::size_t bytesPorSetor, bool sobrescrever) {
    namespace fs = std::filesystem;

    if (bytesPorSetor == 0 || (bytesPorSetor & (bytesPorSetor - 1)) != 0) {
        throw ErroDeDispositivo("o tamanho de setor precisa ser potencia de dois");
    }
    if (tamanhoEmBytes < bytesPorSetor) {
        throw ErroDeDispositivo("a imagem precisa ter ao menos um setor");
    }
    if (tamanhoEmBytes % bytesPorSetor != 0) {
        throw ErroDeDispositivo("o tamanho da imagem precisa ser multiplo do setor");
    }

    std::error_code ec;
    if (!sobrescrever && fs::exists(fs::path(caminho), ec)) {
        throw ErroDeDispositivo("'" + caminho +
                                "' ja existe. Apague-o antes, ou peca para "
                                "sobrescrever explicitamente.");
    }

    {
        std::ofstream novo(caminho, std::ios::binary | std::ios::trunc);
        if (!novo) {
            throw ErroDeDispositivo("nao foi possivel criar '" + caminho + "'");
        }
    }

    // `resize_file` nao grava byte algum: pede ao sistema de arquivos do
    // hospedeiro um arquivo daquele tamanho, o que e instantaneo mesmo para
    // gigabytes, porque o espaco so e materializado quando escrito.
    fs::resize_file(fs::path(caminho), tamanhoEmBytes, ec);
    if (ec) {
        throw ErroDeDispositivo("nao foi possivel dimensionar '" + caminho + "': " +
                                ec.message());
    }

    return abrirImagem(caminho, true, bytesPorSetor);
}

DispositivoPtr recortarVolume(DispositivoPtr disco, Lba primeiroSetor,
                              std::uint64_t quantidadeDeSetores,
                              std::string descricao, bool permitirEscrita) {
    return std::make_shared<DispositivoDeVolume>(std::move(disco), primeiroSetor,
                                                 quantidadeDeSetores,
                                                 std::move(descricao), permitirEscrita);
}

}  // namespace disco
