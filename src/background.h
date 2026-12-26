// Apps abertos sem janela: quem "fechou" mas continua rodando, e a caixa que mostra todos.
#pragma once
#include "pch.h"

namespace background {

struct App
{
    std::wstring item; // identificador do catálogo (ver apps.h)
    std::wstring tip;  // o que o ícone da bandeja diz
    int trayKey = 0;   // ícone na bandeja (0 = nenhum que tenhamos)
    bool windows = false;
    bool system = false; // do próprio Windows: não se encerra
};

void init();
void shutdown();
void onChanged(std::function<void()> fn);

// Têm ícone na bandeja do Windows, mas se registraram sem que víssemos.
const std::vector<App>& lost();
std::wstring itemOf(DWORD pid);

void open(const App& a);
void quit(const std::wstring& item);
void menu(const App& a, const RECT& anchor);

void togglePanel(const RECT& anchor);
bool panelOpen();
void closePanel();

} // namespace background
