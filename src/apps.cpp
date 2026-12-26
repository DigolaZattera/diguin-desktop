#include "pch.h"
#include "apps.h"
#include "config.h"
#include "util.h"
#include <winver.h>

namespace apps {

using namespace winrt;

namespace {

struct IconEntry
{
    com_ptr<ID2D1Bitmap1> bmp;
    bool loading = false;
    bool failed = false;
    std::vector<std::function<void()>> waiters;
};

struct State
{
    std::vector<App> list;
    std::unordered_map<std::wstring, size_t> byId;  // id em minúsculas
    std::unordered_map<std::wstring, size_t> byExe; // executável em minúsculas
    std::unordered_map<std::wstring, std::vector<size_t>> byDir;
    std::unordered_map<std::wstring, int> exeCache; // heurística já resolvida (-1 = nenhum)
    std::unordered_set<std::wstring> stopDirs;
    std::wstring winDir;
    bool ready = false;
    bool loading = false;
    double loadedAt = 0;
    std::vector<std::function<void()>> listeners;
    std::map<std::pair<std::wstring, int>, IconEntry> icons;
    std::unordered_map<std::wstring, std::wstring> names;
    std::unordered_set<std::wstring> unknown;
    std::unordered_map<std::wstring, HWND> hosts;         // item em Java → janela que o representa
    std::unordered_map<std::wstring, gfx::Pixels> hostIcons;
    std::vector<std::function<void()>> iconListeners;
};

State& st()
{
    static State s;
    return s;
}

std::wstring shellString(IShellItem2* item, const PROPERTYKEY& key)
{
    PWSTR s = nullptr;
    std::wstring out;
    if (item && SUCCEEDED(item->GetString(key, &s)) && s)
    {
        out = s;
        CoTaskMemFree(s);
    }
    return out;
}

bool looksLikeDocument(const std::wstring& lowerId)
{
    if (lowerId.find(L"://") != std::wstring::npos) return true;
    for (auto ext : { L".url", L".htm", L".html", L".chm", L".txt", L".pdf", L".rtf", L".website" })
        if (util::endsWith(lowerId, ext)) return true;
    return false;
}

constexpr const wchar_t* kSteamGame = L"steam://rungameid/";

std::vector<App> enumerate()
{
    std::vector<App> out;
    com_ptr<IShellItem> folder;
    if (FAILED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(folder.put())))) return out;
    com_ptr<IEnumShellItems> en;
    if (FAILED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(en.put())))) return out;
    std::unordered_set<std::wstring> seen;
    for (;;)
    {
        com_ptr<IShellItem> item;
        ULONG got = 0;
        if (en->Next(1, item.put(), &got) != S_OK || !got) break;
        auto item2 = item.try_as<IShellItem2>();
        App a;
        PWSTR s = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &s)) && s)
        {
            a.name = util::trim(s);
            CoTaskMemFree(s);
        }
        a.id = shellString(item2.get(), PKEY_AppUserModel_ID);
        if (a.id.empty())
        {
            s = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &s)) && s)
            {
                a.id = s;
                CoTaskMemFree(s);
            }
        }
        if (a.name.empty() || a.id.empty()) continue;
        std::wstring lowId = util::lower(a.id);
        if (!seen.insert(lowId).second) continue;
        a.packaged = a.id.find(L'!') != std::wstring::npos;
        a.exe = util::lower(shellString(item2.get(), PKEY_Link_TargetParsingPath));
        bool game = util::startsWith(a.exe, kSteamGame); // atalho de jogo criado pela Steam
        std::wstring lowName = util::lower(a.name);
        if (util::startsWith(lowName, L"uninstall") || util::startsWith(lowName, L"desinstalar") || util::startsWith(lowName, L"remover ")) continue;
        if (lowName.find(L"readme") != std::wstring::npos || lowName.find(L"release notes") != std::wstring::npos || lowName.find(L"documentation") != std::wstring::npos) continue;
        if (game)
        {
            a.id = lowId = a.exe;
            a.exe.clear();
        }
        else if (!a.packaged)
        {
            if (util::startsWith(a.exe, L"::"))
                a.exe.clear(); // item do Shell (Explorador, Painel de Controle, Executar…)
            else if (!a.exe.empty())
            {
                bool program = false;
                for (auto ext : { L".exe", L".msc", L".cpl", L".bat", L".cmd", L".appref-ms" })
                    if (util::endsWith(a.exe, ext)) program = true;
                if (!program) continue; // pastas, sites e documentos do menu Iniciar
                std::wstring stem = util::fileStem(a.exe);
                if (stem.find(L"unins") != std::wstring::npos || stem == L"uninstall") continue;
            }
            else if (looksLikeDocument(lowId))
                continue;
        }
        a.key = util::fold(a.name);
        out.push_back(std::move(a));
    }
    std::sort(out.begin(), out.end(), [](const App& x, const App& y) {
        return CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS, x.name.c_str(), -1, y.name.c_str(), -1, nullptr, nullptr, 0) == CSTR_LESS_THAN;
    });
    return out;
}

