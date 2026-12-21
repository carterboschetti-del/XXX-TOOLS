// XXX-TOOLS - Windows entry point: window, Direct3D 11 + Dear ImGui, tray
// icon, global hotkeys, key capture and start-up/shut-down handling.
#include "winutil.h"
#include "backup.h"
#include "../core/common.h"
#include "../core/settings.h"
#include "../core/system.h"
#include "../core/tweaks.h"
#include "../core/games.h"
#include "../core/network.h"
#include "../core/cleaner.h"
#include "../core/input.h"
#include "../core/shader.h"
#include "../core/timer.h"
#include "../core/voice.h"
#include "internal.h"
#include "../ui/ui.h"
#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
#include <d3d11.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <objbase.h>
#include <algorithm>
#include <thread>
#include "../core/update.h"
#include "../core/input.h"
#include "../core/pingboost.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace sp {

using namespace win;

namespace {

const wchar_t* kClassName = L"XXXToolsMainWindow";   // older versions used "XXXMainWindow" / "SmoothPlayMainWindow"

ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
IDXGISwapChain* g_swap = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
UINT g_resizeW = 0, g_resizeH = 0;
bool g_minimized = false, g_hidden = false, g_occluded = false, g_quitting = false;
float g_dpiScale = 1.f, g_pendingScale = 0.f;
int g_pendingFrames = 4;
NOTIFYICONDATAW g_nid{};
UINT g_taskbarCreated = 0, g_showMsg = 0;
HICON g_iconBig = nullptr, g_iconSmall = nullptr;

// key capture / hotkeys
std::atomic<int> g_captureSlot{0};
int g_capVk = 0, g_capMods = 0, g_capDoneSlot = 0;
std::mutex g_hkMutex;
std::string g_hotkeyProblem;

enum TrayCmd { TC_OPEN = 1, TC_BOOST, TC_CLICKER, TC_SHADER, TC_QUIT };

void CreateRenderTarget() {
    ID3D11Texture2D* back = nullptr;
    if (SUCCEEDED(g_swap->GetBuffer(0, IID_PPV_ARGS(&back))) && back) {
        g_dev->CreateRenderTargetView(back, nullptr, &g_rtv);
        back->Release();
    }
}
void CleanupRenderTarget() { if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; } }

bool CreateDeviceD3D(HWND hWnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hWnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 3, D3D11_SDK_VERSION, &sd,
                                               &g_swap, &g_dev, &got, &g_ctx);
    if (FAILED(hr))   // broken/missing GPU driver: fall back to the software renderer
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 3, D3D11_SDK_VERSION, &sd, &g_swap,
                                           &g_dev, &got, &g_ctx);
    if (FAILED(hr)) return false;
    CreateRenderTarget();
    return true;
}

ID3D11ShaderResourceView* g_logoSrv = nullptr;

void CreateLogoTexture() {
    if (g_logoSrv) { g_logoSrv->Release(); g_logoSrv = nullptr; }
    if (!g_dev) return;
    int size = std::max(16, (int)(kLogoSize * g_dpiScale + 0.5f));
    std::vector<unsigned char> px = LogoPixels(size);
    D3D11_TEXTURE2D_DESC d{};
    d.Width = d.Height = (UINT)size;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem = px.data();
    init.SysMemPitch = (UINT)size * 4;
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(g_dev->CreateTexture2D(&d, &init, &tex)) || !tex) return;
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = d.Format;
    sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sv.Texture2D.MipLevels = 1;
    g_dev->CreateShaderResourceView(tex, &sv, &g_logoSrv);
    tex->Release();
}

void CleanupDeviceD3D() {
    CleanupRenderTarget();
    if (g_swap) { g_swap->Release(); g_swap = nullptr; }
    if (g_ctx) { g_ctx->Release(); g_ctx = nullptr; }
    if (g_dev) { g_dev->Release(); g_dev = nullptr; }
}

