// ---------------------------------------------------------------------------
// tests/teste_pasta_protegida.cpp  -  o registro de disco fisico fora do alcance
//                                     de processos sem privilegio
//
// Pendencia P1 (docs/PENDENCIAS.md): o registro de desfazer de um disco fisico
// ficava em %LOCALAPPDATA%, que qualquer processo do usuario grava sem
// elevacao. Um registro plantado ali seria aplicado ao disco pelo programa
// elevado, no desfazer.
//
// Os testes rodam SEM elevacao, entao nao podem criar nada com dono
// "Administradores". Por isso a conta confiavel e parametro: aqui ela e o
// proprio usuario, e a logica conferida - dono, entradas da DACL, ponto de
// reparse, recusa antes de ler e de gravar - e exatamente a de producao.
// ---------------------------------------------------------------------------
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "disco/dispositivo/pasta_protegida.hpp"
#include "disco/dispositivo/registro_desfazer.hpp"
#include "prova.hpp"

#include <aclapi.h>
#include <sddl.h>

namespace {

namespace fs = std::filesystem;
constexpr std::size_t kBps = 512;

std::vector<std::byte> setorCheio(unsigned valor) {
    return std::vector<std::byte>(kBps, static_cast<std::byte>(valor & 0xFFu));
}

std::string fabricarImagem(const char* nome, std::uint64_t setores = 16) {
    const std::string caminho = prova::caminhoTemporario(nome);
    std::ofstream saida(caminho, std::ios::binary | std::ios::trunc);
    const auto s = setorCheio(0x11);
    for (std::uint64_t l = 0; l < setores; ++l) {
        saida.write(reinterpret_cast<const char*>(s.data()),
                    static_cast<std::streamsize>(s.size()));
    }
    return caminho;
}

/// Pasta temporaria nova e vazia (apagada antes, se sobrou de outra execucao).
fs::path pastaNova(const char* nome) {
    const fs::path p = prova::caminhoTemporario(nome);
    std::error_code erro;
    fs::remove_all(p, erro);
    return p;
}

/// Troca a DACL de `caminho` pela descrita em SDDL. E o que um processo do
/// usuario faria para "afrouxar" um registro.
bool trocarDacl(const fs::path& caminho, const std::wstring& sddlDaDacl) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            sddlDaDacl.c_str(), SDDL_REVISION_1, &sd, nullptr)) {
        return false;
    }
    PACL dacl = nullptr;
    BOOL tem = FALSE;
    BOOL padrao = FALSE;
    ::GetSecurityDescriptorDacl(sd, &tem, &dacl, &padrao);
    std::wstring w = caminho.wstring();
    const DWORD r = ::SetNamedSecurityInfoW(
        w.data(), SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr,
        dacl, nullptr);
    ::LocalFree(sd);
    return r == ERROR_SUCCESS;
}

std::wstring largo(const std::string& s) { return std::wstring(s.begin(), s.end()); }

/// Um setor gravado pela interface de `Dispositivo` (com a prioridade padrao).
void escrever(disco::Dispositivo& dev, disco::Lba lba, const std::vector<std::byte>& dados) {
    dev.escreverSetores(lba, 1, dados);
}

disco::RegistroDeDesfazer::Config configProtegida(const fs::path& arquivo,
                                                  const std::string& sidUsuario) {
    disco::RegistroDeDesfazer::Config cfg;
    cfg.arquivoDoRegistro = arquivo.string();
    cfg.exigirArquivoProtegido = true;
    cfg.sidsConfiaveis = {sidUsuario};
    return cfg;
}

}  // namespace

