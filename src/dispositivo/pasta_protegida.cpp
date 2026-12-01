// ---------------------------------------------------------------------------
// src/dispositivo/pasta_protegida.cpp  -  camada 1: pasta que so administrador grava
//
// Ver o cabecalho para o porque. Aqui, o como:
//
//   criar     CreateDirectoryW com um descritor de seguranca montado em SDDL:
//
//               O:<dono>D:P(A;OICI;FA;;;<sid confiavel>)...(A;OICI;RC;;;OW)
//
//             "O:" e o dono; "D:P" e uma DACL PROTEGIDA, que nao herda nada
//             da pasta de cima (o %ProgramData% deixa qualquer usuario criar
//             coisas nele); cada "(A;OICI;FA;;;sid)" da acesso total ao sid,
//             herdado por arquivos (OI) e subpastas (CI). A ultima entrada e
//             para OWNER RIGHTS ("OW"): sem ela o DONO de um arquivo recebe,
//             implicitamente, o direito de trocar as permissoes dele; com ela,
//             o dono so tem o que a entrada diz - aqui, ler o descritor.
//
//   conferir  GetNamedSecurityInfoW devolve dono e DACL; cada entrada que
//             PERMITE algo a um SID nao confiavel e examinada, e qualquer
//             direito de escrita, de apagar ou de trocar dono/permissoes
//             torna o objeto nao protegido.
//
// Nada aqui "conserta" uma pasta insegura. Se ela ja existe com dono ou
// permissoes erradas, o que esta dentro dela pode ter sido plantado; a unica
// resposta segura e recusar e dizer ao usuario o que apagar.
// ---------------------------------------------------------------------------
#include "disco/dispositivo/pasta_protegida.hpp"

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "disco/dispositivo/dispositivo.hpp"

#if defined(_WIN32)
#  include <windows.h>
#  include <aclapi.h>
#  include <sddl.h>
#endif

namespace disco {

std::vector<std::string> sidsConfiaveisPadrao() {
    return {"S-1-5-32-544",   // BUILTIN\Administradores
            "S-1-5-18"};      // NT AUTHORITY\SYSTEM
}

#if defined(_WIN32)

namespace {

struct LiberaLocal {
    void operator()(void* p) const {
        if (p != nullptr) ::LocalFree(p);
    }
};
using MemoriaLocal = std::unique_ptr<void, LiberaLocal>;

[[nodiscard]] std::string utf8(const wchar_t* texto) {
    if (texto == nullptr || *texto == L'\0') return {};
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, texto, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string saida(static_cast<std::size_t>(n - 1), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, texto, -1, saida.data(), n, nullptr, nullptr);
    return saida;
}

[[nodiscard]] std::wstring largo(const std::string& texto) {
    if (texto.empty()) return {};
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, texto.c_str(), -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring saida(static_cast<std::size_t>(n - 1), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, texto.c_str(), -1, saida.data(), n);
    return saida;
}

[[nodiscard]] std::string mensagemDoSistema(DWORD codigo) {
    wchar_t* bruto = nullptr;
    const DWORD n = ::FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, codigo, 0, reinterpret_cast<wchar_t*>(&bruto), 0, nullptr);
    MemoriaLocal guarda(bruto);
    std::string texto = n != 0 ? utf8(bruto) : std::string{};
    while (!texto.empty() && (texto.back() == '\n' || texto.back() == '\r' ||
                              texto.back() == ' ' || texto.back() == '.')) {
        texto.pop_back();
    }
    return texto + " (codigo " + std::to_string(codigo) + ")";
}

/// SID em texto, e o nome da conta quando o Windows sabe dizer.
[[nodiscard]] std::string descreverSid(PSID sid) {
    std::string texto;
    wchar_t* bruto = nullptr;
    if (::ConvertSidToStringSidW(sid, &bruto)) {
        MemoriaLocal guarda(bruto);
        texto = utf8(bruto);
    }
    wchar_t nome[256];
    wchar_t dominio[256];
    DWORD tamNome = 256;
    DWORD tamDominio = 256;
    SID_NAME_USE uso{};
    if (::LookupAccountSidW(nullptr, sid, nome, &tamNome, dominio, &tamDominio, &uso)) {
        const std::string conta =
            (dominio[0] != L'\0' ? utf8(dominio) + "\\" : std::string{}) + utf8(nome);
        return conta + " (" + texto + ")";
    }
    return texto.empty() ? std::string("SID ilegivel") : texto;
}

/// Os SIDs confiaveis convertidos, com a memoria devolvida no fim.
class SidsConfiaveis {
public:
    explicit SidsConfiaveis(const std::vector<std::string>& textos) {
        for (const auto& t : textos) {
            PSID sid = nullptr;
            const std::wstring w = largo(t);
            if (!::ConvertStringSidToSidW(w.c_str(), &sid)) {
                throw ErroDeDispositivo("SID confiavel invalido: '" + t + "'");
            }
            sids_.emplace_back(sid);
        }
    }
    [[nodiscard]] bool contem(PSID sid) const {
        for (const auto& s : sids_) {
            if (::EqualSid(s.get(), sid)) return true;
        }
        return false;
    }

private:
    std::vector<MemoriaLocal> sids_;
};

/// Direitos que, nas maos de outra conta, quebram a protecao: escrever ou
/// acrescentar (em pasta: criar arquivo ou subpasta), apagar, apagar filho,
/// trocar atributos, permissoes ou dono, e os genericos que os incluem.
constexpr DWORD kDireitosPerigosos =
    FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_DELETE_CHILD |
    FILE_WRITE_ATTRIBUTES | DELETE | WRITE_DAC | WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL;

[[nodiscard]] std::wstring sddl(const std::vector<std::string>& sids, bool pasta) {
    if (sids.empty()) throw ErroDeDispositivo("nenhum SID confiavel informado");
    const std::wstring heranca = pasta ? L"OICI" : L"";
    std::wstring s = L"O:" + largo(sids.front()) + L"D:P";
    for (const auto& sid : sids) s += L"(A;" + heranca + L";FA;;;" + largo(sid) + L")";
    s += L"(A;" + heranca + L";RC;;;OW)";
    return s;
}

[[nodiscard]] MemoriaLocal descritor(const std::wstring& textoSddl) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            textoSddl.c_str(), SDDL_REVISION_1, &sd, nullptr)) {
        throw ErroDeDispositivo("descritor de seguranca invalido: " +
                                mensagemDoSistema(::GetLastError()));
    }
    return MemoriaLocal(sd);
}

}  // namespace

