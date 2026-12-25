#include "pch.h"
#include "spotlight.h"
#include "app.h"
#include "apps.h"
#include "bar.h"
#include "config.h"
#include "gfx.h"
#include "sys.h"
#include "ui.h"
#include "util.h"
#include "wins.h"
#include <oledb.h>
#include <oledberr.h>

namespace spotlight {

using namespace winrt;
using gfx::Color;
using ui::ID;
using ui::Rect;

namespace {

// ================================================================ resultados

struct Result
{
    std::wstring title;
    std::wstring kind;    // texto à direita
    std::wstring icon;    // item para apps::icon (vazio = usa o glifo)
    wchar_t glyph = 0;
    std::wstring path;    // para "mostrar no Explorador"
    float score = 0;
    std::function<void()> run;
    bool keepOpen = false;
};

// ---- correspondência de texto

float tokenScore(const std::wstring& key, const std::wstring& q)
{
    if (q.empty() || key.empty()) return 0;
    if (key == q) return 100;
    if (util::startsWith(key, q)) return 92 - std::min(12.f, (float)(key.size() - q.size()) * 0.4f);
    size_t pos = key.find(q);
    if (pos != std::wstring::npos)
    {
        bool wordStart = pos > 0 && !iswalnum(key[pos - 1]);
        return wordStart ? 78.f : 56.f;
    }
    // iniciais das palavras ("vsc" → "visual studio code")
    std::wstring initials;
    for (size_t i = 0; i < key.size(); ++i)
        if (iswalnum(key[i]) && (i == 0 || !iswalnum(key[i - 1]))) initials += key[i];
    if (q.size() >= 2 && util::startsWith(initials, q)) return 70;
    // letras na ordem
    // letras na ordem, desde que fiquem próximas (tolera uma letra faltando ou trocada de lugar)
    if (q.size() >= 3)
    {
        size_t best = std::wstring::npos;
        for (size_t start = 0; start < key.size(); ++start)
        {
            if (key[start] != q[0]) continue;
            size_t k = 1, last = start;
            for (size_t i = start + 1; i < key.size() && k < q.size(); ++i)
                if (key[i] == q[k])
                {
                    last = i;
                    ++k;
                }
            if (k < q.size()) break; // se não coube daqui, não cabe mais adiante
            best = std::min(best, last - start + 1);
        }
        if (best != std::wstring::npos)
        {
            float spread = (float)best / (float)q.size();
            if (spread <= 1.8f) return 40.f - (spread - 1) * 14.f;
        }
    }
    return 0;
}

float matchScore(const std::wstring& key, const std::vector<std::wstring>& tokens, const std::wstring& whole)
{
    float full = tokenScore(key, whole);
    if (tokens.size() <= 1) return full;
    float lowest = 100;
    for (auto& t : tokens)
    {
        float s = tokenScore(key, t);
        if (s <= 0) return full;
        lowest = std::min(lowest, s);
    }
    return std::max(full, lowest - 4);
}

float usageBoost(const std::wstring& item)
{
    const Config::Usage* u = usageOf(item);
    if (!u) return 0;
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    long long now = (((long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime) / 10000000LL;
    long long age = now - u->last;
    float boost = std::min(12.f, u->count * 1.2f);
    if (age < 86400) boost += 6;
    else if (age < 7 * 86400) boost += 3;
    return boost;
}

// ---- calculadora

struct Calc
{
    const wchar_t* p;
    bool ok = true;
    int ops = 0;

    void ws()
    {
        while (*p == L' ') ++p;
    }
    double expr()
    {
        double v = term();
        for (;;)
        {
            ws();
            if (*p == L'+')
            {
                ++p;
                v += term();
                ++ops;
            }
            else if (*p == L'-' || *p == L'−')
            {
                ++p;
                v -= term();
                ++ops;
            }
            else
                return v;
        }
    }
    double term()
    {
        double v = unary();
        for (;;)
        {
            ws();
            wchar_t c = *p;
            bool times = c == L'*' || c == L'×' || ((c == L'x' || c == L'X') && (iswdigit(p[1]) || p[1] == L' ' || p[1] == L'('));
            if (times)
            {
                ++p;
                v *= unary();
                ++ops;
            }
            else if (c == L'/' || c == L'÷')
            {
                ++p;
                double d = unary();
                if (d == 0) ok = false;
                v = d == 0 ? 0 : v / d;
                ++ops;
            }
            else
                return v;
        }
    }
    double unary()
    {
        ws();
        if (*p == L'-' || *p == L'−')
        {
            ++p;
            return -unary();
        }
        if (*p == L'+')
        {
            ++p;
            return unary();
        }
        return power();
    }
    double power()
    {
        double b = postfix();
        ws();
        if (*p == L'^')
        {
            ++p;
            double e = unary();
            ++ops;
            return std::pow(b, e);
        }
        return b;
    }
    double postfix()
    {
        double v = primary();
        ws();
        while (*p == L'%')
        {
            ++p;
            v /= 100;
            ++ops;
            ws();
            // "15% de 80" (ou "of"): porcentagem de um valor
            bool de = (p[0] == L'd' || p[0] == L'D') && (p[1] == L'e' || p[1] == L'E');
            bool of = (p[0] == L'o' || p[0] == L'O') && (p[1] == L'f' || p[1] == L'F');
            if ((de || of) && (p[2] == L' ' || p[2] == L'(' || iswdigit(p[2])))
            {
                p += 2;
                v *= unary();
                ws();
            }
        }
        return v;
    }
    double primary()
    {
        ws();
        if (*p == L'(')
        {
            ++p;
            double v = expr();
            ws();
            if (*p == L')')
                ++p;
            else
                ok = false;
            return v;
        }
        if (iswdigit(*p) || ((*p == L'.' || *p == L',') && iswdigit(p[1])))
        {
            std::string digits;
            bool sep = false;
            while (iswdigit(*p) || ((*p == L'.' || *p == L',') && !sep && iswdigit(p[1])))
            {
                if (*p == L'.' || *p == L',')
                {
                    sep = true;
                    digits += '.';
                }
                else
                    digits += (char)*p;
                ++p;
            }
            return atof(digits.c_str());
        }
        if (iswalpha(*p))
        {
            std::wstring name;
            while (iswalpha(*p)) name += (wchar_t)towlower(*p++);
            if (name == L"pi") return 3.14159265358979323846;
            if (name == L"e") return 2.71828182845904523536;
            ws();
            if (*p != L'(')
            {
                ok = false;
                return 0;
            }
            double a = primary();
            ++ops;
            if (name == L"sqrt" || name == L"raiz") return a < 0 ? (ok = false, 0.0) : std::sqrt(a);
            if (name == L"sin" || name == L"sen") return std::sin(a);
            if (name == L"cos") return std::cos(a);
            if (name == L"tan") return std::tan(a);
            if (name == L"ln") return a <= 0 ? (ok = false, 0.0) : std::log(a);
            if (name == L"log") return a <= 0 ? (ok = false, 0.0) : std::log10(a);
            if (name == L"abs") return std::fabs(a);
            if (name == L"round") return std::round(a);
            ok = false;
            return 0;
        }
        ok = false;
        return 0;
    }
};

bool calculate(const std::wstring& text, std::wstring& out)
{
    Calc c{ text.c_str() };
    double v = c.expr();
    c.ws();
    if (!c.ok || *c.p != 0 || c.ops == 0 || !std::isfinite(v)) return false;
    wchar_t buf[64];
    if (std::fabs(v - std::round(v)) < 1e-9 && std::fabs(v) < 1e15)
        swprintf(buf, 64, L"%lld", (long long)std::llround(v));
    else
        swprintf(buf, 64, L"%.10g", v);
    out = buf;
    wchar_t dec[8] = L".";
    GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SDECIMAL, dec, 8);
    if (dec[0] == L',' && out.find(L'e') == std::wstring::npos) std::replace(out.begin(), out.end(), L'.', L',');
    return true;
}

void copyText(HWND owner, const std::wstring& text)
{
    if (!OpenClipboard(owner)) return;
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes))
    {
        memcpy(GlobalLock(mem), text.c_str(), bytes);
        GlobalUnlock(mem);
        if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
    }
    CloseClipboard();
}

std::wstring urlEncode(const std::wstring& text)
{
    std::string utf8 = util::narrow(text);
    std::wstring out;
    for (unsigned char ch : utf8)
    {
        if (isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~')
            out += (wchar_t)ch;
        else if (ch == ' ')
            out += L'+';
        else
            out += util::format(L"%%%02X", ch);
    }
    return out;
}

bool looksLikeUrl(const std::wstring& q)
{
    if (q.find(L' ') != std::wstring::npos || q.size() < 4) return false;
    if (util::startsWith(q, L"http://") || util::startsWith(q, L"https://") || util::startsWith(q, L"www.")) return true;
    size_t dot = q.rfind(L'.');
    if (dot == std::wstring::npos || dot == 0 || dot + 2 >= q.size()) return false;
    std::wstring tld = util::lower(q.substr(dot + 1));
    size_t slash = tld.find(L'/');
    if (slash != std::wstring::npos) tld = tld.substr(0, slash);
    for (auto t : { L"com", L"br", L"net", L"org", L"io", L"dev", L"app", L"gov", L"edu", L"tv", L"me", L"ai", L"co" })
        if (tld == t) return true;
    return false;
}

// ---- arquivos (índice do Windows Search via OLE DB)

struct FileHit
{
    std::wstring path, name;
    bool folder = false;
};

const GUID kDefaultDialect = { 0xc8b521fb, 0x5cf3, 0x11ce, { 0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d } };

std::vector<FileHit> searchFiles(const std::vector<std::wstring>& tokens, int limit)
{
    std::vector<FileHit> out;
    std::wstring contains;
    for (auto& t : tokens)
    {
        std::wstring clean;
        for (wchar_t ch : t)
            if (iswalnum(ch) || ch == L'_' || ch == L'-' || ch == L'.') clean += ch;
        if (clean.empty()) continue;
        if (!contains.empty()) contains += L" AND ";
        contains += L"\"" + clean + L"*\"";
    }
    if (contains.empty()) return out;
    std::wstring sql = util::format(L"SELECT TOP %d System.ItemUrl, System.ItemNameDisplay, System.ItemType FROM SystemIndex WHERE scope='file:' AND CONTAINS(System.ItemNameDisplay, '%s') ORDER BY System.Search.Rank DESC",
                                    limit * 3, contains.c_str());
    try
    {
        CLSID clsid;
        if (FAILED(CLSIDFromProgID(L"Search.CollatorDSO", &clsid))) return out;
        com_ptr<IDBInitialize> init;
        if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(init.put()))) || FAILED(init->Initialize())) return out;
        com_ptr<IDBCreateSession> session = init.as<IDBCreateSession>();
        com_ptr<IDBCreateCommand> factory;
        if (FAILED(session->CreateSession(nullptr, __uuidof(IDBCreateCommand), reinterpret_cast<IUnknown**>(factory.put())))) return out;
        com_ptr<ICommandText> command;
        if (FAILED(factory->CreateCommand(nullptr, __uuidof(ICommandText), reinterpret_cast<IUnknown**>(command.put())))) return out;
        if (FAILED(command->SetCommandText(kDefaultDialect, sql.c_str()))) return out;
        com_ptr<IRowset> rowset;
        if (FAILED(command->Execute(nullptr, __uuidof(IRowset), nullptr, nullptr, reinterpret_cast<IUnknown**>(rowset.put()))) || !rowset) return out;

