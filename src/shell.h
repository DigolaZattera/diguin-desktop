// Integração com o Windows: barra de tarefas, atalhos globais, instalação,
// proteção contra travamentos e a troca do Diguin Desktop antigo.
//
// Regra de ouro: tudo o que este módulo altera no Windows é devolvido ao sair,
// inclusive se o app travar (um processo vigia separado cuida disso).
#pragma once
#include "pch.h"

namespace shell {

// ---- ciclo de vida ----
void init();      // aplica as preferências (barra do Windows, atalhos) e liga a proteção
void shutdown();  // devolve tudo ao normal
void apply();     // as preferências mudaram
void endSession();        // o Windows está encerrando a sessão: devolve a barra já
void explorerRestarted(); // o Explorer voltou: reaplica

bool taskbarHidden();
// Altura ocupada pela barra do Windows na borda de baixo do monitor (0 se oculta).
int taskbarInset(HMONITOR mon);
void testKey(DWORD vk, bool down); // testes: passa uma tecla pelo gancho sem tocar no teclado
bool altSpaceOk(); // falso se outro programa ficou com o Alt+Espaço
bool winKeyOk();   // falso se não foi possível observar a tecla Windows

// ---- ações ----
void taskView();
void showDesktop();

// ---- instalação ----
std::wstring installDir();
std::wstring installedExe();
bool runningInstalled();
std::wstring previousExe();     // cópia guardada da versão de antes da última atualização
std::wstring previousVersion(); // vazio se não há para onde voltar
bool goBack();                  // troca pela versão anterior e reabre
bool install(std::wstring& error); // copia o executável, cria o atalho e o registro de desinstalação
int uninstall();                   // fluxo de "Diguin.exe --uninstall"
// Abre um programa fora da árvore de processos atual (como se o usuário tivesse clicado nele).
bool launchDetached(const std::wstring& file, const std::wstring& args);
void relaunch(const std::wstring& args = L""); // reinicia o Diguin
std::wstring carriedArgs();                    // opções que a próxima instância herda (" --data=…")

// ---- Diguin Desktop antigo ----
void forgetOldDiguin(); // foi removido do computador: nada mais a devolver para ele
bool oldDiguinRunning();
bool oldDiguinPresent();     // há arquivos ou inicialização do antigo neste computador
void removeOldDiguin(std::function<void(const std::wstring& error)> done); // fecha, desativa e manda o programa para a Lixeira
void closeOldDiguin(std::function<void(bool closed)> done);
bool oldAutostartPresent(); // o antigo ainda inicia junto com o Windows
void disableOldAutostart(); // guarda o comando nas preferências e tira da inicialização
bool oldAutostartSaved();
void restoreOldAutostart();

std::wstring hostPackage(); // pacote do app que nos abriu "por dentro" (vazio no caso normal)
bool startedByExplorer();   // aberto pelo Explorer (duplo clique, menu Iniciar, início da sessão)?
bool restartFromExplorer(); // reabre este mesmo comando como filho do Explorer

// ---- testes ----
void useTestIdentity();   // instala com outro nome, sem tocar na instalação de verdade
bool removeTestInstall(); // apaga o que o teste instalou

// ---- proteção ----
void installCrashHandler();
void startWatchdog(bool recovered = false);
int runWatchdog(const wchar_t* arg); // processo vigia: "Diguin.exe --watchdog=<pid>"

} // namespace shell
