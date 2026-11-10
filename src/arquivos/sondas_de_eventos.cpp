// ---------------------------------------------------------------------------
// src/arquivos/sondas_de_eventos.cpp  -  defeitos ja detectados -> eventos
//
// A varredura segue a ordem em que o proprio programa le um disco: setor 0,
// tabela de particoes, e depois cada volume (setor de boot, montagem, MFT,
// indice da raiz). Cada estrutura e uma "instrucao": entre elas ha um ponto
// de atendimento, e um pedido de encerramento (Ctrl-C, temporizador, remocao)
// para a varredura ali, sem deixar nada pela metade - ler nao altera o meio.
// ---------------------------------------------------------------------------
#include "disco/arquivos/sondas_de_eventos.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <exception>
#include <memory>
#include <set>

#include "disco/arquivos/fat32.hpp"
#include "disco/arquivos/ntfs.hpp"
#include "disco/arquivos/sistema_arquivos.hpp"
#include "disco/nucleo/bytes.hpp"
#include "disco/particao/tabela_particoes.hpp"

namespace disco {
namespace {

std::string hexa(std::uint64_t v, int digitos) {
    char s[32];
    std::snprintf(s, sizeof s, "0x%0*llX", digitos, static_cast<unsigned long long>(v));
    return s;
}

bool todoZero(const std::vector<std::byte>& setor) {
    return std::all_of(setor.begin(), setor.end(),
                       [](std::byte b) { return b == std::byte{0}; });
}

/// Estado da varredura: conta as estruturas e implementa o ponto de
/// atendimento comum a todas elas.
class Varredura {
public:
    Varredura(DespachanteDeEventos& d, const OpcoesDaVarredura& o, RelatoDaVarredura& r)
        : d_(d), o_(o), r_(r) {}

    /// Fronteira entre estruturas. Devolve falso se a varredura deve parar.
    bool fronteira(const std::string& proxima) {
        if (o_.antesDaEstrutura) o_.antesDaEstrutura(r_.estruturasExaminadas);
        d_.avancarOperacao(r_.estruturasExaminadas, proxima);
        d_.atenderPendentes();
        if (d_.encerramentoPedido()) {
            r_.interrompida = true;
            r_.motivoDaInterrupcao = "encerramento pedido por uma rotina de tratamento "
                                     "antes de: " + proxima;
            r_.passos.push_back("varredura encerrada antes de: " + proxima);
            return false;
        }
        ++r_.estruturasExaminadas;
        return true;
    }

    void passo(std::string s) { r_.passos.push_back(std::move(s)); }

    void sinalizar(TipoDeEvento t, std::string origem, std::string detalhe,
                   std::optional<std::uint64_t> setor) {
        d_.sinalizar(Evento{t, std::move(origem), std::move(detalhe), setor});
    }

