// Barra de menus no topo de cada monitor.
#pragma once
#include "pch.h"

namespace bar {

void init();
void shutdown();
void refresh();    // preferências ou monitores mudaram
void reset();      // recria as barras e o espaço reservado (o Explorer reiniciou)
void invalidate(); // redesenha
// Âncoras na tela para abrir painéis pelo teclado (false se não houver barra no monitor).
bool controlCenterAnchor(HMONITOR mon, RECT& out);
bool clockAnchor(HMONITOR mon, RECT& out);
void powerMenu(const RECT& anchor, bool above); // Bloquear, Suspender, Reiniciar…

} // namespace bar
