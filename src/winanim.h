// Animação das janelas dos outros apps, sempre com a imagem da própria janela:
//   abrir      — sai pequenina do ícone no Dock e expande (sem ícone no Dock: nasce do meio)
//   minimizar  — encolhe até o ícone;  restaurar — sai dele de novo
//   maximizar e voltar — cresce (ou encolhe) de um tamanho ao outro, sem deformar
//   fechar     — encolhe para dentro da tela, no meio da própria janela, e some
// O desenho fica numa janela nossa que o mouse atravessa e que só existe durante a animação.
#pragma once
#include "pch.h"
#include "wins.h"

namespace winanim {

bool enabled();
void init(); // devolve janelas que tenham ficado escondidas se o app caiu no meio de uma animação
void shutdown();
void debugPointer(int x, int y);  // testes: finge que o ponteiro está aqui

// ---- avisos do rastreador de janelas ----
void shown(HWND hwnd, DWORD tick); // acabou de aparecer (tick = hora do aviso do Windows)
void opened(HWND hwnd);            // janela nova (ou que voltou a aparecer)
void uncloaked(HWND hwnd);         // apps da Loja nascem invisíveis e aparecem depois
void closed(const wins::Win& win); // sumiu; `win` é o último estado conhecido
void minimizing(HWND hwnd);        // minimizada por ela mesma ou pelo Windows
void pressed();                    // o mouse apertou algo numa janela de moldura própria
void moved(HWND hwnd);
void zoomed(HWND hwnd, RECT from, RECT to); // maximizou ou voltou ao tamanho normal
bool holding(HWND hwnd);           // escondida por nós enquanto a animação de abrir acontece

// ---- pedidos nossos (Dock, barra, atalhos) ----
void prepareClose(HWND hwnd);                        // guarda o retrato antes de fechar
bool minimize(HWND hwnd, std::function<void()> act); // falso: não há o que animar, siga direto
bool restore(HWND hwnd, std::function<void()> act);  // idem
bool prepareZoom(HWND hwnd, std::function<void()> act); // idem

} // namespace winanim