        struct Row
        {
            DBSTATUS pathStatus;
            DBSTATUS nameStatus;
            DBSTATUS typeStatus;
            wchar_t path[600];
            wchar_t name[300];
            wchar_t type[64];
        };
        DBBINDING b[3]{};
        const size_t offsets[3] = { offsetof(Row, path), offsetof(Row, name), offsetof(Row, type) };
        const size_t status[3] = { offsetof(Row, pathStatus), offsetof(Row, nameStatus), offsetof(Row, typeStatus) };
        const size_t sizes[3] = { sizeof(Row::path), sizeof(Row::name), sizeof(Row::type) };
        for (int i = 0; i < 3; ++i)
        {
            b[i].iOrdinal = i + 1;
            b[i].obValue = offsets[i];
            b[i].obStatus = status[i];
            b[i].dwPart = DBPART_VALUE | DBPART_STATUS;
            b[i].dwMemOwner = DBMEMOWNER_CLIENTOWNED;
            b[i].eParamIO = DBPARAMIO_NOTPARAM;
            b[i].cbMaxLen = sizes[i];
            b[i].wType = DBTYPE_WSTR;
        }
        com_ptr<IAccessor> accessor = rowset.as<IAccessor>();
        HACCESSOR handle = 0;
        if (FAILED(accessor->CreateAccessor(DBACCESSOR_ROWDATA, 3, b, 0, &handle, nullptr))) return out;
        auto row = std::make_unique<Row>();
        bool done = false;
        while (!done)
        {
            HROW rows[16]{};
            HROW* prows = rows;
            DBCOUNTITEM got = 0;
            HRESULT hr = rowset->GetNextRows(DB_NULL_HCHAPTER, 0, 16, &got, &prows);
            if (FAILED(hr) || got == 0) break;
            for (DBCOUNTITEM i = 0; i < got && !done; ++i)
            {
                memset(row.get(), 0, sizeof(Row));
                if (FAILED(rowset->GetData(rows[i], handle, row.get())) || row->pathStatus != DBSTATUS_S_OK) continue;
                FileHit hit;
                hit.path = row->path;
                // System.ItemUrl vem como "file:C:/pasta/arquivo" (o caminho de exibição pode estar traduzido)
                if (util::startsWith(hit.path, L"file:")) hit.path = hit.path.substr(5);
                else continue;
                std::replace(hit.path.begin(), hit.path.end(), L'/', L'\\');
                if (hit.path.size() < 3) continue;
                hit.name = row->nameStatus == DBSTATUS_S_OK ? row->name : util::fileName(hit.path);
                std::wstring type = row->typeStatus == DBSTATUS_S_OK ? util::lower(row->type) : L"";
                hit.folder = type == L"directory" || type == L"folder";
                std::wstring low = util::lower(hit.path);
                // atalhos e arquivos internos de apps só poluem a lista
                if (type == L".lnk" || type == L".url" || low.find(L"\\appdata\\") != std::wstring::npos || low.find(L"\\$recycle.bin\\") != std::wstring::npos || low.find(L"\\node_modules\\") != std::wstring::npos) continue;
                out.push_back(std::move(hit));
                if ((int)out.size() >= limit) done = true;
            }
            rowset->ReleaseRows(got, rows, nullptr, nullptr, nullptr);
            if (hr == DB_S_ENDOFROWSET) break;
        }
        accessor->ReleaseAccessor(handle, nullptr);
    }
    catch (...)
    {
    }
    return out;
}

