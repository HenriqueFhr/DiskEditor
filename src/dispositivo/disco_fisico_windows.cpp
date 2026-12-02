// ---------------------------------------------------------------------------
// src/dispositivo/disco_fisico_windows.cpp  -  camada 1: disco fisico, Windows
//
// Este arquivo e a unica parte do programa que fala com o sistema operacional
// hospedeiro para obter dados do disco. Vale a pena notar o que acontece aqui,
// porque e a ementa inteira num lugar:
//
//  * O caminho "\\.\PhysicalDrive0" nao e um arquivo: e um nome no espaco de
//    nomes de OBJETOS do nucleo, que resolve para o DRIVER do dispositivo. A
//    mesma CreateFileW serve para abrir arquivo e dispositivo - e a
//    "independencia de dispositivo" e o "tudo e arquivo" das unidades 1 e 5.
//
//  * Abrir o disco cru para LEITURA exige privilegio de administrador. Essa e
//    uma INSTRUCAO PRIVILEGIADA no sentido exato dos slides: a operacao existe,
//    o processo sabe pedi-la, e o nucleo a recusa porque o processo esta em
//    MODO USUARIO sem o direito correspondente. A falha devolvida e
//    ERROR_ACCESS_DENIED (5).
//
//  * Toda transferencia precisa ser ALINHADA ao tamanho do setor e multipla
//    dele. Nao e capricho do Windows: o controlador do disco endereca setores,
//    nao bytes. Pedir 7 bytes do deslocamento 1234 e impossivel no hardware -
//    e por isso que `Dispositivo::lerFaixa` existe.
//
//  * `DeviceIoControl` com IOCTL_DISK_GET_DRIVE_GEOMETRY_EX e a forma de
//    perguntar ao driver a geometria. Em `.img` bastava medir o arquivo; num
//    disco nao ha "fim de arquivo" para procurar.
//
//  * A escrita direta em setores de um volume MONTADO e bloqueada pelo
//    Windows desde o Vista, a menos que o volume seja desmontado ou travado.
//    E uma protecao do nucleo contra exatamente aquilo que este programa sabe
//    fazer, e o motivo pelo qual as regras de seguranca do trabalho restringem
//    a escrita a imagens, discos virtuais e pendrives.
// ---------------------------------------------------------------------------
#if defined(_WIN32)

#include <windows.h>
// winioctl.h depende de windows.h e precisa vir depois.
#include <winioctl.h>

#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#include "disco/dispositivo/dispositivo.hpp"
#include "disco/nucleo/diario.hpp"

namespace disco {
namespace {

/// Mensagem do sistema para um codigo de erro do Windows.
std::string mensagemDoWindows(DWORD codigo) {
    LPWSTR buffer = nullptr;
    const DWORD n = ::FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, codigo, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);

    std::string saida;
    if (n != 0 && buffer != nullptr) {
        const int bytes = ::WideCharToMultiByte(CP_UTF8, 0, buffer, static_cast<int>(n),
                                                nullptr, 0, nullptr, nullptr);
        if (bytes > 0) {
            saida.resize(static_cast<std::size_t>(bytes));
            ::WideCharToMultiByte(CP_UTF8, 0, buffer, static_cast<int>(n), saida.data(),
                                  bytes, nullptr, nullptr);
        }
    }
    if (buffer != nullptr) ::LocalFree(buffer);

    while (!saida.empty() && (saida.back() == '\n' || saida.back() == '\r' ||
                              saida.back() == ' ' || saida.back() == '\0')) {
        saida.pop_back();
    }
    char sufixo[32];
    std::snprintf(sufixo, sizeof sufixo, " (erro %lu)", static_cast<unsigned long>(codigo));
    return saida + sufixo;
}

std::wstring paraWide(const std::string& s) {
    if (s.empty()) return {};
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                                        nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string paraUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                                        nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n,
                          nullptr, nullptr);
    return s;
}

