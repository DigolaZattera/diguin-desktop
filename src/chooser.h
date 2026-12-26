// Escolha da janela: miniaturas ao vivo de cada janela de um app, acima do ícone no Dock.
#pragma once
#include "pch.h"

namespace chooser {

void toggle(const std::wstring& item, const RECT& anchor);
bool isOpen();
void close();
void shutdown();

} // namespace chooser
