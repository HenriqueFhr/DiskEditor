// ---------------------------------------------------------------------------
// src/dispositivo/dispositivo_observado.cpp  -  a camada 1 vista pelo vetor
//
// Duas pecas:
//
//  1. O decorador de observacao. Ele nao trata nada: sinaliza e relanca. A
//     regra e nao mudar comportamento algum que os testes das outras camadas
//     validam - a excecao que sai daqui e a mesma que entrou.
//
//     A falha de E/S e um evento SINCRONO (foi a propria leitura que falhou).
//     Quando o codigo do Windows diz que o meio sumiu, ha tambem um evento
//     ASSINCRONO: a remocao aconteceu fora do programa, em momento que o
//     programa nao escolheu, e so foi PERCEBIDA nesta E/S. Por isso os dois
//     sao sinalizados - a excecao da operacao e a interrupcao do mundo.
//
//  2. A escrita interrompivel. O problema que ela resolve e concreto: sem
//     tratador, o Ctrl-C encerra o processo no meio de um laco de escrita, e o
//     disco fica com metade das unidades novas e metade antigas. E o "torn
//     write" que o fixup do NTFS existe para detectar.
// ---------------------------------------------------------------------------
#include "disco/dispositivo/dispositivo_observado.hpp"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <utility>

namespace disco {

const char* nomeDaCausa(CausaDaFalha causa) {
    switch (causa) {
        case CausaDaFalha::SetorIlegivel:      return "setor ilegivel";
        case CausaDaFalha::FimDaMidia:         return "fim da midia";
        case CausaDaFalha::DispositivoAusente: return "dispositivo ausente";
        case CausaDaFalha::Outra:              return "outra";
    }
    return "?";
}

std::optional<unsigned long> codigoDoWindowsNaMensagem(const std::string& m) {
    // Formato produzido por mensagemDoWindows() em disco_fisico_windows.cpp.
    const std::string marca = "(erro ";
    const auto p = m.rfind(marca);
    if (p == std::string::npos) return std::nullopt;
    std::size_t i = p + marca.size();
    unsigned long v = 0;
    bool algum = false;
    while (i < m.size() && m[i] >= '0' && m[i] <= '9') {
        v = v * 10 + static_cast<unsigned long>(m[i] - '0');
        algum = true;
        ++i;
    }
    if (!algum || i >= m.size() || m[i] != ')') return std::nullopt;
    return v;
}

CausaDaFalha classificarFalha(const std::string& mensagem) {
    if (const auto codigo = codigoDoWindowsNaMensagem(mensagem)) {
        switch (*codigo) {
            case 23:    // ERROR_CRC
            case 27:    // ERROR_SECTOR_NOT_FOUND
            case 1117:  // ERROR_IO_DEVICE
                return CausaDaFalha::SetorIlegivel;
            case 38:    // ERROR_HANDLE_EOF
            case 1100:  // ERROR_END_OF_MEDIA
                return CausaDaFalha::FimDaMidia;
            case 21:    // ERROR_NOT_READY
            case 55:    // ERROR_DEV_NOT_EXIST
            case 433:   // ERROR_NO_SUCH_DEVICE
            case 1167:  // ERROR_DEVICE_NOT_CONNECTED
                return CausaDaFalha::DispositivoAusente;
            default:
                return CausaDaFalha::Outra;
        }
    }
    // Textos que a propria camada 1 produz (dispositivo.cpp, imagem.cpp).
    if (mensagem.find("fora do meio") != std::string::npos ||
        mensagem.find("leitura curta") != std::string::npos) {
        return CausaDaFalha::FimDaMidia;
    }
    return CausaDaFalha::Outra;
}

namespace {

class DispositivoObservado final : public Dispositivo {
public:
    DispositivoObservado(DispositivoPtr envolvido, DespachanteDeEventos& d)
        : envolvido_(std::move(envolvido)), d_(d) {}

    [[nodiscard]] const InfoDispositivo& info() const override {
        return envolvido_->info();
    }

