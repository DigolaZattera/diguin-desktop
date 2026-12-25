#include "pch.h"
#include "sys.h"
#include "gfx.h"
#include "util.h"
#include <winioctl.h>
#include <shcore.h>

namespace sys {

using namespace winrt;
namespace wmc = winrt::Windows::Media::Control;
namespace wdr = winrt::Windows::Devices::Radios;
namespace wf = winrt::Windows::Foundation;

namespace {

std::vector<std::function<void(unsigned)>> g_listeners;
bool g_started = false;
std::shared_ptr<bool> g_alive;

void emit(unsigned what)
{
    if (!g_started) return;
    auto copy = g_listeners;
    for (auto& fn : copy)
        if (fn) fn(what);
}

// Executa na thread de UI, se o módulo ainda estiver ativo.
void onUi(std::function<void()> fn)
{
    std::weak_ptr<bool> weak = g_alive;
    util::post([weak, fn = std::move(fn)] {
        if (!weak.expired()) fn();
    });
}

// ================================================================ som

const PROPERTYKEY kFriendlyName = { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14 };
const GUID kAudioContext = { 0xd16072a1, 0x2b1c, 0x4e61, { 0x9a, 0x3f, 0x51, 0x0c, 0x7e, 0x22, 0x84, 0x19 } };

struct __declspec(uuid("f8679f50-850a-41cf-9c72-430f290290c8")) IPolicyConfig : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, WAVEFORMATEX*, WAVEFORMATEX*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR deviceId, ERole role) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};
const CLSID kPolicyConfigClient = { 0x870af99c, 0x171d, 0x4f9e, { 0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9 } };

struct AudioState
{
    com_ptr<IMMDeviceEnumerator> enumerator;
    com_ptr<IAudioEndpointVolume> endpoint;
    com_ptr<IAudioEndpointVolumeCallback> callback;
    com_ptr<IMMNotificationClient> notify;
    std::wstring deviceId, deviceName;
    float volume = 0;
    bool muted = false;
    bool rebindQueued = false;
} A;

void bindDefaultDevice();

struct VolumeCallback : implements<VolumeCallback, IAudioEndpointVolumeCallback>
{
    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA data) noexcept override
    {
        if (!data) return S_OK;
        float v = data->fMasterVolume;
        bool m = data->bMuted != FALSE;
        onUi([v, m] {
            if (A.volume == v && A.muted == m) return;
            A.volume = v;
            A.muted = m;
            emit(Audio);
        });
        return S_OK;
    }
};

void queueRebind()
{
    onUi([] {
        if (A.rebindQueued) return;
        A.rebindQueued = true;
        util::after(250, [weak = std::weak_ptr<bool>(g_alive)] {
            if (weak.expired()) return;
            A.rebindQueued = false;
            bindDefaultDevice();
            emit(Audio);
        });
    });
}

struct DeviceNotify : implements<DeviceNotify, IMMNotificationClient>
{
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) noexcept override
    {
        queueRebind();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) noexcept override
    {
        queueRebind();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole, LPCWSTR) noexcept override
    {
        if (flow == eRender) queueRebind();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) noexcept override { return S_OK; }
};

std::wstring deviceName(IMMDevice* dev)
{
    std::wstring name;
    com_ptr<IPropertyStore> props;
    if (!dev || FAILED(dev->OpenPropertyStore(STGM_READ, props.put()))) return name;
    PROPVARIANT pv;
    PropVariantInit(&pv);
    if (SUCCEEDED(props->GetValue(kFriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) name = pv.pwszVal;
    PropVariantClear(&pv);
    return name;
}

std::wstring deviceId(IMMDevice* dev)
{
    std::wstring id;
    PWSTR s = nullptr;
    if (dev && SUCCEEDED(dev->GetId(&s)) && s)
    {
        id = s;
        CoTaskMemFree(s);
    }
    return id;
}

void unbindDevice()
{
    if (A.endpoint && A.callback) A.endpoint->UnregisterControlChangeNotify(A.callback.get());
    A.endpoint = nullptr;
    A.deviceId.clear();
    A.deviceName.clear();
}

void bindDefaultDevice()
{
    unbindDevice();
    if (!A.enumerator) return;
    com_ptr<IMMDevice> dev;
    if (FAILED(A.enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, dev.put())) || !dev) return;
    if (FAILED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, A.endpoint.put_void())) || !A.endpoint) return;
    A.deviceId = deviceId(dev.get());
    A.deviceName = deviceName(dev.get());
    float v = 0;
    BOOL m = FALSE;
    A.endpoint->GetMasterVolumeLevelScalar(&v);
    A.endpoint->GetMute(&m);
    A.volume = v;
    A.muted = m != FALSE;
    if (A.callback) A.endpoint->RegisterControlChangeNotify(A.callback.get());
}