util::Worker& searchWorker()
{
    static util::Worker w(L"Diguin search");
    return w;
}

// ================================================================ painel

class Spotlight : public ui::Panel
{
public:
    static constexpr float kW = 680, kField = 60, kRow = 46, kPadBottom = 8;

    void show()
    {
        style.material = gfx::Material::Panel;
        style.radius = 20;
        style.shadow = 56;
        style.shadowAlpha = 0.55f;
        field_.placeholder = L"Buscar apps, arquivos, contas e comandos";
        field_.clear();
        results_.clear();
        files_.clear();
        sel_ = 0;
        ++generation_;
        HMONITOR mon = nullptr;
        if (HWND fg = GetForegroundWindow(); fg && !wins::isShellWindow(fg))
            mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
        else
        {
            POINT pt;
            GetCursorPos(&pt);
            mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
        }
        auto allowed = app::monitors();
        if (!allowed.empty() && std::find(allowed.begin(), allowed.end(), mon) == allowed.end()) mon = allowed.front();
        apps::refresh();
        rebuild();
        openCentered(mon, kW, heightFor((int)results_.size()), 0.22f);
    }

protected:
    void opened() override
    {
        field_.blinkStart = util::now();
        blink_ = util::every(530, [this] { repaint(); });
    }
    void closed() override
    {
        util::cancel(blink_);
        ++generation_;
        results_.clear();
        files_.clear();
    }

