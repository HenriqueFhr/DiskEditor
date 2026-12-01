// ---------------------------------------------------------------------------
// tests/teste_gpt.cpp  -  a GUID Partition Table, fabricada byte a byte
//
// A GPT e a estrutura em que mais coisa pode dar errado silenciosamente, e por
// isso os testes a montam inteira aqui: MBR protetor no setor 0, cabecalho
// primario no LBA 1, vetor de 128 entradas a partir do LBA 2, vetor da copia
// de seguranca pouco antes do fim e cabecalho da copia no ultimo setor.
//
// O CRC32 das estruturas e calculado pelo PROPRIO teste, com `disco::crc32`,
// usando a regra da especificacao: o CRC do cabecalho cobre os `tamanho` bytes
// declarados COM O CAMPO DE CRC ZERADO. Fabricar a estrutura assim e o unico
// jeito de provar que o decodificador segue a mesma regra - se ele esquecer de
// zerar o campo, nenhum dos CRC confere e os casos falham.
//
// Os casos de corrupcao (CRC do cabecalho, CRC do vetor, copia divergente)
// existem para provar a REDUNDANCIA: e ela, e nao o CRC em si, a vantagem da
// GPT sobre o MBR.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "disco/nucleo/bytes.hpp"
#include "disco/particao/tabela_particoes.hpp"
#include "prova.hpp"

namespace {

constexpr std::size_t kBps = 512;

// Geometria da imagem de teste: 2048 setores (1 MiB).
constexpr std::uint64_t kTotalDeSetores = 2048;
constexpr disco::Lba kLbaCabecalhoPrimario = 1;
constexpr disco::Lba kLbaEntradasPrimarias = 2;
constexpr std::uint32_t kEntradas = 128;
constexpr std::uint32_t kBytesPorEntrada = 128;
constexpr std::size_t kBytesDoVetor = kEntradas * kBytesPorEntrada;   // 16 KiB
constexpr std::uint64_t kSetoresDoVetor = kBytesDoVetor / kBps;       // 32
constexpr disco::Lba kLbaCabecalhoDaCopia = kTotalDeSetores - 1;      // 2047
constexpr disco::Lba kLbaEntradasDaCopia = kLbaCabecalhoDaCopia - kSetoresDoVetor;
constexpr disco::Lba kPrimeiroUsavel = kLbaEntradasPrimarias + kSetoresDoVetor;  // 34
constexpr disco::Lba kUltimoUsavel = kLbaEntradasDaCopia - 1;                    // 2014

const char* const kGuidEfi = "C12A7328-F81F-11D2-BA4B-00A0C93EC93B";
const char* const kGuidDadosWindows = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7";
const char* const kGuidDoDisco = "1A2B3C4D-5E6F-4071-8293-A4B5C6D7E8F9";
const char* const kGuidUnico1 = "11111111-2222-4333-8444-555555555555";
const char* const kGuidUnico2 = "66666666-7777-4888-8999-AAAAAAAAAAAA";

/// Uma imagem inteira em memoria, montada deslocamento por deslocamento.
class Imagem {
public:
    explicit Imagem(std::uint64_t setores)
        : bytes_(static_cast<std::size_t>(setores) * kBps, std::byte{0}) {}