/// Fecha o handle ao sair de escopo (RAII sobre um recurso do nucleo).
class Punho {
public:
    Punho() = default;
    explicit Punho(HANDLE h) : h_(h) {}
    ~Punho() { fechar(); }
    Punho(const Punho&)            = delete;
    Punho& operator=(const Punho&) = delete;
    Punho(Punho&& o) noexcept : h_(o.h_) { o.h_ = INVALID_HANDLE_VALUE; }
    Punho& operator=(Punho&& o) noexcept {
        if (this != &o) { fechar(); h_ = o.h_; o.h_ = INVALID_HANDLE_VALUE; }
        return *this;
    }
    void fechar() {
        if (h_ != INVALID_HANDLE_VALUE && h_ != nullptr) ::CloseHandle(h_);
        h_ = INVALID_HANDLE_VALUE;
    }
    [[nodiscard]] HANDLE get() const { return h_; }
    [[nodiscard]] bool valido() const {
        return h_ != INVALID_HANDLE_VALUE && h_ != nullptr;
    }

private:
    HANDLE h_{INVALID_HANDLE_VALUE};
};

/// Geometria obtida do driver.
struct Geometria {
    std::uint64_t tamanhoEmBytes{0};
    std::size_t setorLogico{512};
    std::size_t setorFisico{512};
    bool removivel{false};
};

bool consultarGeometria(HANDLE h, Geometria& g) {
    DISK_GEOMETRY_EX geo{};
    DWORD devolvidos = 0;
    if (::DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, nullptr, 0, &geo,
                          sizeof geo, &devolvidos, nullptr)) {
        g.tamanhoEmBytes = static_cast<std::uint64_t>(geo.DiskSize.QuadPart);
        g.setorLogico = geo.Geometry.BytesPerSector;
        g.setorFisico = geo.Geometry.BytesPerSector;
        g.removivel = (geo.Geometry.MediaType == RemovableMedia);
    } else {
        // Um VOLUME (\\.\C:) nao responde a geometria de disco; responde ao
        // comprimento. Por isso as duas tentativas.
        GET_LENGTH_INFORMATION comprimento{};
        if (!::DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO, nullptr, 0, &comprimento,
                               sizeof comprimento, &devolvidos, nullptr)) {
            return false;
        }
        g.tamanhoEmBytes = static_cast<std::uint64_t>(comprimento.Length.QuadPart);
    }

    // O tamanho do setor FISICO vem de outra consulta. E a diferenca entre os
    // 512 bytes que o disco finge ter e os 4096 que ele realmente usa.
    STORAGE_PROPERTY_QUERY consulta{};
    consulta.PropertyId = StorageAccessAlignmentProperty;
    consulta.QueryType = PropertyStandardQuery;
    STORAGE_ACCESS_ALIGNMENT_DESCRIPTOR alinhamento{};
    if (::DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &consulta, sizeof consulta,
                          &alinhamento, sizeof alinhamento, &devolvidos, nullptr)) {
        if (alinhamento.BytesPerLogicalSector != 0) {
            g.setorLogico = alinhamento.BytesPerLogicalSector;
        }
        if (alinhamento.BytesPerPhysicalSector != 0) {
            g.setorFisico = alinhamento.BytesPerPhysicalSector;
        }
    }
    if (g.setorLogico == 0) g.setorLogico = 512;
    if (g.setorFisico == 0) g.setorFisico = g.setorLogico;
    return g.tamanhoEmBytes != 0;
}

/// O volume aberto em `h` ocupa algum trecho do disco fisico `numeroDoDisco`?
/// IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS e FILE_ANY_ACCESS: funciona tambem com
/// um punho aberto sem acesso a dados.
bool volumeEstaNoDisco(HANDLE h, DWORD numeroDoDisco) {
    alignas(8) unsigned char bruto[sizeof(VOLUME_DISK_EXTENTS) + 16 * sizeof(DISK_EXTENT)];
    DWORD devolvidos = 0;
    if (!::DeviceIoControl(h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, bruto,
                           sizeof bruto, &devolvidos, nullptr)) {
        return false;
    }
    const auto* extensoes = reinterpret_cast<const VOLUME_DISK_EXTENTS*>(bruto);
    const DISK_EXTENT* lista = extensoes->Extents;
    for (DWORD i = 0; i < extensoes->NumberOfDiskExtents && i < 16; ++i) {
        if (lista[i].DiskNumber == numeroDoDisco) return true;
    }
    return false;
}

class DiscoFisicoWindows final : public Dispositivo {
    /// Volumes deste disco travados e desmontados enquanto ele esta aberto
    /// para escrita (ver `travarVolumesDoDisco`). Fecham com o objeto, e o
    /// Windows remonta o volume no proximo acesso.
    std::vector<Punho> volumesTravados_;