    static float heightFor(int rows) { return rows > 0 ? kField + 1 + rows * kRow + kPadBottom * 2 : kField; }

    void command(std::vector<Result>& out, const std::vector<std::wstring>& tokens, const std::wstring& q, const wchar_t* title, const wchar_t* keys, wchar_t glyph, std::function<void()> run)
    {
        float s = std::max(matchScore(util::fold(title), tokens, q), matchScore(keys, tokens, q) - 6);
        if (s < 30) return;
        Result r;
        r.title = title;
        r.kind = L"Comando";
        r.glyph = glyph;
        r.score = s * 0.93f;
        r.run = std::move(run);
        out.push_back(std::move(r));
    }

    void rebuild()
    {
        std::wstring raw = util::trim(field_.text);
        std::wstring q = util::fold(raw);
        std::vector<std::wstring> tokens;
        for (auto& t : util::split(q, L' '))
            if (!t.empty()) tokens.push_back(t);
        std::vector<Result> out;

        if (q.empty())
        {
            // sugestões: os apps mais usados
            std::vector<std::pair<float, const apps::App*>> top;
            for (auto& a : apps::all())
            {
                float b = usageBoost(apps::itemId(a));
                if (b > 0) top.emplace_back(b, &a);
            }
            std::sort(top.begin(), top.end(), [](auto& x, auto& y) { return x.first > y.first; });
            if (top.size() > 6) top.resize(6);
            for (auto& [b, a] : top)
            {
                Result r;
                r.title = a->name;
                r.kind = L"Usado recentemente";
                r.icon = apps::itemId(*a);
                r.path = a->exe;
                std::wstring item = r.icon;
                r.run = [item] { apps::launch(item); };
                out.push_back(std::move(r));
            }
            results_ = std::move(out);
            sel_ = 0;
            return;
        }

        std::wstring value;
        if (calculate(raw, value))
        {
            Result r;
            r.title = L"= " + value;
            r.kind = L"Enter copia o resultado";
            r.glyph = L'\uE8EF';
            r.score = 1000;
            HWND owner = hwnd;
            r.run = [owner, value] { copyText(owner, value); };
            out.push_back(std::move(r));
        }

        std::vector<Result> found;
        for (auto& a : apps::all())
        {
            float s = matchScore(a.key, tokens, q);
            if (s < 18) continue;
            Result r;
            r.title = a.name;
            r.kind = L"Aplicativo";
            r.icon = apps::itemId(a);
            r.path = a.exe;
            r.score = s + usageBoost(r.icon);
            std::wstring item = r.icon;
            r.run = [item] { apps::launch(item); };
            found.push_back(std::move(r));
        }
        std::sort(found.begin(), found.end(), [](const Result& a, const Result& b) { return a.score > b.score; });
        if (found.size() > 5) found.resize(5);

        if (q.size() >= 2)
        {
            int count = 0;
            for (auto& w : wins::list())
            {
                float s = matchScore(util::fold(w.title), tokens, q);
                if (s < 50) continue;
                Result r;
                r.title = w.title;
                r.kind = L"Janela aberta";
                r.icon = w.appId;
                r.score = s * 0.82f;
                HWND h = w.hwnd;
                r.run = [h] { wins::activate(h); };
                found.push_back(std::move(r));
                if (++count >= 3) break;
            }
        }

        auto ask = [](const wchar_t* title, const wchar_t* message, const wchar_t* ok, bool danger, std::function<void()> fn) { return [=] { ui::confirm(title, message, ok, danger, fn); }; };
        command(found, tokens, q, L"Bloquear tela", L"lock travar", L'\uE72E', [] { sys::lock(); });
        command(found, tokens, q, L"Suspender", L"dormir sleep hibernar", L'\uE708', [] { sys::sleep(); });
        command(found, tokens, q, L"Reiniciar o computador", L"restart reboot", L'\uE777', ask(L"Reiniciar o computador?", L"Os apps abertos serão fechados.", L"Reiniciar", false, [] { sys::restart(); }));
        command(found, tokens, q, L"Desligar o computador", L"shutdown power off", L'\uE7E8', ask(L"Desligar o computador?", L"Os apps abertos serão fechados.", L"Desligar", true, [] { sys::powerOff(); }));
        command(found, tokens, q, L"Sair da conta", L"logout logoff sign out", L'\uE77B', ask(L"Sair da sua conta?", L"Todos os apps serão fechados.", L"Sair", false, [] { sys::signOut(); }));
        command(found, tokens, q, L"Esvaziar Lixeira", L"trash recycle lixo", L'\uE74D', ask(L"Esvaziar a Lixeira?", L"Os itens serão apagados de forma permanente.", L"Esvaziar", true, [] {
                    util::taskWorker().run([] { SHEmptyRecycleBinW(nullptr, nullptr, SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI); });
                }));
        command(found, tokens, q, gfx::theme().dark ? L"Mudar para o modo claro" : L"Mudar para o modo escuro", L"tema dark light escuro claro", L'\uE793', [] { sys::setDarkMode(!sys::darkMode()); });
        command(found, tokens, q, L"Preferências do Diguin", L"settings config ajustes diguin", L'\uE713', [] { app::openPrefs(0); });
        command(found, tokens, q, L"Launchpad", L"apps aplicativos todos", L'\uE71D', [] { app::toggleLaunchpad(); });
        command(found, tokens, q, L"Captura de tela", L"screenshot print recorte snip", L'\uE722', [] { apps::openPath(L"ms-screenclip:"); });
        command(found, tokens, q, L"Gerenciador de Tarefas", L"task manager processos", L'\uE9D9', [] { apps::openPath(L"taskmgr.exe"); });
        command(found, tokens, q, L"Configurações do Windows", L"settings ajustes painel", L'\uE115', [] { apps::openPath(L"ms-settings:"); });
        command(found, tokens, q, L"Configurações de Wi‑Fi", L"wifi rede internet network", L'\uE701', [] { apps::openPath(L"ms-settings:network-wifi"); });
        command(found, tokens, q, L"Configurações de Bluetooth", L"dispositivos fone mouse", L'\uE702', [] { apps::openPath(L"ms-settings:bluetooth"); });
        command(found, tokens, q, L"Configurações de tela", L"display monitor resolucao", L'\uE7F4', [] { apps::openPath(L"ms-settings:display"); });
        command(found, tokens, q, L"Configurações de som", L"audio sound volume microfone", L'\uE767', [] { apps::openPath(L"ms-settings:sound"); });
        command(found, tokens, q, L"Windows Update", L"atualizacao atualizar update", L'\uE895', [] { apps::openPath(L"ms-settings:windowsupdate"); });
        command(found, tokens, q, L"Aplicativos instalados", L"desinstalar remover programas uninstall", L'\uE71D', [] { apps::openPath(L"ms-settings:appsfeatures"); });
        command(found, tokens, q, L"Encerrar o Diguin Desktop", L"quit sair fechar diguin", L'\uE711', [] { app::quit(); });

        std::sort(found.begin(), found.end(), [](const Result& a, const Result& b) { return a.score > b.score; });
        if (found.size() > 6) found.resize(6);
        for (auto& r : found) out.push_back(std::move(r));

        int room = 9 - (int)out.size() - 1;
        for (auto& f : files_)
        {
            if (room-- <= 0) break;
            Result r;
            r.title = f.name;
            std::wstring folder = util::fileName(util::parentDir(f.path));
            r.kind = (f.folder ? L"Pasta" : L"Arquivo") + (folder.empty() ? std::wstring() : L" — " + folder);
            r.icon = L"file:" + f.path;
            r.path = f.path;
            std::wstring path = f.path;
            r.run = [path] {
                bumpUsage(L"file:" + path);
                apps::openPath(path);
            };
            out.push_back(std::move(r));
        }

        if (looksLikeUrl(raw))
        {
            Result r;
            r.title = raw;
            r.kind = L"Abrir no navegador";
            r.glyph = L'\uE774';
            std::wstring url = (util::startsWith(raw, L"http://") || util::startsWith(raw, L"https://")) ? raw : L"https://" + raw;
            r.run = [url] { apps::openPath(url); };
            out.insert(out.begin(), std::move(r));
        }
        {
            static const wchar_t* names[3] = { L"Google", L"Bing", L"DuckDuckGo" };
            static const wchar_t* urls[3] = { L"https://www.google.com/search?q=", L"https://www.bing.com/search?q=", L"https://duckduckgo.com/?q=" };
            int engine = std::clamp(cfg().webEngine, 0, 2);
            Result r;
            r.title = L"Pesquisar “" + raw + L"” na web";
            r.kind = names[engine];
            r.glyph = L'\uE721';
            std::wstring url = urls[engine] + urlEncode(raw);
            r.run = [url] { apps::openPath(url); };
            out.push_back(std::move(r));
        }
        results_ = std::move(out);
        sel_ = std::clamp(sel_, 0, std::max(0, (int)results_.size() - 1));
    }