void initAudio()
{
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(A.enumerator.put())))) return;
    A.callback = make<VolumeCallback>();
    A.notify = make<DeviceNotify>();
    A.enumerator->RegisterEndpointNotificationCallback(A.notify.get());
    bindDefaultDevice();
}

void shutdownAudio()
{
    unbindDevice();
    if (A.enumerator && A.notify) A.enumerator->UnregisterEndpointNotificationCallback(A.notify.get());
    A.notify = nullptr;
    A.callback = nullptr;
    A.enumerator = nullptr;
}

// ================================================================ mídia

struct MediaState
{
    wmc::GlobalSystemMediaTransportControlsSessionManager manager{ nullptr };
    wmc::GlobalSystemMediaTransportControlsSession session{ nullptr };
    event_token tokSession{}, tokProps{}, tokPlayback{};
    bool refreshQueued = false;
    int generation = 0;
    std::wstring artKey;
} M;
Media g_media;

void refreshMedia();

void queueMediaRefresh()
{
    onUi([] {
        if (M.refreshQueued) return;
        M.refreshQueued = true;
        util::after(140, [weak = std::weak_ptr<bool>(g_alive)] {
            if (weak.expired()) return;
            M.refreshQueued = false;
            refreshMedia();
        });
    });
}

void detachSession()
{
    try
    {
        if (M.session)
        {
            M.session.MediaPropertiesChanged(M.tokProps);
            M.session.PlaybackInfoChanged(M.tokPlayback);
        }
    }
    catch (...)
    {
    }
    M.session = nullptr;
}

void clearMedia()
{
    if (!g_media.has) return;
    g_media = Media{};
    M.artKey.clear();
    emit(MediaInfo);
}

// thread de UI
void refreshMedia()
{
    if (!M.manager) return;
    try
    {
        auto current = M.manager.GetCurrentSession();
        if (current != M.session)
        {
            detachSession();
            M.session = current;
            if (current)
            {
                M.tokProps = current.MediaPropertiesChanged([](auto&&, auto&&) { queueMediaRefresh(); });
                M.tokPlayback = current.PlaybackInfoChanged([](auto&&, auto&&) { queueMediaRefresh(); });
            }
        }
        if (!current)
        {
            clearMedia();
            return;
        }
        bool playing = false;
        if (auto info = current.GetPlaybackInfo()) playing = info.PlaybackStatus() == wmc::GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
        std::wstring app = current.SourceAppUserModelId().c_str();
        int gen = ++M.generation;
        auto op = current.TryGetMediaPropertiesAsync();
        op.Completed([gen, playing, app](auto const& o, wf::AsyncStatus status) {
            if (status != wf::AsyncStatus::Completed) return;
            try
            {
                auto props = o.GetResults();
                if (!props) return;
                std::wstring title = props.Title().c_str();
                std::wstring artist = props.Artist().c_str();
                auto thumb = props.Thumbnail();
                onUi([gen, playing, app, title, artist, thumb] {
                    if (gen != M.generation) return;
                    if (title.empty() && artist.empty())
                    {
                        clearMedia();
                        return;
                    }
                    std::wstring key = app + L"\n" + title + L"\n" + artist;
                    bool sameTrack = key == M.artKey;
                    g_media.has = true;
                    g_media.playing = playing;
                    g_media.title = title;
                    g_media.artist = artist;
                    g_media.app = app;
                    if (!sameTrack)
                    {
                        g_media.art = nullptr;
                        M.artKey = key;
                    }
                    emit(MediaInfo);
                    if ((sameTrack && g_media.art) || !thumb) return;
                    try
                    {
                        auto read = thumb.OpenReadAsync();
                        read.Completed([gen](auto const& r, wf::AsyncStatus st) {
                            if (st != wf::AsyncStatus::Completed) return;
                            try
                            {
                                auto stream = r.GetResults();
                                com_ptr<IStream> native;
                                if (FAILED(CreateStreamOverRandomAccessStream(winrt::get_unknown(stream), IID_PPV_ARGS(native.put())))) return;
                                gfx::Pixels px = gfx::pixelsFromStream(native.get(), 192);
                                if (!px.ok()) return;
                                onUi([gen, px = std::move(px)] {
                                    if (gen != M.generation) return;
                                    g_media.art = gfx::bitmapFromPixels(px);
                                    emit(MediaInfo);
                                });
                            }
                            catch (...)
                            {
                            }
                        });
                    }
                    catch (...)
                    {
                    }
                });
            }
            catch (...)
            {
            }
        });
    }
    catch (...)
    {
        clearMedia();
    }
}

