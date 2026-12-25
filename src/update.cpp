#include "pch.h"
#include "update.h"
#include "app.h"
#include "bar.h"
#include "config.h"
#include "shell.h"
#include "ui.h"
#include "util.h"
#include "version.h"
#include "wins.h"
#include <bcrypt.h>
#include <winhttp.h>

namespace update {
namespace {

struct Version
{
    int n[3]{};
    bool ok = false;
    bool operator<(const Version& o) const { return std::lexicographical_compare(n, n + 3, o.n, o.n + 3); }
    bool operator==(const Version& o) const { return std::equal(n, n + 3, o.n); }
};

// só "número.número.número": o texto também vira parte de endereço e de nome de arquivo
Version parse(const std::wstring& s)
{
    Version v;
    size_t at = 0;
    for (int i = 0; i < 3; ++i)
    {
        size_t from = at;
        while (at < s.size() && s[at] >= L'0' && s[at] <= L'9') v.n[i] = v.n[i] * 10 + (s[at++] - L'0');
        if (at == from || at - from > 5) return v;
        if (i < 2 && (at >= s.size() || s[at++] != L'.')) return v;
    }
    v.ok = at == s.size();
    return v;
}

struct Release
{
    std::wstring version, notes, hash;
    unsigned long long size = 0;
};

State g_state = State::Idle;
int g_percent = 0;
Release g_latest;
std::wstring g_error;
bool g_busy = false;
UINT_PTR g_timer = 0;
std::vector<std::function<void()>> g_changed;

const unsigned long long kMaxExe = 64ull << 20;

std::wstring base()
{
    // testes: um servidor local no lugar do GitHub, só no modo de desenvolvimento
    if (app::options().dev)
    {
        wchar_t over[300]{};
        DWORD n = GetEnvironmentVariableW(L"DIGUIN_UPDATE_BASE", over, ARRAYSIZE(over));
        if (n > 0 && n < ARRAYSIZE(over)) return over;
    }
    return L"https://github.com/" + util::widen(DIGUIN_REPO) + L"/releases";
}

std::wstring folder() { return util::dataDir() + L"\\atualizacao"; }

void set(State s)
{
    g_state = s;
    bar::invalidate();
    for (auto& fn : g_changed) fn();
}

void fail(const std::wstring& why)
{
    g_error = why;
    g_busy = false;
    util::log(L"atualização: %s", why.c_str());
    set(State::Failed);
}

// ---------------------------------------------------------------- rede

struct Http
{
    HINTERNET h = nullptr;
    Http(HINTERNET v) : h(v) {}
    Http(const Http&) = delete;
    ~Http()
    {
        if (h) WinHttpCloseHandle(h);
    }
    operator HINTERNET() const { return h; }
};

// Baixa `url` entregando os pedaços a `sink`. Devolve o código HTTP, ou 0 se não houve conexão.
int fetch(const std::wstring& url, unsigned long long limit, const std::function<bool(const BYTE*, DWORD)>& sink)
{
    URL_COMPONENTS u{ sizeof(u) };
    wchar_t host[256]{}, path[1500]{};
    u.lpszHostName = host;
    u.dwHostNameLength = ARRAYSIZE(host);
    u.lpszUrlPath = path;
    u.dwUrlPathLength = ARRAYSIZE(path);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u)) return 0;
    bool secure = u.nScheme == INTERNET_SCHEME_HTTPS;
    if (!secure && !app::options().dev) return 0;
    Http session(WinHttpOpen(L"DiguinDesktop/" TEXT(DIGUIN_VERSION), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0));
    if (!session) return 0;
    WinHttpSetTimeouts(session, 10000, 10000, 15000, 30000);
    Http link(WinHttpConnect(session, host, u.nPort, 0));
    if (!link) return 0;
    Http req(WinHttpOpenRequest(link, L"GET", path, nullptr, nullptr, nullptr, (secure ? WINHTTP_FLAG_SECURE : 0) | WINHTTP_FLAG_REFRESH));
    if (!req) return 0;
    // o GitHub redireciona para o servidor de arquivos; nunca aceita sair de https
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
    if (!WinHttpSendRequest(req, nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(req, nullptr)) return 0;
    DWORD code = 0, len = sizeof(code);
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &len, nullptr);
    if (code != 200) return (int)code;
    std::vector<BYTE> buf(64 * 1024);
    unsigned long long total = 0;
    for (;;)
    {
        DWORD got = 0;
        if (!WinHttpReadData(req, buf.data(), (DWORD)buf.size(), &got)) return 0;
        if (!got) return 200;
        total += got;
        if (total > limit || !sink(buf.data(), got)) return -1;
    }
}

