// Catálogo de aplicativos instalados (shell:AppsFolder), ícones e abertura.
//
// Identificadores de item usados em todo o app:
//   app:<AUMID>      aplicativo do catálogo (mesmo formato dos fixados do Diguin antigo)
//   exe:<caminho>    executável fora do catálogo
//   file:<caminho>   arquivo ou pasta
//   uri:<endereço>   ms-settings:, https:, shell:…
#pragma once
#include "pch.h"
#include "gfx.h"

namespace apps {

struct App
{
    std::wstring id;   // AUMID / nome de análise dentro de shell:AppsFolder
    std::wstring name;
    std::wstring key;  // nome sem acentos, em minúsculas (busca)
    std::wstring exe;  // executável de destino em minúsculas (apps clássicos)
    bool packaged = false;
};

void init();                      // carrega o catálogo em segundo plano
void refresh(bool force = false); // recarrega se estiver velho
bool ready();
const std::vector<App>& all();                 // thread de UI, ordenado por nome
const App* find(const std::wstring& aumid);
const App* findByExe(const std::wstring& exePath); // inclui heurística de pasta
void onChanged(std::function<void()> fn);

std::wstring itemId(const App& a); // "app:<id>"
std::wstring name(const std::wstring& item);
std::wstring pathOf(const std::wstring& item); // caminho no disco, quando existe
void unknownExe(const std::wstring& path);     // programa fora do catálogo: talvez instalado há pouco
// Minecraft e outros programas em Java rodam todos no mesmo javaw.exe: o nome e o ícone vêm da janela.
void adoptWindow(const std::wstring& item, HWND hwnd, const std::wstring& title);
void onIconChanged(std::function<void()> fn);

void launch(const std::wstring& item, bool admin = false);
void openLocation(const std::wstring& item);
void reveal(const std::wstring& path); // mostra o arquivo selecionado no Explorador
void openPath(const std::wstring& pathOrUri, const std::wstring& args = L"");

// Ícones: `icon` devolve o que já estiver em cache e, se faltar, carrega em
// segundo plano e chama `ready` (thread de UI) quando chegar.
winrt::com_ptr<ID2D1Bitmap1> icon(const std::wstring& item, int sizePx, std::function<void()> ready = nullptr);
void dropIcons(bool onlyLarge = false); // libera o cache (troca de dispositivo gráfico ou economia de memória)

} // namespace apps