void install(std::vector<App> list)
{
    auto& s = st();
    s.list = std::move(list);
    s.byId.clear();
    s.byExe.clear();
    s.byDir.clear();
    s.exeCache.clear();
    for (size_t i = 0; i < s.list.size(); ++i)
    {
        const App& a = s.list[i];
        s.byId.emplace(util::lower(a.id), i);
        if (!a.exe.empty())
        {
            // vários atalhos podem apontar para o mesmo programa (ex.: cmd.exe):
            // fica o atalho "canônico", cujo identificador termina no próprio executável
            auto [it, fresh] = s.byExe.emplace(a.exe, i);
            if (!fresh)
            {
                std::wstring file = L"\\" + util::fileName(a.exe);
                bool mine = util::endsWith(util::lower(a.id), file);
                bool theirs = util::endsWith(util::lower(s.list[it->second].id), file);
                if (mine && !theirs) it->second = i;
            }
            s.byDir[util::parentDir(a.exe)].push_back(i);
        }
    }
    s.ready = true;
    s.loading = false;
    s.loadedAt = util::now();
    auto listeners = s.listeners;
    for (auto& fn : listeners)
        if (fn) fn();
}

// Recorta as bordas transparentes para que todos os ícones ocupem o mesmo quadrado.
RECT contentBounds(const gfx::Pixels& px)
{
    int minX = px.w, minY = px.h, maxX = -1, maxY = -1;
    for (int y = 0; y < px.h; ++y)
    {
        const uint8_t* row = px.data.data() + (size_t)y * px.w * 4;
        for (int x = 0; x < px.w; ++x)
        {
            if (row[x * 4 + 3] > 14)
            {
                if (x < minX) minX = x;
                if (x > maxX) maxX = x;
                if (y < minY) minY = y;
                if (y > maxY) maxY = y;
            }
        }
    }
    if (maxX < 0) return RECT{ 0, 0, px.w, px.h };
    return RECT{ minX, minY, maxX + 1, maxY + 1 };
}

gfx::Pixels cropSquare(const gfx::Pixels& px, const RECT& b)
{
    int side = std::max(b.right - b.left, b.bottom - b.top);
    if (side >= px.w && side >= px.h) return px;
    int cx = (b.left + b.right) / 2, cy = (b.top + b.bottom) / 2;
    int x0 = cx - side / 2, y0 = cy - side / 2;
    gfx::Pixels out;
    out.w = out.h = side;
    out.data.assign((size_t)side * side * 4, 0);
    for (int y = 0; y < side; ++y)
    {
        int sy = y0 + y;
        if (sy < 0 || sy >= px.h) continue;
        int sx0 = std::max(0, x0), sx1 = std::min(px.w, x0 + side);
        if (sx1 <= sx0) continue;
        memcpy(out.data.data() + ((size_t)y * side + (sx0 - x0)) * 4, px.data.data() + ((size_t)sy * px.w + sx0) * 4, (size_t)(sx1 - sx0) * 4);
    }
    return out;
}

std::wstring parsingFor(const std::wstring& item)
{
    if (util::startsWith(item, L"app:")) return L"shell:AppsFolder\\" + item.substr(4);
    if (util::startsWith(item, L"exe:")) return item.substr(4);
    if (util::startsWith(item, L"file:")) return item.substr(5);
    return item;
}