void initMedia()
{
    try
    {
        auto op = wmc::GlobalSystemMediaTransportControlsSessionManager::RequestAsync();
        op.Completed([](auto const& o, wf::AsyncStatus status) {
            if (status != wf::AsyncStatus::Completed) return;
            try
            {
                auto manager = o.GetResults();
                onUi([manager] {
                    M.manager = manager;
                    try
                    {
                        M.tokSession = M.manager.CurrentSessionChanged([](auto&&, auto&&) { queueMediaRefresh(); });
                    }
                    catch (...)
                    {
                    }
                    refreshMedia();
                });
            }
            catch (...)
            {
            }
        });
    }
    catch (...)
    {
        // Windows sem a API de controle de mídia: o cartão simplesmente não aparece
    }
}

void shutdownMedia()
{
    detachSession();
    try
    {
        if (M.manager) M.manager.CurrentSessionChanged(M.tokSession);
    }
    catch (...)
    {
    }
    M.manager = nullptr;
    g_media = Media{};
}

template <typename F>
void withSession(F&& f)
{
    try
    {
        if (M.session) f(M.session);
    }
    catch (...)
    {
    }
}

// ================================================================ rede

Network g_net;
HANDLE g_netNotify = nullptr;
bool g_netQueued = false;
std::atomic<bool> g_netBusy{ false };

Network queryNetwork()
{
    Network n;
    com_ptr<INetworkListManager> nlm;
    if (SUCCEEDED(CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL, IID_PPV_ARGS(nlm.put()))) && nlm)
    {
        VARIANT_BOOL b = VARIANT_FALSE;
        if (SUCCEEDED(nlm->get_IsConnected(&b))) n.connected = b != VARIANT_FALSE;
        b = VARIANT_FALSE;
        if (SUCCEEDED(nlm->get_IsConnectedToInternet(&b))) n.internet = b != VARIANT_FALSE;
        com_ptr<IEnumNetworks> en;
        if (n.connected && SUCCEEDED(nlm->GetNetworks(NLM_ENUM_NETWORK_CONNECTED, en.put())) && en)
        {
            com_ptr<INetwork> net;
            ULONG got = 0;
            if (en->Next(1, net.put(), &got) == S_OK && net)
            {
                BSTR name = nullptr;
                if (SUCCEEDED(net->GetName(&name)) && name)
                {
                    n.name = name;
                    SysFreeString(name);
                }
            }
        }
    }
    HANDLE wlan = nullptr;
    DWORD version = 0;
    if (WlanOpenHandle(2, nullptr, &version, &wlan) == ERROR_SUCCESS && wlan)
    {
        PWLAN_INTERFACE_INFO_LIST list = nullptr;
        if (WlanEnumInterfaces(wlan, nullptr, &list) == ERROR_SUCCESS && list)
        {
            for (DWORD i = 0; i < list->dwNumberOfItems; ++i)
            {
                if (list->InterfaceInfo[i].isState != wlan_interface_state_connected) continue;
                PWLAN_CONNECTION_ATTRIBUTES attr = nullptr;
                DWORD size = 0;
                if (WlanQueryInterface(wlan, &list->InterfaceInfo[i].InterfaceGuid, wlan_intf_opcode_current_connection, nullptr, &size, reinterpret_cast<PVOID*>(&attr), nullptr) == ERROR_SUCCESS && attr)
                {
                    n.wifi = true;
                    n.connected = true;
                    n.signal = (int)attr->wlanAssociationAttributes.wlanSignalQuality;
                    const DOT11_SSID& ssid = attr->wlanAssociationAttributes.dot11Ssid;
                    if (ssid.uSSIDLength > 0) n.name = util::widen(std::string_view(reinterpret_cast<const char*>(ssid.ucSSID), ssid.uSSIDLength));
                    WlanFreeMemory(attr);
                    break;
                }
            }
            WlanFreeMemory(list);
        }
        WlanCloseHandle(wlan, nullptr);
    }
    return n;
}