std::wstring networkError(int code)
{
    if (code == 0) return L"Sem conexão com o GitHub. Tente de novo mais tarde.";
    if (code == 404) return L"Nenhuma versão publicada foi encontrada.";
    if (code == -1) return L"O arquivo recebido não é o esperado.";
    return util::format(L"O GitHub respondeu com erro %d. Tente de novo mais tarde.", code);
}

// ---------------------------------------------------------------- conferência

class Sha256
{
public:
    Sha256() { BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &h_, nullptr, 0, nullptr, 0, 0); }
    ~Sha256()
    {
        if (h_) BCryptDestroyHash(h_);
    }
    void add(const BYTE* p, DWORD n)
    {
        if (h_ && BCryptHashData(h_, const_cast<BYTE*>(p), n, 0) < 0) bad_ = true;
    }
    std::wstring hex()
    {
        BYTE d[32]{};
        if (!h_ || bad_ || BCryptFinishHash(h_, d, sizeof(d), 0) < 0) return {};
        std::wstring s;
        for (BYTE b : d) s += util::format(L"%02x", b);
        return s;
    }

private:
    BCRYPT_HASH_HANDLE h_ = nullptr;
    bool bad_ = false;
};

Version versionOf(const std::wstring& exe)
{
    Version v;
    DWORD z = 0, size = GetFileVersionInfoSizeW(exe.c_str(), &z);
    std::vector<BYTE> data(size);
    VS_FIXEDFILEINFO* f = nullptr;
    UINT len = 0;
    if (!size || !GetFileVersionInfoW(exe.c_str(), 0, size, data.data()) || !VerQueryValueW(data.data(), L"\\", (void**)&f, &len) || !f) return v;
    v.n[0] = HIWORD(f->dwProductVersionMS);
    v.n[1] = LOWORD(f->dwProductVersionMS);
    v.n[2] = HIWORD(f->dwProductVersionLS);
    v.ok = true;
    return v;
}

// O arquivo "atualizacao.txt" que acompanha cada versão: chave=valor, e as novidades no fim.
std::optional<Release> readManifest(const std::string& text)
{
    Release r;
    bool inNotes = false;
    for (auto& raw : util::split(util::widen(text), L'\n'))
    {
        std::wstring line = util::trim(raw);
        if (inNotes)
        {
            if (r.notes.size() < 600) r.notes += (r.notes.empty() ? L"" : L"\n") + line;
            continue;
        }
        size_t eq = line.find(L'=');
        if (eq == std::wstring::npos) continue;
        std::wstring key = line.substr(0, eq), value = line.substr(eq + 1);
        if (key == L"versao") r.version = value;
        if (key == L"tamanho") r.size = _wcstoui64(value.c_str(), nullptr, 10);
        if (key == L"sha256") r.hash = util::lower(value);
        if (key == L"novidades")
        {
            inNotes = true;
            r.notes = value;
        }
    }
    r.notes = util::trim(r.notes);
    if (!parse(r.version).ok || r.hash.size() != 64 || r.size < 100'000 || r.size > kMaxExe) return std::nullopt;
    return r;
}

void announce()
{
    if (cfg().updateSeen == g_latest.version) return; // um aviso por versão
    if (wins::gaming())
    {
        util::after(60000, [] { announce(); });
        return;
    }
    for (HMONITOR m : app::monitors())
    {
        if (wins::fullscreen(m)) continue;
        cfg().updateSeen = g_latest.version;
        saveConfigSoon();
        RECT rc = ui::monitorRect(m, false);
        float sc = ui::scaleForMonitor(m);
        LONG y = rc.top + (LONG)((cfg().barEnabled ? cfg().barHeight : 0) * sc) + app::options().barDrop, cx = (rc.left + rc.right) / 2;
        ui::showHint(L"Diguin " + g_latest.version + L" disponível  ·  clique no logo da barra e em “Atualizar”", RECT{ cx - 1, y, cx + 1, y + (LONG)(4 * sc) }, false, 900.f);
        util::after(9000, [] { ui::hideHint(); });
        return;
    }
}

void found(int code, std::optional<Release> r, bool manual)
{
    g_busy = false;
    if (code != 200 || !r)
    {
        std::wstring why = networkError(code == 200 ? -1 : code);
        if (manual) return fail(why);
        util::log(L"atualização: %s", why.c_str());
        // sem alarde: tenta de novo na próxima vez, sem esquecer o que já sabia
        return set(pending() ? State::Available : State::Idle);
    }
    g_latest = *r;
    bool newer = pending();
    util::log(L"atualização: a mais nova é %s, esta é %s", g_latest.version.c_str(), current().c_str());
    set(newer ? State::Available : State::Current);
    if (newer && !manual) announce();
}

void downloaded(const std::wstring& file, int code, const std::wstring& problem)
{
    if (code != 200 || !problem.empty())
    {
        DeleteFileW(file.c_str());
        return fail(problem.empty() ? networkError(code) : problem);
    }
    set(State::Installing);
    util::log(L"atualização: %s conferida, trocando", g_latest.version.c_str());
    if (app::options().dev)
    {
        g_busy = false;
        return; // testes: a troca de verdade não acontece
    }
    saveConfigNow();
    // a versão nova fecha esta, toma o lugar dela e reabre
    if (!shell::launchDetached(file, L"--update" + shell::carriedArgs())) return fail(L"Não foi possível abrir o atualizador.");
    util::after(20000, [] {
        if (g_state == State::Installing) fail(L"A troca não terminou. Tente de novo.");
    });
}

} // namespace

