// Rastreador de janelas: quais apps estão abertos, qual está em foco e onde.
// Tudo é guiado por eventos do sistema; não há sondagem periódica.
#pragma once
#include "pch.h"

namespace wins {

struct Win
{
    HWND hwnd = nullptr;
    std::wstring title;
    std::wstring appId; // "app:…" ou "exe:…"
    DWORD pid = 0;
    RECT rect{};        // limites visíveis
    bool minimized = false;
    bool zoomed = false; // maximizada
    bool topmost = false;
    bool fullscreen = false;
    HMONITOR monitor = nullptr;
};

void init();
void shutdown();

const std::vector<Win>& list();                         // ordem Z: o primeiro está na frente
const Win* get(HWND hwnd);
std::vector<const Win*> ofApp(const std::wstring& appId);
bool running(const std::wstring& appId);

HWND active();                 // janela de app em foco (nulo = área de trabalho)
const std::wstring& activeApp();
bool desktopActive();

bool gaming();             // um jogo (ou vídeo) é dono da tela agora: nada de abrir, mover ou recriar janelas
bool gameOn(HMONITOR mon); // há algo em tela cheia neste monitor que não é vídeo de navegador
bool playing();            // como gaming(), mas só para jogos: vídeo de navegador em tela cheia não conta
bool isGame(HWND hwnd);    // já foi vista ocupando a tela inteira, sem moldura
void screenModeChanged();  // a resolução mudou
bool fullscreen(HMONITOR mon);                 // há um app em tela cheia neste monitor
bool overlaps(const RECT& area);               // alguma janela aberta cobre esta área

void onChanged(std::function<void()> fn); // lista, títulos ou foco
void onMoved(std::function<void()> fn);   // a janela em foco mudou de lugar/tamanho
void rescan();
void rescanSoon();

std::wstring appOf(HWND hwnd); // a que app pertence uma janela qualquer
std::wstring appOfProcess(DWORD pid);
std::wstring appOfProcess(const std::wstring& aumid, const std::wstring& path, DWORD pid);
RECT lastRect(HWND hwnd);      // último lugar em que ela esteve antes de ser minimizada

void activate(HWND hwnd);
void minimize(HWND hwnd);
void toggleMaximize(HWND hwnd);
void close(HWND hwnd);
bool isOurs(HWND hwnd);
bool isShellWindow(HWND hwnd); // área de trabalho / barra do Windows

} // namespace wins
