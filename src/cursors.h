// Cursores do Diguin: desenhados em vetor pelo próprio app, na cor de destaque escolhida.
#pragma once
#include "pch.h"

namespace cursors {

using Saved = std::vector<std::pair<std::wstring, std::wstring>>; // nome do valor -> "tipo|conteúdo"

void init(); // acompanha as preferências (não faz nada no modo de teste)

// Gera o conjunto completo (17 arquivos) em uma pasta. Pode rodar em qualquer thread.
bool writeSet(const std::wstring& dir, uint32_t accent);

// Devolve os cursores guardados antes da troca (também usado na desinstalação).
void restore(const Saved& saved);

} // namespace cursors