    /// O Windows recusa escrita crua em setores de um volume MONTADO (desde o
    /// Vista), e com ERROR_NOT_READY nos de um volume posto OFFLINE (o que
    /// `mountvol /p` faz). O caminho certo e o das ferramentas de gravacao de
    /// imagem: o proprio processo que escreve trava o volume
    /// (FSCTL_LOCK_VOLUME) e o desmonta (FSCTL_DISMOUNT_VOLUME), e segura a
    /// trava enquanto escreve. Sem isto, nenhuma escrita em pendrive formatado
    /// funcionava - achado no primeiro teste em hardware real, 01/12/2026.
    void travarVolumesDoDisco(const std::string& caminho) {
        STORAGE_DEVICE_NUMBER numero{};
        DWORD devolvidos = 0;
        if (!::DeviceIoControl(punho_.get(), IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0,
                               &numero, sizeof numero, &devolvidos, nullptr)) {
            return;   // sem numero (ex.: volume \\.\X:), nada a enumerar
        }
        wchar_t nome[MAX_PATH];
        HANDLE busca = ::FindFirstVolumeW(nome, MAX_PATH);
        if (busca == INVALID_HANDLE_VALUE) return;
        do {
            std::wstring volume = nome;   // "\\?\Volume{...}\"
            if (!volume.empty() && volume.back() == L'\\') volume.pop_back();
            Punho h(::CreateFileW(volume.c_str(), GENERIC_READ | GENERIC_WRITE,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                  0, nullptr));
            if (!h.valido()) {
                // Sem abrir para escrita nao ha como travar. Antes, o volume
                // era PULADO em silencio - e se ele fosse deste disco (por
                // exemplo, travado por outra abertura ainda viva), a escrita
                // falhava depois com "Access is denied". Um punho sem acesso
                // basta para perguntar de que disco ele e.
                const DWORD motivo = ::GetLastError();
                Punho consulta(::CreateFileW(volume.c_str(), 0,
                                             FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                             OPEN_EXISTING, 0, nullptr));
                if (consulta.valido() && volumeEstaNoDisco(consulta.get(), numero.DeviceNumber)) {
                    ::FindVolumeClose(busca);
                    throw ErroDeDispositivo(
                        "o volume " + paraUtf8(volume) + " de '" + caminho +
                        "' nao pode ser aberto para a trava de escrita (" +
                        mensagemDoWindows(motivo) +
                        "). Ele esta em uso - talvez por outra janela do DiskEditor ou "
                        "outro programa com o disco aberto para escrita. Feche-os e tente "
                        "de novo.");
                }
                continue;
            }
            if (!volumeEstaNoDisco(h.get(), numero.DeviceNumber)) continue;

            // Explorer e antivirus abrem o volume por instantes: algumas
            // tentativas antes de desistir.
            bool travou = false;
            for (int tentativa = 0; tentativa < 10 && !travou; ++tentativa) {
                travou = ::DeviceIoControl(h.get(), FSCTL_LOCK_VOLUME, nullptr, 0, nullptr, 0,
                                           &devolvidos, nullptr) != 0;
                if (!travou) ::Sleep(200);
            }
            if (!travou) {
                ::FindVolumeClose(busca);
                throw ErroDeDispositivo(
                    "o volume " + paraUtf8(volume) + " de '" + caminho +
                    "' esta em uso e nao pode ser travado para a escrita direta (" +
                    mensagemDoWindows(::GetLastError()) +
                    "). Feche janelas e programas que usem o pendrive e tente de novo.");
            }
            ::DeviceIoControl(h.get(), FSCTL_DISMOUNT_VOLUME, nullptr, 0, nullptr, 0,
                              &devolvidos, nullptr);
            diario::info("abrir", "volume " + paraUtf8(volume) + " de '" + caminho +
                                      "' travado e desmontado para a escrita direta");
            volumesTravados_.push_back(std::move(h));
        } while (::FindNextVolumeW(busca, nome, MAX_PATH));
        ::FindVolumeClose(busca);
    }

public:
    DiscoFisicoWindows(const std::string& caminho, bool permitirEscrita) {
        const DWORD acesso = GENERIC_READ | (permitirEscrita ? GENERIC_WRITE : 0u);
        // FILE_SHARE_READ | FILE_SHARE_WRITE e obrigatorio: o Windows tem o
        // disco aberto para o proprio uso. Sem o compartilhamento, a abertura
        // falha mesmo com privilegio de administrador.
        punho_ = Punho(::CreateFileW(paraWide(caminho).c_str(), acesso,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!punho_.valido()) {
            const DWORD e = ::GetLastError();
            std::string dica;
            if (e == ERROR_ACCESS_DENIED) {
                dica =
                    "\n  O acesso bruto ao disco e uma operacao privilegiada: "
                    "execute o programa como administrador.";
            } else if (e == ERROR_FILE_NOT_FOUND) {
                dica = "\n  Verifique o nome com o comando 'discos'.";
            }
            throw ErroDeDispositivo("nao foi possivel abrir '" + caminho + "': " +
                                    mensagemDoWindows(e) + dica);
        }

        Geometria g;
        if (!consultarGeometria(punho_.get(), g)) {
            throw ErroDeDispositivo("nao foi possivel obter a geometria de '" +
                                    caminho + "': " + mensagemDoWindows(::GetLastError()));
        }

        if (permitirEscrita) travarVolumesDoDisco(caminho);

        info_.descricao = caminho;
        info_.caminho = caminho;
        info_.bytesPorSetorLogico = g.setorLogico;
        info_.bytesPorSetorFisico = g.setorFisico;
        info_.totalDeSetores = g.tamanhoEmBytes / g.setorLogico;
        info_.removivel = g.removivel;
        info_.somenteLeitura = !permitirEscrita;
    }

    [[nodiscard]] const InfoDispositivo& info() const override { return info_; }

    void lerSetores(Lba inicio, std::size_t quantidade, std::span<std::byte> destino,
                    Prioridade) override {
        exigeSetoresValidos(inicio, quantidade);
        exigeBufferDeSetores(destino.size(), quantidade);
        std::lock_guard<std::mutex> trava(mutex_);
        posicionar(inicio);

        // ReadFile pode devolver menos do que foi pedido; o laco insiste ate
        // completar, como faz um driver de verdade.
        std::size_t total = 0;
        while (total < destino.size()) {
            DWORD lidos = 0;
            const DWORD pedir = static_cast<DWORD>(destino.size() - total);
            if (!::ReadFile(punho_.get(), destino.data() + total, pedir, &lidos, nullptr)) {
                throw ErroDeDispositivo("falha ao ler o setor " +
                                        std::to_string(inicio) + ": " +
                                        mensagemDoWindows(::GetLastError()));
            }
            if (lidos == 0) {
                throw ErroDeDispositivo("leitura curta no setor " +
                                        std::to_string(inicio));
            }
            total += lidos;
        }
    }

    void escreverSetores(Lba inicio, std::size_t quantidade,
                         std::span<const std::byte> origem, Prioridade) override {
        exigePermissaoDeEscrita();
        exigeSetoresValidos(inicio, quantidade);
        exigeBufferDeSetores(origem.size(), quantidade);
        std::lock_guard<std::mutex> trava(mutex_);
        posicionar(inicio);

        std::size_t total = 0;
        while (total < origem.size()) {
            DWORD escritos = 0;
            const DWORD pedir = static_cast<DWORD>(origem.size() - total);
            if (!::WriteFile(punho_.get(), origem.data() + total, pedir, &escritos,
                             nullptr)) {
                const DWORD e = ::GetLastError();
                std::string dica;
                if (e == ERROR_ACCESS_DENIED || e == ERROR_WRITE_PROTECT) {
                    dica =
                        "\n  O Windows recusa a escrita direta em setores de um "
                        "volume montado. Use uma imagem, um disco virtual ou "
                        "midia removivel desmontada.";
                }
                throw ErroDeDispositivo("falha ao gravar o setor " +
                                        std::to_string(inicio) + ": " +
                                        mensagemDoWindows(e) + dica);
            }
            total += escritos;
        }
    }

    void sincronizar() override {
        std::lock_guard<std::mutex> trava(mutex_);
        ::FlushFileBuffers(punho_.get());
    }

private:
    void posicionar(Lba lba) {
        LARGE_INTEGER posicao{};
        posicao.QuadPart = static_cast<LONGLONG>(
            lba * static_cast<std::uint64_t>(info_.bytesPorSetorLogico));
        if (!::SetFilePointerEx(punho_.get(), posicao, nullptr, FILE_BEGIN)) {
            throw ErroDeDispositivo("falha ao posicionar no setor " +
                                    std::to_string(lba) + ": " +
                                    mensagemDoWindows(::GetLastError()));
        }
    }

    InfoDispositivo info_;
    Punho punho_;
    std::mutex mutex_;
};

/// Modelo e numero de serie, da descricao do dispositivo de armazenamento.
void consultarIdentificacao(HANDLE h, std::string& modelo, std::string& serie) {
    STORAGE_PROPERTY_QUERY consulta{};
    consulta.PropertyId = StorageDeviceProperty;
    consulta.QueryType = PropertyStandardQuery;

    std::vector<unsigned char> buffer(2048, 0);
    DWORD devolvidos = 0;
    if (!::DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &consulta, sizeof consulta,
                           buffer.data(), static_cast<DWORD>(buffer.size()), &devolvidos,
                           nullptr)) {
        return;
    }

