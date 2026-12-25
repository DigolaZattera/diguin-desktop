// Atualizações: procura versões novas nas Releases do GitHub, avisa e instala.
//
// Nada é baixado nem trocado sem a pessoa clicar. A única coisa enviada é o pedido do
// arquivo público com o número da última versão.
#pragma once
#include "pch.h"

namespace update {

enum class State
{
    Idle,        // ainda não procurou
    Checking,
    Current,     // já é a mais nova
    Available,   // há versão nova, esperando o clique
    Downloading,
    Installing,  // baixada e conferida: o Diguin vai fechar e reabrir
    Failed,
};

void init();     // procura sozinho pouco depois de abrir e a cada poucas horas
void shutdown();
void check(bool manual);
void install();  // baixa, confere e troca
void ask();      // pergunta antes de instalar, mostrando as novidades

State state();
int percent();                    // andamento do download
const std::wstring& latest();     // número da versão encontrada
const std::wstring& notes();      // novidades
const std::wstring& error();
std::wstring current();           // versão deste programa
bool pending();                   // há versão nova conhecida

void cleanUp();                   // apaga o que o atualizador baixou
void onChanged(std::function<void()> fn);

} // namespace update