gfx::Pixels loadIconPixels(const std::wstring& item, int size)
{
    gfx::Pixels px;
    if (item == L"diguin:trash")
        px = gfx::stockIcon(SIID_RECYCLER, std::max(size, 64));
    else if (item == L"diguin:trash-full")
        px = gfx::stockIcon(SIID_RECYCLERFULL, std::max(size, 64));
    else if (util::startsWith(item, L"stock:"))
        px = gfx::stockIcon((SHSTOCKICONID)_wtoi(item.c_str() + 6), std::max(size, 32));
    else
    {
        std::wstring parsing = parsingFor(item);
        px = gfx::shellIcon(parsing, size);
        if (px.ok())
        {
            RECT b = contentBounds(px);
            float f = (float)std::max(b.right - b.left, b.bottom - b.top) / (float)std::max(px.w, px.h);
            if (f > 0.05f && f < 0.80f && size < 256)
            {
                int bigger = std::min(256, (int)std::ceil(size / f));
                if (bigger > size)
                {
                    gfx::Pixels again = gfx::shellIcon(parsing, bigger);
                    if (again.ok()) px = std::move(again);
                }
            }
        }
    }
    if (!px.ok()) px = gfx::stockIcon(SIID_APPLICATION, std::max(size, 32));
    if (px.ok()) px = cropSquare(px, contentBounds(px));
    return px;
}

std::wstring fileDescription(const std::wstring& path)
{
    DWORD handle = 0;
    DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (!size) return L"";
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return L"";
    struct Lang { WORD lang, code; }* langs = nullptr;
    UINT len = 0;
    std::vector<std::wstring> blocks;
    if (VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", (void**)&langs, &len) && langs)
        for (UINT i = 0; i < len / sizeof(Lang); ++i) blocks.push_back(util::format(L"\\StringFileInfo\\%04x%04x\\", langs[i].lang, langs[i].code));
    blocks.push_back(L"\\StringFileInfo\\040904b0\\");
    blocks.push_back(L"\\StringFileInfo\\040904e4\\");
    for (auto& block : blocks)
    {
        for (auto field : { L"FileDescription", L"ProductName" })
        {
            wchar_t* value = nullptr;
            UINT n = 0;
            if (VerQueryValueW(data.data(), (block + field).c_str(), (void**)&value, &n) && value && n > 1)
            {
                std::wstring v = util::trim(value);
                if (!v.empty()) return v;
            }
        }
    }
    return L"";
}

void execute(std::wstring target, std::wstring args, std::wstring dir, bool admin)
{
    util::taskWorker().run([target = std::move(target), args = std::move(args), dir = std::move(dir), admin] {
        SHELLEXECUTEINFOW sei{ sizeof(sei) };
        sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_LOG_USAGE;
        sei.lpFile = target.c_str();
        sei.lpParameters = args.empty() ? nullptr : args.c_str();
        sei.lpDirectory = dir.empty() ? nullptr : dir.c_str();
        sei.lpVerb = admin ? L"runas" : nullptr;
        sei.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&sei)) util::log(L"apps: falha ao abrir %s (%u)", target.c_str(), GetLastError());
    });
}

} // namespace

void onChanged(std::function<void()> fn) { st().listeners.push_back(std::move(fn)); }
bool ready() { return st().ready; }
const std::vector<App>& all() { return st().list; }
std::wstring itemId(const App& a) { return L"app:" + a.id; }

void refresh(bool force)
{
    auto& s = st();
    if (s.loading) return;
    if (!force && s.ready && util::now() - s.loadedAt < 45.0) return;
    s.loading = true;
    util::taskWorker().run([] {
        auto list = enumerate();
        util::post([list = std::move(list)]() mutable {
            auto& s = st();
            // evita avisar todo mundo quando nada mudou
            bool same = s.ready && list.size() == s.list.size();
            if (same)
                for (size_t i = 0; i < list.size(); ++i)
                    if (list[i].id != s.list[i].id || list[i].name != s.list[i].name || list[i].exe != s.list[i].exe)
                    {
                        same = false;
                        break;
                    }
            if (same)
            {
                s.loading = false;
                s.loadedAt = util::now();
                return;
            }
            install(std::move(list));
        });
    });
}

