// Serviços do sistema usados pela barra e pela Central de Controle:
// som, mídia, rede, rádios, energia, brilho, aparência e indicadores.
// Tudo é guiado por notificações; as chamadas lentas rodam fora da thread de UI.
#pragma once
#include "pch.h"

namespace sys {

enum Change : unsigned
{
    Audio = 1,
    MediaInfo = 2,
    Net = 4,
    Radios = 8,
    Power = 16,
    Brightness = 32,
};

void init();
void shutdown();
void onChanged(std::function<void(unsigned what)> fn);

// ---- som ----
struct AudioDevice
{
    std::wstring id, name;
    bool isDefault = false;
};
bool audioAvailable();
float volume(); // 0..1
bool muted();
void setVolume(float v);
void setMuted(bool m);
std::wstring outputName();
std::vector<AudioDevice> outputs();
void setOutput(const std::wstring& id);

// ---- mídia em reprodução ----
struct Media
{
    bool has = false;
    bool playing = false;
    std::wstring title, artist, app;
    winrt::com_ptr<ID2D1Bitmap1> art;
};
const Media& media();
void mediaPlayPause();
void mediaNext();
void mediaPrev();

// ---- rede ----
struct Network
{
    bool connected = false;
    bool internet = false;
    bool wifi = false;
    int signal = 0; // 0..100 (Wi‑Fi)
    std::wstring name;
};
const Network& network();
void refreshNetwork();

bool wifiAvailable();
bool wifiOn();
void setWifi(bool on);
bool bluetoothAvailable();
bool bluetoothOn();
void setBluetooth(bool on);

// ---- energia ----
struct Battery
{
    bool present = false;
    bool charging = false;
    bool saver = false;
    int percent = 100;
    int minutesLeft = -1;
};
Battery battery();
void lock();
void sleep();
void restart();
void powerOff();
void signOut();

// ---- brilho ----
bool brightnessAvailable();
float brightness();
void setBrightness(float v);

// ---- aparência do Windows ----
bool darkMode();
void setDarkMode(bool dark);

// ---- manter acordado ----
void applyKeepAwake(bool on);

// ---- indicadores ----
struct Stats
{
    float cpu = 0; // 0..1 desde a última chamada
    float mem = 0; // 0..1
    unsigned long long memUsed = 0, memTotal = 0;
};
Stats stats();

} // namespace sys