void CALLBACK ipChanged(PVOID, PMIB_IPINTERFACE_ROW, MIB_NOTIFICATION_TYPE)
{
    onUi([] {
        if (g_netQueued) return;
        g_netQueued = true;
        util::after(900, [weak = std::weak_ptr<bool>(g_alive)] {
            if (weak.expired()) return;
            g_netQueued = false;
            refreshNetwork();
        });
    });
}

// ---- rádios ----

struct RadioState
{
    wdr::Radio wifi{ nullptr }, bluetooth{ nullptr };
    bool wifiOn = false, bluetoothOn = false;
    event_token tokWifi{}, tokBluetooth{};
} R;

void readRadios()
{
    try
    {
        if (R.wifi) R.wifiOn = R.wifi.State() == wdr::RadioState::On;
        if (R.bluetooth) R.bluetoothOn = R.bluetooth.State() == wdr::RadioState::On;
    }
    catch (...)
    {
    }
}

void initRadios()
{
    try
    {
        auto op = wdr::Radio::GetRadiosAsync();
        op.Completed([](auto const& o, wf::AsyncStatus status) {
            if (status != wf::AsyncStatus::Completed) return;
            try
            {
                wdr::Radio wifi{ nullptr }, bt{ nullptr };
                for (auto const& radio : o.GetResults())
                {
                    if (radio.Kind() == wdr::RadioKind::WiFi && !wifi) wifi = radio;
                    if (radio.Kind() == wdr::RadioKind::Bluetooth && !bt) bt = radio;
                }
                onUi([wifi, bt] {
                    R.wifi = wifi;
                    R.bluetooth = bt;
                    auto changed = [](auto&&, auto&&) {
                        onUi([] {
                            readRadios();
                            emit(Radios);
                            refreshNetwork();
                        });
                    };
                    try
                    {
                        if (R.wifi) R.tokWifi = R.wifi.StateChanged(changed);
                        if (R.bluetooth) R.tokBluetooth = R.bluetooth.StateChanged(changed);
                    }
                    catch (...)
                    {
                    }
                    readRadios();
                    emit(Radios);
                });
            }
            catch (...)
            {
            }
        });
    }
    catch (...)
    {
    }
}

void setRadio(wdr::Radio radio, bool on)
{
    if (!radio) return;
    try
    {
        auto access = wdr::Radio::RequestAccessAsync();
        access.Completed([radio, on](auto const&, wf::AsyncStatus) {
            try
            {
                radio.SetStateAsync(on ? wdr::RadioState::On : wdr::RadioState::Off);
            }
            catch (...)
            {
            }
        });
    }
    catch (...)
    {
    }
}

void shutdownRadios()
{
    try
    {
        if (R.wifi) R.wifi.StateChanged(R.tokWifi);
        if (R.bluetooth) R.bluetooth.StateChanged(R.tokBluetooth);
    }
    catch (...)
    {
    }
    R.wifi = nullptr;
    R.bluetooth = nullptr;
}

// ================================================================ brilho

