// Painéis da barra: Central de Controle e calendário.
#pragma once
#include "pch.h"

namespace panels {

void toggleControlCenter(const RECT& anchor);
bool controlCenterOpen();
void toggleCalendar(const RECT& anchor);
bool calendarOpen();
void closeAll();
void shutdown();

} // namespace panels