int main() {
    const std::string eu = disco::sidDoUsuarioAtual();

    PROVA("o SID do usuario atual e lido do token do processo") {
        CONFERE(eu.rfind("S-1-5-", 0) == 0);
    }

    PROVA("uma pasta comum do usuario NAO esta protegida para Administradores/SYSTEM") {
        const auto pasta = pastaNova("diskeditor_pp_comum");
        fs::create_directory(pasta);
        const auto c = disco::conferirProtecao(pasta, disco::sidsConfiaveisPadrao());
        // Sem elevacao, o dono e o usuario; elevado, o dono e Administradores,
        // mas a pasta herda do %TEMP% escrita para o usuario. Nos dois casos a
        // reprovacao tem de vir, com um motivo dito.
        CONFERE(!c.protegida);
        CONFERE(!c.motivo.empty());
        fs::remove_all(pasta);
    }

    PROVA("caminho que nao existe nao esta protegido") {
        const auto c = disco::conferirProtecao(pastaNova("diskeditor_pp_inexistente"), {eu});
        CONFERE(!c.protegida);
        CONFERE(c.motivo.find("nao existe") != std::string::npos);
    }

    PROVA("pasta criada protegida confere; outra conta com escrita a reprova") {
        const auto pasta = pastaNova("diskeditor_pp_criada");
        disco::garantirPastaProtegida(pasta, {eu});
        CONFERE(fs::is_directory(pasta));
        const auto c = disco::conferirProtecao(pasta, {eu});
        CONFERE(c.protegida);
        CONFERE_IGUAL(c.motivo, std::string());

        // Chamar de novo sobre a pasta que ja existe e protegida: aceita.
        disco::garantirPastaProtegida(pasta, {eu});

        // "Todos" (WD) com controle total: e a pasta afrouxada.
        CONFERE(trocarDacl(pasta, L"D:P(A;OICI;FA;;;" + largo(eu) + L")(A;OICI;FA;;;WD)"));
        const auto afrouxada = disco::conferirProtecao(pasta, {eu});
        CONFERE(!afrouxada.protegida);
        CONFERE(afrouxada.motivo.find("escrita") != std::string::npos);
        CONFERE_LANCA(disco::garantirPastaProtegida(pasta, {eu}), disco::EscritaNegada);

        // Leitura para todos nao afrouxa: o que importa e quem GRAVA.
        CONFERE(trocarDacl(pasta, L"D:P(A;OICI;FA;;;" + largo(eu) + L")(A;OICI;FR;;;WD)"));
        CONFERE(disco::conferirProtecao(pasta, {eu}).protegida);
        fs::remove_all(pasta);
    }

    PROVA("pasta pre-criada por outro (dono nao confiavel) e recusada, nao consertada") {
        // Uma pasta comum: o dono e o usuario, mas as contas confiaveis aqui
        // sao so SYSTEM - o papel do "outro processo" que chegou antes.
        const auto pasta = pastaNova("diskeditor_pp_precriada");
        fs::create_directory(pasta);
        CONFERE_LANCA(disco::garantirPastaProtegida(pasta, {"S-1-5-18"}), disco::EscritaNegada);
        CONFERE(fs::is_directory(pasta));   // continua la: nada foi "consertado"
        fs::remove_all(pasta);
    }

    PROVA("junction no lugar da pasta e recusada") {
        const auto destino = pastaNova("diskeditor_pp_destino");
        disco::garantirPastaProtegida(destino, {eu});
        const auto juncao = pastaNova("diskeditor_pp_juncao");
        const std::string comando = "cmd /c mklink /J \"" + juncao.string() + "\" \"" +
                                    destino.string() + "\" >nul 2>nul";
        if (std::system(comando.c_str()) == 0 && fs::exists(juncao)) {
            const auto c = disco::conferirProtecao(juncao, {eu});
            CONFERE(!c.protegida);
            CONFERE(c.motivo.find("reparse") != std::string::npos);
            fs::remove(juncao);
        }
        fs::remove_all(destino);
    }

    PROVA("registro protegido: gravado, com o dono trocado, e lido de volta") {
        const auto imagem = fabricarImagem("diskeditor_pp_1.img");
        const auto pasta = pastaNova("diskeditor_pp_reg1");
        const auto arquivo = pasta / "PhysicalDrive9.desfazer.txt";
        {
            auto meio = disco::abrirImagem(imagem, true);
            disco::RegistroDeDesfazer reg(meio, configProtegida(arquivo, eu));
            escrever(reg, 3, setorCheio(0xAB));
            CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{1});
        }
        CONFERE(fs::exists(arquivo));
        CONFERE(disco::conferirProtecao(pasta, {eu}).protegida);
        CONFERE(disco::conferirProtecao(arquivo, {eu}).protegida);

        {
            auto meio = disco::abrirImagem(imagem, true);
            disco::RegistroDeDesfazer reg(meio, configProtegida(arquivo, eu));
            reg.carregarRegistro();
            CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{1});
            CONFERE(reg.desfazer(1));
            CONFERE(meio->ler(3, 1) == setorCheio(0x11));
        }   // o destrutor salva o registro: a limpeza vem depois
        fs::remove_all(pasta);
        fs::remove(imagem);
    }

    PROVA("registro afrouxado depois de gravado NAO e carregado") {
        const auto imagem = fabricarImagem("diskeditor_pp_2.img");
        const auto pasta = pastaNova("diskeditor_pp_reg2");
        const auto arquivo = pasta / "PhysicalDrive9.desfazer.txt";
        {
            auto meio = disco::abrirImagem(imagem, true);
            disco::RegistroDeDesfazer reg(meio, configProtegida(arquivo, eu));
            escrever(reg, 5, setorCheio(0xCD));
        }
        // Outra conta ganha escrita no ARQUIVO: e o registro que um processo
        // sem privilegio poderia ter reescrito.
        CONFERE(trocarDacl(arquivo, L"D:P(A;;FA;;;" + largo(eu) + L")(A;;FA;;;WD)"));

        {
            auto meio = disco::abrirImagem(imagem, true);
            disco::RegistroDeDesfazer reg(meio, configProtegida(arquivo, eu));
            CONFERE_LANCA(reg.carregarRegistro(), disco::EscritaNegada);
            CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{0});
            // E nenhuma escrita nova acontece por cima dele.
            CONFERE_LANCA(escrever(reg, 6, setorCheio(0xEE)), disco::EscritaNegada);
            CONFERE(meio->ler(6, 1) == setorCheio(0x11));
        }
        fs::remove_all(pasta);
        fs::remove(imagem);
    }

    PROVA("pasta do registro sem protecao impede a escrita, e o disco fica intacto") {
        const auto imagem = fabricarImagem("diskeditor_pp_3.img");
        const auto pasta = pastaNova("diskeditor_pp_reg3");
        fs::create_directory(pasta);   // pasta comum: Administradores tem escrita
        {
            auto meio = disco::abrirImagem(imagem, true);
            disco::RegistroDeDesfazer reg(
                meio, configProtegida(pasta / "PhysicalDrive9.desfazer.txt", eu));
            CONFERE_LANCA(escrever(reg, 2, setorCheio(0x99)), disco::EscritaNegada);
            CONFERE(meio->ler(2, 1) == setorCheio(0x11));
            CONFERE_IGUAL(reg.quantidadeDeAnotacoes(), std::size_t{0});
            CONFERE(!fs::exists(pasta / "PhysicalDrive9.desfazer.txt"));
        }
        fs::remove_all(pasta);
        fs::remove(imagem);
    }

    PROVA("pasta afrouxada no meio da sessao: o desfazer recusa ANTES de tocar o disco") {
        // O caso achado no ensaio de 01/12: gravar com a pasta protegida, o
        // Explorer ("Continuar") dar controle total ao usuario, e entao
        // desfazer. Antes, o disco voltava e o registro seguia "pendente".
        const auto imagem = fabricarImagem("diskeditor_pp_4.img");
        const auto pasta = pastaNova("diskeditor_pp_reg4");
        const auto arquivo = pasta / "PhysicalDrive9.desfazer.txt";
        {
            auto meio = disco::abrirImagem(imagem, true);
            disco::RegistroDeDesfazer reg(meio, configProtegida(arquivo, eu));
            escrever(reg, 7, setorCheio(0x5A));
            CONFERE(trocarDacl(pasta, L"D:P(A;OICI;FA;;;" + largo(eu) + L")(A;OICI;FA;;;WD)"));
            CONFERE_LANCA(reg.desfazer(1), disco::EscritaNegada);
            // Disco e registro continuam de acordo: a escrita segue no disco
            // e a anotacao segue pendente.
            CONFERE(meio->ler(7, 1) == setorCheio(0x5A));
            CONFERE(!reg.anotacoes().front().desfeita);
            // Com a pasta protegida de novo, o mesmo desfazer funciona.
            CONFERE(trocarDacl(pasta, L"D:P(A;OICI;FA;;;" + largo(eu) + L")"));
            CONFERE(reg.desfazer(1));
            CONFERE(meio->ler(7, 1) == setorCheio(0x11));
        }
        fs::remove_all(pasta);
        fs::remove(imagem);
    }

    PROVA("imagem continua sem exigencia: o registro fica ao lado dela") {
        CONFERE(!disco::alvoEhDispositivo("teste.img"));
        CONFERE(!disco::alvoEhDispositivo("C:\\imagens\\teste.img"));
        CONFERE(disco::alvoEhDispositivo("\\\\.\\PhysicalDrive2"));
        CONFERE(disco::alvoEhDispositivo("//./PhysicalDrive2"));
    }

    PROVA("uma regra so para 'dispositivo': namespace sim, rede e caminho longo nao") {
        // Dispositivos, em qualquer grafia de namespace.
        CONFERE(disco::alvoEhDispositivo("\\\\?\\PhysicalDrive2"));
        CONFERE(disco::alvoEhDispositivo("//?/PhysicalDrive2"));
        CONFERE(disco::alvoEhDispositivo("\\\\.\\C:"));
        CONFERE(disco::alvoEhDispositivo("\\\\.\\C:\\"));
        CONFERE(disco::alvoEhDispositivo("\\\\.\\GLOBALROOT\\Device\\Harddisk2\\DR0"));
        // Arquivos que tambem comecam por duas barras. Antes de 01/12 eram
        // tratados como dispositivo pelo registro de desfazer.
        CONFERE(!disco::alvoEhDispositivo("\\\\servidor\\pasta\\x.img"));
        CONFERE(!disco::alvoEhDispositivo("//servidor/pasta/x.img"));
        CONFERE(!disco::alvoEhDispositivo("\\\\?\\C:\\imagens\\x.img"));
        CONFERE(!disco::alvoEhDispositivo("\\\\?\\UNC\\servidor\\pasta\\x.img"));
        CONFERE(!disco::alvoEhDispositivo("\\\\"));
        // E o registro de uma imagem de rede fica ao lado dela, nao no
        // %ProgramData%.
        CONFERE_IGUAL(disco::caminhoPadraoDoRegistro("\\\\servidor\\pasta\\x.img"),
                      std::string("\\\\servidor\\pasta\\x.img.desfazer.txt"));
    }

    PROVA("abrirImagem recusa um dispositivo: o disco do sistema nao escapa por ela") {
        // Aberto como "imagem", um disco fisico passaria por fora da recusa
        // do disco do sistema. A recusa vem antes de qualquer tentativa de
        // abrir, entao vale mesmo sem administrador.
        CONFERE_LANCA(disco::abrirImagem("\\\\.\\PhysicalDrive0", true), disco::ErroDeDispositivo);
        CONFERE_LANCA(disco::abrirImagem("\\\\?\\PhysicalDrive0", true), disco::ErroDeDispositivo);
        CONFERE_LANCA(disco::abrirImagem("//./C:", false), disco::ErroDeDispositivo);
    }

    PROVA("o registro de disco fisico vai para %ProgramData%\\DiskEditor") {
        const fs::path caminho = disco::caminhoPadraoDoRegistro("\\\\.\\PhysicalDrive2");
        CONFERE_IGUAL(caminho.filename().string(), std::string("PhysicalDrive2.desfazer.txt"));
        CONFERE_IGUAL(caminho.parent_path().filename().string(), std::string("DiskEditor"));
        const char* dados = std::getenv("ProgramData");
        if (dados != nullptr) {
            CONFERE(fs::path(dados) == caminho.parent_path().parent_path());
        }
        // E NAO no %LOCALAPPDATA%, que qualquer processo do usuario grava.
        if (const char* local = std::getenv("LOCALAPPDATA"); local != nullptr) {
            CONFERE(caminho.string().rfind(local, 0) != 0);
        }
    }

    return prova::resultado();
}
