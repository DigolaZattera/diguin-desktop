#include "pch.h"
#include "background.h"
#include "app.h"
#include "apps.h"
#include "bar.h"
#include "config.h"
#include "dock.h"
#include "gfx.h"
#include "tray.h"
#include "ui.h"
#include "util.h"
#include "wins.h"

namespace background {

using gfx::Color;
using ui::ID;
using ui::Rect;

namespace {

struct Proc
{
    DWORD pid = 0;
    std::wstring path, aumid;
    bool known = false;  // o Windows já viu um ícone de bandeja dele
    bool frozen = false; // app da loja suspenso: não está fazendo nada
    bool gui = false;    // tem alguma janela, mesmo escondida (programas de terminal não têm)
    std::wstring item;
};

struct State
{
    std::vector<Proc> procs;
    std::vector<App> lost;
    std::unordered_map<DWORD, std::wstring> items;
    std::unordered_set<DWORD> asked;
    std::unordered_set<std::wstring> quitting;
    std::vector<std::function<void()>> listeners;
    std::vector<std::function<void()>> waiting; // querem saber quando a leitura terminar
    UINT_PTR timer = 0;
    double scannedAt = -1000;
    bool scanning = false, queued = false, started = false;
};

State& st()
{
    static State s;
    return s;
}

// O Windows anota aqui todo programa que já pôs um ícone na bandeja (Windows 11).
std::unordered_set<std::wstring> knownTrayApps()
{
    std::unordered_set<std::wstring> out;
    HKEY root = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings", 0, KEY_READ, &root)) return out;
    wchar_t name[128];
    for (DWORD i = 0;; ++i)
    {
        DWORD n = ARRAYSIZE(name);
        if (RegEnumKeyExW(root, i, name, &n, nullptr, nullptr, nullptr, nullptr)) break;
        auto path = util::regString(root, name, L"ExecutablePath");
        if (!path || path->empty()) continue;
        std::wstring p = *path;
        GUID id{};
        if (size_t end = p.find(L'}'); p[0] == L'{' && end != std::wstring::npos && SUCCEEDED(CLSIDFromString(p.substr(0, end + 1).c_str(), &id))) p = util::knownFolder(id) + p.substr(end + 1);
        out.insert(util::lower(p));
    }
    RegCloseKey(root);
    return out;
}

bool isFrozen(HANDLE proc)
{
    struct Extended
    {
        SIZE_T size;
        ULONG_PTR basic[6];
        ULONG flags;
    } info{ sizeof(Extended) };
    using Query = LONG(NTAPI*)(HANDLE, int, void*, ULONG, ULONG*);
    static Query query = reinterpret_cast<Query>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess"));
    return query && query(proc, 0, &info, sizeof(info), nullptr) >= 0 && (info.flags & 0x10) != 0;
}

std::vector<Proc> readProcesses()
{
    std::vector<Proc> out;
    auto known = knownTrayApps();
    DWORD me = GetCurrentProcessId(), session = 0;
    ProcessIdToSessionId(me, &session);
    wchar_t win[MAX_PATH]{};
    GetWindowsDirectoryW(win, MAX_PATH);
    std::wstring winDir = util::lower(win) + L"\\";
    std::wstring mine = util::lower(util::fileName(util::exePath()));
    std::unordered_set<DWORD> gui;
    EnumWindows(
        [](HWND h, LPARAM lp) -> BOOL {
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            reinterpret_cast<std::unordered_set<DWORD>*>(lp)->insert(pid);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&gui));
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W pe{ sizeof(pe) };
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
    {
        DWORD s = 0;
        if (pe.th32ProcessID == me || !ProcessIdToSessionId(pe.th32ProcessID, &s) || s != session) continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (!h) continue;
        Proc p;
        p.pid = pe.th32ProcessID;
        wchar_t buf[1024];
        DWORD n = ARRAYSIZE(buf);
        if (QueryFullProcessImageNameW(h, 0, buf, &n)) p.path.assign(buf, n);
        UINT32 k = ARRAYSIZE(buf);
        if (GetApplicationUserModelId(h, &k, buf) == ERROR_SUCCESS && k > 1) p.aumid = buf;
        p.frozen = isFrozen(h);
        CloseHandle(h);
        std::wstring low = util::lower(p.path);
        if (low.empty() || util::startsWith(low, winDir) || util::fileName(low) == mine) continue; // o nosso vigia também roda
        p.known = known.count(low) != 0;
        p.gui = gui.count(p.pid) != 0;
        out.push_back(std::move(p));
    }
    CloseHandle(snap);
    return out;
}

void notify()
{
    auto copy = st().listeners;
    for (auto& fn : copy) fn();
}

bool isSystem(const std::wstring& item)
{
    static const std::wstring winDir = [] {
        wchar_t win[MAX_PATH]{};
        GetWindowsDirectoryW(win, MAX_PATH);
        return util::lower(win) + L"\\";
    }();
    return item == L"app:Microsoft.Windows.Explorer" || util::startsWith(util::lower(apps::pathOf(item)), winDir);
}

// Pede só a este programa que registre o ícone de novo (é o aviso de quando o Explorer reinicia).
void askFor(DWORD pid)
{
    EnumWindows(
        [](HWND h, LPARAM lp) -> BOOL {
            static const UINT created = RegisterWindowMessageW(L"TaskbarCreated");
            DWORD p = 0;
            GetWindowThreadProcessId(h, &p);
            if (p == (DWORD)lp) SendNotifyMessageW(h, created, 0, 0);
            return TRUE;
        },
        (LPARAM)pid);
}

std::unordered_set<std::wstring> onTray()
{
    std::unordered_set<std::wstring> out;
    for (auto& i : tray::icons()) out.insert(itemOf(i.pid));
    return out;
}

void compute()
{
    auto& s = st();
    auto have = onTray();
    std::vector<App> lost;
    for (auto& p : s.procs)
    {
        if (!p.known || have.count(p.item)) continue;
        if (tray::active() && s.asked.insert(p.pid).second) askFor(p.pid);
        if (wins::running(p.item)) continue;
        have.insert(p.item);
        App a;
        a.item = p.item;
        lost.push_back(a);
    }
    s.lost = std::move(lost);
    notify();
}

void scan(std::function<void()> then = nullptr)
{
    auto& s = st();
    if (!s.started) return;
    if (then) s.waiting.push_back(std::move(then));
    if (s.scanning) return;
    s.scanning = true;
    s.scannedAt = util::now();
    util::taskWorker().run([] {
        auto procs = readProcesses();
        util::post([procs = std::move(procs)]() mutable {
            auto& s = st();
            s.scanning = false;
            if (!s.started) return;
            s.procs = std::move(procs);
            std::unordered_set<DWORD> alive;
            for (auto& p : s.procs)
            {
                alive.insert(p.pid);
                p.item = wins::appOfProcess(p.aumid, p.path, p.pid);
            }
            std::erase_if(s.asked, [&](DWORD pid) { return !alive.count(pid); });
            std::erase_if(s.items, [&](auto& e) { return !alive.count(e.first); });
            compute();
            auto waiting = std::move(s.waiting);
            s.waiting.clear();
            for (auto& fn : waiting) fn();
        });
    });
}

void scanSoon(UINT ms)
{
    auto& s = st();
    if (s.queued) return;
    s.queued = true;
    util::after(ms, [] {
        st().queued = false;
        // com jogo ou vídeo em tela cheia, só de vez em quando (outro monitor pode estar mostrando a barra)
        if (!wins::gaming() || util::now() - st().scannedAt > 45) scan();
    });
}

// ------------------------------------------------------------ encerrar

void hint(const std::wstring& text)
{
    HMONITOR m = app::cursorMonitor();
    RECT rc = ui::monitorRect(m, false);
    float sc = ui::scaleForMonitor(m);
    LONG y = rc.top + (LONG)((cfg().barEnabled ? cfg().barHeight : 0) * sc) + app::options().barDrop, cx = (rc.left + rc.right) / 2;
    ui::showHint(text, RECT{ cx - 1, y, cx + 1, y + (LONG)(4 * sc) }, false, 900.f);
    util::after(6000, [] { ui::hideHint(); });
}


// Do jeito que o Windows faz ao desligar: avisa cada janela, espera, e só então encerra.
bool endProcesses(const std::vector<DWORD>& pids)
{
    std::vector<HANDLE> procs;
    bool denied = false;
    for (DWORD pid : pids)
    {
        if (HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid))
            procs.push_back(h);
        else if (GetLastError() == ERROR_ACCESS_DENIED)
            denied = true;
    }
    std::vector<HWND> windows;
    std::pair<const std::vector<DWORD>*, std::vector<HWND>*> ctx{ &pids, &windows };
    EnumWindows(
        [](HWND h, LPARAM lp) -> BOOL {
            auto& c = *reinterpret_cast<std::pair<const std::vector<DWORD>*, std::vector<HWND>*>*>(lp);
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            if (std::find(c.first->begin(), c.first->end(), pid) != c.first->end()) c.second->push_back(h);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    for (UINT msg : { (UINT)WM_QUERYENDSESSION, (UINT)WM_ENDSESSION })
        for (HWND h : windows) SendNotifyMessageW(h, msg, msg == WM_ENDSESSION, ENDSESSION_CLOSEAPP);
    double until = util::now() + 2.0;
    for (HANDLE h : procs)
    {
        double left = std::max(0.0, until - util::now());
        if (WaitForSingleObject(h, (DWORD)(left * 1000)) == WAIT_TIMEOUT && !TerminateProcess(h, 0)) denied = true;
        CloseHandle(h);
    }
    return !denied;
}

void finishQuit(const std::wstring& item, int tries)
{
    auto& s = st();
    if (wins::running(item))
    {
        // uma janela que não fecha costuma estar perguntando se quer salvar: a resposta é da pessoa
        if (tries < 16) return util::after(250, [item, tries] { finishQuit(item, tries + 1); });
        s.quitting.erase(item);
        notify();
        return hint(apps::name(item) + L" ainda está com uma janela aberta. Veja se está perguntando algo.");
    }
    scan([item] {
        std::vector<DWORD> pids;
        for (auto& p : st().procs)
            if (p.item == item) pids.push_back(p.pid);
        util::log(L"encerrar %s: %d processos", item.c_str(), (int)pids.size());
        util::taskWorker().run([item, pids] {
            bool ok = endProcesses(pids);
            util::post([item, ok] {
                st().quitting.erase(item);
                tray::sweep();
                scan();
                if (!ok) hint(apps::name(item) + L" roda como administrador. Feche pelo menu do ícone dele.");
            });
        });
    });
}

// ------------------------------------------------------------ a caixa

class Box : public ui::Panel
{
public:
    static constexpr float kW = 372, kRow = 46, kHead = 30, kPad = 10, kMaxH = 620;

    void toggle(const RECT& anchor)
    {
        if (isOpen()) return close();
        style.material = gfx::Material::Panel;
        style.radius = 20;
        style.shadow = 40;
        style.shadowAlpha = 0.46f;
        offset_ = 0;
        collect();
        openAnchored(anchor, 2, false, kW, height(), 8);
        scan();
    }

    void refresh()
    {
        if (!isOpen()) return;
        collect();
        resizeContent(kW, height());
        invalidate();
    }

protected:
    float contentH() const
    {
        float h = kHead + std::max<size_t>(1, hidden_) * kRow;
        if (rows_.size() > hidden_) h += kHead + 6 + (rows_.size() - hidden_) * kRow;
        return h;
    }
    float height() const { return std::min(kMaxH, contentH() + 2 * kPad); }

    void collect()
    {
        auto& s = st();
        rows_.clear();
        std::unordered_set<std::wstring> seen;
        std::vector<App> open;
        auto add = [&](App a) {
            if (a.item.empty() || !seen.insert(a.item).second) return;
            a.windows = wins::running(a.item);
            a.system = isSystem(a.item);
            (a.windows ? open : rows_).push_back(std::move(a));
        };
        for (auto& i : tray::icons())
        {
            App a;
            a.item = itemOf(i.pid);
            if (a.item == L"app:Microsoft.Windows.Explorer") continue; // ícones do próprio Windows
            a.tip = i.tip;
            a.trayKey = i.key;
            add(a);
        }
        for (auto& a : s.lost) add(a);
        // sem ícone nenhum, mas é um app do menu Iniciar e está rodando
        for (auto& p : s.procs)
        {
            if (p.frozen || !p.gui || !util::startsWith(p.item, L"app:") || !apps::find(p.item.substr(4))) continue;
            App a;
            a.item = p.item;
            add(a);
        }
        for (auto& w : wins::list())
        {
            App a;
            a.item = w.appId;
            add(a);
        }
        auto byName = [](const App& x, const App& y) { return util::fold(apps::name(x.item)) < util::fold(apps::name(y.item)); };
        std::sort(rows_.begin(), rows_.end(), byName);
        std::sort(open.begin(), open.end(), byName);
        hidden_ = rows_.size();
        rows_.insert(rows_.end(), open.begin(), open.end());
    }

    void build(ui::Ui& ui) override
    {
        auto& th = ui.th;
        float W = (float)surface_.width(), H = (float)surface_.height(), pad = ui.px(kPad);
        Rect view{ pad, pad, W - 2 * pad, H - 2 * pad };
        float y = view.y - ui.scroll(view, ID("rolagem"), ui.px(contentH()), offset_);
        ui.pushClip(view);
        if (ui.px(contentH()) > view.h) view.w -= ui.px(8); // lugar da barra de rolagem
        auto head = [&](const wchar_t* text) {
            ui.text(text, Rect{ view.x + ui.px(8), y, view.w, ui.px(kHead) }, 12, th.text2, gfx::Semibold);
            y += ui.px(kHead);
        };
        head(L"Em segundo plano");
        if (!hidden_)
        {
            ui.text(L"Nenhum app escondido agora", Rect{ view.x + ui.px(8), y, view.w, ui.px(kRow) }, 13, th.text3);
            y += ui.px(kRow);
        }
        App opened, menuFor, ended;
        RECT menuAt{};
        for (size_t i = 0; i < rows_.size(); ++i)
        {
            if (i == hidden_)
            {
                y += ui.px(6);
                head(L"Com janela aberta");
            }
            const App& a = rows_[i];
            Rect r{ view.x, y, view.w, ui.px(kRow) };
            y += r.h;
            if (r.b() < view.y || r.y > view.b()) continue;
            uint32_t id = ID("linha", (int)std::hash<std::wstring>{}(a.item));
            bool ending = st().quitting.count(a.item) != 0;
            float bw = ui.px(76);
            Rect end{ r.r() - bw - ui.px(6), r.cy() - ui.px(13), bw, ui.px(26) };
            bool canEnd = !a.system && !ending;
            if (canEnd && ui.button(end, id + 1, L"Encerrar", 0)) ended = a;
            bool onButton = canEnd && ui.over(end);
            if (!onButton && ui.click(r, id)) opened = a;
            if (!onButton && ui.rclick(r, id))
            {
                menuFor = a;
                RECT pr = panelRect();
                menuAt = RECT{ pr.left + (LONG)ui.in.mx, pr.top + (LONG)ui.in.my, pr.left + (LONG)ui.in.mx + 1, pr.top + (LONG)ui.in.my + 1 };
            }
            if (!ui.p) continue;
            if (hotId() == id) ui.round(r, ui.px(10), ui.held(id) ? th.press : th.hover);
            float k = ui.px(28);
            auto bmp = apps::icon(a.item, (int)k, [this, weak = alive()] {
                if (!weak.expired()) invalidate();
            });
            if (bmp) ui.image(bmp.get(), Rect{ r.x + ui.px(8), r.cy() - k / 2, k, k });
            float tx = r.x + ui.px(46), tw = (a.system ? r.r() : end.x) - tx - ui.px(8);
            std::wstring name = apps::name(a.item), sub = a.tip.substr(0, a.tip.find_first_of(L"\r\n"));
            if (ending) sub = L"Encerrando…";
            if (a.windows && sub.empty())
                if (auto ws = wins::ofApp(a.item); ws.size() > 1) sub = util::format(L"%d janelas", (int)ws.size());
            sub = util::trim(sub);
            if (sub.empty() || util::iequals(sub, util::trim(name)))
                ui.text(name, Rect{ tx, r.y, tw, r.h }, 13, th.text, gfx::Medium);
            else
            {
                ui.text(name, Rect{ tx, r.cy() - ui.px(17), tw, ui.px(18) }, 13, th.text, gfx::Medium);
                ui.text(sub, Rect{ tx, r.cy() + ui.px(1), tw, ui.px(16) }, 11.5f, th.text2);
            }
        }
        ui.popClip();
        if (!ended.item.empty()) return quit(ended.item);
        if (!menuFor.item.empty()) return menu(menuFor, menuAt);
        if (opened.item.empty()) return;
        closeNoRestore();
        background::open(opened);
    }

    std::vector<App> rows_; // primeiro os escondidos, depois os que têm janela
    size_t hidden_ = 0;
    float offset_ = 0;
};

std::unique_ptr<Box> g_box;

} // namespace

void onChanged(std::function<void()> fn) { st().listeners.push_back(std::move(fn)); }
const std::vector<App>& lost() { return st().lost; }

std::wstring itemOf(DWORD pid)
{
    auto& s = st();
    auto it = s.items.find(pid);
    if (it != s.items.end()) return it->second;
    std::wstring item = wins::appOfProcess(pid);
    if (apps::ready()) s.items[pid] = item;
    return item;
}

void open(const App& a)
{
    if (auto ws = wins::ofApp(a.item); !ws.empty()) return wins::activate(ws[0]->hwnd);
    if (a.trayKey && !util::startsWith(a.item, L"app:"))
    {
        POINT pt{};
        GetCursorPos(&pt);
        for (UINT m : { WM_LBUTTONDOWN, WM_LBUTTONUP, WM_LBUTTONDBLCLK, WM_LBUTTONUP }) tray::mouse(a.trayKey, m, pt);
        return;
    }
    // já está rodando: abrir de novo faz o próprio app trazer a janela de volta
    apps::launch(a.item);
    dock::bounce(a.item);
}

void quit(const std::wstring& item)
{
    if (isSystem(item) || !st().quitting.insert(item).second) return;
    notify();
    for (auto* w : wins::ofApp(item)) wins::close(w->hwnd);
    finishQuit(item, 0);
}

void menu(const App& a, const RECT& anchor)
{
    std::vector<ui::MenuItem> m;
    m.push_back(ui::MenuItem::title(apps::name(a.item)));
    ui::MenuItem x;
    x.label = L"Abrir";
    x.glyph = L'\uE8A7';
    x.action = [a] { background::open(a); };
    m.push_back(x);
    if (a.trayKey)
    {
        x.label = L"Menu do app…";
        x.glyph = L'\uE712';
        x.action = [a] {
            POINT pt{};
            GetCursorPos(&pt);
            tray::mouse(a.trayKey, WM_RBUTTONDOWN, pt);
            tray::mouse(a.trayKey, WM_RBUTTONUP, pt);
        };
        m.push_back(x);
    }
    if (!a.system)
    {
        m.push_back(ui::MenuItem::sep());
        x.label = L"Encerrar";
        x.glyph = L'\uE711';
        x.danger = true;
        x.action = [a] { quit(a.item); };
        m.push_back(x);
    }
    ui::showMenu(std::move(m), anchor, 0, false, 200);
}

void togglePanel(const RECT& anchor)
{
    if (!g_box)
    {
        g_box = std::make_unique<Box>();
        g_box->onClosed = [] { bar::invalidate(); };
    }
    g_box->toggle(anchor);
}

bool panelOpen() { return g_box && g_box->isOpen(); }
void closePanel()
{
    if (g_box) g_box->closeNoRestore();
}

void init()
{
    auto& s = st();
    if (s.started) return;
    s.started = true;
    onChanged([] {
        if (g_box) g_box->refresh();
        bar::invalidate();
    });
    tray::onChanged([] {
        if (st().started) compute();
    });
    wins::onChanged([] {
        if (g_box) g_box->refresh();
        scanSoon(1200);
    });
    apps::onChanged([] {
        st().items.clear();
        scanSoon(50);
    });
    s.timer = util::every(20000, [] { scanSoon(1); });
    scanSoon(3000);
}

void shutdown()
{
    auto& s = st();
    util::cancel(s.timer);
    s.started = false;
    g_box.reset();
    s.listeners.clear();
    s.lost.clear();
}

} // namespace background