void init()
{
    auto& s = st();
    wchar_t win[MAX_PATH]{};
    GetWindowsDirectoryW(win, MAX_PATH);
    s.winDir = util::lower(win);
    for (auto id : { FOLDERID_ProgramFiles, FOLDERID_ProgramFilesX86, FOLDERID_ProgramData, FOLDERID_LocalAppData, FOLDERID_RoamingAppData, FOLDERID_UserProgramFiles, FOLDERID_Profile, FOLDERID_Desktop, FOLDERID_Downloads, FOLDERID_Documents })
    {
        std::wstring p = util::lower(util::knownFolder(id));
        if (!p.empty()) s.stopDirs.insert(p);
    }
    gfx::onDeviceReset([] { dropIcons(); });
    refresh(true);
}

const App* find(const std::wstring& aumid)
{
    auto& s = st();
    auto it = s.byId.find(util::lower(aumid));
    return it == s.byId.end() ? nullptr : &s.list[it->second];
}

// Jogos moram dentro da pasta da loja (Steam\steamapps\common\Jogo\...), mas são outro programa.
// A Steam anota em steamapps\appmanifest_<id>.acf o nome e a pasta de cada um.
struct SteamGame
{
    std::wstring id, name;
};

SteamGame steamGame(const std::wstring& exePath)
{
    SteamGame g;
    std::wstring low = util::lower(exePath);
    const std::wstring mark = L"\\steamapps\\common\\";
    size_t at = low.find(mark);
    if (at == std::wstring::npos) return g;
    size_t from = at + mark.size(), to = low.find(L'\\', from);
    if (to == std::wstring::npos) return g;
    std::wstring folder = low.substr(from, to - from), dir = exePath.substr(0, at) + L"\\steamapps\\";
    auto field = [](const std::string& text, const char* key) -> std::wstring {
        size_t k = text.find(std::string("\"") + key + "\"");
        if (k == std::string::npos) return L"";
        size_t a = text.find('"', k + strlen(key) + 2);
        size_t b = a == std::string::npos ? a : text.find('"', a + 1);
        return b == std::string::npos ? L"" : util::widen(text.substr(a + 1, b - a - 1));
    };
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"appmanifest_*.acf").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return g;
    do
    {
        HANDLE file = CreateFileW((dir + fd.cFileName).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (file == INVALID_HANDLE_VALUE) continue;
        std::string text(4096, '\0'); // os campos ficam no começo
        DWORD n = 0;
        ReadFile(file, text.data(), (DWORD)text.size(), &n, nullptr);
        CloseHandle(file);
        text.resize(n);
        if (util::lower(field(text, "installdir")) != folder) continue;
        g.id = field(text, "appid");
        g.name = util::trim(field(text, "name"));
    } while (g.id.empty() && FindNextFileW(h, &fd));
    FindClose(h);
    return g;
}

const App* findByExe(const std::wstring& exePath)
{
    auto& s = st();
    if (exePath.empty()) return nullptr;
    std::wstring low = util::lower(exePath);
    auto it = s.byExe.find(low);
    if (it != s.byExe.end()) return &s.list[it->second];
    auto cached = s.exeCache.find(low);
    if (cached != s.exeCache.end()) return cached->second < 0 ? nullptr : &s.list[cached->second];

    int found = -1;
    if (low.find(L"\\steamapps\\") != std::wstring::npos)
    {
        // com atalho no menu Iniciar, a janela e o atalho são o mesmo ícone; sem atalho, o jogo vai por conta própria
        auto g = s.byId.find(kSteamGame + steamGame(exePath).id);
        if (g != s.byId.end()) found = (int)g->second;
    }
    else if (!util::startsWith(low, s.winDir))
    {
        std::wstring stem = util::fileStem(low);
        std::wstring dir = util::parentDir(low);
        for (int level = 0; level < 4 && dir.size() > 3; ++level)
        {
            if (s.stopDirs.count(dir)) break;
            std::wstring folder = util::fileName(dir);
            if (folder == L"games" || folder == L"jogos") break; // bibliotecas de outras lojas: cada pasta aí dentro é um jogo
            auto d = s.byDir.find(dir);
            if (d != s.byDir.end())
            {
                if (d->second.size() == 1)
                    found = (int)d->second[0];
                else
                    for (size_t idx : d->second)
                    {
                        std::wstring other = util::fileStem(s.list[idx].exe);
                        if (stem.find(other) != std::wstring::npos || other.find(stem) != std::wstring::npos)
                        {
                            found = (int)idx;
                            break;
                        }
                    }
                break;
            }
            dir = util::parentDir(dir);
        }
    }
    s.exeCache[low] = found;
    return found < 0 ? nullptr : &s.list[found];
}

