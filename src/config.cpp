#include "pch.h"
#include "config.h"
#include "util.h"

static Config g_cfg;
static std::vector<std::function<void()>> g_listeners;
static UINT_PTR g_saveTimer = 0;

static const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* kRunName = L"DiguinDesktop2";

Config& cfg() { return g_cfg; }

static std::wstring configPath() { return util::dataDir() + L"\\config.ini"; }

const std::vector<AccentColor>& accentPalette()
{
    static const std::vector<AccentColor> palette = {
        { L"Azul", 0x1E88FF },   { L"Ciano", 0x19C2D6 }, { L"Verde", 0x30C463 },   { L"Amarelo", 0xF5B91E },
        { L"Laranja", 0xFF8A1F }, { L"Vermelho", 0xFF4D4F }, { L"Rosa", 0xFF4F9A }, { L"Roxo", 0xA667F5 },
        { L"Grafite", 0x8E8E93 },
    };
    return palette;
}

template <typename T>
static T clampv(T v, T lo, T hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

void loadConfig()
{
    util::Ini ini;
    Config c;
    if (ini.load(configPath()))
    {
        c.firstRun = ini.getBool(L"Geral", L"primeiraVez", true);
        c.hideTaskbar = ini.getBool(L"Geral", L"ocultarBarraWindows", c.hideTaskbar);
        c.winKeySpotlight = ini.getBool(L"Geral", L"teclaWindows", c.winKeySpotlight);
        c.altSpaceSpotlight = ini.getBool(L"Geral", L"altEspaco", c.altSpaceSpotlight);
        c.trayHost = ini.getBool(L"Geral", L"bandeja", c.trayHost);
        c.hotCorner = ini.getBool(L"Geral", L"cantoAtivo", c.hotCorner);

        c.updateCheck = ini.getBool(L"Geral", L"procurarAtualizacoes", c.updateCheck);
        c.updateSeen = ini.get(L"Estado", L"versaoAvisada");
        c.theme = clampv(ini.getInt(L"Aparencia", L"tema", c.theme), 0, 2);
        c.accent = clampv(ini.getInt(L"Aparencia", L"destaque", c.accent), 0, (int)accentPalette().size() - 1);
        c.glass = clampv((float)ini.getNum(L"Aparencia", L"vidro", c.glass), 0.4f, 1.6f);
        c.reduceMotion = ini.getBool(L"Aparencia", L"reduzirMovimento", c.reduceMotion);
        c.reduceTransparency = ini.getBool(L"Aparencia", L"reduzirTransparencia", c.reduceTransparency);
        c.windowMotion = ini.getBool(L"Aparencia", L"animarJanelas", c.windowMotion);
        c.cursors = ini.getBool(L"Aparencia", L"cursores", c.cursors);

        c.barEnabled = ini.getBool(L"Barra", L"ativa", c.barEnabled);
        c.barAllMonitors = ini.getBool(L"Barra", L"todosMonitores", c.barAllMonitors);
        c.barHeight = clampv(ini.getInt(L"Barra", L"altura", c.barHeight), 24, 40);
        c.barShowTitle = ini.getBool(L"Barra", L"tituloJanela", c.barShowTitle);
        c.barShowStats = ini.getBool(L"Barra", L"indicadores", c.barShowStats);
        c.barShowMedia = ini.getBool(L"Barra", L"midia", c.barShowMedia);
        c.barShowSeconds = ini.getBool(L"Barra", L"segundos", c.barShowSeconds);
        c.barShowDate = ini.getBool(L"Barra", L"data", c.barShowDate);
        c.clock24 = ini.getBool(L"Barra", L"relogio24", c.clock24);

        c.dockEnabled = ini.getBool(L"Dock", L"ativo", c.dockEnabled);
        c.dockIcon = clampv(ini.getInt(L"Dock", L"icone", c.dockIcon), 32, 72);
        c.dockMagnify = clampv((float)ini.getNum(L"Dock", L"ampliacao", c.dockMagnify), 1.0f, 2.0f);
        c.dockHide = clampv(ini.getInt(L"Dock", L"recolher", c.dockHide), 0, 2);
        c.dockAllMonitors = ini.getBool(L"Dock", L"todosMonitores", c.dockAllMonitors);
        c.dockShowTrash = ini.getBool(L"Dock", L"lixeira", c.dockShowTrash);
        c.dockShowLaunchpad = ini.getBool(L"Dock", L"launchpad", c.dockShowLaunchpad);
        c.dockShowRecents = ini.getBool(L"Dock", L"abertos", c.dockShowRecents);
        c.pins = ini.list(L"Fixados");
        c.pinsSeeded = ini.getBool(L"Dock", L"fixadosIniciais", !c.pins.empty());

        c.spotFiles = ini.getBool(L"Spotlight", L"arquivos", c.spotFiles);
        c.webEngine = clampv(ini.getInt(L"Spotlight", L"buscador", c.webEngine), 0, 2);

        c.keepAwake = ini.getBool(L"Estado", L"naoDormir", false);
        c.taskbarPrevState = ini.getInt(L"Estado", L"barraWindowsAntes", -1);
        c.cursorsApplied = ini.getInt(L"Estado", L"cursoresAplicados", -1);
        c.cursorsPrev = ini.entries(L"CursoresAntes");
        c.oldDiguinRun = ini.get(L"Estado", L"diguinAntigo");

        for (auto& kv : ini.entries(L"Uso"))
        {
            auto parts = util::split(kv.second, L',');
            Config::Usage u;
            if (!parts.empty()) u.count = _wtoi(parts[0].c_str());
            if (parts.size() > 1) u.last = _wtoi64(parts[1].c_str());
            if (u.count > 0) c.usage[kv.first] = u;
        }
    }
    g_cfg = std::move(c);
}

void saveConfigNow()
{
    util::cancel(g_saveTimer);
    const Config& c = g_cfg;
    util::Ini ini;
    ini.setInt(L"Geral", L"primeiraVez", c.firstRun);
    ini.setInt(L"Geral", L"ocultarBarraWindows", c.hideTaskbar);
    ini.setInt(L"Geral", L"teclaWindows", c.winKeySpotlight);
    ini.setInt(L"Geral", L"altEspaco", c.altSpaceSpotlight);
    ini.setInt(L"Geral", L"bandeja", c.trayHost);
    ini.setInt(L"Geral", L"cantoAtivo", c.hotCorner);
    ini.setInt(L"Geral", L"procurarAtualizacoes", c.updateCheck);
    ini.set(L"Estado", L"versaoAvisada", c.updateSeen);

    ini.setInt(L"Aparencia", L"tema", c.theme);
    ini.setInt(L"Aparencia", L"destaque", c.accent);
    ini.setNum(L"Aparencia", L"vidro", c.glass);
    ini.setInt(L"Aparencia", L"reduzirMovimento", c.reduceMotion);
    ini.setInt(L"Aparencia", L"reduzirTransparencia", c.reduceTransparency);
    ini.setInt(L"Aparencia", L"animarJanelas", c.windowMotion);
    ini.setInt(L"Aparencia", L"cursores", c.cursors);

    ini.setInt(L"Barra", L"ativa", c.barEnabled);
    ini.setInt(L"Barra", L"todosMonitores", c.barAllMonitors);
    ini.setInt(L"Barra", L"altura", c.barHeight);
    ini.setInt(L"Barra", L"tituloJanela", c.barShowTitle);
    ini.setInt(L"Barra", L"indicadores", c.barShowStats);
    ini.setInt(L"Barra", L"midia", c.barShowMedia);
    ini.setInt(L"Barra", L"segundos", c.barShowSeconds);
    ini.setInt(L"Barra", L"data", c.barShowDate);
    ini.setInt(L"Barra", L"relogio24", c.clock24);

    ini.setInt(L"Dock", L"ativo", c.dockEnabled);
    ini.setInt(L"Dock", L"icone", c.dockIcon);
    ini.setNum(L"Dock", L"ampliacao", c.dockMagnify);
    ini.setInt(L"Dock", L"recolher", c.dockHide);
    ini.setInt(L"Dock", L"todosMonitores", c.dockAllMonitors);
    ini.setInt(L"Dock", L"lixeira", c.dockShowTrash);
    ini.setInt(L"Dock", L"launchpad", c.dockShowLaunchpad);
    ini.setInt(L"Dock", L"abertos", c.dockShowRecents);
    ini.setList(L"Fixados", c.pins);
    ini.setInt(L"Dock", L"fixadosIniciais", c.pinsSeeded);

    ini.setInt(L"Spotlight", L"arquivos", c.spotFiles);
    ini.setInt(L"Spotlight", L"buscador", c.webEngine);

    ini.setInt(L"Estado", L"naoDormir", c.keepAwake);
    ini.setInt(L"Estado", L"barraWindowsAntes", c.taskbarPrevState);
    ini.setInt(L"Estado", L"cursoresAplicados", c.cursorsApplied);
    ini.set(L"Estado", L"diguinAntigo", c.oldDiguinRun);
    for (auto& kv : c.cursorsPrev) ini.set(L"CursoresAntes", kv.first, kv.second);

    // mantém só os 200 itens mais usados
    std::vector<std::pair<std::wstring, Config::Usage>> usage(c.usage.begin(), c.usage.end());
    std::sort(usage.begin(), usage.end(), [](auto& a, auto& b) { return a.second.last > b.second.last; });
    if (usage.size() > 200) usage.resize(200);
    for (auto& u : usage) ini.set(L"Uso", u.first, util::format(L"%d,%lld", u.second.count, u.second.last));

    ini.save(configPath());
}

void saveConfigSoon()
{
    util::cancel(g_saveTimer);
    g_saveTimer = util::every(1500, [] { saveConfigNow(); });
}

static std::wstring usageKey(const std::wstring& id)
{
    // '=' e quebras de linha não podem aparecer em chaves do INI
    std::wstring key = id;
    for (auto& ch : key)
        if (ch == L'=' || ch == L'\r' || ch == L'\n' || ch == L'[' || ch == L']') ch = L'_';
    return key;
}

const Config::Usage* usageOf(const std::wstring& id)
{
    auto it = g_cfg.usage.find(usageKey(id));
    return it == g_cfg.usage.end() ? nullptr : &it->second;
}

std::vector<std::wstring> oldDiguinPins()
{
    std::vector<std::wstring> pins;
    auto data = util::readFile(util::knownFolder(FOLDERID_LocalAppData) + L"\\DiguinDesktop\\preferencias.ini");
    if (!data || data->size() < 4) return pins;
    // arquivo em UTF-16 LE com BOM
    std::wstring text;
    if ((unsigned char)(*data)[0] == 0xFF && (unsigned char)(*data)[1] == 0xFE)
        text.assign(reinterpret_cast<const wchar_t*>(data->data() + 2), (data->size() - 2) / sizeof(wchar_t));
    else
        text = util::widen(*data);
    bool inPins = false;
    for (auto& raw : util::split(text, L'\n'))
    {
        std::wstring line = util::trim(raw);
        if (line.empty()) continue;
        if (line[0] == L'[')
        {
            inPins = line == L"[Pins]";
            continue;
        }
        if (!inPins) continue;
        size_t eq = line.find(L'=');
        if (eq == std::wstring::npos) continue;
        std::wstring value = util::trim(line.substr(eq + 1));
        if (util::startsWith(value, L"app:") || util::startsWith(value, L"exe:")) pins.push_back(value);
    }
    return pins;
}

void bumpUsage(const std::wstring& id)
{
    if (id.empty()) return;
    std::wstring key = usageKey(id);
    auto& u = g_cfg.usage[key];
    u.count++;
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    u.last = (((long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime) / 10000000LL;
    saveConfigSoon();
}

void onConfigChanged(std::function<void()> fn) { g_listeners.push_back(std::move(fn)); }

void notifyConfigChanged()
{
    auto copy = g_listeners;
    for (auto& fn : copy)
        if (fn) fn();
    saveConfigSoon();
}

bool autostartEnabled()
{
    auto v = util::regString(HKEY_CURRENT_USER, kRunKey, kRunName);
    return v && !v->empty();
}

bool setAutostart(bool on)
{
    if (on) return util::regSetString(HKEY_CURRENT_USER, kRunKey, kRunName, L"\"" + util::exePath() + L"\" --autostart");
    util::regDeleteValue(HKEY_CURRENT_USER, kRunKey, kRunName);
    return true;
}

bool setAutostartFor(const std::wstring& exe, bool on)
{
    if (on) return util::regSetString(HKEY_CURRENT_USER, kRunKey, kRunName, L"\"" + exe + L"\" --autostart");
    util::regDeleteValue(HKEY_CURRENT_USER, kRunKey, kRunName);
    return true;
}