    [[nodiscard]] std::span<std::byte> setor(disco::Lba lba, std::uint64_t quantos = 1) {
        return {bytes_.data() + static_cast<std::size_t>(lba) * kBps,
                static_cast<std::size_t>(quantos) * kBps};
    }
    [[nodiscard]] std::string gravar(const char* nome) const {
        const std::string caminho =
            prova::caminhoTemporario(nome);
        std::ofstream saida(caminho, std::ios::binary | std::ios::trunc);
        saida.write(reinterpret_cast<const char*>(bytes_.data()),
                    static_cast<std::streamsize>(bytes_.size()));
        return caminho;
    }

private:
    std::vector<std::byte> bytes_;
};

std::uint8_t hexDoChar(char c) {
    if (c >= '0' && c <= '9') return static_cast<std::uint8_t>(c - '0');
    if (c >= 'A' && c <= 'F') return static_cast<std::uint8_t>(c - 'A' + 10);
    return static_cast<std::uint8_t>(c - 'a' + 10);
}

/// Escreve um GUID no formato MISTO da especificacao UEFI: os tres primeiros
/// campos em little-endian, os dois ultimos em big-endian. Esta funcao e o
/// inverso exato de `Guid::texto()`, e e de proposito que ela nao reaproveita
/// o codigo do programa: se os dois estiverem errados do mesmo jeito, o teste
/// nao provaria nada.
void escreverGuid(std::span<std::byte> buf, std::size_t off, const char* texto) {
    std::uint8_t b[16]{};
    std::size_t n = 0;
    for (const char* p = texto; *p != '\0'; ++p) {
        if (*p == '-') continue;
        const std::uint8_t alto = hexDoChar(*p);
        ++p;
        const std::uint8_t baixo = hexDoChar(*p);
        b[n++] = static_cast<std::uint8_t>((alto << 4) | baixo);
    }
    // b[] esta na ordem de LEITURA do texto; o disco quer os tres primeiros
    // campos invertidos.
    const std::uint8_t octetos[16] = {b[3],  b[2],  b[1],  b[0], b[5],  b[4],
                                      b[7],  b[6],  b[8],  b[9], b[10], b[11],
                                      b[12], b[13], b[14], b[15]};
    for (std::size_t i = 0; i < 16; ++i) {
        buf[off + i] = static_cast<std::byte>(octetos[i]);
    }
}

/// Nome da particao em UTF-16LE, 36 unidades de 16 bits (72 bytes).
void escreverNomeUtf16(std::span<std::byte> buf, std::size_t off,
                       const std::vector<std::uint16_t>& unidades) {
    for (std::size_t i = 0; i < 36; ++i) {
        const std::uint16_t u = i < unidades.size() ? unidades[i] : 0;
        disco::escreveLe<std::uint16_t>(buf, off + i * 2, u);
    }
}

std::vector<std::uint16_t> paraUtf16(const char* ascii) {
    std::vector<std::uint16_t> u;
    for (const char* p = ascii; *p != '\0'; ++p) {
        u.push_back(static_cast<std::uint16_t>(static_cast<unsigned char>(*p)));
    }
    return u;
}

struct EntradaDeTeste {
    const char* tipo{nullptr};
    const char* unico{nullptr};
    disco::Lba primeiro{0};
    disco::Lba ultimo{0};
    std::uint64_t atributos{0};
    std::vector<std::uint16_t> nome;
};

void escreverEntradaGpt(std::span<std::byte> vetor, std::uint32_t indice,
                        const EntradaDeTeste& e) {
    const std::size_t base = static_cast<std::size_t>(indice) * kBytesPorEntrada;
    if (e.tipo != nullptr) escreverGuid(vetor, base + 0, e.tipo);
    if (e.unico != nullptr) escreverGuid(vetor, base + 16, e.unico);
    disco::escreveLe<std::uint64_t>(vetor, base + 32, e.primeiro);
    disco::escreveLe<std::uint64_t>(vetor, base + 40, e.ultimo);
    disco::escreveLe<std::uint64_t>(vetor, base + 48, e.atributos);
    escreverNomeUtf16(vetor, base + 56, e.nome);
}

/// Monta o vetor de 128 entradas padrao dos testes: uma EFI System, uma
/// Microsoft basic data com os atributos de somente leitura e oculta, e uma
/// terceira entrada com GUID DE TIPO NULO - que e slot vazio, nao particao,
/// mesmo tendo LBA preenchido.
std::vector<std::byte> vetorDeEntradasPadrao() {
    std::vector<std::byte> v(kBytesDoVetor, std::byte{0});

    EntradaDeTeste efi;
    efi.tipo = kGuidEfi;
    efi.unico = kGuidUnico1;
    efi.primeiro = 34;
    efi.ultimo = 1057;
    efi.nome = paraUtf16("Sistema EFI");
    escreverEntradaGpt(v, 0, efi);

    EntradaDeTeste dados;
    dados.tipo = kGuidDadosWindows;
    dados.unico = kGuidUnico2;
    dados.primeiro = 1058;
    dados.ultimo = 2014;
    // bit 60 = somente leitura; bit 62 = oculta.
    dados.atributos = (1ULL << 60) | (1ULL << 62);
    dados.nome = paraUtf16("Dados");
    dados.nome.push_back(0x00E7);   // 'c' cedilha: prova a conversao UTF-16 -> UTF-8
    dados.nome.push_back(0x00E3);   // 'a' com til
    dados.nome.push_back('o');
    escreverEntradaGpt(v, 1, dados);

    // Slot com tipo nulo mas LBA preenchido: nao pode virar particao.
    EntradaDeTeste fantasma;
    fantasma.primeiro = 500;
    fantasma.ultimo = 600;
    fantasma.nome = paraUtf16("nao existe");
    escreverEntradaGpt(v, 2, fantasma);

    return v;
}

struct ParametrosDoCabecalho {
    disco::Lba meuLba{0};
    disco::Lba alternativo{0};
    disco::Lba lbaDasEntradas{0};
    std::uint32_t crcDasEntradas{0};
};

/// Escreve um cabecalho GPT completo e coerente no setor dado, calculando o
/// CRC32 sobre os 92 bytes declarados COM O CAMPO DE CRC ZERADO.
void escreverCabecalhoGpt(std::span<std::byte> setor, const ParametrosDoCabecalho& p) {
    std::fill(setor.begin(), setor.end(), std::byte{0});
    const char assinatura[8] = {'E', 'F', 'I', ' ', 'P', 'A', 'R', 'T'};
    for (std::size_t i = 0; i < 8; ++i) {
        setor[i] = static_cast<std::byte>(assinatura[i]);
    }
    disco::escreveLe<std::uint32_t>(setor, 8, 0x00010000u);   // revisao 1.0
    disco::escreveLe<std::uint32_t>(setor, 12, 92u);          // tamanho do cabecalho
    disco::escreveLe<std::uint32_t>(setor, 16, 0u);           // CRC: zerado para o calculo
    disco::escreveLe<std::uint32_t>(setor, 20, 0u);           // reservado
    disco::escreveLe<std::uint64_t>(setor, 24, p.meuLba);
    disco::escreveLe<std::uint64_t>(setor, 32, p.alternativo);
    disco::escreveLe<std::uint64_t>(setor, 40, kPrimeiroUsavel);
    disco::escreveLe<std::uint64_t>(setor, 48, kUltimoUsavel);
    escreverGuid(setor, 56, kGuidDoDisco);
    disco::escreveLe<std::uint64_t>(setor, 72, p.lbaDasEntradas);
    disco::escreveLe<std::uint32_t>(setor, 80, kEntradas);
    disco::escreveLe<std::uint32_t>(setor, 84, kBytesPorEntrada);
    disco::escreveLe<std::uint32_t>(setor, 88, p.crcDasEntradas);

    const std::uint32_t crc = disco::crc32(setor.subspan(0, 92));
    disco::escreveLe<std::uint32_t>(setor, 16, crc);
}

void escreverMbrProtetor(std::span<std::byte> setor) {
    const std::size_t base = 446;
    disco::escreveLe<std::uint8_t>(setor, base + 0, 0x00);
    setor[base + 1] = std::byte{0x00};
    setor[base + 2] = std::byte{0x02};
    setor[base + 3] = std::byte{0x00};
    disco::escreveLe<std::uint8_t>(setor, base + 4, 0xEE);
    setor[base + 5] = std::byte{0xFE};
    setor[base + 6] = std::byte{0xFF};
    setor[base + 7] = std::byte{0xFF};
    disco::escreveLe<std::uint32_t>(setor, base + 8, 1u);
    disco::escreveLe<std::uint32_t>(setor, base + 12,
                                    static_cast<std::uint32_t>(kTotalDeSetores - 1));
    setor[510] = std::byte{0x55};
    setor[511] = std::byte{0xAA};
}

/// Monta a imagem GPT inteira: MBR protetor (opcional), cabecalho e vetor
/// primarios, vetor e cabecalho da copia de seguranca.
Imagem montarImagemGpt(bool comMbrProtetor,
                       const std::vector<std::byte>& entradasPrimarias,
                       const std::vector<std::byte>& entradasDaCopia) {
    Imagem img(kTotalDeSetores);
    if (comMbrProtetor) escreverMbrProtetor(img.setor(0));

    auto destinoPrim = img.setor(kLbaEntradasPrimarias, kSetoresDoVetor);
    std::copy(entradasPrimarias.begin(), entradasPrimarias.end(), destinoPrim.begin());
    auto destinoCopia = img.setor(kLbaEntradasDaCopia, kSetoresDoVetor);
    std::copy(entradasDaCopia.begin(), entradasDaCopia.end(), destinoCopia.begin());

    escreverCabecalhoGpt(img.setor(kLbaCabecalhoPrimario),
                         {kLbaCabecalhoPrimario, kLbaCabecalhoDaCopia,
                          kLbaEntradasPrimarias, disco::crc32(entradasPrimarias)});
    escreverCabecalhoGpt(img.setor(kLbaCabecalhoDaCopia),
                         {kLbaCabecalhoDaCopia, kLbaCabecalhoPrimario,
                          kLbaEntradasDaCopia, disco::crc32(entradasDaCopia)});
    return img;
}

Imagem montarImagemGpt(bool comMbrProtetor) {
    const auto v = vetorDeEntradasPadrao();
    return montarImagemGpt(comMbrProtetor, v, v);
}

bool temAchadoCom(const disco::TabelaDeParticoes& t, const std::string& trecho) {
    return std::any_of(t.achados.begin(), t.achados.end(),
                       [&](const disco::AchadoDaTabela& a) {
                           return a.mensagem.find(trecho) != std::string::npos;
                       });
}

// ------------------------------------------------- setores de boot fabricados

/// Imagem de um volume com o setor de boot do NTFS: a assinatura esta no campo
/// OEM, no deslocamento 3, e e ela que vale - nao o byte de tipo do MBR.
std::string imagemNtfs() {
    Imagem img(16);
    auto s = img.setor(0);
    s[0] = std::byte{0xEB};
    s[1] = std::byte{0x52};
    s[2] = std::byte{0x90};
    const char oem[8] = {'N', 'T', 'F', 'S', ' ', ' ', ' ', ' '};
    for (std::size_t i = 0; i < 8; ++i) s[3 + i] = static_cast<std::byte>(oem[i]);
    disco::escreveLe<std::uint16_t>(s, 11, 512);
    disco::escreveLe<std::uint8_t>(s, 13, 8);
    s[510] = std::byte{0x55};
    s[511] = std::byte{0xAA};
    return img.gravar("diskeditor_teste_gpt_ntfs.img");
}

/// BPB de FAT32: a marca da familia e BPB_FATSz16 == 0 com BPB_FATSz32 != 0.
std::string imagemFat32() {
    Imagem img(16);
    auto s = img.setor(0);
    s[0] = std::byte{0xEB};
    s[1] = std::byte{0x58};
    s[2] = std::byte{0x90};
    const char oem[8] = {'M', 'S', 'D', 'O', 'S', '5', '.', '0'};
    for (std::size_t i = 0; i < 8; ++i) s[3 + i] = static_cast<std::byte>(oem[i]);
    disco::escreveLe<std::uint16_t>(s, 11, 512);     // BPB_BytsPerSec
    disco::escreveLe<std::uint8_t>(s, 13, 8);        // BPB_SecPerClus
    disco::escreveLe<std::uint16_t>(s, 14, 32);      // BPB_RsvdSecCnt
    disco::escreveLe<std::uint8_t>(s, 16, 2);        // BPB_NumFATs
    disco::escreveLe<std::uint16_t>(s, 17, 0);       // BPB_RootEntCnt (zero na FAT32)
    disco::escreveLe<std::uint16_t>(s, 19, 0);       // BPB_TotSec16
    disco::escreveLe<std::uint16_t>(s, 22, 0);       // BPB_FATSz16 = 0
    disco::escreveLe<std::uint32_t>(s, 32, 262144);  // BPB_TotSec32
    disco::escreveLe<std::uint32_t>(s, 36, 2048);    // BPB_FATSz32 != 0
    s[510] = std::byte{0x55};
    s[511] = std::byte{0xAA};
    return img.gravar("diskeditor_teste_gpt_fat32.img");
}

/// BPB de FAT16: BPB_FATSz16 != 0 e contagem de clusters na faixa da FAT16.
std::string imagemFat16() {
    Imagem img(16);
    auto s = img.setor(0);
    disco::escreveLe<std::uint16_t>(s, 11, 512);
    disco::escreveLe<std::uint8_t>(s, 13, 4);
    disco::escreveLe<std::uint16_t>(s, 14, 1);
    disco::escreveLe<std::uint8_t>(s, 16, 2);
    disco::escreveLe<std::uint16_t>(s, 17, 512);     // raiz de tamanho fixo
    disco::escreveLe<std::uint16_t>(s, 19, 0);
    disco::escreveLe<std::uint16_t>(s, 22, 200);     // BPB_FATSz16 != 0
    disco::escreveLe<std::uint32_t>(s, 32, 40000);
    s[510] = std::byte{0x55};
    s[511] = std::byte{0xAA};
    return img.gravar("diskeditor_teste_gpt_fat16.img");
}

/// Superbloco do ext2/3/4: fica no deslocamento 1024 do VOLUME (os primeiros
/// 1024 bytes sao reservados ao codigo de boot) e a magica 0xEF53 esta no
/// deslocamento 56 dele, isto e, em 1080.
std::string imagemExt4() {
    Imagem img(16);
    auto bloco = img.setor(0, 16);
    disco::escreveLe<std::uint32_t>(bloco, 1024 + 0, 1024);    // s_inodes_count
    disco::escreveLe<std::uint16_t>(bloco, 1024 + 56, 0xEF53); // s_magic
    return img.gravar("diskeditor_teste_gpt_ext4.img");
}

}  // namespace

