// Utilitários gerais: texto, caminhos, registro, INI, despacho entre threads.
#pragma once
#include "pch.h"

namespace util {

// ---- texto ----
std::wstring widen(std::string_view utf8);
std::string narrow(std::wstring_view w);
std::wstring lower(std::wstring_view s);
std::wstring fold(std::wstring_view s); // minúsculas e sem acentos, para busca
std::wstring trim(std::wstring_view s);
bool startsWith(std::wstring_view s, std::wstring_view prefix);
bool endsWith(std::wstring_view s, std::wstring_view suffix);
bool iequals(std::wstring_view a, std::wstring_view b);
bool icontains(std::wstring_view hay, std::wstring_view needle);
std::vector<std::wstring> split(std::wstring_view s, wchar_t sep);
std::wstring format(const wchar_t* fmt, ...);
std::wstring replaceAll(std::wstring s, std::wstring_view from, std::wstring_view to);

// ---- caminhos ----
std::wstring exePath();
std::wstring exeDir();
std::wstring dataDir(); // %LOCALAPPDATA%\Diguin2
std::wstring knownFolder(REFKNOWNFOLDERID id);
bool fileExists(const std::wstring& path);
bool dirExists(const std::wstring& path);
std::wstring fileName(const std::wstring& path);
std::wstring fileStem(const std::wstring& path);
std::wstring parentDir(const std::wstring& path);
std::wstring expandEnv(const std::wstring& s);
std::optional<std::string> readFile(const std::wstring& path);
bool writeFile(const std::wstring& path, std::string_view data);

// ---- registro ----
std::optional<DWORD> regDword(HKEY root, const wchar_t* key, const wchar_t* name);
std::optional<std::wstring> regString(HKEY root, const wchar_t* key, const wchar_t* name);
bool regSetDword(HKEY root, const wchar_t* key, const wchar_t* name, DWORD value);
bool regSetString(HKEY root, const wchar_t* key, const wchar_t* name, const std::wstring& value);
bool regDeleteValue(HKEY root, const wchar_t* key, const wchar_t* name);

// ---- diagnóstico ----
void setLogEnabled(bool on);
void log(const wchar_t* fmt, ...);
double now(); // segundos, relógio monotônico

// ---- despacho ----
void initDispatch();     // thread de UI
void shutdownDispatch();
HWND messageWindow();
void post(std::function<void()> fn);                 // executa na thread de UI
void after(UINT ms, std::function<void()> fn);       // uma vez, na thread de UI
UINT_PTR every(UINT ms, std::function<void()> fn);   // periódico, na thread de UI
void cancel(UINT_PTR& timer);
using MsgHook = std::function<bool(UINT, WPARAM, LPARAM, LRESULT&)>;
void addMessageHook(MsgHook hook); // mensagens recebidas pela janela oculta

// Fila de trabalho em thread própria (STA), para chamadas lentas do Shell/COM.
class Worker
{
public:
    explicit Worker(const wchar_t* name);
    ~Worker();
    void run(std::function<void()> fn);
    void stop();

private:
    void loop();
    std::wstring name_;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<std::function<void()>> queue_;
    bool quit_ = false;
};
Worker& iconWorker();
Worker& taskWorker();
void stopWorkers();

// ---- INI em UTF-8 ----
class Ini
{
public:
    bool load(const std::wstring& path);
    bool save(const std::wstring& path) const;
    std::wstring get(const std::wstring& sec, const std::wstring& key, const std::wstring& def = L"") const;
    int getInt(const std::wstring& sec, const std::wstring& key, int def) const;
    double getNum(const std::wstring& sec, const std::wstring& key, double def) const;
    bool getBool(const std::wstring& sec, const std::wstring& key, bool def) const;
    void set(const std::wstring& sec, const std::wstring& key, const std::wstring& value);
    void setInt(const std::wstring& sec, const std::wstring& key, long long value);
    void setNum(const std::wstring& sec, const std::wstring& key, double value);
    std::vector<std::wstring> list(const std::wstring& sec) const;
    void setList(const std::wstring& sec, const std::vector<std::wstring>& values);
    std::vector<std::pair<std::wstring, std::wstring>> entries(const std::wstring& sec) const;
    void clearSection(const std::wstring& sec);

private:
    struct Section
    {
        std::wstring name;
        std::vector<std::pair<std::wstring, std::wstring>> items;
    };
    const Section* find(const std::wstring& sec) const;
    Section& ensure(const std::wstring& sec);
    std::vector<Section> sections_;
};

} // namespace util
