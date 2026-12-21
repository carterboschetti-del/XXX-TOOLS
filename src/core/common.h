// XXX-TOOLS - shared helpers used by every module.
// This header is platform-neutral: no <windows.h> here, so the UI code can be
// compiled for the Linux preview harness too.
#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include <functional>
#include <mutex>
#include <atomic>

#define SP_APP_NAME    "XXX-TOOLS"
#define SP_APP_VERSION "2.8.0"
// Where new versions are published: a public GitHub repository with update/version.txt (the newest version) and
// update/<version>/XXX-TOOLS.exe, XXX-TOOLS.exe.sig and notes.txt (see tools/publish_update.py).
#define SP_UPDATE_REPO "carterboschetti-del/XXX-TOOLS"

#if defined(__GNUC__)
#define SP_PRINTF(a, b) __attribute__((format(printf, a, b)))
#else
#define SP_PRINTF(a, b)
#endif

namespace sp {

enum class Severity { Good = 0, Tip = 1, Warning = 2, Critical = 3 };

// Pages of the app (sidebar order).
enum PageId {
    PAGE_HOME = 0, PAGE_BOOST, PAGE_TWEAKS, PAGE_NETWORK, PAGE_CLEANER, PAGE_STARTUP,
    PAGE_CLICKER, PAGE_MACROS, PAGE_SPECS, PAGE_SETTINGS,
    PAGE_SHADERS, PAGE_THEMES,   // added in 2.0 (kept at the end so a saved "last page" number still means the same page)
    PAGE_TIMER,                  // added in 2.2
    PAGE_VOICE,                  // added in 2.6
    PAGE_COUNT
};

// ---------------------------------------------------------------- text
std::string Fmt(const char* fmt, ...) SP_PRINTF(1, 2);
std::string FormatBytes(uint64_t bytes);
std::string FormatMhz(int mhz);
std::string ToLower(std::string s);
bool IEquals(const std::string& a, const std::string& b);
bool IContains(const std::string& hay, const std::string& needle);
bool IStartsWith(const std::string& s, const std::string& prefix);
std::string Trim(const std::string& s);
std::vector<std::string> Split(const std::string& s, char sep);
std::string Join(const std::vector<std::string>& v, const std::string& sep);

// ---------------------------------------------------------------- logging
// Everything XXX-TOOLS changes is written here (and to log.txt) so the user
// can always see what happened.
void Log(const char* fmt, ...) SP_PRINTF(1, 2);
std::vector<std::string> LogLines(size_t maxLines = 400);

// ---------------------------------------------------------------- jobs
// A Job runs one slow operation on a background thread and exposes progress
// and result lines to the UI. Jobs are long-lived (static) objects.
class Job {
public:
    bool Start(std::function<void(Job&)> fn);   // false if already running
    bool Running() const { return running_.load(); }
    bool Finished() const { return finished_.load(); } // finished at least once since Start
    void SetStatus(const std::string& s);
    std::string Status() const;
    void AddLine(const std::string& s);
    std::vector<std::string> Lines() const;
    void SetProgress(float p) { progress_.store(p); }
    float Progress() const { return progress_.load(); }  // <0 = unknown
    void Cancel() { cancel_.store(true); }
    bool Cancelled() const { return cancel_.load(); }
    void SetOk(bool ok) { ok_.store(ok); }
    bool Ok() const { return ok_.load(); }
    void ClearFinished() { finished_.store(false); }
private:
    std::atomic<bool> running_{false}, finished_{false}, cancel_{false}, ok_{true};
    std::atomic<float> progress_{-1.f};
    mutable std::mutex m_;
    std::string status_;
    std::vector<std::string> lines_;
};

// ---------------------------------------------------------------- platform hooks
// Implemented in win/platform_win.cpp (and preview/mock.cpp for the preview).
void RequestRedraw();                    // wake the UI so it repaints soon
double NowSeconds();                     // monotonic clock
std::string AppDataDir();                // %APPDATA%\XXX-TOOLS (created if missing)
bool MovedFromOldName();                 // true if this run took over the folder of an older build (XXX or SmoothPlay)
void* LogoTexture();                     // the app picture as a GPU texture (ImTextureID), or nullptr
const int kLogoSize = 34;                // logo size in the sidebar (before DPI scaling)
std::vector<unsigned char> LogoPixels(int size);   // RGBA, size x size, resampled from res/logo_source.png
std::string FontPath(const char* file);  // full path of a system font file
bool ReadTextFile(const std::string& path, std::string& out);
bool WriteTextFile(const std::string& path, const std::string& data);
void AppendLogLine(const std::string& line); // appends to %APPDATA%\XXX-TOOLS\log.txt
bool FileExists(const std::string& path);
void OpenUrl(const std::string& url);    // also works for ms-settings: links
void OpenPath(const std::string& path);  // opens a folder or file in Explorer
bool IsElevated();
void CopyToClipboard(const std::string& text);
void ShowTrayNotification(const std::string& title, const std::string& text);
void HideToTray();
void MinimizeApp();
void QuitApp();
bool SetStartWithWindows(bool on, std::string* msg);   // scheduled task, starts minimized to the tray
void RestartPc();
// Pictures and textures (Themes page). Textures are created and released on the UI thread.
void* CreateTextureRGBA(const unsigned char* rgba, int w, int h);   // ImTextureID, or nullptr
void ReleaseTexture(void* tex);
bool LoadImageRGBA(const std::string& path, int maxSide, std::vector<unsigned char>* rgba, int* w, int* h);  // any thread
bool PickImageFile(std::string* path);   // "open file" dialog for pictures; false if cancelled
bool CopyFileUtf8(const std::string& from, const std::string& to);   // overwrites
void DeleteFileUtf8(const std::string& path);
void SetWindowColors(unsigned captionRgb, unsigned textRgb, bool dark);   // title bar colors (0xRRGGBB)
std::string ClockTime(double unixSeconds); // "9:41 PM"
double UnixNow();

// Toasts: short messages that pop up in the corner of the app.
void Toast(Severity s, const std::string& text);
struct ToastMsg { Severity sev; std::string text; double born; };
std::vector<ToastMsg> ActiveToasts();

} // namespace sp