std::wstring name(const std::wstring& item)
{
    auto& s = st();
    if (util::startsWith(item, L"app:"))
    {
        std::wstring id = item.substr(4);
        if (auto* a = find(id)) return a->name;
        // sem catálogo: usa o trecho final do identificador
        size_t bang = id.find(L'!');
        std::wstring base = bang == std::wstring::npos ? id : id.substr(0, bang);
        size_t slash = base.find_last_of(L'\\');
        if (slash != std::wstring::npos) base = util::fileStem(base.substr(slash + 1));
        size_t under = base.find(L'_');
        if (under != std::wstring::npos && bang != std::wstring::npos) base = base.substr(0, under);
        size_t dot = base.find_last_of(L'.');
        if (dot != std::wstring::npos && dot + 1 < base.size() && bang != std::wstring::npos) base = base.substr(dot + 1);
        return base;
    }
    if (util::startsWith(item, L"exe:"))
    {
        std::wstring path = item.substr(4);
        auto it = s.names.find(path);
        if (it != s.names.end()) return it->second;
        std::wstring n = steamGame(path).name; // muitos jogos se descrevem com nomes internos
        if (n.empty()) n = fileDescription(path);
        if (n.empty()) n = util::fileStem(path);
        s.names[path] = n;
        return n;
    }
    if (util::startsWith(item, L"file:")) return util::fileName(item.substr(5));
    if (item == L"diguin:launchpad") return L"Launchpad";
    if (item == L"diguin:trash") return L"Lixeira";
    return item;
}

std::wstring pathOf(const std::wstring& item)
{
    if (util::startsWith(item, L"app:"))
    {
        if (auto* a = find(item.substr(4))) return a->exe;
        return L"";
    }
    if (util::startsWith(item, L"exe:")) return item.substr(4);
    if (util::startsWith(item, L"file:")) return item.substr(5);
    return L"";
}

void unknownExe(const std::wstring& path)
{
    auto& s = st();
    std::wstring low = util::lower(path);
    if (!s.ready || util::startsWith(low, s.winDir) || !s.unknown.insert(low).second) return;
    if (util::now() - s.loadedAt > 20) refresh(true);
}

void onIconChanged(std::function<void()> fn) { st().iconListeners.push_back(std::move(fn)); }

static void fetchWindowIcon(const std::wstring& item, HWND hwnd)
{
    util::taskWorker().run([item, hwnd] {
        DWORD_PTR icon = 0;
        for (WPARAM kind : { (WPARAM)ICON_BIG, (WPARAM)ICON_SMALL2 })
            if (!icon) SendMessageTimeoutW(hwnd, WM_GETICON, kind, 0, SMTO_ABORTIFHUNG, 300, &icon);
        if (!icon) icon = GetClassLongPtrW(hwnd, GCLP_HICON);
        HICON copy = icon ? CopyIcon(reinterpret_cast<HICON>(icon)) : nullptr;
        if (!copy) return;
        gfx::Pixels px = gfx::pixelsFromHICON(copy);
        DestroyIcon(copy);
        if (!px.ok()) return;
        px = cropSquare(px, contentBounds(px));
        util::post([item, px = std::move(px)]() mutable {
            auto& s = st();
            auto& old = s.hostIcons[item];
            if (old.w == px.w && old.h == px.h && old.data == px.data) return;
            old = std::move(px);
            std::erase_if(s.icons, [&](auto& e) { return e.first.first == item && !e.second.loading; });
            auto copy = s.iconListeners;
            for (auto& fn : copy) fn();
        });
    });
}