float DpiScaleFor(HWND hwnd) {
    typedef UINT(WINAPI * GetDpiForWindowFn)(HWND);
    static auto fn = (GetDpiForWindowFn)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    UINT dpi = 96;
    if (fn && hwnd) dpi = fn(hwnd);
    else {
        HDC dc = GetDC(nullptr);
        dpi = (UINT)GetDeviceCaps(dc, LOGPIXELSX);
        ReleaseDC(nullptr, dc);
    }
    return std::max(1.f, dpi / 96.f);
}

void DarkTitleBar(HWND hwnd) {
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
    COLORREF caption = RGB(0x05, 0x05, 0x05);
    DwmSetWindowAttribute(hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &caption, sizeof(caption));
}

void AddTrayIcon(HWND hwnd) {
    g_nid = NOTIFYICONDATAW{};
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_APP_TRAY;
    g_nid.hIcon = g_iconSmall ? g_iconSmall : LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(g_nid.szTip, L"XXX-TOOLS");
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

void ShowMainWindow() {
    if (!g_mainWnd) return;
    if (g_hidden || IsIconic(g_mainWnd)) ui::SayHello();   // opened from the tray (or the taskbar): say hello again
    g_hidden = false;
    ShowWindow(g_mainWnd, IsIconic(g_mainWnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(g_mainWnd);
    g_pendingFrames = 4;
}

void TrayMenu(HWND hwnd) {
    HMENU m = CreatePopupMenu();
    BoostStatus bs = GetBoostStatus();
    ClickerStatus cs = GetClickerStatus();
    AppendMenuW(m, MF_STRING, TC_OPEN, L"Open XXX-TOOLS");
    AppendMenuW(m, MF_STRING, TC_BOOST, bs.active ? L"Stop boost" : L"Boost now");
    AppendMenuW(m, MF_STRING, TC_CLICKER, cs.running ? L"Stop auto clicker" : L"Start auto clicker");
    ShaderState sh = LoadShaderState();
    AppendMenuW(m, MF_STRING, TC_SHADER, sh.enabled ? L"Turn shader off" : L"Turn shader on");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, TC_QUIT, L"Quit XXX-TOOLS");
    SetMenuDefaultItem(m, TC_OPEN, FALSE);
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(m);
    switch (cmd) {
    case TC_OPEN: ShowMainWindow(); break;
    case TC_BOOST: if (bs.active) StopBoostAsync(); else BoostNowAsync(); break;
    case TC_CLICKER: ClickerToggle(); break;
    case TC_SHADER: {
        ShaderState now = LoadShaderState();
        now.enabled = !now.enabled;
        now.used = true;
        SaveShaderState(now);
        ShaderSync();
        internal::NoteShaderChangedOutside();   // the Shaders page re-reads it
        break;
    }
    case TC_QUIT: QuitApp(); break;
    default: break;
    }
}

void UnregisterAllHotkeys() {
    if (!g_mainWnd) return;
    UnregisterHotKey(g_mainWnd, HK_CLICKER);
    UnregisterHotKey(g_mainWnd, HK_MACRO_PLAY);
    UnregisterHotKey(g_mainWnd, HK_MACRO_REC);
    UnregisterHotKey(g_mainWnd, HK_VOICE_TOGGLE);
    for (int i = 0; i < (int)VoicePresets().size(); i++) UnregisterHotKey(g_mainWnd, HK_VOICE_BASE + i);
}

bool IsModifierVk(int vk) {
    return vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_LSHIFT || vk == VK_RSHIFT || vk == VK_LCONTROL ||
           vk == VK_RCONTROL || vk == VK_LMENU || vk == VK_RMENU || vk == VK_LWIN || vk == VK_RWIN;
}

// Returns true if the key press was used for a pending key capture.
bool HandleCaptureKey(WPARAM wParam) {
    int slot = g_captureSlot.load();
    if (!slot) return false;
    int vk = (int)wParam;
    if (vk == VK_ESCAPE) { CancelKeyCapture(); return true; }
    bool hotkeySlot = slot == HK_CLICKER || slot == HK_MACRO_PLAY || slot == HK_MACRO_REC || slot == HK_SHADER_TOGGLE ||
                      slot == HK_SHADER_NEXT || slot == HK_VOICE_TOGGLE ||
                      (slot >= HK_VOICE_BASE && slot < HK_VOICE_BASE + (int)VoicePresets().size());
    if (hotkeySlot && IsModifierVk(vk)) return true;   // wait for the real key
    int mods = 0;
    if (hotkeySlot) {
        if (GetKeyState(VK_CONTROL) < 0) mods |= MOD_CONTROL;
        if (GetKeyState(VK_SHIFT) < 0) mods |= MOD_SHIFT;
        if (GetKeyState(VK_MENU) < 0) mods |= MOD_ALT;
    }
    {
        std::lock_guard<std::mutex> lk(g_hkMutex);
        g_capVk = vk;
        g_capMods = mods;
        g_capDoneSlot = slot;
    }
    if (hotkeySlot) {
        std::lock_guard<std::recursive_mutex> lk(CfgMutex());
        Settings& c = Cfg();
        if (slot == HK_CLICKER) { c.hkClickerVk = vk; c.hkClickerMods = mods; }
        if (slot == HK_MACRO_PLAY) { c.hkMacroPlayVk = vk; c.hkMacroPlayMods = mods; }
        if (slot == HK_MACRO_REC) { c.hkMacroRecVk = vk; c.hkMacroRecMods = mods; }
        if (slot == HK_VOICE_TOGGLE) { c.hkVoiceVk = vk; c.hkVoiceMods = mods; }
        if (slot >= HK_VOICE_BASE && slot < HK_VOICE_BASE + (int)VoicePresets().size())
            c.voiceKeys = VoiceKeySet(c.voiceKeys, VoicePresets()[slot - HK_VOICE_BASE].name, vk, mods);
        MarkSettingsDirty();
    }
    g_captureSlot = 0;
    ReregisterHotkeys();
    g_pendingFrames = 4;
    return true;
}

LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if ((msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) && HandleCaptureKey(wParam)) return 0;
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) return 1;
    if (msg == g_taskbarCreated && g_taskbarCreated) { AddTrayIcon(hWnd); return 0; }
    if (msg == g_showMsg && g_showMsg) { ShowMainWindow(); return 0; }
    switch (msg) {
    case WM_SIZE:
        g_minimized = wParam == SIZE_MINIMIZED;
        if (!g_minimized) { g_resizeW = LOWORD(lParam); g_resizeH = HIWORD(lParam); }
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mmi = (MINMAXINFO*)lParam;
        mmi->ptMinTrackSize.x = (LONG)(980 * g_dpiScale);
        mmi->ptMinTrackSize.y = (LONG)(620 * g_dpiScale);
        return 0;
    }
    case WM_DPICHANGED: {
        g_pendingScale = HIWORD(wParam) / 96.f;
        RECT* r = (RECT*)lParam;
        SetWindowPos(hWnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU) return 0;   // no Alt menu beep
        break;
    case WM_HOTKEY:
        if (wParam == HK_CLICKER) ClickerToggle();
        else if (wParam == HK_MACRO_PLAY) MacroHotkeyPlay();
        else if (wParam == HK_MACRO_REC) MacroHotkeyRecord();
        else if (wParam == HK_VOICE_TOGGLE) VoiceHotkeyToggle();
        else if ((int)wParam >= HK_VOICE_BASE && (int)wParam < HK_VOICE_BASE + (int)VoicePresets().size()) {
            ApplyVoicePreset((int)wParam - HK_VOICE_BASE);
            g_pendingFrames = 4;
        }
        g_pendingFrames = 4;
        return 0;
    case WM_APP_TRAY:
        switch (LOWORD(lParam)) {
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK: ShowMainWindow(); break;
        case WM_RBUTTONUP:
        case WM_CONTEXTMENU: TrayMenu(hWnd); break;
        default: break;
        }
        return 0;
    case WM_APP_REDRAW:
        g_pendingFrames = std::max(g_pendingFrames, 2);
        return 0;
    case WM_APP_SHADER:
        internal::NoteShaderChangedOutside();
        g_pendingFrames = std::max(g_pendingFrames, 3);
        return 0;
    case WM_CLOSE:
        if (!g_quitting && CfgSnapshot().trayOnClose) {
            HideToTray();
            return 0;
        }
        DestroyWindow(hWnd);
        return 0;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wParam) {   // Windows is shutting down: put temporary changes back now
            ShutdownBoost();
            PbShutdown();
            if (WifiGamingModeOn()) SetWifiGamingMode(false, false, nullptr);
            RevertPendingRefresh();
            TimerResShutdown();
            VoiceStop();
            SaveSettings();
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default: break;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

void OptOutOfBackgroundThrottling() {
    // Windows 11 lowers timer precision for apps without a visible window; the
    // auto clicker needs 1 ms timing while a game has focus.
    struct PowerThrottlingState { ULONG Version, ControlMask, StateMask; };
    typedef BOOL(WINAPI * SetProcInfoFn)(HANDLE, int, LPVOID, DWORD);
    auto fn = (SetProcInfoFn)(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation");
    if (!fn) return;
    PowerThrottlingState st{1, 0x1 | 0x4, 0};   // EXECUTION_SPEED | IGNORE_TIMER_RESOLUTION, both off
    fn(GetCurrentProcess(), 4 /*ProcessPowerThrottling*/, &st, sizeof(st));
}

} // namespace

// ================================================================== platform hooks owned by the window
void ShowTrayNotification(const std::string& title, const std::string& text) {
    if (!g_mainWnd) return;
    NOTIFYICONDATAW n = g_nid;
    n.uFlags = NIF_INFO;
    wcsncpy_s(n.szInfoTitle, W(title).c_str(), _TRUNCATE);
    wcsncpy_s(n.szInfo, W(text).c_str(), _TRUNCATE);
    n.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

void HideToTray() {
    if (!g_mainWnd) return;
    ShowWindow(g_mainWnd, SW_HIDE);
    g_hidden = true;
    std::lock_guard<std::recursive_mutex> lk(CfgMutex());
    if (!Cfg().trayHintShown) {
        Cfg().trayHintShown = true;
        MarkSettingsDirty();
        ShowTrayNotification("XXX-TOOLS is still running", "It's down here so Auto Boost and your hotkeys keep working. Right-click the icon to quit.");
    }
}

void MinimizeApp() { if (g_mainWnd) ShowWindow(g_mainWnd, SW_MINIMIZE); }

namespace internal {
bool MainWindowHidden() { return g_hidden; }
}

void QuitApp() {
    g_quitting = true;
    if (g_mainWnd) PostMessageW(g_mainWnd, WM_CLOSE, 0, 0);
}

void* LogoTexture() { return g_logoSrv; }

void* CreateTextureRGBA(const unsigned char* px, int w, int h) {
    if (!g_dev || !px || w <= 0 || h <= 0 || w > 16384 || h > 16384) return nullptr;
    D3D11_TEXTURE2D_DESC d{};
    d.Width = (UINT)w;
    d.Height = (UINT)h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem = px;
    init.SysMemPitch = (UINT)w * 4;
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(g_dev->CreateTexture2D(&d, &init, &tex)) || !tex) return nullptr;
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = d.Format;
    sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sv.Texture2D.MipLevels = 1;
    ID3D11ShaderResourceView* srv = nullptr;
    g_dev->CreateShaderResourceView(tex, &sv, &srv);
    tex->Release();
    return srv;
}

void ReleaseTexture(void* tex) {
    if (tex) ((ID3D11ShaderResourceView*)tex)->Release();
}

// Title bar in the theme's colors (Windows 11; Windows 10 only takes the dark/light part).
void SetWindowColors(unsigned captionRgb, unsigned textRgb, bool dark) {
    if (!g_mainWnd) return;
    BOOL d = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(g_mainWnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &d, sizeof(d));
    COLORREF caption = RGB((captionRgb >> 16) & 255, (captionRgb >> 8) & 255, captionRgb & 255);
    DwmSetWindowAttribute(g_mainWnd, 35 /*DWMWA_CAPTION_COLOR*/, &caption, sizeof(caption));
    COLORREF text = RGB((textRgb >> 16) & 255, (textRgb >> 8) & 255, textRgb & 255);
    DwmSetWindowAttribute(g_mainWnd, 36 /*DWMWA_TEXT_COLOR*/, &text, sizeof(text));
}

bool SetStartWithWindows(bool on, std::string* msg) {
    wchar_t exe[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
    std::string script;
    if (on) {
        script =
            "$ErrorActionPreference='Stop'\n"
            "try {\n"
            "$a = New-ScheduledTaskAction -Execute " + PsQuoteU(U(exe)) + " -Argument '--minimized'\n"
            "$t = New-ScheduledTaskTrigger -AtLogOn -User \"$env:USERDOMAIN\\$env:USERNAME\"\n"
            "$t.Delay = 'PT30S'\n"
            "$p = New-ScheduledTaskPrincipal -UserId \"$env:USERDOMAIN\\$env:USERNAME\" -LogonType Interactive -RunLevel Highest\n"
            "$s = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit ([TimeSpan]::Zero)\n"
            "Register-ScheduledTask -TaskName 'XXX-TOOLS Startup' -Action $a -Trigger $t -Principal $p -Settings $s -Force | Out-Null\n"
            "'OK' } catch { 'ERR ' + $_.Exception.Message }\n";
    } else {
        script = "try { Unregister-ScheduledTask -TaskName 'XXX-TOOLS Startup' -Confirm:$false -ErrorAction Stop; 'OK' } catch { 'OK' }\n";
    }
    RunResult r = RunPowerShell(script, 60000);
    bool ok = r.started && r.output.find("OK") != std::string::npos;
    if (msg) *msg = ok ? (on ? "XXX-TOOLS will start with Windows." : "XXX-TOOLS won't start with Windows anymore.")
                       : "Couldn't change the startup task: " + Trim(r.output);
    Log("Start with Windows -> %s (%s)", on ? "on" : "off", ok ? "ok" : Trim(r.output).c_str());
    return ok;
}

void RestartPc() {
    Log("Restart requested");
    ShutdownBoost();
    SaveSettings();
    wchar_t sys[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    RunHidden(L"\"" + std::wstring(sys) + L"\\shutdown.exe\" /r /t 5 /c \"XXX-TOOLS: restarting to finish optimizing\"", 10000);
}

// ================================================================== hotkeys / key capture
std::string HotkeyLabel(int vk, int mods) {
    std::string s;
    if (mods & MOD_CONTROL) s += "Ctrl+";
    if (mods & MOD_SHIFT) s += "Shift+";
    if (mods & MOD_ALT) s += "Alt+";
    return s + KeyName(vk);
}

void BeginKeyCapture(int slot) {
    UnregisterAllHotkeys();   // otherwise F6/F7/F8 would trigger instead of being captured
    ShaderPauseHotkeys(true); // the same for the Shaders hotkeys (registered by the shader helper)
    {
        std::lock_guard<std::mutex> lk(g_hkMutex);
        g_capDoneSlot = 0;
    }
    g_captureSlot = slot;
    if (g_mainWnd) SetForegroundWindow(g_mainWnd);
}

int KeyCaptureSlot() { return g_captureSlot.load(); }

void CancelKeyCapture() {
    g_captureSlot = 0;
    ReregisterHotkeys();
}

bool TakeCapturedKey(int slot, int& vk, int& mods) {
    std::lock_guard<std::mutex> lk(g_hkMutex);
    if (g_capDoneSlot != slot) return false;
    vk = g_capVk;
    mods = g_capMods;
    g_capDoneSlot = 0;
    return true;
}

void ReregisterHotkeys() {
    if (!g_mainWnd) return;
    UnregisterAllHotkeys();
    Settings c = CfgSnapshot();
    std::string problems;
    struct HK { int id, vk, mods; };
    std::vector<HK> list = {
        {HK_CLICKER, c.hkClickerVk, c.hkClickerMods},
        {HK_MACRO_PLAY, c.hkMacroPlayVk, c.hkMacroPlayMods},
        {HK_MACRO_REC, c.hkMacroRecVk, c.hkMacroRecMods},
        {HK_VOICE_TOGGLE, c.hkVoiceVk, c.hkVoiceMods},
    };
    for (int i = 0; i < (int)VoicePresets().size(); i++) {
        int vk = 0, mods = 0;
        if (VoiceKeyGet(c.voiceKeys, VoicePresets()[i].name, vk, mods)) list.push_back({HK_VOICE_BASE + i, vk, mods});
    }
    for (auto& h : list) {
        if (!h.vk) continue;
        if (!RegisterHotKey(g_mainWnd, h.id, (UINT)h.mods | MOD_NOREPEAT, (UINT)h.vk)) {
            if (!problems.empty()) problems += " ";
            problems += HotkeyLabel(h.vk, h.mods) + " is already used by another app or is taken twice - pick a different key.";
        }
    }
    std::lock_guard<std::mutex> lk(g_hkMutex);
    g_hotkeyProblem = problems;
    if (!g_captureSlot.load()) ShaderPauseHotkeys(false);
}

std::string HotkeyProblem() { std::lock_guard<std::mutex> lk(g_hkMutex); return g_hotkeyProblem; }

} // namespace sp

// ================================================================== WinMain
namespace sp {
namespace win {
// Another copy is already running. The same XXX-TOOLS.exe opened again (it was in the tray): just show it.
// A different XXX-TOOLS.exe - usually an older version still in the tray after downloading a new one - is
// asked to clean up as if Windows were shutting down (Boost and Wi-Fi put back, settings saved), then
// closed, so the new version really starts instead of only showing the old window.
static bool TakeOverOtherCopy(HANDLE single) {
    // An older XXX / SmoothPlay can't find this window (its class name is new), so it can't close XXX-TOOLS.
    HWND other = FindWindowW(L"XXXToolsMainWindow", nullptr);
    if (!other) other = FindWindowW(L"XXXMainWindow", nullptr);
    if (!other) other = FindWindowW(L"SmoothPlayMainWindow", nullptr);
    if (!other) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(other, &pid);
    if (!pid || pid == GetCurrentProcessId()) return false;
    HANDLE ph = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
    if (!ph) return false;
    wchar_t theirs[1024], mine[1024];
    DWORD n = 1024;
    bool got = QueryFullProcessImageNameW(ph, 0, theirs, &n) != 0;
    GetModuleFileNameW(nullptr, mine, 1024);
    if (!got || _wcsicmp(theirs, mine) == 0) { CloseHandle(ph); return false; }   // same copy
    DWORD_PTR res = 0;
    SendMessageTimeoutW(other, WM_ENDSESSION, TRUE, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 15000, &res);
    if (WaitForSingleObject(ph, 1000) == WAIT_TIMEOUT) TerminateProcess(ph, 0);
    WaitForSingleObject(ph, 5000);
    CloseHandle(ph);
    NOTIFYICONDATAW gone{};   // its tray icon would linger until hovered
    gone.cbSize = sizeof(gone);
    gone.hWnd = other;
    gone.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &gone);
    DWORD w = WaitForSingleObject(single, 5000);   // its single-instance lock is ours now
    return w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
}

// "Start with Windows": make sure the task exists and points at this copy of XXX-TOOLS.exe.
static void EnsureStartupTask() {
    if (!CfgSnapshot().startWithWindows) return;
    wchar_t mine[1024];
    GetModuleFileNameW(nullptr, mine, 1024);
    RunResult r = RunHidden(L"schtasks.exe /query /tn \"XXX-TOOLS Startup\" /xml", 15000);
    if (r.started && r.exitCode == 0 && ToLower(r.output).find(ToLower(U(mine))) != std::string::npos) return;
    std::string msg;
    SetStartWithWindows(true, &msg);
    Log("Start with Windows: %s", msg.empty() ? "set up" : msg.c_str());
}
} // namespace win
} // namespace sp

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR cmdLine, int) {
    using namespace sp;
    using namespace sp::win;
    // The background shader helper is this same exe started with --shader-host (no window, no tray icon).
    if (cmdLine && wcsstr(cmdLine, L"--shader-host")) return RunShaderHost();
    bool startHidden = cmdLine && wcsstr(cmdLine, L"--minimized") != nullptr;
    std::string updatedFrom;   // "--after-update 2.0.0": started by an update (or a failed one)
    if (const wchar_t* a = cmdLine ? wcsstr(cmdLine, L"--after-update ") : nullptr) {
        a += wcslen(L"--after-update ");
        while (*a && *a != L' ' && updatedFrom.size() < 20) updatedFrom += (char)*a++;
    }

    g_showMsg = RegisterWindowMessageW(L"SmoothPlay.ShowWindow");
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\SmoothPlay.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS && !TakeOverOtherCopy(single)) {
        // This same copy is already running (maybe in the tray): bring it to the front instead.
        PostMessageW(HWND_BROADCAST, g_showMsg, 0, 0);
        return 0;
    }

    ImGui_ImplWin32_EnableDpiAwareness();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    CoInitializeSecurity(nullptr, -1, nullptr, nullptr, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr,
                         EOAC_NONE, nullptr);
    OptOutOfBackgroundThrottling();

    LoadSettings();
    // A newer version waiting in the updates folder is put in place before anything else happens.
    internal::UpdateNoteStart(updatedFrom);
    if (internal::UpdateInstallAtStart(&single, startHidden)) {
        CoUninitialize();
        return 0;
    }
    backup::Load();
    if (MovedFromOldName()) {
        Log("Took over the settings of the older version (XXX / SmoothPlay)");
        std::thread([] {
            // The older versions' start-up tasks would open the old exe: remove them, then add ours.
            RunHidden(L"schtasks.exe /delete /tn \"SmoothPlay\" /f", 15000);
            RunHidden(L"schtasks.exe /delete /tn \"XXX Startup\" /f", 15000);
            if (CfgSnapshot().startWithWindows) SetStartWithWindows(true, nullptr);
        }).detach();
    }
    Log("XXX-TOOLS %s started%s", SP_APP_VERSION, IsElevated() ? " (administrator)" : " (NOT administrator)");
    std::thread(EnsureStartupTask).detach();
    RecoverWifiGamingMode();
    if (CfgSnapshot().cleanAtStartup) StartStartupClean();

    g_iconBig = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    g_iconSmall = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = g_iconBig;
    wc.hIconSm = g_iconSmall;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(0x0F, 0x11, 0x15));
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    // Size the window for the screen it opens on.
    POINT origin{0, 0};
    HMONITOR mon = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    g_dpiScale = DpiScaleFor(nullptr);
    int workW = mi.rcWork.right - mi.rcWork.left, workH = mi.rcWork.bottom - mi.rcWork.top;
    int w = std::min((int)(1260 * g_dpiScale), workW - 40);
    int h = std::min((int)(820 * g_dpiScale), workH - 40);
    int x = mi.rcWork.left + (workW - w) / 2, y = mi.rcWork.top + (workH - h) / 2;
    HWND hwnd = CreateWindowExW(0, kClassName, L"XXX-TOOLS", WS_OVERLAPPEDWINDOW, x, y, w, h, nullptr, nullptr, hInst, nullptr);
    if (!hwnd) return 1;
    g_mainWnd = hwnd;
    g_dpiScale = DpiScaleFor(hwnd);
    DarkTitleBar(hwnd);
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    if (!CreateDeviceD3D(hwnd)) {
        CleanupDeviceD3D();
        MessageBoxW(nullptr, L"XXX-TOOLS couldn't start Direct3D 11. Please install your graphics driver and try again.",
                    L"XXX-TOOLS", MB_ICONERROR);
        return 1;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ui::Init();
    ui::BuildFonts(g_dpiScale);
    ui::ApplyStyle(g_dpiScale);
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);
    CreateLogoTexture();

    AddTrayIcon(hwnd);
    ReregisterHotkeys();

    // Background services
    StartLiveMonitor();
    StartSysInfoScan();
    RefreshTweaks();
    RefreshNetInfo();
    RefreshGames();
    StartGameWatcher();
    PbStartBackground();   // Ping Booster: lag reports while you play
    StartTimerService();   // Timer Resolution: holds the faster timer while XXX-TOOLS runs (tray too)
    if (CfgSnapshot().firstRunDone) StartHealthCheck();
    std::thread([] { ShaderSync(); }).detach();   // make sure the Shaders helper runs (and is this version) if it's used
    StartUpdateWatcher();
    StartVoiceAtLaunch();   // Voice Changer: back on if it was on

    if (startHidden) g_hidden = true;
    else {
        ShowWindow(hwnd, SW_SHOWDEFAULT);
        UpdateWindow(hwnd);
    }

    double lastSave = NowSeconds();
    bool done = false;
    while (!done) {
        bool visible = !g_hidden && !g_minimized;
        DWORD timeout;
        if (!visible || g_occluded) timeout = 1000;
        else if (g_pendingFrames > 0 || ui::WantsAnimation()) timeout = 0;
        else timeout = 500;   // idle: repaint twice a second for live numbers
        if (timeout) MsgWaitForMultipleObjectsEx(0, nullptr, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        MSG msg;
        bool gotInput = false;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) done = true;
            if (msg.message != WM_APP_REDRAW && msg.message != WM_TIMER) gotInput = true;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (done) break;
        if (NowSeconds() - lastSave > 3) {
            SaveSettingsIfDirty();
            lastSave = NowSeconds();
            // A new version arrived while XXX-TOOLS sits in the tray and nothing's going on: install it now.
            if (g_hidden && !g_quitting && internal::UpdateWantsIdleInstall()) {
                ClickerStatus cs = GetClickerStatus();
                MacroStatus ms = GetMacroStatus();
                bool gaming = GetBoostStatus().active;
                for (auto& g : GetGames()) gaming |= g.running;
                if (!cs.running && !ms.playing && !ms.recording && !gaming && !HealthCheckRunning()) {
                    std::string m;
                    if (!InstallUpdateNow(&m)) Log("Updates: %s", m.c_str());
                }
            }
        }
        visible = !g_hidden && !g_minimized;
        if (!visible) continue;
        if (gotInput) g_pendingFrames = std::max(g_pendingFrames, 3);

        if (g_occluded) {
            if (g_swap->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED) continue;
            g_occluded = false;
        }
        if (g_pendingScale > 0.f) {
            g_dpiScale = g_pendingScale;
            g_pendingScale = 0.f;
            ui::BuildFonts(g_dpiScale);
            ui::ApplyStyle(g_dpiScale);
            ImGui_ImplDX11_InvalidateDeviceObjects();
            ImGui_ImplDX11_CreateDeviceObjects();
            CreateLogoTexture();
        }
        if (g_resizeW && g_resizeH) {
            CleanupRenderTarget();
            g_swap->ResizeBuffers(0, g_resizeW, g_resizeH, DXGI_FORMAT_UNKNOWN, 0);
            g_resizeW = g_resizeH = 0;
            CreateRenderTarget();
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        ui::Frame();
        ImGui::Render();
        const float clear[4] = {0.059f, 0.067f, 0.082f, 1.f};
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_ctx->ClearRenderTargetView(g_rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        HRESULT hr = g_swap->Present(1, 0);
        g_occluded = hr == DXGI_STATUS_OCCLUDED;
        if (g_pendingFrames > 0) g_pendingFrames--;
    }

    // ---- shut down: undo temporary changes, save, clean up
    Log("XXX-TOOLS closing");
    ClickerStop();
    MacroStop();
    ShutdownBoost();
    PbShutdown();
    if (WifiGamingModeOn()) SetWifiGamingMode(false, false, nullptr);
    RevertPendingRefresh();
    TimerResShutdown();
    VoiceStop();
    internal::ShaderAppClosing();
    UnregisterAllHotkeys();
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    SaveSettings();
    if (g_logoSrv) { g_logoSrv->Release(); g_logoSrv = nullptr; }
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDeviceD3D();
    DestroyWindow(hwnd);
    UnregisterClassW(kClassName, hInst);
    internal::FinishPendingUpdate(&single);   // installing an update: the new version starts now
    if (single) CloseHandle(single);
    CoUninitialize();
    return 0;
}
