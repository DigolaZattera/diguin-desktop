#include "pch.h"
#include "util.h"

namespace util {

// ---------------------------------------------------------------- texto

std::wstring widen(std::string_view s)
{
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string narrow(std::wstring_view w)
{
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring lower(std::wstring_view s)
{
    std::wstring r(s);
    if (!r.empty()) CharLowerBuffW(r.data(), (DWORD)r.size());
    return r;
}

std::wstring fold(std::wstring_view s)
{
    if (s.empty()) return {};
    // decompõe (á -> a + ´) e remove as marcas combinantes
    int n = FoldStringW(MAP_COMPOSITE, s.data(), (int)s.size(), nullptr, 0);
    std::wstring d(n, L'\0');
    FoldStringW(MAP_COMPOSITE, s.data(), (int)s.size(), d.data(), n);
    std::wstring r;
    r.reserve(d.size());
    for (wchar_t c : d)
    {
        if (c >= 0x0300 && c <= 0x036F) continue;
        r.push_back(c);
    }
    if (!r.empty()) CharLowerBuffW(r.data(), (DWORD)r.size());
    return r;
}

std::wstring trim(std::wstring_view s)
{
    size_t a = 0, b = s.size();
    while (a < b && iswspace(s[a])) ++a;
    while (b > a && iswspace(s[b - 1])) --b;
    return std::wstring(s.substr(a, b - a));
}

bool startsWith(std::wstring_view s, std::wstring_view p) { return s.size() >= p.size() && s.compare(0, p.size(), p) == 0; }
bool endsWith(std::wstring_view s, std::wstring_view p) { return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0; }

bool iequals(std::wstring_view a, std::wstring_view b)
{
    return a.size() == b.size() && CompareStringOrdinal(a.data(), (int)a.size(), b.data(), (int)b.size(), TRUE) == CSTR_EQUAL;
}

bool icontains(std::wstring_view hay, std::wstring_view needle)
{
    if (needle.empty()) return true;
    return lower(hay).find(lower(needle)) != std::wstring::npos;
}

std::vector<std::wstring> split(std::wstring_view s, wchar_t sep)
{
    std::vector<std::wstring> out;
    size_t start = 0;
    for (size_t i = 0; i <= s.size(); ++i)
    {
        if (i == s.size() || s[i] == sep)
        {
            out.emplace_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    return out;
}

std::wstring format(const wchar_t* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    va_list copy;
    va_copy(copy, args);
    int n = _vscwprintf(fmt, copy);
    va_end(copy);
    std::wstring s(n > 0 ? n : 0, L'\0');
    if (n > 0) vswprintf_s(s.data(), s.size() + 1, fmt, args);
    va_end(args);
    return s;
}

std::wstring replaceAll(std::wstring s, std::wstring_view from, std::wstring_view to)
{
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::wstring::npos)
    {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

// ---------------------------------------------------------------- caminhos

std::wstring exePath()
{
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, buf, ARRAYSIZE(buf));
    return std::wstring(buf, n);
}

std::wstring parentDir(const std::wstring& path)
{
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? std::wstring() : path.substr(0, p);
}

std::wstring exeDir() { return parentDir(exePath()); }

std::wstring knownFolder(REFKNOWNFOLDERID id)
{
    PWSTR p = nullptr;
    std::wstring r;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &p)) && p) r = p;
    CoTaskMemFree(p);
    return r;
}

std::wstring dataDir()
{
    static std::wstring dir;
    if (dir.empty())
    {
        wchar_t over[MAX_PATH];
        DWORD n = GetEnvironmentVariableW(L"DIGUIN_DATA", over, ARRAYSIZE(over));
        if (n > 0 && n < ARRAYSIZE(over))
            dir = over;
        else
            dir = knownFolder(FOLDERID_LocalAppData) + L"\\Diguin2";
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    }
    return dir;
}

bool fileExists(const std::wstring& path)
{
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool dirExists(const std::wstring& path)
{
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring fileName(const std::wstring& path)
{
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? path : path.substr(p + 1);
}

std::wstring fileStem(const std::wstring& path)
{
    std::wstring n = fileName(path);
    size_t p = n.find_last_of(L'.');
    return p == std::wstring::npos || p == 0 ? n : n.substr(0, p);
}

std::wstring expandEnv(const std::wstring& s)
{
    wchar_t buf[2048];
    DWORD n = ExpandEnvironmentStringsW(s.c_str(), buf, ARRAYSIZE(buf));
    return n > 0 && n <= ARRAYSIZE(buf) ? std::wstring(buf) : s;
}

std::optional<std::string> readFile(const std::wstring& path)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::nullopt;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    std::string data;
    if (size.QuadPart > 0 && size.QuadPart < 64 * 1024 * 1024)
    {
        data.resize((size_t)size.QuadPart);
        DWORD got = 0;
        ReadFile(h, data.data(), (DWORD)data.size(), &got, nullptr);
        data.resize(got);
    }
    CloseHandle(h);
    return data;
}

bool writeFile(const std::wstring& path, std::string_view data)
{
    // grava em arquivo temporário e troca, para nunca deixar um arquivo pela metade
    std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    BOOL ok = WriteFile(h, data.data(), (DWORD)data.size(), &wrote, nullptr);
    CloseHandle(h);
    if (!ok || wrote != data.size())
    {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

// ---------------------------------------------------------------- registro

std::optional<DWORD> regDword(HKEY root, const wchar_t* key, const wchar_t* name)
{
    DWORD v = 0, size = sizeof(v);
    if (RegGetValueW(root, key, name, RRF_RT_REG_DWORD, nullptr, &v, &size) == ERROR_SUCCESS) return v;
    return std::nullopt;
}

std::optional<std::wstring> regString(HKEY root, const wchar_t* key, const wchar_t* name)
{
    wchar_t buf[2048];
    DWORD size = sizeof(buf);
    if (RegGetValueW(root, key, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, buf, &size) == ERROR_SUCCESS) return std::wstring(buf);
    return std::nullopt;
}

bool regSetDword(HKEY root, const wchar_t* key, const wchar_t* name, DWORD value)
{
    return RegSetKeyValueW(root, key, name, REG_DWORD, &value, sizeof(value)) == ERROR_SUCCESS;
}

bool regSetString(HKEY root, const wchar_t* key, const wchar_t* name, const std::wstring& value)
{
    return RegSetKeyValueW(root, key, name, REG_SZ, value.c_str(), (DWORD)((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

bool regDeleteValue(HKEY root, const wchar_t* key, const wchar_t* name)
{
    return RegDeleteKeyValueW(root, key, name) == ERROR_SUCCESS;
}

// ---------------------------------------------------------------- diagnóstico

static bool g_logEnabled = false;
static std::mutex g_logMutex;

void setLogEnabled(bool on) { g_logEnabled = on; }

void log(const wchar_t* fmt, ...)
{
    if (!g_logEnabled) return;
    wchar_t buf[2048];
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(buf, ARRAYSIZE(buf), _TRUNCATE, fmt, args);
    va_end(args);
    SYSTEMTIME st;
    GetLocalTime(&st);
    std::wstring line = format(L"%02d:%02d:%02d.%03d  %s\r\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, buf);
    OutputDebugStringW(line.c_str());
    std::lock_guard lock(g_logMutex);
    HANDLE h = CreateFileW((dataDir() + L"\\diguin.log").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE)
    {
        std::string u = narrow(line);
        DWORD w = 0;
        WriteFile(h, u.data(), (DWORD)u.size(), &w, nullptr);
        CloseHandle(h);
    }
}

double now()
{
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)freq.QuadPart;
}

// ---------------------------------------------------------------- despacho

static HWND g_msgWnd = nullptr;
static DWORD g_uiThread = 0;
static const UINT WM_RUN = WM_APP + 1;
static std::unordered_map<UINT_PTR, std::pair<std::function<void()>, bool>> g_timers;
static UINT_PTR g_nextTimer = 100;
static std::vector<MsgHook> g_hooks;

static LRESULT CALLBACK DispatchProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_RUN)
    {
        std::unique_ptr<std::function<void()>> fn(reinterpret_cast<std::function<void()>*>(l));
        if (fn && *fn) (*fn)();
        return 0;
    }
    if (m == WM_TIMER)
    {
        auto it = g_timers.find((UINT_PTR)w);
        if (it != g_timers.end())
        {
            auto fn = it->second.first; // cópia: o callback pode cancelar o próprio timer
            bool repeat = it->second.second;
            if (!repeat)
            {
                KillTimer(h, w);
                g_timers.erase(it);
            }
            if (fn) fn();
        }
        return 0;
    }
    for (size_t i = 0; i < g_hooks.size(); ++i)
    {
        LRESULT r = 0;
        if (g_hooks[i](m, w, l, r)) return r;
    }
    return DefWindowProcW(h, m, w, l);
}

void initDispatch()
{
    g_uiThread = GetCurrentThreadId();
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = DispatchProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"Diguin2.Dispatch";
    RegisterClassExW(&wc);
    // janela de nível superior oculta (não message-only) para receber broadcasts do sistema
    g_msgWnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"Diguin2", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
}

void shutdownDispatch()
{
    if (g_msgWnd)
    {
        for (auto& t : g_timers) KillTimer(g_msgWnd, t.first);
        g_timers.clear();
        g_hooks.clear();
        DestroyWindow(g_msgWnd);
        g_msgWnd = nullptr;
    }
}

HWND messageWindow() { return g_msgWnd; }

void post(std::function<void()> fn)
{
    if (!g_msgWnd) return;
    auto* p = new std::function<void()>(std::move(fn));
    if (!PostMessageW(g_msgWnd, WM_RUN, 0, reinterpret_cast<LPARAM>(p))) delete p;
}

void after(UINT ms, std::function<void()> fn)
{
    if (!g_msgWnd) return;
    UINT_PTR id = g_nextTimer++;
    g_timers[id] = { std::move(fn), false };
    SetTimer(g_msgWnd, id, ms, nullptr);
}

UINT_PTR every(UINT ms, std::function<void()> fn)
{
    if (!g_msgWnd) return 0;
    UINT_PTR id = g_nextTimer++;
    g_timers[id] = { std::move(fn), true };
    SetTimer(g_msgWnd, id, ms, nullptr);
    return id;
}

void cancel(UINT_PTR& timer)
{
    if (timer && g_msgWnd)
    {
        KillTimer(g_msgWnd, timer);
        g_timers.erase(timer);
    }
    timer = 0;
}

void addMessageHook(MsgHook hook) { g_hooks.push_back(std::move(hook)); }

// ---------------------------------------------------------------- Worker

Worker::Worker(const wchar_t* name) : name_(name)
{
    thread_ = std::thread([this] { loop(); });
}

Worker::~Worker() { stop(); }

void Worker::run(std::function<void()> fn)
{
    {
        std::lock_guard lock(mutex_);
        if (quit_) return;
        queue_.push_back(std::move(fn));
    }
    cv_.notify_one();
}

void Worker::stop()
{
    {
        std::lock_guard lock(mutex_);
        if (quit_) return;
        quit_ = true;
        queue_.clear();
    }
    cv_.notify_one();
    if (thread_.joinable()) thread_.join();
}

void Worker::loop()
{
    SetThreadDescription(GetCurrentThread(), name_.c_str());
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    for (;;)
    {
        std::function<void()> fn;
        {
            std::unique_lock lock(mutex_);
            cv_.wait(lock, [this] { return quit_ || !queue_.empty(); });
            if (quit_) break;
            fn = std::move(queue_.front());
            queue_.erase(queue_.begin());
        }
        try
        {
            fn();
        }
        catch (...)
        {
            log(L"worker %s: exceção ignorada", name_.c_str());
        }
    }
    CoUninitialize();
}

static std::unique_ptr<Worker> g_iconWorker, g_taskWorker;

Worker& iconWorker()
{
    if (!g_iconWorker) g_iconWorker = std::make_unique<Worker>(L"Diguin icons");
    return *g_iconWorker;
}

Worker& taskWorker()
{
    if (!g_taskWorker) g_taskWorker = std::make_unique<Worker>(L"Diguin tasks");
    return *g_taskWorker;
}

void stopWorkers()
{
    if (g_iconWorker) g_iconWorker->stop();
    if (g_taskWorker) g_taskWorker->stop();
    g_iconWorker.reset();
    g_taskWorker.reset();
}

// ---------------------------------------------------------------- Ini

bool Ini::load(const std::wstring& path)
{
    sections_.clear();
    auto data = readFile(path);
    if (!data) return false;
    std::wstring text = widen(*data);
    if (!text.empty() && text[0] == 0xFEFF) text.erase(0, 1);
    Section* cur = nullptr;
    size_t pos = 0;
    while (pos <= text.size())
    {
        size_t end = text.find(L'\n', pos);
        if (end == std::wstring::npos) end = text.size();
        std::wstring line = trim(std::wstring_view(text).substr(pos, end - pos));
        pos = end + 1;
        if (line.empty() || line[0] == L';' || line[0] == L'#') continue;
        if (line.front() == L'[' && line.back() == L']')
        {
            cur = &ensure(line.substr(1, line.size() - 2));
            continue;
        }
        size_t eq = line.find(L'=');
        if (eq == std::wstring::npos || !cur) continue;
        cur->items.emplace_back(trim(std::wstring_view(line).substr(0, eq)), trim(std::wstring_view(line).substr(eq + 1)));
    }
    return true;
}

bool Ini::save(const std::wstring& path) const
{
    std::wstring out;
    for (auto& s : sections_)
    {
        out += L"[" + s.name + L"]\r\n";
        for (auto& kv : s.items) out += kv.first + L"=" + kv.second + L"\r\n";
        out += L"\r\n";
    }
    return writeFile(path, narrow(out));
}

const Ini::Section* Ini::find(const std::wstring& sec) const
{
    for (auto& s : sections_)
        if (s.name == sec) return &s;
    return nullptr;
}

Ini::Section& Ini::ensure(const std::wstring& sec)
{
    for (auto& s : sections_)
        if (s.name == sec) return s;
    sections_.push_back({ sec, {} });
    return sections_.back();
}

std::wstring Ini::get(const std::wstring& sec, const std::wstring& key, const std::wstring& def) const
{
    if (auto* s = find(sec))
        for (auto& kv : s->items)
            if (kv.first == key) return kv.second;
    return def;
}

int Ini::getInt(const std::wstring& sec, const std::wstring& key, int def) const
{
    std::wstring v = get(sec, key);
    if (v.empty()) return def;
    wchar_t* end = nullptr;
    long r = wcstol(v.c_str(), &end, 10);
    return end == v.c_str() ? def : (int)r;
}

double Ini::getNum(const std::wstring& sec, const std::wstring& key, double def) const
{
    std::wstring v = get(sec, key);
    if (v.empty()) return def;
    wchar_t* end = nullptr;
    double r = wcstod(v.c_str(), &end);
    return end == v.c_str() ? def : r;
}

bool Ini::getBool(const std::wstring& sec, const std::wstring& key, bool def) const { return getInt(sec, key, def ? 1 : 0) != 0; }

void Ini::set(const std::wstring& sec, const std::wstring& key, const std::wstring& value)
{
    Section& s = ensure(sec);
    for (auto& kv : s.items)
    {
        if (kv.first == key)
        {
            kv.second = value;
            return;
        }
    }
    s.items.emplace_back(key, value);
}

void Ini::setInt(const std::wstring& sec, const std::wstring& key, long long value) { set(sec, key, std::to_wstring(value)); }
void Ini::setNum(const std::wstring& sec, const std::wstring& key, double value) { set(sec, key, format(L"%.4f", value)); }

std::vector<std::wstring> Ini::list(const std::wstring& sec) const
{
    std::vector<std::wstring> out;
    if (auto* s = find(sec))
        for (auto& kv : s->items) out.push_back(kv.second);
    return out;
}

void Ini::setList(const std::wstring& sec, const std::vector<std::wstring>& values)
{
    Section& s = ensure(sec);
    s.items.clear();
    for (size_t i = 0; i < values.size(); ++i) s.items.emplace_back(std::to_wstring(i), values[i]);
}

std::vector<std::pair<std::wstring, std::wstring>> Ini::entries(const std::wstring& sec) const
{
    if (auto* s = find(sec)) return s->items;
    return {};
}

void Ini::clearSection(const std::wstring& sec) { ensure(sec).items.clear(); }

} // namespace util