    void queryChanged()
    {
        sel_ = 0;
        files_.clear();
        int gen = ++generation_;
        rebuild();
        sync();
        std::wstring q = util::fold(util::trim(field_.text));
        if (!cfg().spotFiles || q.size() < 2) return;
        std::wstring ignored;
        if (calculate(util::trim(field_.text), ignored)) return;
        std::vector<std::wstring> tokens;
        for (auto& t : util::split(q, L' '))
            if (!t.empty()) tokens.push_back(t);
        // espera uma pausa na digitação antes de consultar o índice
        util::after(170, [this, gen, tokens, weak = alive()] {
            if (weak.expired() || gen != generation_ || !isOpen()) return;
            searchWorker().run([this, gen, tokens, weak] {
                auto hits = searchFiles(tokens, 5);
                util::post([this, gen, weak, hits = std::move(hits)]() mutable {
                    if (weak.expired() || gen != generation_ || !isOpen()) return;
                    files_ = std::move(hits);
                    int keep = sel_;
                    rebuild();
                    sel_ = std::clamp(keep, 0, std::max(0, (int)results_.size() - 1));
                    sync();
                });
            });
        });
    }

    void sync()
    {
        resizeContent(kW, heightFor((int)results_.size()));
        logic();
        paint();
    }

    void activate(int index, bool reveal)
    {
        if (index < 0 || index >= (int)results_.size()) return;
        Result r = results_[index];
        if (reveal && !r.path.empty())
        {
            std::wstring path = r.path;
            closeNoRestore();
            util::taskWorker().run([path] {
                PIDLIST_ABSOLUTE pidl = nullptr;
                if (SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, &pidl, 0, nullptr)) && pidl)
                {
                    SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
                    CoTaskMemFree(pidl);
                }
            });
            return;
        }
        closeNoRestore();
        if (r.run) util::post(r.run);
    }

    bool onKey(UINT vk, bool ctrl, bool shift, bool alt) override
    {
        int n = (int)results_.size();
        switch (vk)
        {
        case VK_DOWN:
            if (n) sel_ = (sel_ + 1) % n;
            repaint();
            return true;
        case VK_UP:
            if (n) sel_ = (sel_ - 1 + n) % n;
            repaint();
            return true;
        case VK_TAB:
            if (n) sel_ = (sel_ + (shift ? n - 1 : 1)) % n;
            repaint();
            return true;
        case VK_RETURN:
            activate(sel_, ctrl);
            return true;
        case VK_ESCAPE:
            if (!field_.text.empty())
            {
                field_.clear();
                queryChanged();
                return true;
            }
            return false;
        }
        if (alt) return false;
        field_.changed = false;
        if (field_.onKey(vk, ctrl, shift))
        {
            if (field_.changed)
                queryChanged();
            else
                repaint();
            return true;
        }
        return false;
    }

    bool onChar(wchar_t ch) override
    {
        if (field_.onChar(ch)) queryChanged();
        return true;
    }

    void build(ui::Ui& ui) override
    {
        auto& th = ui.th;
        float W = (float)surface_.width();
        Rect top{ 0, 0, W, ui.px(kField) };
        ui.icon(L'\uE721', Rect{ ui.px(18), 0, ui.px(28), top.h }, 19, th.text2);
        field_.draw(ui, Rect{ ui.px(56), 0, W - ui.px(76), top.h }, 21, gfx::Regular, true);
        if (results_.empty()) return;
        ui.fill(Rect{ 0, top.h, W, 1 }, th.sep);
        float y = top.h + 1 + ui.px(kPadBottom);
        float rowH = ui.px(kRow);
        int iconPx = (int)ui.px(30);
        for (int i = 0; i < (int)results_.size(); ++i)
        {
            Result& r = results_[i];
            Rect row{ ui.px(8), y, W - ui.px(16), rowH };
            y += rowH;
            uint32_t id = ID("res", i);
            if (!ui.p && ui.over(row) && sel_ != i && (ui.in.mx != lastMx_ || ui.in.my != lastMy_)) sel_ = i;
            if (ui.click(row, id)) activate(i, ui.in.ctrl);
            bool on = sel_ == i;
            if (on) ui.round(row, ui.px(10), th.accent.alpha(0.92f));
            Color fg = on ? Color(1, 1, 1, 1) : th.text;
            Color dim = on ? Color(1, 1, 1, 0.78f) : th.text2;
            Rect ic{ row.x + ui.px(10), row.cy() - iconPx / 2.f, (float)iconPx, (float)iconPx };
            if (!r.icon.empty())
            {
                auto bmp = apps::icon(r.icon, iconPx, [this, weak = alive()] {
                    if (!weak.expired() && isOpen()) invalidate();
                });
                if (bmp) ui.image(bmp.get(), ic);
            }
            else if (ui.p)
            {
                ui.round(ic, ui.px(8), on ? Color(1, 1, 1, 0.20f) : th.field);
                ui.icon(r.glyph, ic, 14.5f, fg);
            }
            float kindW = std::min(ui.textW(r.kind, 12), row.w * 0.42f);
            ui.text(r.kind, Rect{ row.r() - kindW - ui.px(14), row.y, kindW + ui.px(2), row.h }, 12, dim, gfx::Regular, 2);
            ui.text(r.title, Rect{ ic.r() + ui.px(12), row.y, row.r() - kindW - ui.px(34) - ic.r() - ui.px(12), row.h }, 14.5f, fg, r.score >= 1000 ? gfx::Semibold : gfx::Regular);
        }
        if (!ui.p)
        {
            lastMx_ = ui.in.mx;
            lastMy_ = ui.in.my;
        }
    }

    ui::TextField field_;
    std::vector<Result> results_;
    std::vector<FileHit> files_;
    int sel_ = 0;
    int generation_ = 0;
    UINT_PTR blink_ = 0;
    float lastMx_ = -1, lastMy_ = -1;
};

std::unique_ptr<Spotlight> g_spot;

} // namespace

void toggle()
{
    if (!g_spot) g_spot = std::make_unique<Spotlight>();
    if (g_spot->isOpen())
        g_spot->close();
    else
    {
        app::closeTransientPanels();
        g_spot->show();
    }
}

void close()
{
    if (g_spot && g_spot->isOpen()) g_spot->closeNoRestore();
}

bool isOpen() { return g_spot && g_spot->isOpen(); }

void shutdown()
{
    g_spot.reset();
    searchWorker().stop();
}

} // namespace spotlight