    void lerSetores(Lba inicio, std::size_t quantidade, std::span<std::byte> destino,
                    Prioridade prioridade) override {
        try {
            envolvido_->lerSetores(inicio, quantidade, destino, prioridade);
        } catch (const ErroDeDispositivo& erro) {
            sinalizarFalha(TipoDeEvento::FalhaDeLeitura, inicio, erro.what());
            throw;
        }
    }

    void escreverSetores(Lba inicio, std::size_t quantidade,
                         std::span<const std::byte> origem,
                         Prioridade prioridade) override {
        try {
            envolvido_->escreverSetores(inicio, quantidade, origem, prioridade);
        } catch (const EscritaNegada& erro) {
            d_.sinalizar(Evento{TipoDeEvento::ViolacaoDeProtecao, "dispositivo",
                                erro.what(), inicio});
            throw;
        } catch (const ErroDeDispositivo& erro) {
            sinalizarFalha(TipoDeEvento::FalhaDeEscrita, inicio, erro.what());
            throw;
        }
    }

    void sincronizar() override { envolvido_->sincronizar(); }

private:
    void sinalizarFalha(TipoDeEvento tipo, Lba lba, const std::string& mensagem) {
        const CausaDaFalha causa = classificarFalha(mensagem);
        if (causa == CausaDaFalha::DispositivoAusente) {
            // A interrupcao primeiro: ela fica pendente e sera atendida na
            // proxima fronteira, depois do tratamento sincrono abaixo.
            d_.sinalizar(Evento{TipoDeEvento::RemocaoDoDispositivo, "dispositivo",
                                mensagem, lba});
        }
        d_.sinalizar(Evento{tipo, std::string("dispositivo: ") + nomeDaCausa(causa),
                            mensagem, lba});
    }