std::string sidDoUsuarioAtual() {
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token)) {
        throw ErroDeDispositivo("OpenProcessToken: " + mensagemDoSistema(::GetLastError()));
    }
    DWORD tamanho = 0;
    ::GetTokenInformation(token, TokenUser, nullptr, 0, &tamanho);
    std::vector<unsigned char> buffer(tamanho);
    const BOOL ok = ::GetTokenInformation(token, TokenUser, buffer.data(), tamanho, &tamanho);
    ::CloseHandle(token);
    if (!ok) {
        throw ErroDeDispositivo("GetTokenInformation: " + mensagemDoSistema(::GetLastError()));
    }
    const auto* usuario = reinterpret_cast<const TOKEN_USER*>(buffer.data());
    wchar_t* bruto = nullptr;
    if (!::ConvertSidToStringSidW(usuario->User.Sid, &bruto)) {
        throw ErroDeDispositivo("ConvertSidToStringSid: " + mensagemDoSistema(::GetLastError()));
    }
    MemoriaLocal guarda(bruto);
    return utf8(bruto);
}

ConferenciaDeProtecao conferirProtecao(const std::filesystem::path& caminho,
                                       const std::vector<std::string>& sidsConfiaveis) {
    ConferenciaDeProtecao r;
    const std::wstring w = caminho.wstring();

    const DWORD atributos = ::GetFileAttributesW(w.c_str());
    if (atributos == INVALID_FILE_ATTRIBUTES) {
        r.motivo = "'" + caminho.string() + "' nao existe";
        return r;
    }
    if ((atributos & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        r.motivo = "'" + caminho.string() +
                   "' e um ponto de reparse (junction ou link simbolico): poderia apontar "
                   "para outro lugar entre a conferencia e o uso";
        return r;
    }

    PSID dono = nullptr;
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    const DWORD erro = ::GetNamedSecurityInfoW(
        w.c_str(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
        &dono, nullptr, &dacl, nullptr, &sd);
    MemoriaLocal guarda(sd);
    if (erro != ERROR_SUCCESS) {
        r.motivo = "nao foi possivel ler as permissoes de '" + caminho.string() +
                   "': " + mensagemDoSistema(erro);
        return r;
    }

    const SidsConfiaveis confiaveis(sidsConfiaveis);
    if (dono == nullptr || !confiaveis.contem(dono)) {
        r.motivo = "o dono de '" + caminho.string() + "' e " +
                   (dono != nullptr ? descreverSid(dono) : std::string("ninguem")) +
                   ", que nao e uma conta confiavel";
        return r;
    }
    if (dacl == nullptr) {
        r.motivo = "'" + caminho.string() + "' tem DACL nula: acesso total para todos";
        return r;
    }

    for (DWORD i = 0; i < dacl->AceCount; ++i) {
        void* bruto = nullptr;
        if (!::GetAce(dacl, i, &bruto)) continue;
        const auto* cabecalho = static_cast<const ACE_HEADER*>(bruto);
        // Entradas que so valem para o que for criado dentro (herdaveis e nao
        // efetivas aqui) nao dao direito sobre ESTE objeto.
        if ((cabecalho->AceFlags & INHERIT_ONLY_ACE) != 0) continue;

        if (cabecalho->AceType == ACCESS_DENIED_ACE_TYPE ||
            cabecalho->AceType == ACCESS_DENIED_OBJECT_ACE_TYPE ||
            cabecalho->AceType == ACCESS_DENIED_CALLBACK_ACE_TYPE ||
            cabecalho->AceType == ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE) {
            continue;   // negar nunca afrouxa a protecao
        }
        if (cabecalho->AceType != ACCESS_ALLOWED_ACE_TYPE) {
            // Outros tipos que PERMITEM (com objeto, com callback) tem o SID em
            // outra posicao. Nao acontecem em arquivos comuns; na duvida, recusa.
            r.motivo = "'" + caminho.string() + "' tem uma entrada de permissao de tipo " +
                       std::to_string(cabecalho->AceType) + ", que esta conferencia nao avalia";
            return r;
        }
        const auto* ace = static_cast<const ACCESS_ALLOWED_ACE*>(bruto);
        PSID sid = const_cast<DWORD*>(&ace->SidStart);
        if (confiaveis.contem(sid)) continue;
        if ((ace->Mask & kDireitosPerigosos) != 0) {
            char mascara[16];
            std::snprintf(mascara, sizeof mascara, "0x%08lX",
                          static_cast<unsigned long>(ace->Mask));
            r.motivo = "'" + caminho.string() + "' da direito de escrita (mascara " + mascara +
                       ") a " + descreverSid(sid) + ", que nao e uma conta confiavel";
            return r;
        }
    }
    r.protegida = true;
    return r;
}

void garantirPastaProtegida(const std::filesystem::path& pasta,
                            const std::vector<std::string>& sidsConfiaveis) {
    const auto sd = descritor(sddl(sidsConfiaveis, /*pasta=*/true));
    SECURITY_ATTRIBUTES atributos{};
    atributos.nLength = sizeof atributos;
    atributos.lpSecurityDescriptor = sd.get();
    atributos.bInheritHandle = FALSE;

    const std::wstring w = pasta.wstring();
    if (!::CreateDirectoryW(w.c_str(), &atributos)) {
        const DWORD erro = ::GetLastError();
        if (erro == ERROR_INVALID_OWNER) {
            throw ErroDeDispositivo(
                "nao foi possivel criar a pasta protegida '" + pasta.string() +
                "': o dono precisa ser o grupo Administradores, e o Windows so permite "
                "isso a um processo elevado. Abra o programa como administrador.");
        }
        if (erro != ERROR_ALREADY_EXISTS) {
            throw ErroDeDispositivo("nao foi possivel criar a pasta protegida '" +
                                    pasta.string() + "': " + mensagemDoSistema(erro));
        }
    }
    // Conferida sempre, inclusive logo depois de criada: se outro processo a
    // criou primeiro (entre "nao existe" e o CreateDirectoryW), ERROR_ALREADY_
    // EXISTS chega aqui com a pasta DELE.
    const auto c = conferirProtecao(pasta, sidsConfiaveis);
    if (!c.protegida) {
        throw EscritaNegada(
            "a pasta do registro de desfazer nao esta protegida: " + c.motivo +
            ". Um registro nessa pasta pode ter sido gravado por um programa sem "
            "privilegio e nao e usado. Apague a pasta como administrador; o programa "
            "a recria protegida na proxima gravacao.");
    }
}

void protegerArquivo(const std::filesystem::path& arquivo,
                     const std::vector<std::string>& sidsConfiaveis) {
    const auto sd = descritor(sddl(sidsConfiaveis, /*pasta=*/false));
    PSID dono = nullptr;
    BOOL donoPadrao = FALSE;
    PACL dacl = nullptr;
    BOOL temDacl = FALSE;
    BOOL daclPadrao = FALSE;
    ::GetSecurityDescriptorOwner(sd.get(), &dono, &donoPadrao);
    ::GetSecurityDescriptorDacl(sd.get(), &temDacl, &dacl, &daclPadrao);

    std::wstring w = arquivo.wstring();
    const DWORD erro = ::SetNamedSecurityInfoW(
        w.data(), SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION |
            PROTECTED_DACL_SECURITY_INFORMATION,
        dono, nullptr, dacl, nullptr);
    if (erro != ERROR_SUCCESS) {
        throw ErroDeDispositivo("nao foi possivel proteger '" + arquivo.string() +
                                "': " + mensagemDoSistema(erro));
    }
}

#else  // fora do Windows: nao ha disco fisico nesta ferramenta

std::string sidDoUsuarioAtual() { return {}; }

ConferenciaDeProtecao conferirProtecao(const std::filesystem::path&,
                                       const std::vector<std::string>&) {
    return {false, "protecao por ACL so existe no Windows"};
}

void garantirPastaProtegida(const std::filesystem::path& pasta,
                            const std::vector<std::string>&) {
    throw ErroDeDispositivo("pasta protegida nao suportada fora do Windows: " +
                            pasta.string());
}

void protegerArquivo(const std::filesystem::path& arquivo, const std::vector<std::string>&) {
    throw ErroDeDispositivo("pasta protegida nao suportada fora do Windows: " +
                            arquivo.string());
}

#endif

}  // namespace disco
