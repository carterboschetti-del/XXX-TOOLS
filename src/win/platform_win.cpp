// Platform hooks declared in core/common.h (Windows versions).
#include "winutil.h"
#include <thread>
#include "../core/common.h"
#include <shellapi.h>
#include <ctime>

namespace sp {

using namespace win;

void RequestRedraw() {
    if (g_mainWnd) PostMessageW(g_mainWnd, WM_APP_REDRAW, 0, 0);
}

double NowSeconds() {
    static LARGE_INTEGER freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)freq.QuadPart;
}

double UnixNow() { return (double)time(nullptr); }

std::string ClockTime(double unixSeconds) {
    time_t t = (time_t)unixSeconds;
    struct tm lt;
    localtime_s(&lt, &t);
    int h = lt.tm_hour % 12;
    if (h == 0) h = 12;
    return Fmt("%d:%02d %s", h, lt.tm_min, lt.tm_hour < 12 ? "AM" : "PM");
}

static bool g_movedFromOld = false;

std::string AppDataDir() {
    static std::string cached;
    if (!cached.empty()) return cached;
    std::wstring dir = JoinPath(RoamingAppData(), L"XXX-TOOLS");
    // This app used to be called XXX, and before that SmoothPlay. If an older version ran on this PC,
    // keep its settings, macros and - most importantly - its saved original settings, so "Undo all
    // changes" still works. The folder is moved; if something has a file in it open, it's copied instead.
    if (!DirExistsW(dir)) {
        for (const wchar_t* oldName : {L"XXX", L"SmoothPlay"}) {
            std::wstring old = JoinPath(RoamingAppData(), oldName);
            if (!DirExistsW(old)) continue;
            if (MoveFileExW(old.c_str(), dir.c_str(), 0)) { g_movedFromOld = true; break; }
            CreateDirectoryW(dir.c_str(), nullptr);
            bool copied = false;
            for (auto& f : ListFiles(old))
                if (CopyFileW(JoinPath(old, f).c_str(), JoinPath(dir, f).c_str(), TRUE)) copied = true;
            std::wstring oldMacros = JoinPath(old, L"macros"), newMacros = JoinPath(dir, L"macros");
            if (DirExistsW(oldMacros)) {
                CreateDirectoryW(newMacros.c_str(), nullptr);
                for (auto& f : ListFiles(oldMacros)) CopyFileW(JoinPath(oldMacros, f).c_str(), JoinPath(newMacros, f).c_str(), TRUE);
            }
            if (copied) { g_movedFromOld = true; break; }
        }
    }
    CreateDirectoryW(dir.c_str(), nullptr);
    cached = U(dir);
    return cached;
}

bool MovedFromOldName() { AppDataDir(); return g_movedFromOld; }

std::string FontPath(const char* file) {
    return U(JoinPath(JoinPath(WindowsDir(), L"Fonts"), W(file)));
}

bool ReadTextFile(const std::string& path, std::string& out) { return ReadFileBytes(W(path), out); }
bool WriteTextFile(const std::string& path, const std::string& data) { return WriteFileBytes(W(path), data); }
bool FileExists(const std::string& path) { return FileExistsW(W(path)); }

void AppendLogLine(const std::string& line) {
    static std::mutex m;
    std::lock_guard<std::mutex> lk(m);
    static bool rotated = false;
    std::wstring path = JoinPath(W(AppDataDir()), L"log.txt");
    if (!rotated) {
        rotated = true;
        WIN32_FILE_ATTRIBUTE_DATA fa;
        if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa) && fa.nFileSizeLow > 1024 * 1024) {
            std::wstring old = JoinPath(W(AppDataDir()), L"log-old.txt");
            MoveFileExW(path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    std::string l = line + "\r\n";
    DWORD wrote = 0;
    WriteFile(h, l.data(), (DWORD)l.size(), &wrote, nullptr);
    CloseHandle(h);
}

void OpenUrl(const std::string& url) {
    // Web pages open in the user's normal (not administrator) browser.
    std::wstring u = W(url);
    std::thread([u] {
        if (!ShellExecuteAsUser(u, L"", L"", SW_SHOWNORMAL)) ShellExecuteW(nullptr, L"open", u.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }).detach();
}

void OpenPath(const std::string& path) {
    ShellExecuteW(nullptr, L"open", W(path).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool IsElevated() {
    HANDLE tok;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    TOKEN_ELEVATION el{};
    DWORD len = 0;
    bool ok = GetTokenInformation(tok, TokenElevation, &el, sizeof(el), &len) && el.TokenIsElevated;
    CloseHandle(tok);
    return ok;
}

void CopyToClipboard(const std::string& text) {
    std::wstring w = W(text);
    if (!OpenClipboard(g_mainWnd)) return;
    EmptyClipboard();
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t));
    if (mem) {
        void* p = GlobalLock(mem);
        memcpy(p, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(mem);
        if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
    }
    CloseClipboard();
}

} // namespace sp