struct DisplayBrightness
{
    UCHAR policy, ac, dc;
};
const DWORD kQueryBrightness = CTL_CODE(FILE_DEVICE_VIDEO, 0x126, METHOD_BUFFERED, FILE_ANY_ACCESS);
const DWORD kSetBrightness = CTL_CODE(FILE_DEVICE_VIDEO, 0x127, METHOD_BUFFERED, FILE_ANY_ACCESS);

struct BrightState
{
    std::atomic<bool> available{ false };
    std::atomic<bool> lcd{ false };
    std::atomic<float> value{ 0.5f };
    std::atomic<float> pending{ -1.f };
    std::atomic<bool> busy{ false };
} B;

template <typename F>
void forEachPhysicalMonitor(F&& fn)
{
    std::vector<HMONITOR> mons;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR m, HDC, LPRECT, LPARAM lp) -> BOOL {
            reinterpret_cast<std::vector<HMONITOR>*>(lp)->push_back(m);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&mons));
    for (HMONITOR m : mons)
    {
        DWORD count = 0;
        if (!GetNumberOfPhysicalMonitorsFromHMONITOR(m, &count) || count == 0 || count > 8) continue;
        std::vector<PHYSICAL_MONITOR> phys(count);
        if (!GetPhysicalMonitorsFromHMONITOR(m, count, phys.data())) continue;
        for (auto& p : phys) fn(p.hPhysicalMonitor);
        DestroyPhysicalMonitors(count, phys.data());
    }
}

bool lcdQuery(float& out)
{
    HANDLE h = CreateFileW(L"\\\\.\\LCD", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DisplayBrightness db{};
    DWORD ret = 0;
    bool ok = DeviceIoControl(h, kQueryBrightness, nullptr, 0, &db, sizeof(db), &ret, nullptr) != FALSE && ret >= sizeof(db);
    if (ok)
    {
        SYSTEM_POWER_STATUS ps{};
        GetSystemPowerStatus(&ps);
        out = (ps.ACLineStatus == 0 ? db.dc : db.ac) / 100.0f;
    }
    CloseHandle(h);
    return ok;
}

void lcdSet(float v)
{
    HANDLE h = CreateFileW(L"\\\\.\\LCD", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    UCHAR level = (UCHAR)std::clamp((int)std::lround(v * 100), 0, 100);
    DisplayBrightness db{ 3, level, level };
    DWORD ret = 0;
    DeviceIoControl(h, kSetBrightness, &db, sizeof(db), nullptr, 0, &ret, nullptr);
    CloseHandle(h);
}

void probeBrightness()
{
    util::taskWorker().run([] {
        float v = 0.5f;
        if (lcdQuery(v))
        {
            B.lcd = true;
            B.available = true;
            B.value = v;
        }
        else
        {
            bool any = false;
            forEachPhysicalMonitor([&](HANDLE h) {
                DWORD lo = 0, cur = 0, hi = 0;
                if (!any && GetMonitorBrightness(h, &lo, &cur, &hi) && hi > lo)
                {
                    any = true;
                    v = (float)(cur - lo) / (float)(hi - lo);
                }
            });
            if (any)
            {
                B.available = true;
                B.value = v;
            }
        }
        onUi([] { emit(Brightness); });
    });
}

void applyBrightness()
{
    if (B.busy.exchange(true)) return;
    util::taskWorker().run([] {
        for (;;)
        {
            float v = B.pending.exchange(-1.f);
            if (v < 0) break;
            if (B.lcd)
                lcdSet(v);
            else
                forEachPhysicalMonitor([&](HANDLE h) {
                    DWORD lo = 0, cur = 0, hi = 0;
                    if (GetMonitorBrightness(h, &lo, &cur, &hi) && hi > lo) SetMonitorBrightness(h, lo + (DWORD)std::lround(v * (hi - lo)));
                });
        }
        B.busy = false;
        if (B.pending.load() >= 0) onUi([] { applyBrightness(); });
    });
}

// ================================================================ energia

bool enableShutdownPrivilege()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return false;
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    bool ok = LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid) && AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr) && GetLastError() == ERROR_SUCCESS;
    CloseHandle(token);
    return ok;
}

const wchar_t* kPersonalize = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

} // namespace

// ================================================================ API

void onChanged(std::function<void(unsigned)> fn) { g_listeners.push_back(std::move(fn)); }