    [[nodiscard]] const OpcoesDaVarredura& opcoes() const { return o_; }

private:
    DespachanteDeEventos& d_;
    const OpcoesDaVarredura& o_;
    RelatoDaVarredura& r_;
};

/// Confere o 0x55AA do primeiro setor de um volume. Um setor todo zerado e
/// "sem formatacao", nao defeito, e nao gera evento.
/// Devolve falso se o setor estiver sem formatacao ou ilegivel.
bool conferirSetorDeBoot(Varredura& v, Dispositivo& volume, Lba lbaNoDisco,
                         const std::string& nome) {
    std::vector<std::byte> setor;
    try {
        setor = volume.ler(0, 1, Prioridade::Lote);
    } catch (const ErroDeDispositivo& erro) {
        v.passo(nome + ": setor de boot ilegivel (" + erro.what() + ")");
        return false;
    }
    if (todoZero(setor)) {
        v.passo(nome + ": primeiro setor todo zerado - sem formatacao");
        return false;
    }
    const auto assinatura = leLe<std::uint16_t>({setor.data(), setor.size()},
                                                setor.size() - 2);
    if (assinatura != 0xAA55) {
        v.sinalizar(TipoDeEvento::AssinaturaDeBootAusente, "setor de boot do volume",
                    nome + ": os dois ultimos bytes do setor valem " +
                        hexa(assinatura, 4) + ", e nao 0xAA55",
                    lbaNoDisco);
        v.passo(nome + ": setor de boot SEM a assinatura 0xAA55");
    } else {
        v.passo(nome + ": setor de boot com a assinatura 0xAA55");
    }
    return true;
}

/// Os registros MFT e o indice da raiz de um volume NTFS.
void examinarNtfs(Varredura& v, VolumeNTFS& ntfsVol, Lba baseNoDisco,
                  const std::string& nome) {
    const std::uint64_t total =
        std::min<std::uint64_t>(ntfsVol.quantidadeDeRegistros(),
                                v.opcoes().limiteDeRegistrosMft);
    std::uint64_t comFixupRuim = 0;
    for (std::uint64_t n = 0; n < total; ++n) {
        if (!v.fronteira(nome + ": registro MFT " + std::to_string(n))) return;
        ntfs::Registro reg;
        try {
            reg = ntfsVol.registro(n);
        } catch (const std::exception& erro) {
            v.passo(nome + ": registro " + std::to_string(n) + " ilegivel: " + erro.what());
            continue;
        }
        const auto& fx = reg.fixup;
        const bool vetorInvalido = reg.cabecalho.assinaturaValida && !fx.aplicado;
        if (fx.setoresInconsistentes.empty() && !vetorInvalido) continue;
        ++comFixupRuim;
        if (fx.setoresInconsistentes.empty()) {
            v.sinalizar(TipoDeEvento::FixupIncorreto, "registro MFT",
                        nome + ": registro " + std::to_string(n) +
                            ": fixup nao aplicado (vetor de atualizacao invalido)",
                        baseNoDisco + reg.lba);
        }
        for (const std::size_t s : fx.setoresInconsistentes) {
            v.sinalizar(TipoDeEvento::FixupIncorreto, "registro MFT",
                        nome + ": registro " + std::to_string(n) + ", setor " +
                            std::to_string(s) + " do registro: o fim nao traz o "
                            "numero de sequencia " + hexa(fx.numeroDeSequencia, 4),
                        baseNoDisco + reg.lba + s);
        }
    }
    v.passo(nome + ": " + std::to_string(total) + " registros MFT examinados, " +
            std::to_string(comFixupRuim) + " com fixup incorreto");

    // Indice da raiz: o fixup dos blocos INDX e conferido por percorrerIndice,
    // que relata com o prefixo "INDX: " em achados(). A sonda le esse relato;
    // nao refaz a conferencia.
    // A montagem pode ja ter percorrido a raiz; por isso o relato inteiro e
    // lido, e cada achado conta uma vez so.
    if (!v.fronteira(nome + ": indice da raiz")) return;
    try {
        (void)ntfsVol.listar("\\");
    } catch (const std::exception& erro) {
        v.passo(nome + ": raiz ilegivel: " + erro.what());
    }
    std::set<std::string> vistos;
    std::size_t problemasNoIndx = 0;
    for (const auto& a : ntfsVol.achados()) {
        if (a.rfind("INDX: ", 0) != 0 || !vistos.insert(a).second) continue;
        if (a.find("termina em") == std::string::npos &&
            a.find("fixup nao aplicado") == std::string::npos) {
            continue;
        }
        ++problemasNoIndx;
        v.sinalizar(TipoDeEvento::FixupIncorreto, "bloco INDX", nome + ": " + a,
                    std::nullopt);
    }
    v.passo(nome + ": indice da raiz percorrido, " + std::to_string(problemasNoIndx) +
            " bloco(s) INDX com fixup incorreto");
}

void examinarVolume(Varredura& v, DispositivoPtr volume, Lba baseNoDisco,
                    const std::string& nome) {
    if (!v.fronteira(nome + ": setor de boot")) return;
    if (!conferirSetorDeBoot(v, *volume, baseNoDisco, nome)) return;

    if (!v.fronteira(nome + ": montagem")) return;
    SistemaDeArquivosPtr sistema;
    try {
        sistema = montar(volume);
    } catch (const std::exception& erro) {
        v.passo(nome + ": montagem falhou: " + erro.what());
        return;
    }
    if (!sistema) {
        v.passo(nome + ": nenhum sistema de arquivos reconhecido pelo conteudo");
        return;
    }
    v.passo(nome + ": montado como " + sistema->info().sistemaDeArquivos);
    if (auto* n = dynamic_cast<VolumeNTFS*>(sistema.get())) {
        examinarNtfs(v, *n, baseNoDisco, nome);
    }
}

}  // namespace

RelatoDaVarredura varrerComEventos(DispositivoPtr alvo, DespachanteDeEventos& d,
                                   const OpcoesDaVarredura& opcoes) {
    RelatoDaVarredura r;
    OperacaoEmCurso operacao(d, "varredura de '" + alvo->info().descricao + "'", false);
    Varredura v(d, opcoes, r);

    // --- setor 0 e tabela de particoes ---
    if (!v.fronteira("tabela de particoes")) return r;
    TabelaDeParticoes tabela;
    try {
        tabela = lerTabelaDeParticoes(*alvo);
    } catch (const std::exception& erro) {
        v.passo(std::string("tabela de particoes ilegivel: ") + erro.what());
        d.atenderPendentes();
        return r;
    }
    v.passo(std::string("tabela de particoes: ") + nomeDoFormato(tabela.formato) + ", " +
            std::to_string(tabela.particoes.size()) + " particao(oes)");

    bool setorZeroSemFormatacao = false;
    if (!tabela.assinaturaMbrValida) {
        std::vector<std::byte> s0;
        try {
            s0 = alvo->ler(0, 1, Prioridade::Lote);
        } catch (const ErroDeDispositivo&) {
        }
        setorZeroSemFormatacao = !s0.empty() && todoZero(s0);
        if (!s0.empty() && !setorZeroSemFormatacao) {
            const auto a = leLe<std::uint16_t>({s0.data(), s0.size()}, s0.size() - 2);
            v.sinalizar(TipoDeEvento::AssinaturaDeBootAusente, "setor 0",
                        "setor 0 termina em " + hexa(a, 4) +
                            ": nem MBR nem setor de boot de volume (falta 0xAA55)",
                        0);
        }
    }

    if (tabela.gpt) {
        const ConferenciaDaGpt& g = *tabela.gpt;
        if (!g.crcDoCabecalhoConfere) {
            v.sinalizar(TipoDeEvento::CrcDaGptInvalido, "GPT: cabecalho",
                        "CRC32 do cabecalho: lido " + hexa(g.crcDoCabecalhoLido, 8) +
                            ", calculado " + hexa(g.crcDoCabecalhoCalculado, 8),
                        1);
        }
        if (!g.crcDasEntradasConfere) {
            v.sinalizar(TipoDeEvento::CrcDaGptInvalido, "GPT: vetor de entradas",
                        "CRC32 do vetor de entradas: lido " +
                            hexa(g.crcDasEntradasLido, 8) + ", calculado " +
                            hexa(g.crcDasEntradasCalculado, 8),
                        2);
        }
        v.passo(std::string("GPT: CRC do cabecalho ") +
                (g.crcDoCabecalhoConfere ? "confere" : "NAO confere") +
                ", CRC das entradas " + (g.crcDasEntradasConfere ? "confere" : "NAO confere") +
                ", copia de seguranca " +
                (g.copiaDeSegurancaPresente ? "presente" : "ausente"));
    }

    // --- volumes ---
    std::vector<Particao> volumes;
    for (const auto& p : tabela.particoes) {
        if (!p.estendida && p.quantidadeDeSetores > 0) volumes.push_back(p);
    }
    if (volumes.empty()) {
        // Sem particoes: o alvo inteiro pode ser um volume (superfloppy). Se o
        // setor 0 ja gerou o evento de assinatura, nao se repete.
        if (tabela.assinaturaMbrValida) {
            examinarVolume(v, alvo, 0, "volume unico");
        } else if (setorZeroSemFormatacao) {
            v.passo("alvo sem tabela e sem formatacao");
        }
    } else {
        for (const auto& p : volumes) {
            if (r.interrompida) break;
            const std::string nome = "particao " + std::to_string(p.numero);
            DispositivoPtr volume;
            try {
                volume = recortarVolume(alvo, p.primeiroSetor, p.quantidadeDeSetores, nome,
                                        false);
            } catch (const std::exception& erro) {
                v.passo(nome + ": nao cabe no alvo: " + erro.what());
                continue;
            }
            examinarVolume(v, volume, p.primeiroSetor, nome);
        }
    }

    if (!r.interrompida) d.atenderPendentes();
    return r;
}

// ---------------------------------------------------------------------------
// Fabrica de alvos com defeito
// ---------------------------------------------------------------------------
const char* nomeDoDefeito(DefeitoFabricado d) {
    switch (d) {
        case DefeitoFabricado::Nenhum:             return "nenhum";
        case DefeitoFabricado::CrcDaGpt:           return "crc-gpt";
        case DefeitoFabricado::AssinaturaDoMbr:    return "assinatura-mbr";
        case DefeitoFabricado::AssinaturaDoVolume: return "assinatura-volume";
        case DefeitoFabricado::FixupDoMft:         return "fixup-mft";
        case DefeitoFabricado::FixupDoIndx:        return "fixup-indx";
    }
    return "?";
}

std::optional<DefeitoFabricado> defeitoPorNome(const std::string& nome) {
    for (const auto d : {DefeitoFabricado::Nenhum, DefeitoFabricado::CrcDaGpt,
                         DefeitoFabricado::AssinaturaDoMbr,
                         DefeitoFabricado::AssinaturaDoVolume, DefeitoFabricado::FixupDoMft,
                         DefeitoFabricado::FixupDoIndx}) {
        if (nome == nomeDoDefeito(d)) return d;
    }
    return std::nullopt;
}

namespace {

constexpr std::size_t kBps = 512;

/// Troca os dois ultimos bytes de um setor por um valor que nao e o numero de
/// sequencia: exatamente o que uma escrita interrompida no meio deixa.
void estragarFimDoSetor(std::vector<std::byte>& img, std::size_t offsetDoSetor) {
    img[offsetDoSetor + kBps - 2] ^= std::byte{0x5A};
    img[offsetDoSetor + kBps - 1] ^= std::byte{0xA5};
}

/// Disco GPT minimo: MBR protetor, cabecalho e vetor primarios, vetor e
/// cabecalho da copia. Uma particao de dados vazia.
std::vector<std::byte> fabricarGpt() {
    constexpr std::uint64_t kSetores = 4096;
    constexpr std::uint32_t kEntradas = 128;
    constexpr std::uint32_t kBytesPorEntrada = 128;
    constexpr std::uint64_t kSetoresDoVetor = kEntradas * kBytesPorEntrada / kBps;  // 32
    constexpr Lba kCopia = kSetores - 1;
    constexpr Lba kVetorDaCopia = kCopia - kSetoresDoVetor;
    constexpr Lba kPrimeiroUsavel = 2 + kSetoresDoVetor;
    constexpr Lba kUltimoUsavel = kVetorDaCopia - 1;

    std::vector<std::byte> img(kSetores * kBps, std::byte{0});
    std::span<std::byte> tudo{img};

    // MBR protetor: uma entrada do tipo 0xEE cobrindo o disco.
    tudo[446 + 4] = std::byte{0xEE};
    escreveLe<std::uint32_t>(tudo, 446 + 8, 1);
    escreveLe<std::uint32_t>(tudo, 446 + 12, static_cast<std::uint32_t>(kSetores - 1));
    escreveLe<std::uint16_t>(tudo, 510, 0xAA55);

    // Uma entrada: "Microsoft basic data" (EBD0A0A2-B9E5-4433-87C0-68B6B72699C7),
    // em ordem de disco, de 2048 ate o ultimo usavel.
    std::vector<std::byte> vetor(kEntradas * kBytesPorEntrada, std::byte{0});
    constexpr std::uint8_t kTipo[16] = {0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44,
                                        0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7};
    for (std::size_t i = 0; i < 16; ++i) {
        vetor[i] = static_cast<std::byte>(kTipo[i]);
        vetor[16 + i] = static_cast<std::byte>(0x11 + i);   // GUID unico qualquer
    }
    escreveLe<std::uint64_t>(vetor, 32, 2048);
    escreveLe<std::uint64_t>(vetor, 40, kUltimoUsavel);
    const std::uint32_t crcDoVetor = crc32(vetor);

    const auto cabecalho = [&](Lba meu, Lba outro, Lba vetorEm) {
        std::vector<std::byte> h(kBps, std::byte{0});
        const char* assinatura = "EFI PART";
        for (std::size_t i = 0; i < 8; ++i) h[i] = static_cast<std::byte>(assinatura[i]);
        escreveLe<std::uint32_t>(h, 8, 0x00010000u);
        escreveLe<std::uint32_t>(h, 12, 92);
        escreveLe<std::uint64_t>(h, 24, meu);
        escreveLe<std::uint64_t>(h, 32, outro);
        escreveLe<std::uint64_t>(h, 40, kPrimeiroUsavel);
        escreveLe<std::uint64_t>(h, 48, kUltimoUsavel);
        for (std::size_t i = 0; i < 16; ++i) h[56 + i] = static_cast<std::byte>(0xA0 + i);
        escreveLe<std::uint64_t>(h, 72, vetorEm);
        escreveLe<std::uint32_t>(h, 80, kEntradas);
        escreveLe<std::uint32_t>(h, 84, kBytesPorEntrada);
        escreveLe<std::uint32_t>(h, 88, crcDoVetor);
        // O CRC do cabecalho cobre os 92 bytes com o proprio campo zerado.
        escreveLe<std::uint32_t>(h, 16, crc32({h.data(), 92}));
        return h;
    };
    const auto primario = cabecalho(1, kCopia, 2);
    const auto copia = cabecalho(kCopia, 1, kVetorDaCopia);
    std::copy(primario.begin(), primario.end(), img.begin() + kBps);
    std::copy(vetor.begin(), vetor.end(), img.begin() + 2 * kBps);
    std::copy(vetor.begin(), vetor.end(),
              img.begin() + static_cast<std::ptrdiff_t>(kVetorDaCopia * kBps));
    std::copy(copia.begin(), copia.end(),
              img.begin() + static_cast<std::ptrdiff_t>(kCopia * kBps));
    return img;
}

std::vector<std::byte> fabricarFat32(RelatoDaImagemFat32* relato) {
    ParametrosDaImagemFat32 p;
    p.tamanhoEmBytes = 40ull * 1024 * 1024;
    return gerarImagemFat32(p, relato);
}

}  // namespace

std::vector<std::byte> fabricarAlvoComDefeito(DefeitoFabricado defeito,
                                              std::string* descricao) {
    std::string onde;
    std::vector<std::byte> img;
    switch (defeito) {
        case DefeitoFabricado::Nenhum: {
            img = fabricarFat32(nullptr);
            onde = "imagem FAT32 intacta";
            break;
        }
        case DefeitoFabricado::CrcDaGpt: {
            img = fabricarGpt();
            // Um bit trocado no campo de CRC do cabecalho primario (LBA 1,
            // deslocamento 16): a copia do fim do disco continua integra.
            img[kBps + 16] ^= std::byte{0x01};
            onde = "GPT: bit 0 do CRC32 do cabecalho primario (LBA 1, deslocamento 16) "
                   "invertido; a copia de seguranca esta integra";
            break;
        }
        case DefeitoFabricado::AssinaturaDoMbr: {
            img = fabricarFat32(nullptr);
            img[510] = std::byte{0};
            img[511] = std::byte{0};
            onde = "MBR: 0x55AA do setor 0 (deslocamento 510) zerado";
            break;
        }
        case DefeitoFabricado::AssinaturaDoVolume: {
            RelatoDaImagemFat32 relato;
            img = fabricarFat32(&relato);
            const std::size_t off =
                static_cast<std::size_t>(relato.primeiroSetorDaParticao) * kBps;
            img[off + 510] = std::byte{0};
            img[off + 511] = std::byte{0};
            onde = "FAT32: 0x55AA do setor de boot do volume (LBA " +
                   std::to_string(relato.primeiroSetorDaParticao) + ") zerado";
            break;
        }
        case DefeitoFabricado::FixupDoMft: {
            auto vol = ntfs::fabricarVolumeNtfsDeTeste();
            img = std::move(vol.imagem);
            // Um registro de arquivo comum, nao um metadado: o volume continua
            // montavel e o defeito aparece so na leitura daquele registro.
            const std::uint64_t reg = vol.registroPorNome.at("grande.bin");
            const std::size_t off = static_cast<std::size_t>(
                vol.lcnDoMft * vol.bytesPorCluster + reg * vol.bytesPorRegistroMft);
            estragarFimDoSetor(img, off + kBps);
            onde = "NTFS: fim do setor 1 do registro MFT " + std::to_string(reg) +
                   " (grande.bin), LBA " + std::to_string((off + kBps) / kBps);
            break;
        }
        case DefeitoFabricado::FixupDoIndx: {
            auto vol = ntfs::fabricarVolumeNtfsDeTeste();
            img = std::move(vol.imagem);
            // O bloco INDX e localizado pela assinatura, nao por um numero de
            // cluster copiado da fabrica.
            std::size_t off = img.size();
            for (std::size_t c = 0; c + 4 <= img.size(); c += vol.bytesPorCluster) {
                if (img[c] == std::byte{'I'} && img[c + 1] == std::byte{'N'} &&
                    img[c + 2] == std::byte{'D'} && img[c + 3] == std::byte{'X'}) {
                    off = c;
                    break;
                }
            }
            if (off == img.size()) {
                throw ErroDeEstrutura("fabrica: o volume NTFS nao tem bloco INDX");
            }
            estragarFimDoSetor(img, off + kBps);
            onde = "NTFS: fim do setor 1 do bloco INDX da raiz, LBA " +
                   std::to_string((off + kBps) / kBps);
            break;
        }
    }
    if (descricao != nullptr) *descricao = onde;
    return img;
}

}  // namespace disco
