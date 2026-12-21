// Windows helper implementations.
#include "winutil.h"
#include "../core/common.h"
#include <shlobj.h>
#include <exdisp.h>
#include <shldisp.h>
#include <shlguid.h>
#include <shlwapi.h>
#include <tlhelp32.h>
#include <objbase.h>
#include <algorithm>
#include <cwctype>

namespace sp {
namespace win {

HWND g_mainWnd = nullptr;

std::wstring W(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
std::string U(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
std::string U(const wchar_t* w) { return w ? U(std::wstring(w)) : std::string(); }

std::wstring LowerW(std::wstring s) {
    for (auto& c : s) c = (wchar_t)std::towlower(c);
    return s;
}
bool IEqualsW(const std::wstring& a, const std::wstring& b) { return LowerW(a) == LowerW(b); }

std::wstring ExpandEnv(const std::wstring& s) {
    if (s.find(L'%') == std::wstring::npos) return s;
    DWORD n = ExpandEnvironmentStringsW(s.c_str(), nullptr, 0);
    if (!n) return s;
    std::wstring out(n, L'\0');
    ExpandEnvironmentStringsW(s.c_str(), &out[0], n);
    out.resize(wcslen(out.c_str()));
    return out;
}

std::wstring EnvVar(const wchar_t* name) {
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (!n) return std::wstring();
    std::wstring out(n, L'\0');
    GetEnvironmentVariableW(name, &out[0], n);
    out.resize(wcslen(out.c_str()));
    return out;
}

std::wstring KnownFolder(const GUID& id) {
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) out = p;
    if (p) CoTaskMemFree(p);
    return out;
}
std::wstring LocalAppData() { return KnownFolder(FOLDERID_LocalAppData); }
std::wstring RoamingAppData() { return KnownFolder(FOLDERID_RoamingAppData); }
std::wstring ProgramData() { return KnownFolder(FOLDERID_ProgramData); }
std::wstring WindowsDir() {
    wchar_t buf[MAX_PATH] = {};
    GetWindowsDirectoryW(buf, MAX_PATH);
    return buf;
}

std::wstring JoinPath(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    if (a.back() == L'\\' || a.back() == L'/') return a + b;
    return a + L"\\" + b;
}
std::wstring FileNameOf(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? path : path.substr(p + 1);
}
std::wstring ParentDir(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? std::wstring() : path.substr(0, p);
}
std::wstring LongPath(const std::wstring& p) {
    if (p.size() < 240 || p.rfind(L"\\\\?\\", 0) == 0) return p;
    if (p.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + p.substr(2);
    return L"\\\\?\\" + p;
}
bool FileExistsW(const std::wstring& p) {
    DWORD a = GetFileAttributesW(LongPath(p).c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
bool DirExistsW(const std::wstring& p) {
    DWORD a = GetFileAttributesW(LongPath(p).c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static std::vector<std::wstring> ListEntries(const std::wstring& dir, const wchar_t* pattern, bool wantDirs) {
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(LongPath(JoinPath(dir, pattern)).c_str(), FindExInfoBasic, &fd,
                                FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (isDir == wantDirs) out.push_back(fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return out;
}
std::vector<std::wstring> ListSubdirs(const std::wstring& dir) { return ListEntries(dir, L"*", true); }
std::vector<std::wstring> ListFiles(const std::wstring& dir, const wchar_t* pattern) { return ListEntries(dir, pattern, false); }

bool ReadFileBytes(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(LongPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    if (size.QuadPart > 64ll * 1024 * 1024) { CloseHandle(h); return false; }
    out.resize((size_t)size.QuadPart);
    DWORD got = 0;
    BOOL ok = out.empty() ? TRUE : ReadFile(h, &out[0], (DWORD)out.size(), &got, nullptr);
    CloseHandle(h);
    if (!ok) return false;
    out.resize(got);
    return true;
}

static bool WriteWholeFile(const std::wstring& path, const std::string& data, bool flush) {
    HANDLE h = CreateFileW(LongPath(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    BOOL ok = data.empty() ? TRUE : WriteFile(h, data.data(), (DWORD)data.size(), &wrote, nullptr);
    if (ok && flush) ok = FlushFileBuffers(h);
    CloseHandle(h);
    return ok && wrote == data.size();
}

// Writes to a temporary file next to the target and then swaps it in, so a crash or a full disk
// can never leave a half-written settings file (ours, Roblox's or Fortnite's) behind.
bool WriteFileBytes(const std::wstring& path, const std::string& data) {
    std::wstring tmp = path + L".sp-tmp";
    if (!WriteWholeFile(tmp, data, true)) {
        DeleteFileW(LongPath(tmp).c_str());
        return false;
    }
    if (!MoveFileExW(LongPath(tmp).c_str(), LongPath(path).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(LongPath(tmp).c_str());
        return false;
    }
    return true;
}

std::wstring VersionField(const std::wstring& exePath, const wchar_t* field) {
    DWORD dummy = 0;
    DWORD size = GetFileVersionInfoSizeW(exePath.c_str(), &dummy);
    if (!size) return std::wstring();
    std::vector<BYTE> buf(size);
    if (!GetFileVersionInfoW(exePath.c_str(), 0, size, buf.data())) return std::wstring();
    struct LangCp { WORD lang, cp; } *tr = nullptr;
    UINT trLen = 0;
    std::vector<std::wstring> tries;
    if (VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", (LPVOID*)&tr, &trLen) && tr && trLen >= sizeof(LangCp)) {
        wchar_t q[128];
        swprintf(q, 128, L"\\StringFileInfo\\%04x%04x\\%ls", tr[0].lang, tr[0].cp, field);
        tries.push_back(q);
    }
    tries.push_back(std::wstring(L"\\StringFileInfo\\040904b0\\") + field);
    tries.push_back(std::wstring(L"\\StringFileInfo\\040904e4\\") + field);
    for (auto& q : tries) {
        wchar_t* val = nullptr;
        UINT len = 0;
        if (VerQueryValueW(buf.data(), q.c_str(), (LPVOID*)&val, &len) && val && len > 1) {
            std::wstring s(val);
            while (!s.empty() && (s.back() == L' ' || s.back() == L'\0')) s.pop_back();
            if (!s.empty()) return s;
        }
    }
    return std::wstring();
}

std::wstring ExeFromCommand(const std::wstring& cmdIn) {
    std::wstring cmd = ExpandEnv(cmdIn);
    size_t i = 0;
    while (i < cmd.size() && cmd[i] == L' ') i++;
    if (i < cmd.size() && cmd[i] == L'"') {
        size_t end = cmd.find(L'"', i + 1);
        return cmd.substr(i + 1, end == std::wstring::npos ? std::wstring::npos : end - i - 1);
    }
    std::wstring rest = cmd.substr(i);
    // Unquoted paths with spaces: grow the candidate until it ends in .exe and exists.
    size_t pos = 0;
    while (true) {
        size_t sp = rest.find(L' ', pos);
        std::wstring cand = rest.substr(0, sp);
        std::wstring low = LowerW(cand);
        if (low.size() > 4 && low.compare(low.size() - 4, 4, L".exe") == 0 && FileExistsW(cand)) return cand;
        if (sp == std::wstring::npos) break;
        pos = sp + 1;
    }
    size_t sp = rest.find(L' ');
    return rest.substr(0, sp);
}

// ------------------------------------------------------------------ registry
bool RegGetRaw(HKEY root, const std::wstring& sub, const std::wstring& name, DWORD& type,
               std::vector<BYTE>& data, REGSAM view) {
    HKEY h;
    if (RegOpenKeyExW(root, sub.c_str(), 0, KEY_QUERY_VALUE | view, &h) != ERROR_SUCCESS) return false;
    DWORD size = 0;
    LONG r = RegQueryValueExW(h, name.c_str(), nullptr, &type, nullptr, &size);
    if (r != ERROR_SUCCESS) { RegCloseKey(h); return false; }
    data.resize(size);
    r = RegQueryValueExW(h, name.c_str(), nullptr, &type, size ? data.data() : nullptr, &size);
    RegCloseKey(h);
    if (r != ERROR_SUCCESS) return false;
    data.resize(size);
    return true;
}

bool RegSetRaw(HKEY root, const std::wstring& sub, const std::wstring& name, DWORD type,
               const BYTE* data, DWORD size, REGSAM view) {
    HKEY h;
    if (RegCreateKeyExW(root, sub.c_str(), 0, nullptr, 0, KEY_SET_VALUE | view, nullptr, &h, nullptr) != ERROR_SUCCESS)
        return false;
    LONG r = RegSetValueExW(h, name.c_str(), 0, type, data, size);
    RegCloseKey(h);
    return r == ERROR_SUCCESS;
}

bool RegGetDword(HKEY root, const std::wstring& sub, const std::wstring& name, DWORD& out, REGSAM view) {
    DWORD type = 0;
    std::vector<BYTE> d;
    if (!RegGetRaw(root, sub, name, type, d, view)) return false;
    if (type != REG_DWORD || d.size() < 4) return false;
    memcpy(&out, d.data(), 4);
    return true;
}

bool RegGetString(HKEY root, const std::wstring& sub, const std::wstring& name, std::wstring& out, REGSAM view) {
    DWORD type = 0;
    std::vector<BYTE> d;
    if (!RegGetRaw(root, sub, name, type, d, view)) return false;
    if (type != REG_SZ && type != REG_EXPAND_SZ && type != REG_MULTI_SZ) return false;
    out.assign((const wchar_t*)d.data(), d.size() / sizeof(wchar_t));
    if (type != REG_MULTI_SZ) out.resize(wcslen(out.c_str()));
    return true;
}

bool RegSetDword(HKEY root, const std::wstring& sub, const std::wstring& name, DWORD v, REGSAM view) {
    return RegSetRaw(root, sub, name, REG_DWORD, (const BYTE*)&v, sizeof(v), view);
}
bool RegSetString(HKEY root, const std::wstring& sub, const std::wstring& name, const std::wstring& v, REGSAM view) {
    return RegSetRaw(root, sub, name, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)), view);
}
bool RegDelValue(HKEY root, const std::wstring& sub, const std::wstring& name, REGSAM view) {
    HKEY h;
    LONG o = RegOpenKeyExW(root, sub.c_str(), 0, KEY_SET_VALUE | view, &h);
    if (o == ERROR_FILE_NOT_FOUND) return true;   // the whole key is gone, so the value is too
    if (o != ERROR_SUCCESS) return false;
    LONG r = RegDeleteValueW(h, name.c_str());
    RegCloseKey(h);
    return r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND;
}
bool RegKeyExists(HKEY root, const std::wstring& sub, REGSAM view) {
    HKEY h;
    if (RegOpenKeyExW(root, sub.c_str(), 0, KEY_READ | view, &h) != ERROR_SUCCESS) return false;
    RegCloseKey(h);
    return true;
}
std::vector<std::wstring> RegValueNames(HKEY root, const std::wstring& sub, REGSAM view) {
    std::vector<std::wstring> out;
    HKEY h;
    if (RegOpenKeyExW(root, sub.c_str(), 0, KEY_READ | view, &h) != ERROR_SUCCESS) return out;
    for (DWORD i = 0;; i++) {
        wchar_t name[16384];
        DWORD len = 16384;
        LONG r = RegEnumValueW(h, i, name, &len, nullptr, nullptr, nullptr, nullptr);
        if (r == ERROR_NO_MORE_ITEMS) break;
        if (r == ERROR_SUCCESS) out.push_back(std::wstring(name, len));
        else if (r != ERROR_MORE_DATA) break;
    }
    RegCloseKey(h);
    return out;
}
std::vector<std::wstring> RegSubkeys(HKEY root, const std::wstring& sub, REGSAM view) {
    std::vector<std::wstring> out;
    HKEY h;
    if (RegOpenKeyExW(root, sub.c_str(), 0, KEY_READ | view, &h) != ERROR_SUCCESS) return out;
    for (DWORD i = 0;; i++) {
        wchar_t name[512];
        DWORD len = 512;
        LONG r = RegEnumKeyExW(h, i, name, &len, nullptr, nullptr, nullptr, nullptr);
        if (r != ERROR_SUCCESS) break;
        out.push_back(std::wstring(name, len));
    }
    RegCloseKey(h);
    return out;
}

// ------------------------------------------------------------------ processes
static std::string DecodeOem(const std::string& raw) {
    if (raw.empty()) return raw;
    UINT cp = GetOEMCP();
    int n = MultiByteToWideChar(cp, 0, raw.data(), (int)raw.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(cp, 0, raw.data(), (int)raw.size(), &w[0], n);
    return U(w);
}

RunResult RunHidden(const std::wstring& cmdline, DWORD timeoutMs, bool utf8Output) {
    RunResult r;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return r;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = nul;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = cmdline;
    BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) { CloseHandle(rd); return r; }
    r.started = true;
    std::string raw;
    char buf[4096];
    ULONGLONG start = GetTickCount64();
    auto drain = [&]() {
        DWORD avail = 0;
        while (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD got = 0;
            if (!ReadFile(rd, buf, std::min<DWORD>(avail, sizeof(buf)), &got, nullptr) || !got) break;
            raw.append(buf, got);
        }
    };
    for (;;) {
        drain();
        if (WaitForSingleObject(pi.hProcess, 40) == WAIT_OBJECT_0) { drain(); break; }
        if (GetTickCount64() - start > timeoutMs) {
            TerminateProcess(pi.hProcess, 1);
            r.timedOut = true;
            break;
        }
    }
    GetExitCodeProcess(pi.hProcess, &r.exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(rd);
    r.output = utf8Output ? raw : DecodeOem(raw);
    return r;
}

static std::string Base64(const unsigned char* data, size_t len) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((len + 2) / 3 * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = (uint32_t)data[i] << 16;
        if (i + 1 < len) v |= (uint32_t)data[i + 1] << 8;
        if (i + 2 < len) v |= data[i + 2];
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out.push_back(i + 1 < len ? tbl[(v >> 6) & 63] : '=');
        out.push_back(i + 2 < len ? tbl[v & 63] : '=');
    }
    return out;
}

RunResult RunPowerShell(const std::string& script, DWORD timeoutMs) {
    std::string full = "$ProgressPreference='SilentlyContinue'; [Console]::OutputEncoding=[System.Text.Encoding]::UTF8;\n" + script;
    std::wstring w = W(full);
    std::string b64 = Base64((const unsigned char*)w.data(), w.size() * sizeof(wchar_t));
    wchar_t sys[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring exe = std::wstring(sys) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
    std::wstring cmd = L"\"" + exe + L"\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand " + W(b64);
    return RunHidden(cmd, timeoutMs, true);
}

std::wstring PsQuote(const std::wstring& s) {
    std::wstring out = L"'";
    for (wchar_t c : s) {
        if (c == L'\'' || c == 0x2018 || c == 0x2019) out += L"''";
        else out += c;
    }
    return out + L"'";
}
std::string PsQuoteU(const std::string& s) { return U(PsQuote(W(s))); }

std::vector<ProcEntry> ListProcesses() {
    std::vector<ProcEntry> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            ProcEntry e;
            e.pid = pe.th32ProcessID;
            e.parent = pe.th32ParentProcessID;
            e.exe = LowerW(pe.szExeFile);
            DWORD sess = 0;
            if (ProcessIdToSessionId(e.pid, &sess)) e.session = sess;
            else e.session = 0xFFFFFFFF;
            out.push_back(e);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return out;
}

namespace {
struct UStr { USHORT Length; USHORT MaximumLength; PWSTR Buffer; };
struct SpiHead {   // first fields of SYSTEM_PROCESS_INFORMATION
    ULONG NextEntryOffset;
    ULONG NumberOfThreads;
    LARGE_INTEGER WorkingSetPrivateSize;
    ULONG HardFaultCount;
    ULONG NumberOfThreadsHighWatermark;
    ULONGLONG CycleTime;
    LARGE_INTEGER CreateTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER KernelTime;
    UStr ImageName;
    LONG BasePriority;
    HANDLE UniqueProcessId;
    HANDLE InheritedFromUniqueProcessId;
    ULONG HandleCount;
    ULONG SessionId;
};
}

std::vector<ProcEntry> ListProcessesWithMemory() {
    std::vector<ProcEntry> out;
    typedef LONG(NTAPI * NtQsiFn)(ULONG, PVOID, ULONG, PULONG);
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    auto fn = nt ? (NtQsiFn)(void*)GetProcAddress(nt, "NtQuerySystemInformation") : nullptr;
    if (!fn) return ListProcesses();
    std::vector<BYTE> buf(1 << 20);
    ULONG need = 0;
    LONG st;
    while ((st = fn(5, buf.data(), (ULONG)buf.size(), &need)) == (LONG)0xC0000004L)
        buf.resize(std::max<size_t>(need + (64 << 10), buf.size() * 2));
    if (st != 0) return ListProcesses();
    for (ULONG off = 0;;) {
        auto* p = (SpiHead*)(buf.data() + off);
        if (p->UniqueProcessId) {
            ProcEntry e;
            e.pid = (DWORD)(uintptr_t)p->UniqueProcessId;
            e.parent = (DWORD)(uintptr_t)p->InheritedFromUniqueProcessId;
            e.session = p->SessionId;
            e.exe = p->ImageName.Buffer ? LowerW(std::wstring(p->ImageName.Buffer, p->ImageName.Length / 2)) : L"system";
            e.privateBytes = (uint64_t)p->WorkingSetPrivateSize.QuadPart;
            out.push_back(e);
        }
        if (!p->NextEntryOffset) break;
        off += p->NextEntryOffset;
    }
    return out;
}

std::wstring ProcessPath(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return std::wstring();
    wchar_t buf[MAX_PATH * 4];
    DWORD len = MAX_PATH * 4;
    std::wstring out;
    if (QueryFullProcessImageNameW(h, 0, buf, &len)) out.assign(buf, len);
    CloseHandle(h);
    return out;
}

bool IsProcessRunning(const std::wstring& exeLower) {
    for (auto& p : ListProcesses()) if (p.exe == exeLower) return true;
    return false;
}

bool IsProtectedProcessName(const std::wstring& exe) {
    // Anti-cheat and game processes: XXX-TOOLS never opens, closes or reads them.
    static const wchar_t* prefixes[] = {
        L"vgc", L"vgtray", L"valorant", L"fortniteclient", L"fortnitelauncher", L"easyanticheat", L"beservice",
        L"battleye", L"robloxplayer", L"riotclient", L"eac", L"faceit",
    };
    for (auto* p : prefixes) if (exe.rfind(p, 0) == 0) return true;
    return false;
}

DWORD BuildNumber() {
    static DWORD cached = 0;
    if (cached) return cached;
    typedef LONG(WINAPI * RtlGetVersionFn)(PRTL_OSVERSIONINFOW);
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    auto fn = nt ? (RtlGetVersionFn)(void*)GetProcAddress(nt, "RtlGetVersion") : nullptr;
    RTL_OSVERSIONINFOW vi{};
    vi.dwOSVersionInfoSize = sizeof(vi);
    if (fn && fn(&vi) == 0) cached = vi.dwBuildNumber;
    return cached;
}

bool EnablePrivilege(const wchar_t* name) {
    HANDLE tok;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) return false;
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    bool ok = false;
    if (LookupPrivilegeValueW(nullptr, name, &tp.Privileges[0].Luid)) {
        AdjustTokenPrivileges(tok, FALSE, &tp, sizeof(tp), nullptr, nullptr);
        ok = GetLastError() == ERROR_SUCCESS;
    }
    CloseHandle(tok);
    return ok;
}

uint64_t FileTimeToU64(const FILETIME& ft) { return ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime; }

std::string GuidToString(const GUID& g) {
    wchar_t buf[64] = {};
    StringFromGUID2(g, buf, 64);
    std::wstring s = buf;
    if (s.size() > 2 && s.front() == L'{') s = s.substr(1, s.size() - 2);
    return ToLower(U(s));
}

bool StringToGuid(const std::string& s, GUID& g) {
    std::wstring w = W(Trim(s));
    if (w.empty()) return false;
    if (w.front() != L'{') w = L"{" + w + L"}";
    return SUCCEEDED(CLSIDFromString(w.c_str(), &g));
}

} // namespace win
namespace win {
long long BootTime() { return (long long)UnixNow() - (long long)(GetTickCount64() / 1000); }

// ---------------------------------------------------------------- launch as the signed-in user
// XXX-TOOLS runs as administrator, and anything it starts directly would be too. To open a browser or
// re-open an app normally, ask Explorer (which runs as the user) to start it instead.
static bool DesktopBackground(IDispatch** out) {
    *out = nullptr;
    IShellWindows* psw = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_IShellWindows, (void**)&psw)) || !psw) return false;
    VARIANT vEmpty;
    VariantInit(&vEmpty);
    long hwnd = 0;
    IDispatch* pdisp = nullptr;
    HRESULT hr = psw->FindWindowSW(&vEmpty, &vEmpty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &pdisp);
    psw->Release();
    if (hr != S_OK || !pdisp) return false;
    IShellBrowser* psb = nullptr;
    hr = IUnknown_QueryService(pdisp, SID_STopLevelBrowser, IID_IShellBrowser, (void**)&psb);
    pdisp->Release();
    if (FAILED(hr) || !psb) return false;
    IShellView* psv = nullptr;
    hr = psb->QueryActiveShellView(&psv);
    psb->Release();
    if (FAILED(hr) || !psv) return false;
    hr = psv->GetItemObject(SVGIO_BACKGROUND, IID_IDispatch, (void**)out);
    psv->Release();
    return SUCCEEDED(hr) && *out;
}

bool ShellExecuteAsUser(const std::wstring& file, const std::wstring& params, const std::wstring& dir, int show) {
    HRESULT ci = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool ok = false;
    IDispatch* bg = nullptr;
    if (DesktopBackground(&bg)) {
        IShellFolderViewDual* view = nullptr;
        if (SUCCEEDED(bg->QueryInterface(IID_IShellFolderViewDual, (void**)&view)) && view) {
            IDispatch* app = nullptr;
            if (SUCCEEDED(view->get_Application(&app)) && app) {
                IShellDispatch2* sd = nullptr;
                if (SUCCEEDED(app->QueryInterface(IID_IShellDispatch2, (void**)&sd)) && sd) {
                    BSTR bFile = SysAllocString(file.c_str());
                    VARIANT vArgs, vDir, vOp, vShow;
                    VariantInit(&vArgs); VariantInit(&vDir); VariantInit(&vOp); VariantInit(&vShow);
                    vArgs.vt = VT_BSTR; vArgs.bstrVal = SysAllocString(params.c_str());
                    vDir.vt = VT_BSTR; vDir.bstrVal = SysAllocString(dir.c_str());
                    vOp.vt = VT_BSTR; vOp.bstrVal = SysAllocString(L"open");
                    vShow.vt = VT_I4; vShow.lVal = show;
                    ok = SUCCEEDED(sd->ShellExecute(bFile, vArgs, vDir, vOp, vShow));
                    SysFreeString(bFile);
                    VariantClear(&vArgs); VariantClear(&vDir); VariantClear(&vOp);
                    sd->Release();
                }
                app->Release();
            }
            view->Release();
        }
        bg->Release();
    }
    if (SUCCEEDED(ci)) CoUninitialize();
    return ok;
}
} // namespace win

} // namespace sp