    const auto* d = reinterpret_cast<const STORAGE_DEVICE_DESCRIPTOR*>(buffer.data());
    const auto texto = [&](DWORD offset) -> std::string {
        if (offset == 0 || offset >= buffer.size()) return {};
        const char* p = reinterpret_cast<const char*>(buffer.data()) + offset;
        std::string s(p);
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();
        std::size_t i = 0;
        while (i < s.size() && s[i] == ' ') ++i;
        return s.substr(i);
    };

    const std::string fabricante = texto(d->VendorIdOffset);
    const std::string produto = texto(d->ProductIdOffset);
    modelo = fabricante.empty() ? produto
                                : (produto.empty() ? fabricante : fabricante + " " + produto);
    serie = texto(d->SerialNumberOffset);
}

/// Numero do disco fisico que contem o volume do sistema (onde esta a pasta
/// do Windows), ou -1 se nao der para saber. Consulta com acesso ZERO: nao
/// exige privilegio.
int numeroDoDiscoDoSistema() {
    int discoDoSistema = -1;

    wchar_t pastaDoSistema[MAX_PATH]{};
    if (::GetSystemDirectoryW(pastaDoSistema, MAX_PATH) > 0) {
        wchar_t volume[8] = {pastaDoSistema[0], L':', L'\0'};
        const std::wstring nomeDoVolume = std::wstring(L"\\\\.\\") + volume;
        Punho hv(::CreateFileW(nomeDoVolume.c_str(), 0,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, 0, nullptr));
        if (hv.valido()) {
            std::vector<unsigned char> buffer(1024, 0);
            DWORD devolvidos = 0;
            if (::DeviceIoControl(hv.get(), IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
                                  nullptr, 0, buffer.data(),
                                  static_cast<DWORD>(buffer.size()), &devolvidos,
                                  nullptr)) {
                const auto* ext =
                    reinterpret_cast<const VOLUME_DISK_EXTENTS*>(buffer.data());
                if (ext->NumberOfDiskExtents > 0) {
                    discoDoSistema = static_cast<int>(ext->Extents[0].DiskNumber);
                }
            }
        }
    }
    return discoDoSistema;
}

