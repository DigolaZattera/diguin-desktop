// Bandeja do sistema: os ícones de notificação dos apps aparecem na barra do Diguin.
//
// Como funciona: os apps entregam seus ícones para a primeira janela de classe
// "Shell_TrayWnd" que encontram. Criamos uma janela oculta com essa classe, lemos
// cada pedido e o repassamos intacto para a barra de tarefas verdadeira. Assim o
// Windows continua sincronizado e, ao sair, tudo volta ao normal sozinho.
#pragma once
#include "pch.h"

namespace tray {

struct Icon
{
    int key = 0;
    DWORD pid = 0;
    std::wstring tip;
    winrt::com_ptr<ID2D1Bitmap1> bmp; // nulo: o app ainda não mandou a imagem
};

void init();
void shutdown();
bool active();
const std::vector<Icon>& icons(); // visíveis, em ordem estável
void onChanged(std::function<void()> fn);

// Repassa um evento de mouse (WM_LBUTTONDOWN, WM_RBUTTONUP…) ao dono do ícone.
void mouse(int key, UINT message, POINT screen);
// Onde o ícone está desenhado (para os apps posicionarem seus menus).
void setRect(int key, const RECT& rc);

// Tira os ícones de programas que já encerraram.
void sweep();

// A barra de tarefas verdadeira do Windows (nunca a nossa janela de escuta).
HWND realTaskbar();

// O Explorer reiniciou: volta para a frente e pede os ícones de novo.
void resync();

} // namespace tray
