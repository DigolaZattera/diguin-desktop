// Janela de Preferências e tela de boas-vindas.
#pragma once
#include "pch.h"

namespace prefs {

// Páginas: 0 Geral, 1 Aparência, 2 Barra, 3 Dock, 4 Spotlight, 5 Sobre
void open(int page = 0);
void close();
bool isOpen();
void shutdown();

// ---- boas-vindas (primeira execução) ----
struct WelcomeChoice
{
    bool autostart = true;
    bool hideTaskbar = true;
    bool cursors = true;
    bool replaceOld = true; // só vale quando o Diguin antigo foi encontrado
};
// `done` recebe as escolhas quando o usuário clica em "Começar" (nulo se desistir).
// `quiet`: aparece sem tomar o foco de quem está em uso (um jogo, por exemplo).
void showWelcome(std::function<void(const WelcomeChoice*)> done, bool quiet = false);
void focusWelcome(); // traz para a frente, se estiver aberta
void welcomeStatus(const std::wstring& text, bool error); // andamento mostrado na própria tela
void closeWelcome();
bool welcomeOpen();

} // namespace prefs