    DispositivoPtr envolvido_;
    DespachanteDeEventos& d_;
};

}  // namespace

DispositivoPtr observarDispositivo(DispositivoPtr envolvido,
                                   DespachanteDeEventos& despachante) {
    if (!envolvido) throw ErroDeDispositivo("observarDispositivo: dispositivo nulo");
    return std::make_shared<DispositivoObservado>(std::move(envolvido), despachante);
}

const char* nomeDoDesfecho(ResultadoDaEscritaInterrompivel::Desfecho d) {
    using D = ResultadoDaEscritaInterrompivel::Desfecho;
    switch (d) {
        case D::Concluida:     return "concluida";
        case D::Desfeita:      return "desfeita";
        case D::NaoIniciada:   return "nao iniciada";
        case D::Inconsistente: return "INCONSISTENTE";
    }
    return "?";
}

ResultadoDaEscritaInterrompivel escreverComInterrupcoes(
    Dispositivo& destino, DespachanteDeEventos& despachante, Lba inicio,
    std::span<const std::byte> dados, const OpcoesDaEscritaInterrompivel& opcoes) {
    using D = ResultadoDaEscritaInterrompivel::Desfecho;
    ResultadoDaEscritaInterrompivel r;

    const std::size_t bps = destino.bytesPorSetor();
    if (dados.empty() || dados.size() % bps != 0) {
        throw ErroDeDispositivo("escrita interrompivel: o tamanho precisa ser multiplo "
                                "do setor e nao nulo");
    }
    const std::size_t setores = dados.size() / bps;
    const std::size_t porUnidade = std::max<std::size_t>(1, opcoes.setoresPorUnidade);
    r.unidadesPlanejadas = (setores + porUnidade - 1) / porUnidade;

    char nome[96];
    std::snprintf(nome, sizeof nome, "escrita de %zu setores a partir do LBA %llu",
                  setores, static_cast<unsigned long long>(inicio));

    // O "antes", guardado em memoria para o desfazer. E a mesma ideia do
    // journal: nao se grava nada cuja versao anterior nao se tenha.
    std::vector<std::byte> antes;

    const auto faixa = [&](std::size_t unidade) {
        const std::size_t primeiro = unidade * porUnidade;
        const std::size_t quantos = std::min(porUnidade, setores - primeiro);
        return std::pair<std::size_t, std::size_t>{primeiro, quantos};
    };

    // Desfaz as unidades [0, ate), da ultima para a primeira. Durante o
    // desfazer NAO ha ponto de atendimento: uma segunda interrupcao nao pode
    // deixar o desfazer pela metade.
    const auto desfazer = [&](std::size_t ate) {
        for (std::size_t u = ate; u-- > 0;) {
            const auto [primeiro, quantos] = faixa(u);
            try {
                destino.escreverSetores(
                    inicio + primeiro, quantos,
                    std::span<const std::byte>(antes).subspan(primeiro * bps,
                                                              quantos * bps));
                ++r.unidadesDesfeitas;
            } catch (const std::exception&) {
                for (std::size_t s = 0; s < quantos; ++s) {
                    r.setoresNaoRestaurados.push_back(inicio + primeiro + s);
                }
            }
        }
        std::sort(r.setoresNaoRestaurados.begin(), r.setoresNaoRestaurados.end());
        r.desfecho = r.setoresNaoRestaurados.empty() ? D::Desfeita : D::Inconsistente;
    };

    // A escrita propriamente dita. Fica num bloco proprio para que a
    // operacao de escrita ja tenha ACABADO quando os adiados forem atendidos:
    // um Ctrl-Break que chegue depois da ultima unidade nao aborta nada.
    [&] {
        OperacaoEmCurso operacao(despachante, nome, true);
        try {
            antes = destino.ler(inicio, setores);
        } catch (const std::exception& erro) {
            r.desfecho = D::NaoIniciada;
            r.motivo =
                std::string("o conteudo anterior nao pode ser lido: ") + erro.what();
            return;
        }

        // Secao critica: Ctrl-C e temporizador ficam adiados ate o fim.
        SecaoSemInterrupcoes semInterrupcoes(despachante);
        for (std::size_t u = 0; u < r.unidadesPlanejadas; ++u) {
            if (opcoes.antesDaUnidade) opcoes.antesDaUnidade(u);
            const auto [primeiro, quantos] = faixa(u);
            despachante.avancarOperacao(
                u, "LBA " + std::to_string(inicio + primeiro) + " + " +
                       std::to_string(quantos));

            // Fronteira de instrucao: so o que nao e mascaravel passa aqui.
            despachante.atenderPendentes();
            if (despachante.escritaAbortada()) {
                r.motivo = "evento nao mascaravel antes da unidade " + std::to_string(u);
                desfazer(r.unidadesGravadas);
                break;
            }

            try {
                destino.escreverSetores(
                    inicio + primeiro, quantos,
                    dados.subspan(primeiro * bps, quantos * bps));
                ++r.unidadesGravadas;
            } catch (const EscritaNegada& erro) {
                // Recusa ANTES de tocar o meio (somente leitura, faixa
                // vital): a unidade recusada nao foi gravada e nao entra no
                // desfazer - regrava-la com o "antes" seria recusado de novo.
                r.motivo = "escrita recusada na unidade " + std::to_string(u) + ": " +
                           erro.what();
                desfazer(r.unidadesGravadas);
                break;
            } catch (const std::exception& erro) {
                // A unidade que falhou pode ter sido gravada em parte: entra
                // no desfazer junto com as anteriores.
                r.motivo = "falha ao gravar a unidade " + std::to_string(u) + ": " +
                           erro.what();
                desfazer(r.unidadesGravadas + 1);
                break;
            }
        }
        if (r.unidadesGravadas == r.unidadesPlanejadas && r.motivo.empty()) {
            r.desfecho = D::Concluida;
        }
    }();

    // Fim da secao: a mascara anterior voltou, e o que estava adiado e
    // atendido agora - DEPOIS da escrita, nunca no meio dela.
    despachante.atenderPendentes();
    r.encerramentoPedido = despachante.encerramentoPedido();
    if (r.desfecho == D::Concluida) destino.sincronizar();
    return r;
}

}  // namespace disco