/// Numero do disco fisico a que um caminho de dispositivo pertence, ou -1.
/// Vale para QUALQUER grafia que o Windows aceite - \\.\PhysicalDrive0,
/// \\.\physicaldrive0, //./PhysicalDrive0, \\.\C:,
/// \\.\GLOBALROOT\Device\Harddisk0\DR0 -, porque pergunta ao proprio
/// dispositivo aberto, e nao compara texto. Devolve -2 se o caminho nem abre.
int numeroDoDiscoDe(const std::string& caminho) {
    Punho h(::CreateFileW(paraWide(caminho).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                          nullptr, OPEN_EXISTING, 0, nullptr));
    if (!h.valido()) return -2;
    STORAGE_DEVICE_NUMBER numero{};
    DWORD devolvidos = 0;
    if (!::DeviceIoControl(h.get(), IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, &numero,
                           sizeof numero, &devolvidos, nullptr)) {
        return -1;
    }
    return static_cast<int>(numero.DeviceNumber);
}

}  // namespace

DispositivoPtr abrirDiscoFisico(const std::string& caminho, bool permitirEscrita) {
    // REGRA 2 DA SEGURANCA DA ESCRITA, na camada 1: o disco do sistema nunca e
    // aberto para escrita. A conferencia era feita pela CLI e pela GUI
    // comparando o TEXTO do caminho com \\.\PhysicalDriveN, e
    // //./PhysicalDrive0, a grafia minuscula ou \\.\C: passavam. Aqui o
    // proprio dispositivo diz a que disco pertence. Se nao for possivel saber,
    // a escrita e recusada: na duvida, o disco e tratado como o do sistema.
    if (permitirEscrita) {
        const int sistema = numeroDoDiscoDoSistema();
        // Sem saber QUAL e o disco do sistema (volume do sistema em espacos de
        // armazenamento ou disco dinamico, ambiente de recuperacao), qualquer
        // disco pode ser ele: a escrita e recusada em todos.
        const auto recusar = [&caminho](const std::string& motivo) {
            diario::aviso("recusa", "escrita em '" + caminho + "' recusada: " + motivo);
            throw EscritaNegada(motivo);
        };
        if (sistema < 0) {
            recusar("nao foi possivel identificar o disco do sistema neste "
                    "computador; sem saber qual e, a escrita direta em disco "
                    "fisico e recusada. Use um arquivo de imagem.");
        }
        const int alvo = numeroDoDiscoDe(caminho);
        if (sistema >= 0 && alvo == sistema) {
            recusar("'" + caminho + "' pertence ao disco do sistema (disco " +
                    std::to_string(sistema) +
                    "): a escrita nele nao e permitida por este programa. "
                    "Use um arquivo de imagem, um VHD ou um pendrive de teste.");
        }
        // -2: o caminho nem abre; o construtor abaixo relata o erro real.
        if (sistema >= 0 && alvo == -1) {
            recusar("nao foi possivel confirmar a que disco fisico '" + caminho +
                    "' pertence; sem saber se e o disco do sistema, a escrita e recusada");
        }
    }
    try {
        auto disco = std::make_shared<DiscoFisicoWindows>(caminho, permitirEscrita);
        diario::info("abrir", "disco fisico '" + caminho + "' aberto para " +
                                  (permitirEscrita ? "LEITURA E ESCRITA" : "leitura") +
                                  ", " + std::to_string(disco->totalDeSetores()) + " setores");
        return disco;
    } catch (const std::exception& e) {
        // O caso mais comum e o acesso negado sem administrador: a instrucao
        // privilegiada recusada pelo sistema.
        diario::aviso("abrir", "disco fisico '" + caminho + "' nao abriu: " + e.what());
        throw;
    }
}