int main() {
    const std::string gptBoa = montarImagemGpt(true).gravar("diskeditor_teste_gpt_boa.img");
    const std::string gptSemProtetor =
        montarImagemGpt(false).gravar("diskeditor_teste_gpt_sem_protetor.img");

    PROVA("GPT valida decodifica cabecalho, CRC, nomes e atributos") {
        auto dev = disco::abrirImagem(gptBoa, false);
        const auto t = disco::lerGpt(*dev);

        CONFERE_IGUAL(t.formato, disco::FormatoDeParticionamento::Gpt);
        CONFERE(t.gpt.has_value());
        if (!t.gpt) continue;
        const auto& g = *t.gpt;

        CONFERE(g.assinaturaValida);                 // "EFI PART"
        CONFERE(g.crcDoCabecalhoConfere);            // o campo zerado no calculo
        CONFERE_IGUAL(g.crcDoCabecalhoLido, g.crcDoCabecalhoCalculado);
        CONFERE(g.crcDasEntradasConfere);
        CONFERE_IGUAL(g.crcDasEntradasLido, g.crcDasEntradasCalculado);
        CONFERE_IGUAL(g.revisao, 0x00010000u);
        CONFERE_IGUAL(g.tamanhoDoCabecalho, 92u);
        CONFERE_IGUAL(g.entradasReservadas, 128u);
        CONFERE_IGUAL(g.bytesPorEntrada, 128u);
        CONFERE_IGUAL(g.primeiroSetorUsavel, kPrimeiroUsavel);
        CONFERE_IGUAL(g.ultimoSetorUsavel, kUltimoUsavel);
        CONFERE_IGUAL(g.guidDoDisco.texto(), std::string{kGuidDoDisco});
        CONFERE(g.copiaDeSegurancaPresente);
        CONFERE(g.copiaDeSegurancaConfere);
        CONFERE_IGUAL(g.lbaDaCopia, kLbaCabecalhoDaCopia);

        // A entrada com GUID de tipo nulo nao entra na lista.
        CONFERE_IGUAL(t.particoes.size(), std::size_t{2});
        if (t.particoes.size() != 2) continue;

        const auto& efi = t.particoes[0];
        CONFERE_IGUAL(efi.numero, 1);
        CONFERE_IGUAL(efi.primeiroSetor, disco::Lba{34});
        CONFERE_IGUAL(efi.ultimoSetor, disco::Lba{1057});
        CONFERE_IGUAL(efi.quantidadeDeSetores, std::uint64_t{1024});
        CONFERE_IGUAL(efi.nome, std::string{"Sistema EFI"});
        CONFERE_IGUAL(efi.tipoGuid.texto(), std::string{kGuidEfi});
        CONFERE_IGUAL(efi.guidUnico.texto(), std::string{kGuidUnico1});
        CONFERE_IGUAL(efi.tipoLegivel, std::string{"EFI System"});
        CONFERE(!efi.somenteLeituraPorAtributo);
        CONFERE(!efi.ocultaPorAtributo);

        const auto& dados = t.particoes[1];
        CONFERE_IGUAL(dados.numero, 2);
        CONFERE_IGUAL(dados.primeiroSetor, disco::Lba{1058});
        CONFERE_IGUAL(dados.ultimoSetor, disco::Lba{2014});
        CONFERE_IGUAL(dados.quantidadeDeSetores, std::uint64_t{957});
        // "Dados" + c-cedilha + a-til + 'o', em UTF-8.
        CONFERE_IGUAL(dados.nome, std::string{"Dados\xC3\xA7\xC3\xA3o"});
        CONFERE_IGUAL(dados.tipoLegivel, std::string{"Microsoft basic data"});
        CONFERE(dados.somenteLeituraPorAtributo);    // bit 60
        CONFERE(dados.ocultaPorAtributo);            // bit 62
        CONFERE_IGUAL(dados.atributosGpt, (1ULL << 60) | (1ULL << 62));
    }

    PROVA("nome de particao gravado em ASCII (fora da especificacao) e reconhecido") {
        // A particao de recuperacao do fabricante, no disco deste PC
        // (01/12/2026): "Recovery Data" gravado um byte por caractere no
        // campo UTF-16LE. Lido pela especificacao, vira caracteres chineses.
        auto v = vetorDeEntradasPadrao();
        const char ascii[] = "Recovery Data";
        const std::size_t base = 1 * kBytesPorEntrada + 56;
        for (std::size_t k = 0; k < 72; ++k) v[base + k] = std::byte{0};
        for (std::size_t k = 0; k + 1 < sizeof ascii; ++k) {
            v[base + k] = static_cast<std::byte>(static_cast<unsigned char>(ascii[k]));
        }
        auto img = montarImagemGpt(true, v, v);
        const auto caminho = img.gravar("diskeditor_teste_gpt_ascii.img");
        auto dev = disco::abrirImagem(caminho, false);
        const auto t = disco::lerGpt(*dev);
        CONFERE_IGUAL(t.particoes.size(), std::size_t{2});
        if (t.particoes.size() == 2) {
            CONFERE(t.particoes[1].nome.rfind("Recovery Data", 0) == 0);
            CONFERE(t.particoes[0].nome == "Sistema EFI");   // UTF-16 de verdade: intacto
        }
        bool avisou = false;
        for (const auto& a : t.achados) {
            if (a.mensagem.find("ASCII") != std::string::npos) avisou = true;
        }
        CONFERE(avisou);
        std::error_code erro;
        std::filesystem::remove(caminho, erro);
    }

    PROVA("CRC do cabecalho primario corrompido usa a copia de seguranca") {
        auto img = montarImagemGpt(true);
        // Corrompe SO o campo de CRC do cabecalho primario: todo o resto
        // continua coerente, de modo que a falha seja mesmo de CRC.
        disco::escreveLe<std::uint32_t>(img.setor(kLbaCabecalhoPrimario), 16, 0xBADC0DEu);
        const auto caminho = img.gravar("diskeditor_teste_gpt_crc_cab.img");

        auto dev = disco::abrirImagem(caminho, false);
        const auto t = disco::lerGpt(*dev);

        CONFERE(t.gpt.has_value());
        if (!t.gpt) continue;
        CONFERE(!t.gpt->crcDoCabecalhoConfere);
        CONFERE_IGUAL(t.gpt->crcDoCabecalhoLido, 0xBADC0DEu);
        CONFERE(t.gpt->crcDoCabecalhoLido != t.gpt->crcDoCabecalhoCalculado);
        CONFERE(temAchadoCom(t, "CRC32 do cabecalho primario da GPT NAO confere"));
        CONFERE(temAchadoCom(t, "COPIA DE SEGURANCA"));
        // A copia e boa: as particoes continuam todas la.
        CONFERE_IGUAL(t.formato, disco::FormatoDeParticionamento::Gpt);
        CONFERE_IGUAL(t.particoes.size(), std::size_t{2});
        CONFERE(t.gpt->copiaDeSegurancaPresente);
        CONFERE(t.gpt->copiaDeSegurancaConfere);
    }

    PROVA("CRC do vetor de entradas primario corrompido e relatado") {
        auto img = montarImagemGpt(true);
        // Um byte alterado no vetor primario: o CRC guardado no cabecalho
        // passa a discordar do conteudo.
        auto vetor = img.setor(kLbaEntradasPrimarias, kSetoresDoVetor);
        vetor[40] = static_cast<std::byte>(std::to_integer<unsigned>(vetor[40]) ^ 0xFFu);
        const auto caminho = img.gravar("diskeditor_teste_gpt_crc_vetor.img");

        auto dev = disco::abrirImagem(caminho, false);
        const auto t = disco::lerGpt(*dev);

        CONFERE(t.gpt.has_value());
        if (!t.gpt) continue;
        CONFERE(!t.gpt->crcDasEntradasConfere);
        CONFERE(temAchadoCom(t, "CRC32 do vetor de entradas da GPT primaria NAO confere"));
        // Com a primaria ruim e a copia boa, as particoes vem da copia.
        CONFERE(temAchadoCom(t, "COPIA DE SEGURANCA"));
        CONFERE_IGUAL(t.particoes.size(), std::size_t{2});
        CONFERE(!t.gpt->copiaDeSegurancaConfere);   // os vetores diferem
    }

    PROVA("copia de seguranca divergente da primaria e relatada") {
        // A copia e alterada E o cabecalho dela e recalculado: ela fica
        // internamente coerente, mas DIFERENTE da primaria. Esse e o caso em
        // que uma das duas esta apenas desatualizada.
        auto entradasDaCopia = vetorDeEntradasPadrao();
        disco::escreveLe<std::uint64_t>(entradasDaCopia, kBytesPorEntrada + 40, 1900);
        auto img = montarImagemGpt(true, vetorDeEntradasPadrao(), entradasDaCopia);
        const auto caminho = img.gravar("diskeditor_teste_gpt_copia_diverge.img");

        auto dev = disco::abrirImagem(caminho, false);
        const auto t = disco::lerGpt(*dev);

        CONFERE(t.gpt.has_value());
        if (!t.gpt) continue;
        CONFERE(t.gpt->crcDoCabecalhoConfere);
        CONFERE(t.gpt->crcDasEntradasConfere);
        CONFERE(t.gpt->copiaDeSegurancaPresente);
        CONFERE(!t.gpt->copiaDeSegurancaConfere);
        CONFERE(temAchadoCom(t, "DIFERE do da primaria"));
        // A primaria confere, logo e ela que vale.
        CONFERE_IGUAL(t.particoes.size(), std::size_t{2});
        CONFERE_IGUAL(t.particoes[1].ultimoSetor, disco::Lba{2014});
    }

    PROVA("GPT sem copia de seguranca legivel relata a perda da redundancia") {
        auto img = montarImagemGpt(true);
        std::fill(img.setor(kLbaCabecalhoDaCopia).begin(),
                  img.setor(kLbaCabecalhoDaCopia).end(), std::byte{0});
        const auto caminho = img.gravar("diskeditor_teste_gpt_sem_copia.img");

        auto dev = disco::abrirImagem(caminho, false);
        const auto t = disco::lerGpt(*dev);
        CONFERE(t.gpt.has_value());
        if (!t.gpt) continue;
        CONFERE(!t.gpt->copiaDeSegurancaPresente);
        CONFERE(temAchadoCom(t, "nao ha copia de seguranca da GPT"));
        CONFERE_IGUAL(t.formato, disco::FormatoDeParticionamento::Gpt);
        CONFERE_IGUAL(t.particoes.size(), std::size_t{2});
    }

    PROVA("sem assinatura EFI PART no LBA 1 nao ha GPT e nada lanca") {
        auto img = montarImagemGpt(true);
        auto cab = img.setor(kLbaCabecalhoPrimario);
        std::fill(cab.begin(), cab.end(), std::byte{0});
        auto copia = img.setor(kLbaCabecalhoDaCopia);
        std::fill(copia.begin(), copia.end(), std::byte{0});
        const auto caminho = img.gravar("diskeditor_teste_gpt_nenhuma.img");

        auto dev = disco::abrirImagem(caminho, false);
        disco::TabelaDeParticoes t;
        try {
            t = disco::lerGpt(*dev);
        } catch (const std::exception& e) {
            prova::falhar(__FILE__, __LINE__,
                          std::string("lerGpt lancou sem GPT: ") + e.what());
        }
        CONFERE_IGUAL(t.formato, disco::FormatoDeParticionamento::Nenhum);
        CONFERE(t.particoes.empty());
        CONFERE(t.gpt.has_value());
        CONFERE(t.gpt && !t.gpt->assinaturaValida);
        CONFERE(temAchadoCom(t, "assinatura \"EFI PART\" ausente"));
    }

    PROVA("formato e GptComMbrProtetor quando ha 0xEE no setor 0 e GPT valida") {
        auto dev = disco::abrirImagem(gptBoa, false);
        const auto t = disco::lerTabelaDeParticoes(*dev);
        CONFERE_IGUAL(t.formato, disco::FormatoDeParticionamento::GptComMbrProtetor);
        CONFERE(t.temMbrProtetor);
        CONFERE(t.assinaturaMbrValida);
        CONFERE_IGUAL(t.particoes.size(), std::size_t{2});
        CONFERE_IGUAL(t.codigoDeInicializacao.size(), std::size_t{440});
        CONFERE_IGUAL(std::string{disco::nomeDoFormato(t.formato)},
                      std::string{"GPT (com MBR protetor)"});
    }

    PROVA("GPT valida sem MBR protetor e formato Gpt, com aviso") {
        auto dev = disco::abrirImagem(gptSemProtetor, false);
        const auto t = disco::lerTabelaDeParticoes(*dev);
        CONFERE_IGUAL(t.formato, disco::FormatoDeParticionamento::Gpt);
        CONFERE(!t.temMbrProtetor);
        CONFERE(temAchadoCom(t, "nao traz o MBR protetor"));
    }

    PROVA("as faixas do particionamento protegem MBR, cabecalho, entradas e copia da GPT") {
        // A lista que a GUI e a CLI aplicam antes de qualquer escrita. Num disco
        // GPT: o setor 0, o LBA 1, os 32 setores de entradas e os 33 do fim.
        auto dev = disco::abrirImagem(gptBoa, false);
        const auto t = disco::lerTabelaDeParticoes(*dev);
        const auto faixas = disco::faixasDoParticionamento(t, kTotalDeSetores);
        CONFERE_IGUAL(faixas.size(), std::size_t{4});
        if (faixas.size() == 4) {
            CONFERE_IGUAL(faixas[0].primeiroSetor, disco::Lba{0});
            CONFERE_IGUAL(faixas[1].primeiroSetor, disco::Lba{1});
            CONFERE_IGUAL(faixas[2].primeiroSetor, disco::Lba{2});
            CONFERE_IGUAL(faixas[2].quantidadeDeSetores, std::uint64_t{32});
            CONFERE_IGUAL(faixas[3].primeiroSetor, disco::Lba{kTotalDeSetores - 33});
            CONFERE_IGUAL(faixas[3].quantidadeDeSetores, std::uint64_t{33});
        }
        // Todas negam a escrita e permitem a leitura: o editor precisa mostrar.
        for (const auto& f : faixas) {
            CONFERE(!f.escritaPermitida);
            CONFERE(f.leituraPermitida);
        }
        // Sem GPT, so o setor 0 entra.
        disco::TabelaDeParticoes soMbr;
        const auto doMbr = disco::faixasDoParticionamento(soMbr, kTotalDeSetores);
        CONFERE_IGUAL(doMbr.size(), std::size_t{1});
        if (!doMbr.empty()) CONFERE_IGUAL(doMbr[0].primeiroSetor, disco::Lba{0});
    }

    PROVA("as lacunas da GPT cobrem o inicio e o fim reservados") {
        auto dev = disco::abrirImagem(gptBoa, false);
        const auto t = disco::lerGpt(*dev);
        CONFERE_IGUAL(t.lacunas.size(), std::size_t{2});
        if (t.lacunas.size() == 2) {
            CONFERE_IGUAL(t.lacunas[0].primeiroSetor, disco::Lba{0});
            CONFERE_IGUAL(t.lacunas[0].quantidadeDeSetores, std::uint64_t{34});
            CONFERE_IGUAL(t.lacunas[1].primeiroSetor, disco::Lba{2015});
            CONFERE_IGUAL(t.lacunas[1].quantidadeDeSetores, std::uint64_t{33});
            CONFERE_IGUAL(t.lacunas[1].motivo, std::string{"folga final"});
        }
        CONFERE_IGUAL(t.setoresOcupadosPorParticoes(), std::uint64_t{1024 + 957});
        CONFERE_IGUAL(t.setoresOcupadosPorParticoes() + t.setoresEmLacunas(),
                      kTotalDeSetores);
    }

    PROVA("nomeDoTipoGpt reconhece EFI System e Microsoft basic data") {
        std::vector<std::byte> buf(16);
        escreverGuid(buf, 0, kGuidEfi);
        CONFERE_IGUAL(disco::nomeDoTipoGpt(disco::Guid::ler(buf, 0)),
                      std::string{"EFI System"});
        escreverGuid(buf, 0, kGuidDadosWindows);
        CONFERE_IGUAL(disco::nomeDoTipoGpt(disco::Guid::ler(buf, 0)),
                      std::string{"Microsoft basic data"});
        escreverGuid(buf, 0, "0FC63DAF-8483-4772-8E79-3D69D8477DE4");
        CONFERE_IGUAL(disco::nomeDoTipoGpt(disco::Guid::ler(buf, 0)),
                      std::string{"Linux filesystem"});
        escreverGuid(buf, 0, "DE94BBA4-06D1-4D40-A16A-BFD50179D6AC");
        CONFERE_IGUAL(disco::nomeDoTipoGpt(disco::Guid::ler(buf, 0)),
                      std::string{"Windows Recovery Environment"});
        // Um GUID desconhecido devolve o proprio GUID: e a unica pista que resta.
        escreverGuid(buf, 0, "ABCDEF01-2345-6789-ABCD-EF0123456789");
        CONFERE_IGUAL(disco::nomeDoTipoGpt(disco::Guid::ler(buf, 0)),
                      std::string{"Desconhecido (ABCDEF01-2345-6789-ABCD-EF0123456789)"});
    }

    PROVA("entradas incoerentes da GPT sao relatadas sem derrubar a leitura") {
        auto entradas = vetorDeEntradasPadrao();
        // Entrada 3: ultimo LBA menor que o primeiro.
        EntradaDeTeste invertida;
        invertida.tipo = kGuidDadosWindows;
        invertida.unico = kGuidUnico1;
        invertida.primeiro = 900;
        invertida.ultimo = 800;
        invertida.nome = paraUtf16("invertida");
        escreverEntradaGpt(entradas, 3, invertida);
        // Entrada 4: comeca antes do primeiro setor usavel (invadiria o vetor).
        EntradaDeTeste cedoDemais;
        cedoDemais.tipo = kGuidDadosWindows;
        cedoDemais.unico = kGuidUnico2;
        cedoDemais.primeiro = 2;
        cedoDemais.ultimo = 40;
        cedoDemais.nome = paraUtf16("cedo demais");
        escreverEntradaGpt(entradas, 4, cedoDemais);
        // Entrada 5: termina depois do ultimo usavel (invadiria a copia).
        EntradaDeTeste tardeDemais;
        tardeDemais.tipo = kGuidDadosWindows;
        tardeDemais.unico = kGuidUnico2;
        tardeDemais.primeiro = 2000;
        tardeDemais.ultimo = 2046;
        tardeDemais.nome = paraUtf16("tarde demais");
        escreverEntradaGpt(entradas, 5, tardeDemais);

        const auto caminho = montarImagemGpt(true, entradas, entradas)
                                 .gravar("diskeditor_teste_gpt_incoerentes.img");
        auto dev = disco::abrirImagem(caminho, false);
        const auto t = disco::lerGpt(*dev);

        CONFERE_IGUAL(t.formato, disco::FormatoDeParticionamento::Gpt);
        CONFERE_IGUAL(t.particoes.size(), std::size_t{5});
        CONFERE(temAchadoCom(t, "entrada incoerente"));
        CONFERE(temAchadoCom(t, "antes do primeiro setor usavel"));
        CONFERE(temAchadoCom(t, "depois do ultimo setor usavel"));
        // A entrada invertida fica com zero setores: nao se inventa tamanho
        // negativo, e ela nao entra no calculo das lacunas.
        const auto invertidaLida = t.particaoNumero(4);
        CONFERE(invertidaLida && invertidaLida->quantidadeDeSetores == 0);
    }

    PROVA("cabecalho que declara um vetor absurdo nao aloca o disco na memoria") {
        auto img = montarImagemGpt(true);
        auto cab = img.setor(kLbaCabecalhoPrimario);
        // 4 bilhoes de entradas de 128 bytes: um cabecalho corrompido pode
        // dizer isso, e o decodificador nao pode tentar ler tudo.
        disco::escreveLe<std::uint32_t>(cab, 80, 0xFFFFFFFFu);
        disco::escreveLe<std::uint32_t>(cab, 16, 0u);
        disco::escreveLe<std::uint32_t>(cab, 16, disco::crc32(cab.subspan(0, 92)));
        auto copia = img.setor(kLbaCabecalhoDaCopia);
        std::fill(copia.begin(), copia.end(), std::byte{0});
        const auto caminho = img.gravar("diskeditor_teste_gpt_vetor_absurdo.img");

        auto dev = disco::abrirImagem(caminho, false);
        const auto t = disco::lerGpt(*dev);
        CONFERE_IGUAL(t.formato, disco::FormatoDeParticionamento::Nenhum);
        CONFERE(t.particoes.empty());
        CONFERE(temAchadoCom(t, "nao foi possivel ler o vetor de entradas"));
        CONFERE(t.gpt.has_value());
        CONFERE(t.gpt && t.gpt->crcDoCabecalhoConfere);   // o cabecalho em si confere
        CONFERE(t.gpt && !t.gpt->crcDasEntradasConfere);
    }

    PROVA("MBR com particao real e GPT valida e MBR hibrido") {
        auto img = montarImagemGpt(true);
        // Alem do 0xEE, uma entrada de MBR descrevendo a mesma area da GPT.
        auto mbr = img.setor(0);
        const std::size_t base = 446 + 16;
        disco::escreveLe<std::uint8_t>(mbr, base + 4, 0x07);
        disco::escreveLe<std::uint32_t>(mbr, base + 8, 34u);
        disco::escreveLe<std::uint32_t>(mbr, base + 12, 1024u);
        const auto caminho = img.gravar("diskeditor_teste_gpt_hibrido.img");

        auto dev = disco::abrirImagem(caminho, false);
        const auto t = disco::lerTabelaDeParticoes(*dev);
        CONFERE_IGUAL(t.formato, disco::FormatoDeParticionamento::MbrHibrido);
        CONFERE(temAchadoCom(t, "MBR HIBRIDO"));
        CONFERE(t.temMbrProtetor);
        // A GPT foi adotada como verdadeira: as particoes sao as dela.
        CONFERE_IGUAL(t.particoes.size(), std::size_t{2});
        CONFERE(t.gpt.has_value());
    }

    PROVA("MBR protetor sem GPT utilizavel relata a tabela verdadeira ilegivel") {
        auto img = montarImagemGpt(true);
        auto cab = img.setor(kLbaCabecalhoPrimario);
        std::fill(cab.begin(), cab.end(), std::byte{0});
        auto copia = img.setor(kLbaCabecalhoDaCopia);
        std::fill(copia.begin(), copia.end(), std::byte{0});
        const auto caminho = img.gravar("diskeditor_teste_gpt_protetor_orfao.img");

        auto dev = disco::abrirImagem(caminho, false);
        const auto t = disco::lerTabelaDeParticoes(*dev);
        CONFERE(t.temMbrProtetor);
        CONFERE(temAchadoCom(t, "nenhuma GPT utilizavel"));
        CONFERE(t.gpt.has_value());   // a conferencia da tentativa e preservada
        CONFERE_IGUAL(t.formato, disco::FormatoDeParticionamento::Mbr);
    }

    PROVA("palpitarSistemaDeArquivos acerta NTFS pelo campo OEM") {
        const auto caminho = imagemNtfs();
        auto dev = disco::abrirImagem(caminho, false);
        CONFERE_IGUAL(disco::palpitarSistemaDeArquivos(*dev, 0),
                      disco::PalpiteDeSistemaDeArquivos::Ntfs);
        CONFERE_IGUAL(std::string{disco::nomeDoPalpite(
                          disco::PalpiteDeSistemaDeArquivos::Ntfs)},
                      std::string{"NTFS"});
    }

    PROVA("palpitarSistemaDeArquivos acerta FAT32 pelo BPB_FATSz32") {
        const auto caminho = imagemFat32();
        auto dev = disco::abrirImagem(caminho, false);
        CONFERE_IGUAL(disco::palpitarSistemaDeArquivos(*dev, 0),
                      disco::PalpiteDeSistemaDeArquivos::Fat32);
    }

    PROVA("palpitarSistemaDeArquivos separa FAT16 de FAT32 pela contagem de clusters") {
        const auto caminho = imagemFat16();
        auto dev = disco::abrirImagem(caminho, false);
        CONFERE_IGUAL(disco::palpitarSistemaDeArquivos(*dev, 0),
                      disco::PalpiteDeSistemaDeArquivos::Fat16);
    }

    PROVA("palpitarSistemaDeArquivos acerta ext4 pela magica 0xEF53 do superbloco") {
        const auto caminho = imagemExt4();
        auto dev = disco::abrirImagem(caminho, false);
        CONFERE_IGUAL(disco::palpitarSistemaDeArquivos(*dev, 0),
                      disco::PalpiteDeSistemaDeArquivos::Ext2Ext3Ext4);
    }

    PROVA("palpitarSistemaDeArquivos reconhece exFAT e Linux swap") {
        {
            Imagem img(16);
            auto s = img.setor(0);
            const char oem[8] = {'E', 'X', 'F', 'A', 'T', ' ', ' ', ' '};
            for (std::size_t i = 0; i < 8; ++i) s[3 + i] = static_cast<std::byte>(oem[i]);
            const auto caminho = img.gravar("diskeditor_teste_gpt_exfat.img");
            auto dev = disco::abrirImagem(caminho, false);
            CONFERE_IGUAL(disco::palpitarSistemaDeArquivos(*dev, 0),
                          disco::PalpiteDeSistemaDeArquivos::ExFat);
        }
        {
            // A assinatura do swap fica no FIM da primeira pagina de 4 KiB,
            // porque o inicio da pagina e o cabecalho binario.
            Imagem img(16);
            auto bloco = img.setor(0, 16);
            const char marca[10] = {'S', 'W', 'A', 'P', 'S', 'P', 'A', 'C', 'E', '2'};
            for (std::size_t i = 0; i < 10; ++i) {
                bloco[4096 - 10 + i] = static_cast<std::byte>(marca[i]);
            }
            const auto caminho = img.gravar("diskeditor_teste_gpt_swap.img");
            auto dev = disco::abrirImagem(caminho, false);
            CONFERE_IGUAL(disco::palpitarSistemaDeArquivos(*dev, 0),
                          disco::PalpiteDeSistemaDeArquivos::LinuxSwap);
        }
    }

    PROVA("um disco pequeno demais para a GPT e relatado, nao explode") {
        Imagem img(2);
        const auto caminho = img.gravar("diskeditor_teste_gpt_minusculo.img");
        auto dev = disco::abrirImagem(caminho, false);
        disco::TabelaDeParticoes t;
        try {
            t = disco::lerGpt(*dev);
        } catch (const std::exception& e) {
            prova::falhar(__FILE__, __LINE__,
                          std::string("lerGpt lancou em disco minusculo: ") + e.what());
        }
        CONFERE_IGUAL(t.formato, disco::FormatoDeParticionamento::Nenhum);
        CONFERE(temAchadoCom(t, "nao cabe nem o cabecalho da GPT"));
        CONFERE(t.gpt.has_value());
        // E a porta de entrada da camada 2 tambem sobrevive a ele.
        const auto completa = disco::lerTabelaDeParticoes(*dev);
        CONFERE_IGUAL(completa.formato, disco::FormatoDeParticionamento::Nenhum);
    }

    PROVA("nomeDoFormato e nomeDoPalpite tem texto para todos os casos") {
        using F = disco::FormatoDeParticionamento;
        CONFERE_IGUAL(std::string{disco::nomeDoFormato(F::Nenhum)},
                      std::string{"sem tabela de particoes"});
        CONFERE_IGUAL(std::string{disco::nomeDoFormato(F::Mbr)}, std::string{"MBR"});
        CONFERE_IGUAL(std::string{disco::nomeDoFormato(F::Gpt)}, std::string{"GPT"});
        CONFERE_IGUAL(std::string{disco::nomeDoFormato(F::GptComMbrProtetor)},
                      std::string{"GPT (com MBR protetor)"});
        CONFERE_IGUAL(std::string{disco::nomeDoFormato(F::MbrHibrido)},
                      std::string{"MBR hibrido (MBR e GPT divergem)"});

        using P = disco::PalpiteDeSistemaDeArquivos;
        for (const P p : {P::Desconhecido, P::Fat12, P::Fat16, P::Fat32, P::ExFat,
                          P::Ntfs, P::Ext2Ext3Ext4, P::LinuxSwap, P::SemFormatacao}) {
            CONFERE(std::string{disco::nomeDoPalpite(p)}.size() > 0);
        }
        CONFERE_IGUAL(std::string{disco::nomeDoPalpite(P::Fat32)}, std::string{"FAT32"});
        CONFERE_IGUAL(std::string{disco::nomeDoPalpite(P::Ext2Ext3Ext4)},
                      std::string{"ext2/ext3/ext4"});
        CONFERE_IGUAL(std::string{disco::nomeDoPalpite(P::SemFormatacao)},
                      std::string{"sem formatacao"});
    }

    PROVA("palpitarSistemaDeArquivos fora do disco devolve desconhecido") {
        const auto caminho = imagemNtfs();
        auto dev = disco::abrirImagem(caminho, false);
        CONFERE_IGUAL(disco::palpitarSistemaDeArquivos(*dev, 1000),
                      disco::PalpiteDeSistemaDeArquivos::Desconhecido);
    }

    return prova::resultado();
}
