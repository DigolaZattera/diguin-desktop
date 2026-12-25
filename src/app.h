// Interface global do aplicativo: opções de execução e ações usadas por vários módulos.
#pragma once
#include "pch.h"

namespace app {

struct Options
{
    bool dev = false;          // modo de desenvolvimento: não mexe na barra do Windows nem instala nada
    bool noAppBar = false;     // não reserva espaço na tela
    bool noHooks = false;      // sem gancho de teclado
    bool noTray = false;       // sem hospedagem da bandeja
    bool withTray = false;     // liga a bandeja mesmo no modo de desenvolvimento (testes)
    bool noTaskbar = false;    // não mexe na barra de tarefas do Windows
    int monitor = -1;          // restringe a um monitor (índice) nos testes
    int dockLift = 0;          // eleva o dock em px (testes lado a lado com outra barra)
    int barDrop = 0;           // desce a barra em px (idem)
    float scale = 0;           // finge outra escala de tela (testes)
    SIZE screen{};             // finge uma tela deste tamanho (testes)
    int exitAfterMs = 0;       // encerra sozinho (testes)
    bool log = false;
};

Options& options();
HINSTANCE instance();
void quit();

// Executa um comando textual (linha de comando ou IPC): "spotlight", "launchpad", "prefs", "quit"…
void command(const std::wstring& cmd);

// Ações de alto nível
void toggleSpotlight();
void toggleLaunchpad();
void toggleControlCenter(const RECT& anchor);
void toggleCalendar(const RECT& anchor);
void openPrefs(int page = 0);
void closeTransientPanels();
bool controlCenterOpen();
bool calendarOpen();

// Verdadeiro quando há um app em tela cheia no monitor.
bool fullscreenOn(HMONITOR mon);
void setFullscreen(HMONITOR mon, bool on);

// Monitores em que o shell atua (respeita Options::monitor).
std::vector<HMONITOR> monitors();
HMONITOR primaryMonitor();
HMONITOR cursorMonitor(); // monitor sob o ponteiro, entre os permitidos

} // namespace app