bool audioAvailable() { return A.endpoint != nullptr; }
float volume() { return A.volume; }
bool muted() { return A.muted; }
std::wstring outputName() { return A.deviceName; }

void setVolume(float v)
{
    v = std::clamp(v, 0.f, 1.f);
    A.volume = v;
    if (!A.endpoint) return;
    A.endpoint->SetMasterVolumeLevelScalar(v, &kAudioContext);
    if (A.muted && v > 0.001f)
    {
        A.muted = false;
        A.endpoint->SetMute(FALSE, &kAudioContext);
    }
    emit(Audio);
}

void setMuted(bool m)
{
    A.muted = m;
    if (A.endpoint) A.endpoint->SetMute(m ? TRUE : FALSE, &kAudioContext);
    emit(Audio);
}

std::vector<AudioDevice> outputs()
{
    std::vector<AudioDevice> out;
    if (!A.enumerator) return out;
    com_ptr<IMMDeviceCollection> list;
    if (FAILED(A.enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, list.put())) || !list) return out;
    UINT n = 0;
    list->GetCount(&n);
    for (UINT i = 0; i < n; ++i)
    {
        com_ptr<IMMDevice> dev;
        if (FAILED(list->Item(i, dev.put())) || !dev) continue;
        AudioDevice d;
        d.id = deviceId(dev.get());
        d.name = deviceName(dev.get());
        d.isDefault = d.id == A.deviceId;
        if (!d.id.empty()) out.push_back(std::move(d));
    }
    return out;
}

void setOutput(const std::wstring& id)
{
    com_ptr<IPolicyConfig> policy;
    if (FAILED(CoCreateInstance(kPolicyConfigClient, nullptr, CLSCTX_ALL, __uuidof(IPolicyConfig), policy.put_void())) || !policy) return;
    policy->SetDefaultEndpoint(id.c_str(), eConsole);
    policy->SetDefaultEndpoint(id.c_str(), eMultimedia);
    policy->SetDefaultEndpoint(id.c_str(), eCommunications);
}

const Media& media() { return g_media; }

void mediaPlayPause()
{
    withSession([](auto& s) { s.TryTogglePlayPauseAsync(); });
}
void mediaNext()
{
    withSession([](auto& s) { s.TrySkipNextAsync(); });
}
void mediaPrev()
{
    withSession([](auto& s) { s.TrySkipPreviousAsync(); });
}

const Network& network() { return g_net; }

void refreshNetwork()
{
    if (!g_started || g_netBusy.exchange(true)) return;
    util::taskWorker().run([] {
        Network n = queryNetwork();
        g_netBusy = false;
        onUi([n] {
            bool same = n.connected == g_net.connected && n.internet == g_net.internet && n.wifi == g_net.wifi && n.name == g_net.name && std::abs(n.signal - g_net.signal) < 8;
            g_net = n;
            if (!same) emit(Net);
        });
    });
}

bool wifiAvailable() { return R.wifi != nullptr; }
bool wifiOn() { return R.wifiOn; }
void setWifi(bool on)
{
    R.wifiOn = on;
    setRadio(R.wifi, on);
    emit(Radios);
}
bool bluetoothAvailable() { return R.bluetooth != nullptr; }
bool bluetoothOn() { return R.bluetoothOn; }
void setBluetooth(bool on)
{
    R.bluetoothOn = on;
    setRadio(R.bluetooth, on);
    emit(Radios);
}

Battery battery()
{
    Battery b;
    SYSTEM_POWER_STATUS ps{};
    if (!GetSystemPowerStatus(&ps)) return b;
    b.present = !(ps.BatteryFlag & 128) && ps.BatteryFlag != 255;
    b.charging = (ps.BatteryFlag & 8) != 0 || ps.ACLineStatus == 1;
    b.saver = ps.SystemStatusFlag == 1;
    b.percent = ps.BatteryLifePercent == 255 ? 100 : std::clamp((int)ps.BatteryLifePercent, 0, 100);
    b.minutesLeft = ps.BatteryLifeTime == (DWORD)-1 ? -1 : (int)(ps.BatteryLifeTime / 60);
    return b;
}