std::vector<DiscoDoSistema> listarDiscosDoSistema() {
    std::vector<DiscoDoSistema> discos;

    // Em que disco fisico esta o volume do sistema? Serve para marcar o disco
    // que NUNCA deve ter a escrita liberada.
    const int discoDoSistema = numeroDoDiscoDoSistema();

    for (int n = 0; n < 32; ++n) {
        const std::string caminho = "\\\\.\\PhysicalDrive" + std::to_string(n);

        // Acesso ZERO: permite consultar geometria e identificacao SEM
        // privilegio de administrador. So a leitura dos dados e privilegiada -
        // e e exatamente essa a distincao que os slides fazem entre uma
        // operacao e o direito de executa-la.
        Punho h(::CreateFileW(paraWide(caminho).c_str(), 0,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                              0, nullptr));
        if (!h.valido()) continue;

        Geometria g;
        if (!consultarGeometria(h.get(), g)) continue;

        DiscoDoSistema d;
        d.caminho = caminho;
        d.tamanhoEmBytes = g.tamanhoEmBytes;
        d.bytesPorSetorLogico = g.setorLogico;
        d.bytesPorSetorFisico = g.setorFisico;
        d.removivel = g.removivel;
        d.ehDiscoDoSistema = (n == discoDoSistema);
        consultarIdentificacao(h.get(), d.modelo, d.numeroDeSerie);
        discos.push_back(std::move(d));
    }
    return discos;
}

bool processoElevado() {
    // Pertencer ao grupo de administradores NAO basta: o processo precisa estar
    // com o token elevado. TokenElevation responde exatamente isso.
    Punho token;
    HANDLE bruto = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &bruto)) return false;
    token = Punho(bruto);

    TOKEN_ELEVATION elevacao{};
    DWORD tamanho = sizeof elevacao;
    if (!::GetTokenInformation(token.get(), TokenElevation, &elevacao, sizeof elevacao,
                               &tamanho)) {
        return false;
    }
    return elevacao.TokenIsElevated != 0;
}

}  // namespace disco

#endif  // _WIN32
