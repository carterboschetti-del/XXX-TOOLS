// Internal Windows helpers shared by the win/*.cpp modules.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>
#include <vector>
#include <cstdint>

namespace sp {
namespace win {

std::wstring W(const std::string& utf8);
std::string U(const std::wstring& w);
std::string U(const wchar_t* w);
std::wstring LowerW(std::wstring s);
bool IEqualsW(const std::wstring& a, const std::wstring& b);
std::wstring ExpandEnv(const std::wstring& s);
std::wstring EnvVar(const wchar_t* name);
std::wstring KnownFolder(const GUID& id);
std::wstring LocalAppData();
std::wstring RoamingAppData();
std::wstring ProgramData();
std::wstring WindowsDir();
std::wstring JoinPath(const std::wstring& a, const std::wstring& b);
std::wstring FileNameOf(const std::wstring& path);
std::wstring ParentDir(const std::wstring& path);
bool FileExistsW(const std::wstring& p);
bool DirExistsW(const std::wstring& p);
std::vector<std::wstring> ListSubdirs(const std::wstring& dir);
std::vector<std::wstring> ListFiles(const std::wstring& dir, const wchar_t* pattern = L"*");
bool ReadFileBytes(const std::wstring& path, std::string& out);
bool WriteFileBytes(const std::wstring& path, const std::string& data);
std::wstring LongPath(const std::wstring& p);       // adds \\?\ for long paths
std::wstring VersionField(const std::wstring& exePath, const wchar_t* field);  // "FileDescription"
std::wstring ExeFromCommand(const std::wstring& cmd);  // first token of a command line, expanded

// ---- registry (view = 0, KEY_WOW64_64KEY or KEY_WOW64_32KEY)
bool RegGetRaw(HKEY root, const std::wstring& sub, const std::wstring& name, DWORD& type,
               std::vector<BYTE>& data, REGSAM view = 0);
bool RegSetRaw(HKEY root, const std::wstring& sub, const std::wstring& name, DWORD type,
               const BYTE* data, DWORD size, REGSAM view = 0);
bool RegGetDword(HKEY root, const std::wstring& sub, const std::wstring& name, DWORD& out, REGSAM view = 0);
bool RegGetString(HKEY root, const std::wstring& sub, const std::wstring& name, std::wstring& out, REGSAM view = 0);
bool RegSetDword(HKEY root, const std::wstring& sub, const std::wstring& name, DWORD v, REGSAM view = 0);
bool RegSetString(HKEY root, const std::wstring& sub, const std::wstring& name, const std::wstring& v, REGSAM view = 0);
bool RegDelValue(HKEY root, const std::wstring& sub, const std::wstring& name, REGSAM view = 0);
bool RegKeyExists(HKEY root, const std::wstring& sub, REGSAM view = 0);
std::vector<std::wstring> RegValueNames(HKEY root, const std::wstring& sub, REGSAM view = 0);
std::vector<std::wstring> RegSubkeys(HKEY root, const std::wstring& sub, REGSAM view = 0);

// ---- processes
struct RunResult { bool started = false; bool timedOut = false; DWORD exitCode = 0; std::string output; };
RunResult RunHidden(const std::wstring& cmdline, DWORD timeoutMs = 120000, bool utf8Output = false);
RunResult RunPowerShell(const std::string& script, DWORD timeoutMs = 180000);
std::wstring PsQuote(const std::wstring& s);   // 'single quoted' PowerShell literal
std::string PsQuoteU(const std::string& s);

struct ProcEntry { DWORD pid = 0, parent = 0; std::wstring exe; DWORD session = 0; uint64_t privateBytes = 0; };
std::vector<ProcEntry> ListProcesses();          // name list via Toolhelp (no handles opened)
std::vector<ProcEntry> ListProcessesWithMemory(); // adds private working set (one system call, no handles)
std::wstring ProcessPath(DWORD pid);             // full image path ("" if not allowed)
bool IsProcessRunning(const std::wstring& exeLower);
bool IsProtectedProcessName(const std::wstring& exeLower);   // never touch these

DWORD BuildNumber();
bool EnablePrivilege(const wchar_t* name);
uint64_t FileTimeToU64(const FILETIME& ft);
// When Windows last started (Unix seconds; a few seconds of jitter between calls).
long long BootTime();

// Starts a program/URL as the signed-in user (through Explorer), not as administrator.
bool ShellExecuteAsUser(const std::wstring& file, const std::wstring& params, const std::wstring& dir, int show);

std::string GuidToString(const GUID& g);
bool StringToGuid(const std::string& s, GUID& g);

// The main window (set by main_win.cpp).
extern HWND g_mainWnd;
constexpr UINT WM_APP_REDRAW = WM_APP + 1;
constexpr UINT WM_APP_TRAY = WM_APP + 2;
constexpr UINT WM_APP_RECORD_DONE = WM_APP + 3;
constexpr UINT WM_APP_SHADER = WM_APP + 4;   // the background shader process changed something (a hotkey)

} // namespace win
} // namespace sp
