// "Relatar um problema": junta em um arquivo de texto o que ajuda a entender um defeito.
// O arquivo fica na Área de Trabalho e só sai do computador se a pessoa o enviar.
#pragma once
#include "pch.h"

namespace report {

std::wstring create(const std::wstring& dir = L""); // caminho do arquivo, ou vazio se não deu
void ask();                                         // explica o que vai no arquivo e cria

} // namespace report
