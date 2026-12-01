// ---------------------------------------------------------------------------
// src/dispositivo/busca.cpp  -  camada 1: busca de bytes nos setores
//
// Ver o cabecalho. O ponto delicado e a SOBRA entre blocos: o buffer de cada
// passo e (sobra do bloco anterior) + (bloco novo), e a sobra tem exatamente
// tamanhoDoPadrao - 1 bytes. Assim toda posicao inicial e examinada uma vez
// so: as que cabiam inteiras no bloco anterior ja foram vistas, e as que
// comecam na sobra so agora tem o fim disponivel.
// ---------------------------------------------------------------------------
#include "disco/dispositivo/busca.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace disco {

namespace {

constexpr std::uint64_t kSetoresPorBloco = 2048;

[[nodiscard]] unsigned char minuscula(std::byte b) {
    return static_cast<unsigned char>(std::tolower(std::to_integer<unsigned char>(b)));
}

}  // namespace

ResultadoDaBusca buscarBytes(Dispositivo& dispositivo, std::span<const std::byte> padrao,
                             const OpcoesDaBusca& opcoes) {
    if (padrao.empty()) throw std::invalid_argument("o padrao de busca esta vazio");

    const std::uint64_t total = dispositivo.totalDeSetores();
    if (opcoes.primeiroSetor >= total) {
        throw ErroDeDispositivo("a busca comeca no LBA " + std::to_string(opcoes.primeiroSetor) +
                                ", alem do fim do dispositivo (" + std::to_string(total) +
                                " setores)");
    }
    const std::uint64_t setores =
        opcoes.setores == 0 ? total - opcoes.primeiroSetor : opcoes.setores;
    if (setores > total - opcoes.primeiroSetor) {
        throw ErroDeDispositivo("a faixa de busca passa do fim do dispositivo (" +
                                std::to_string(total) + " setores)");
    }

    const std::uint64_t bps = dispositivo.bytesPorSetor();
    const std::size_t sobraMaxima = padrao.size() - 1;

    // Comparacao byte a byte, com ou sem caixa. `std::search` com predicado:
    // simples de conferir, e o custo dominante aqui e ler o disco.
    const auto iguais = [&](std::byte a, std::byte b) {
        return opcoes.ignorarCaixa ? minuscula(a) == minuscula(b) : a == b;
    };

    ResultadoDaBusca r;
    std::vector<std::byte> buffer;
    std::uint64_t inicioDoBuffer = opcoes.primeiroSetor * bps;   // offset absoluto do buffer[0]

    for (std::uint64_t feitos = 0; feitos < setores;) {
        const auto pedir = std::min(kSetoresPorBloco, setores - feitos);
        const auto bloco = dispositivo.ler(opcoes.primeiroSetor + feitos,
                                           static_cast<std::size_t>(pedir), Prioridade::Lote);
        buffer.insert(buffer.end(), bloco.begin(), bloco.end());
        feitos += pedir;
        r.setoresExaminados = feitos;

        auto de = buffer.begin();
        while (true) {
            const auto achado = std::search(de, buffer.end(), padrao.begin(), padrao.end(), iguais);
            if (achado == buffer.end()) break;

            const auto posicao = static_cast<std::size_t>(achado - buffer.begin());
            OcorrenciaDaBusca o;
            o.offsetAbsoluto = inicioDoBuffer + posicao;
            o.setor = o.offsetAbsoluto / bps;
            o.offsetNoSetor = static_cast<std::size_t>(o.offsetAbsoluto % bps);
            const std::size_t ctxDe =
                posicao >= opcoes.bytesDeContexto ? posicao - opcoes.bytesDeContexto : 0;
            const std::size_t ctxAte =
                std::min(buffer.size(), posicao + padrao.size() + opcoes.bytesDeContexto);
            o.contexto.assign(buffer.begin() + static_cast<std::ptrdiff_t>(ctxDe),
                              buffer.begin() + static_cast<std::ptrdiff_t>(ctxAte));
            o.inicioDoContexto = inicioDoBuffer + ctxDe;
            r.ocorrencias.push_back(std::move(o));

            if (opcoes.maximoDeOcorrencias != 0 &&
                r.ocorrencias.size() >= opcoes.maximoDeOcorrencias) {
                r.chegouAoLimite = true;
                return r;
            }
            de = achado + 1;   // sobrepostas tambem contam
        }

        // Guarda so a sobra: o fim do buffer que ainda pode ser o COMECO de
        // uma ocorrencia que termina no proximo bloco.
        const std::size_t sobra = std::min(sobraMaxima, buffer.size());
        inicioDoBuffer += buffer.size() - sobra;
        buffer.erase(buffer.begin(), buffer.end() - static_cast<std::ptrdiff_t>(sobra));

        if (opcoes.progresso && !opcoes.progresso(feitos, setores)) {
            r.interrompida = true;
            return r;
        }
    }
    return r;
}

std::vector<std::byte> textoEmUtf16(const std::string& utf8) {
    std::vector<std::byte> saida;
    const auto acrescentar = [&](std::uint32_t unidade) {
        saida.push_back(static_cast<std::byte>(unidade & 0xFF));
        saida.push_back(static_cast<std::byte>((unidade >> 8) & 0xFF));
    };
    for (std::size_t i = 0; i < utf8.size();) {
        const auto c = static_cast<unsigned char>(utf8[i]);
        std::uint32_t ponto = 0;
        std::size_t extras = 0;
        if (c < 0x80) {
            ponto = c;
        } else if ((c & 0xE0) == 0xC0) {
            ponto = c & 0x1F;
            extras = 1;
        } else if ((c & 0xF0) == 0xE0) {
            ponto = c & 0x0F;
            extras = 2;
        } else if ((c & 0xF8) == 0xF0) {
            ponto = c & 0x07;
            extras = 3;
        } else {
            throw std::invalid_argument("texto com UTF-8 invalido");
        }
        for (std::size_t k = 1; k <= extras; ++k) {
            if (i + k >= utf8.size()) throw std::invalid_argument("texto com UTF-8 truncado");
            const auto cont = static_cast<unsigned char>(utf8[i + k]);
            if ((cont & 0xC0) != 0x80) throw std::invalid_argument("texto com UTF-8 invalido");
            ponto = (ponto << 6) | (cont & 0x3F);
        }
        i += extras + 1;
        if (ponto >= 0x10000) {   // fora do plano basico: par substituto
            ponto -= 0x10000;
            acrescentar(0xD800 + (ponto >> 10));
            acrescentar(0xDC00 + (ponto & 0x3FF));
        } else {
            acrescentar(ponto);
        }
    }
    return saida;
}

std::vector<std::byte> bytesDoHexadecimal(const std::string& texto) {
    std::string hex;
    for (std::size_t i = 0; i < texto.size(); ++i) {
        const char c = texto[i];
        if (c == ' ' || c == ',' || c == ':' || c == '\t') continue;
        if (c == '0' && i + 1 < texto.size() && (texto[i + 1] == 'x' || texto[i + 1] == 'X')) {
            ++i;
            continue;
        }
        if (!std::isxdigit(static_cast<unsigned char>(c))) {
            throw std::invalid_argument(std::string("caractere '") + c + "' nao e hexadecimal");
        }
        hex += c;
    }
    if (hex.empty()) throw std::invalid_argument("nenhum byte informado");
    if (hex.size() % 2 != 0) {
        throw std::invalid_argument("numero impar de digitos hexadecimais: cada byte tem dois");
    }
    std::vector<std::byte> saida;
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        saida.push_back(static_cast<std::byte>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    }
    return saida;
}

}  // namespace disco