State state() { return g_state; }
int percent() { return g_percent; }
const std::wstring& latest() { return g_latest.version; }
const std::wstring& notes() { return g_latest.notes; }
const std::wstring& error() { return g_error; }
std::wstring current() { return TEXT(DIGUIN_VERSION); }
void onChanged(std::function<void()> fn) { g_changed.push_back(std::move(fn)); }

bool pending()
{
    Version v = parse(g_latest.version);
    return v.ok && parse(current()) < v;
}

void check(bool manual)
{
    if (g_busy) return;
    g_busy = true;
    set(State::Checking);
    std::thread([manual, url = base() + L"/latest/download/atualizacao.txt"] {
        std::string text;
        int code = fetch(url, 64 * 1024, [&](const BYTE* p, DWORD n) {
            text.append(reinterpret_cast<const char*>(p), n);
            return true;
        });
        auto r = code == 200 ? readManifest(text) : std::nullopt;
        util::post([=] { found(code, r, manual); });
    }).detach();
}

void install()
{
    if (g_busy || !pending()) return;
    g_busy = true;
    g_percent = 0;
    set(State::Downloading);
    SHCreateDirectoryExW(nullptr, folder().c_str(), nullptr);
    Release r = g_latest;
    std::wstring file = folder() + L"\\Diguin-" + r.version + L".exe";
    std::thread([r, file, url = base() + L"/download/v" + r.version + L"/Diguin.exe"] {
        std::wstring problem;
        int code = 200;
        HANDLE f = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE)
            problem = L"Não foi possível gravar o arquivo da atualização.";
        else
        {
            Sha256 sum;
            unsigned long long got = 0;
            int shown = 0;
            bool wrote = true;
            code = fetch(url, r.size, [&](const BYTE* p, DWORD n) {
                DWORD w = 0;
                sum.add(p, n);
                got += n;
                wrote = WriteFile(f, p, n, &w, nullptr) && w == n;
                int pct = (int)(got * 100 / r.size);
                if (pct != shown)
                {
                    shown = pct;
                    util::post([pct] {
                        g_percent = pct;
                        if (g_state == State::Downloading) set(State::Downloading);
                    });
                }
                return wrote;
            });
            CloseHandle(f);
            if (!wrote)
                problem = L"Não foi possível gravar o arquivo da atualização.";
            else if (code == 200 && (got != r.size || sum.hex() != r.hash || !(versionOf(file) == parse(r.version))))
                problem = L"O arquivo baixado não confere com o publicado. Nada foi alterado.";
        }
        util::post([=] { downloaded(file, code, problem); });
    }).detach();
}

void ask()
{
    if (!pending()) return;
    std::wstring text = notes().empty() ? L"" : notes() + L"\n\n";
    ui::confirm(L"Atualizar para o Diguin " + latest() + L"?", text + L"O Diguin fecha e reabre em alguns segundos. Suas preferências continuam.", L"Atualizar", false, [] {
        app::openPrefs(5); // mostra o andamento
        install();
    });
}

void cleanUp()
{
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((folder() + L"\\Diguin-*.exe").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do DeleteFileW((folder() + L"\\" + fd.cFileName).c_str());
    while (FindNextFileW(h, &fd));
    FindClose(h);
    RemoveDirectoryW(folder().c_str());
}

void init()
{
    if (g_timer || app::options().dev) return;
    auto automatic = [] {
        if (cfg().updateCheck && !g_busy && g_state != State::Installing) check(false);
    };
    util::after(25000, [automatic] {
        if (!g_busy) cleanUp();
        automatic();
    });
    g_timer = util::every(6 * 3600 * 1000, automatic);
}

void shutdown()
{
    util::cancel(g_timer);
    g_changed.clear();
}

} // namespace update