void lock() { LockWorkStation(); }

void sleep()
{
    // em uma thread à parte: a chamada só retorna quando o computador acorda
    std::thread([] { SetSuspendState(FALSE, FALSE, FALSE); }).detach();
}

void restart()
{
    enableShutdownPrivilege();
    ExitWindowsEx(EWX_REBOOT, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_MINOR_OTHER | SHTDN_REASON_FLAG_PLANNED);
}

void powerOff()
{
    enableShutdownPrivilege();
    ExitWindowsEx(EWX_SHUTDOWN | EWX_POWEROFF, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_MINOR_OTHER | SHTDN_REASON_FLAG_PLANNED);
}

void signOut() { ExitWindowsEx(EWX_LOGOFF, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_MINOR_OTHER | SHTDN_REASON_FLAG_PLANNED); }

bool brightnessAvailable() { return B.available; }
float brightness() { return B.value; }
void setBrightness(float v)
{
    v = std::clamp(v, 0.f, 1.f);
    B.value = v;
    B.pending = v;
    applyBrightness();
}

bool darkMode()
{
    auto v = util::regDword(HKEY_CURRENT_USER, kPersonalize, L"AppsUseLightTheme");
    return v && *v == 0;
}

void setDarkMode(bool dark)
{
    DWORD light = dark ? 0 : 1;
    util::regSetDword(HKEY_CURRENT_USER, kPersonalize, L"AppsUseLightTheme", light);
    util::regSetDword(HKEY_CURRENT_USER, kPersonalize, L"SystemUsesLightTheme", light);
    // avisa o Windows e os outros apps sem travar a interface
    util::taskWorker().run([] {
        DWORD_PTR result = 0;
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"), SMTO_ABORTIFHUNG, 400, &result);
    });
}

void applyKeepAwake(bool on) { SetThreadExecutionState(on ? (ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED) : ES_CONTINUOUS); }

Stats stats()
{
    static ULONGLONG lastIdle = 0, lastTotal = 0;
    Stats s;
    FILETIME idle, kernel, user;
    if (GetSystemTimes(&idle, &kernel, &user))
    {
        auto u64 = [](const FILETIME& f) { return ((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime; };
        ULONGLONG i = u64(idle), total = u64(kernel) + u64(user);
        if (lastTotal && total > lastTotal) s.cpu = std::clamp(1.0f - (float)(i - lastIdle) / (float)(total - lastTotal), 0.f, 1.f);
        lastIdle = i;
        lastTotal = total;
    }
    MEMORYSTATUSEX ms{ sizeof(ms) };
    if (GlobalMemoryStatusEx(&ms))
    {
        s.memTotal = ms.ullTotalPhys;
        s.memUsed = ms.ullTotalPhys - ms.ullAvailPhys;
        s.mem = ms.ullTotalPhys ? (float)s.memUsed / (float)ms.ullTotalPhys : 0;
    }
    return s;
}

void init()
{
    if (g_started) return;
    g_started = true;
    g_alive = std::make_shared<bool>(true);
    initAudio();
    initMedia();
    initRadios();
    probeBrightness();
    refreshNetwork();
    NotifyIpInterfaceChange(AF_UNSPEC, ipChanged, nullptr, FALSE, &g_netNotify);
    util::addMessageHook([](UINT m, WPARAM w, LPARAM, LRESULT&) {
        if (m == WM_POWERBROADCAST && g_started)
        {
            if (w == PBT_APMPOWERSTATUSCHANGE) emit(Power);
            if (w == PBT_APMRESUMEAUTOMATIC || w == PBT_APMRESUMESUSPEND)
            {
                refreshNetwork();
                queueRebind();
                emit(Power);
            }
        }
        return false;
    });
    stats(); // primeira amostra
}

void shutdown()
{
    if (!g_started) return;
    g_started = false;
    g_alive.reset();
    if (g_netNotify) CancelMibChangeNotify2(g_netNotify);
    g_netNotify = nullptr;
    shutdownAudio();
    shutdownMedia();
    shutdownRadios();
    SetThreadExecutionState(ES_CONTINUOUS);
    g_listeners.clear();
}

} // namespace sys
