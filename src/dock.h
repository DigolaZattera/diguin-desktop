// Dock: ícones fixados e apps abertos, com ampliação, indicadores e ocultação inteligente.
#pragma once
#include "pch.h"

namespace dock {

void init();
void shutdown();
void refresh();                        // preferências ou monitores mudaram
void bounce(const std::wstring& item); // animação de "abrindo"
bool iconRect(const std::wstring& item, RECT& out);
// para onde a janela do app "cai": verdadeiro se for o ícone, falso se for só a borda de baixo
bool landing(const std::wstring& item, HMONITOR mon, RECT& out);
bool isPinned(const std::wstring& item);
void setPinned(const std::wstring& item, bool pinned);
void raise();                          // volta para a frente das outras janelas "sempre visíveis"
void setForced(bool on);               // mantém o dock à mostra (Launchpad aberto)
void showIntro(unsigned ms);           // mostra o dock por alguns segundos (primeira abertura)
void debugHover(int screenX, int offsetY); // testes: simula o ponteiro sobre o dock (offsetY < 0 = sai)

} // namespace dock
