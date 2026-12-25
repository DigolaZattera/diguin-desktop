// Preferências do Diguin Desktop 2.
#pragma once
#include "pch.h"

struct Config
{
    // ---- geral ----
    bool firstRun = true;
    bool hideTaskbar = true;       // ocultar a barra de tarefas do Windows enquanto ativo
    bool winKeySpotlight = true;   // toque na tecla Windows abre o Spotlight
    bool altSpaceSpotlight = true; // Alt+Espaço abre o Spotlight
    bool trayHost = true;          // hospedar os ícones da bandeja na barra
    bool hotCorner = false;        // canto superior esquerdo abre a Visão de Tarefas

    bool updateCheck = true;       // procurar versões novas sozinho

    // ---- aparência ----
    int theme = 0;             // 0 automático, 1 escuro, 2 claro
    int accent = 0;            // índice na paleta
    float glass = 1.0f;        // 0.4 (mais transparente) .. 1.6 (mais opaco)
    bool reduceMotion = false;
    bool reduceTransparency = false;
    bool windowMotion = true;  // abrir, fechar e minimizar janelas animando a partir do Dock
    bool cursors = true;       // usar os cursores do Diguin

    // ---- barra de menus ----
    bool barEnabled = true;
    bool barAllMonitors = true;
    int barHeight = 30;
    bool barShowTitle = true;
    bool barShowStats = true;
    bool barShowMedia = true;
    bool barShowSeconds = false;
    bool barShowDate = true;
    bool clock24 = true;

    // ---- dock ----
    bool dockEnabled = true;
    int dockIcon = 48;          // 32..72
    float dockMagnify = 1.5f;   // 1.0 desliga
    int dockHide = 1;           // 0 nunca, 1 inteligente, 2 sempre
    bool dockAllMonitors = true; // como a barra de tarefas do Windows: um dock em cada monitor
    bool dockShowTrash = true;
    bool dockShowLaunchpad = true;
    bool dockShowRecents = true; // apps abertos não fixados
    std::vector<std::wstring> pins;
    bool pinsSeeded = false;     // os fixados iniciais já foram escolhidos

    // ---- spotlight ----
    bool spotFiles = true;
    int webEngine = 0; // 0 Google, 1 Bing, 2 DuckDuckGo

    // ---- estado ----
    bool keepAwake = false;
    std::wstring updateSeen;   // última versão nova já avisada
    int taskbarPrevState = -1; // estado da barra do Windows antes de ocultar
    int cursorsApplied = -1;   // conjunto em uso (versão e cor); -1: não mexemos nos cursores
    std::vector<std::pair<std::wstring, std::wstring>> cursorsPrev; // cursores de antes, para devolver
    std::wstring oldDiguinRun; // comando de inicialização do Diguin antigo, guardado ao assumir
    struct Usage
    {
        int count = 0;
        long long last = 0;
    };
    std::unordered_map<std::wstring, Usage> usage;
};

Config& cfg();
void loadConfig();
void saveConfigSoon(); // grava em até 1,5 s (agrupa alterações)
void saveConfigNow();
void bumpUsage(const std::wstring& id);
const Config::Usage* usageOf(const std::wstring& id);

// Ícones fixados no Diguin Desktop antigo (para importar na primeira execução).
std::vector<std::wstring> oldDiguinPins();

// Avisa os módulos (barra, dock…) que alguma preferência mudou.
void onConfigChanged(std::function<void()> fn);
void notifyConfigChanged();

// "Iniciar com o Windows"
bool autostartEnabled();
bool setAutostart(bool on);
bool setAutostartFor(const std::wstring& exe, bool on); // aponta para um executável específico

struct AccentColor
{
    const wchar_t* name;
    uint32_t rgb;
};
const std::vector<AccentColor>& accentPalette();
