#include "pch.h"
#include "report.h"
#include "app.h"
#include "apps.h"
#include "config.h"
#include "gfx.h"
#include "shell.h"
#include "ui.h"
#include "util.h"
#include "version.h"
#include <lmcons.h>

namespace report {
namespace {

const wchar_t* kWinKey = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";

std::wstring windowsVersion()
{
    auto text = [](const wchar_t* name) { return util::regString(HKEY_LOCAL_MACHINE, kWinKey, name).value_or(L"?"); };
    std::wstring build = text(L"CurrentBuildNumber");
    // o registro diz "Windows 10" até no 11
    return util::format(L"Windows %d %s (%s.%u)", _wtoi(build.c_str()) >= 22000 ? 11 : 10, text(L"DisplayVersion").c_str(), build.c_str(), util::regDword(HKEY_LOCAL_MACHINE, kWinKey, L"UBR").value_or(0));
}

std::wstring screens()
{
    std::wstring out;
    for (HMONITOR m : app::monitors())
    {
        RECT r = ui::monitorRect(m, false), w = ui::monitorRect(m, true);
        out += util::format(L"tela: %dx%d em %d,%d  escala %d%%  livre %dx%d\n", r.right - r.left, r.bottom - r.top, r.left, r.top, (int)std::lround(ui::scaleForMonitor(m) * 100), w.right - w.left, w.bottom - w.top);
    }
    return out;
}

std::wstring graphics()
{
    std::wstring out;
    winrt::com_ptr<IDXGIFactory1> f;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(f.put())))) return out;
    for (UINT i = 0; i < 8; ++i)
    {
        winrt::com_ptr<IDXGIAdapter1> a;
        DXGI_ADAPTER_DESC1 d{};
        if (f->EnumAdapters1(i, a.put()) != S_OK) break;
        if (SUCCEEDED(a->GetDesc1(&d))) out += util::format(L"vídeo: %s\n", d.Description);
    }
    return out;
}

// as últimas linhas de um registro, a partir do começo de uma linha
std::wstring tail(const std::wstring& path, size_t bytes)
{
    auto data = util::readFile(path);
    if (!data || data->empty()) return L"(vazio)\n";
    size_t from = data->size() > bytes ? data->find('\n', data->size() - bytes) : 0;
    return util::widen(std::string_view(*data).substr(from == std::string::npos ? 0 : from));
}

// Só as preferências do próprio Diguin. Apps fixados, contagem de uso e caminhos ficam de fora.
std::wstring settings()
{
    std::wstring out;
    util::Ini ini;
    if (!ini.load(util::dataDir() + L"\\config.ini")) return L"(sem preferências)\n";
    for (auto sec : { L"Geral", L"Aparencia", L"Barra", L"Dock", L"Spotlight" })
    {
        out += util::format(L"[%s]", sec);
        for (auto& [k, v] : ini.entries(sec)) out += L" " + k + L"=" + v;
        out += L"\n";
    }
    return out;
}

void hide(std::wstring& text, const std::wstring& what, const std::wstring& with)
{
    if (what.size() < 3) return;
    std::wstring low = util::lower(text), key = util::lower(what), out;
    size_t at = 0;
    for (size_t hit; (hit = low.find(key, at)) != std::wstring::npos; at = hit + key.size()) out += text.substr(at, hit - at) + with;
    text = out + text.substr(at);
}

} // namespace

std::wstring create(const std::wstring& dir)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    saveConfigNow();
    std::wstring body = util::format(L"Diguin %s  ·  %04d-%02d-%02d %02d:%02d\n%s\n", TEXT(DIGUIN_VERSION), t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, windowsVersion().c_str());
    body += screens() + graphics();
    body += util::format(L"instalado: %d  barra oculta: %d  Alt+Espaço: %d  tecla Windows: %d  tema escuro: %d\n", shell::runningInstalled(), shell::taskbarHidden(), shell::altSpaceOk(), shell::winKeyOk(), gfx::theme().dark);
    body += L"\n===== preferências\n" + settings();
    body += L"\n===== travamentos\n" + tail(util::dataDir() + L"\\travamentos.log", 8 * 1024);
    body += L"\n===== registro\n" + tail(util::dataDir() + L"\\diguin.log", 60 * 1024);

    // o nome da pessoa e o do computador não vão junto
    wchar_t user[UNLEN + 1]{}, machine[MAX_COMPUTERNAME_LENGTH + 1]{};
    DWORD nu = ARRAYSIZE(user), nm = ARRAYSIZE(machine);
    hide(body, util::knownFolder(FOLDERID_Profile), L"%USERPROFILE%");
    if (GetUserNameW(user, &nu)) hide(body, user, L"(usuário)");
    if (GetComputerNameW(machine, &nm)) hide(body, machine, L"(computador)");

    std::wstring file = (dir.empty() ? util::knownFolder(FOLDERID_Desktop) : dir) + util::format(L"\\Diguin - problema %04d-%02d-%02d %02d%02d%02d.txt", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    std::wstring lines = util::replaceAll(util::replaceAll(body, L"\r", L""), L"\n", L"\r\n");
    return util::writeFile(file, "\xEF\xBB\xBF" + util::narrow(lines)) ? file : L"";
}

void ask()
{
    ui::confirm(L"Relatar um problema", L"Cria um arquivo de texto na Área de Trabalho para você mandar a quem te passou o Diguin.\n\nVão nele: versão do Windows, telas, placa de vídeo, preferências do Diguin e o registro do que ele fez, que cita apps abertos. "
                                        L"Seu nome de usuário é retirado. Nada é enviado sozinho.",
                L"Criar arquivo", false, [] {
                    std::wstring file = create();
                    if (file.empty())
                        ui::confirm(L"Não deu para criar o arquivo", L"Confira se há espaço na Área de Trabalho e tente de novo.", L"Entendi", false, [] {});
                    else
                        apps::reveal(file);
                });
}

} // namespace report