void adoptWindow(const std::wstring& item, HWND hwnd, const std::wstring& title)
{
    if (!util::startsWith(item, L"exe:") || title.empty()) return;
    std::wstring stem = util::lower(util::fileStem(item));
    if (stem != L"javaw" && stem != L"java") return;
    auto& s = st();
    auto& host = s.hosts[item];
    if (host != hwnd && IsWindow(host) && IsWindowVisible(host)) return;
    // "Minecraft* 1.20.1 - Um jogador" → "Minecraft 1.20.1"
    std::wstring n = util::trim(util::replaceAll(title.substr(0, title.find(L" - ")), L"*", L""));
    if (!n.empty()) s.names[item.substr(4)] = n;
    if (host == hwnd) return;
    host = hwnd;
    // o jogo costuma trocar o próprio ícone enquanto carrega
    for (UINT ms : { 1u, 2500u, 9000u })
        util::after(ms, [item, hwnd] {
            if (IsWindow(hwnd)) fetchWindowIcon(item, hwnd);
        });
}

void launch(const std::wstring& item, bool admin)
{
    if (item.empty()) return;
    bumpUsage(item);
    if (util::startsWith(item, L"app:") && util::startsWith(item.substr(4), kSteamGame))
        execute(item.substr(4), L"", L"", false); // quem abre é a Steam
    else if (util::startsWith(item, L"app:"))
        execute(L"shell:AppsFolder\\" + item.substr(4), L"", L"", admin);
    else if (util::startsWith(item, L"exe:") || util::startsWith(item, L"file:"))
    {
        std::wstring path = item.substr(item[0] == L'e' ? 4 : 5);
        execute(path, L"", util::startsWith(item, L"exe:") ? util::parentDir(path) : L"", admin);
    }
    else if (util::startsWith(item, L"uri:"))
        execute(item.substr(4), L"", L"", false);
}

void reveal(const std::wstring& path)
{
    util::taskWorker().run([path] {
        PIDLIST_ABSOLUTE pidl = nullptr;
        if (FAILED(SHParseDisplayName(path.c_str(), nullptr, &pidl, 0, nullptr)) || !pidl) return;
        SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        CoTaskMemFree(pidl);
    });
}

void openPath(const std::wstring& pathOrUri, const std::wstring& args) { execute(pathOrUri, args, L"", false); }

void openLocation(const std::wstring& item)
{
    std::wstring path = pathOf(item);
    if (path.empty())
    {
        execute(L"shell:AppsFolder", L"", L"", false);
        return;
    }
    util::taskWorker().run([path] {
        PIDLIST_ABSOLUTE pidl = nullptr;
        if (SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, &pidl, 0, nullptr)) && pidl)
        {
            SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
            CoTaskMemFree(pidl);
        }
    });
}

com_ptr<ID2D1Bitmap1> icon(const std::wstring& item, int sizePx, std::function<void()> readyFn)
{
    auto& s = st();
    sizePx = std::clamp(sizePx, 16, 256);
    auto key = std::make_pair(item, sizePx);
    IconEntry& e = s.icons[key];
    if (e.bmp || e.failed) return e.bmp;
    if (auto own = s.hostIcons.find(item); own != s.hostIcons.end() && !e.loading) return e.bmp = gfx::bitmapFromPixels(own->second);
    if (readyFn) e.waiters.push_back(std::move(readyFn));
    if (!e.loading)
    {
        e.loading = true;
        util::iconWorker().run([item, sizePx, key] {
            gfx::Pixels px = loadIconPixels(item, sizePx);
            util::post([px = std::move(px), key]() mutable {
                auto& s = st();
                auto it = s.icons.find(key);
                if (it == s.icons.end()) return;
                it->second.bmp = gfx::bitmapFromPixels(px);
                it->second.failed = !it->second.bmp;
                it->second.loading = false;
                auto waiters = std::move(it->second.waiters);
                it->second.waiters.clear();
                for (auto& fn : waiters)
                    if (fn) fn();
            });
        });
    }
    return nullptr;
}

void dropIcons(bool onlyLarge)
{
    auto& s = st();
    for (auto it = s.icons.begin(); it != s.icons.end();)
    {
        if (onlyLarge && it->first.second < 72)
            ++it;
        else if (it->second.loading)
        {
            it->second.bmp = nullptr;
            ++it;
        }
        else
            it = s.icons.erase(it);
    }
}

} // namespace apps
