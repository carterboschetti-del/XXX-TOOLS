// Temp-file cleaner. Safety rules:
//  * only folders from the fixed list below are touched, and each root is
//    checked against the user's personal folders before anything is deleted;
//  * links (junctions/symlinks) are never followed: only the link is removed;
//  * cloud placeholder files are skipped;
//  * files that are in use are skipped, not forced;
//  * in temp folders, anything from the last 24 hours is kept (installers may still need it),
//    unless the user turns on "Also delete temp files from the last 24 hours";
//  * an app's cache is left alone while that app is open;
//  * deletes go through handles opened on the item itself, so links can't redirect them.
#include "winutil.h"
#include "internal.h"
#include "../core/cleaner.h"
#include "../core/settings.h"
#include <shlobj.h>
#include <shellapi.h>
#include <thread>
#include <algorithm>

namespace sp {

using namespace win;

namespace {

struct CatDef {
    std::string id, name, desc;
    bool defaultOn, caution;
    std::vector<std::wstring> roots;   // folders whose CONTENTS are deleted
    std::vector<std::wstring> procs;   // per root: skip it while this exe (lower case) is running ("" = never skip)
    std::vector<std::wstring> files;   // single files to delete (fixed paths in admin-only folders)
    void Add(const std::wstring& root, const std::wstring& proc = L"") { roots.push_back(root); procs.push_back(proc); }
};

std::mutex g_cm;
std::vector<CleanCategory> g_cats;
CleanState g_state;
std::atomic<bool> g_busy{false};
Job g_dismJob;

// Subfolders of a folder whose names pass the test (no links).
std::vector<std::wstring> SubDirs(const std::wstring& dir, bool (*want)(const std::wstring& lowerName)) {
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(LongPath(JoinPath(dir, L"*")).c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (want(LowerW(fd.cFileName))) out.push_back(JoinPath(dir, fd.cFileName));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return out;
}

bool IsChromiumProfile(const std::wstring& n) { return n == L"default" || n.rfind(L"profile ", 0) == 0 || n == L"guest profile"; }
bool AnyName(const std::wstring&) { return true; }
bool IsEpicWebCache(const std::wstring& n) { return n.rfind(L"webcache", 0) == 0; }

// Chromium-based browsers and apps keep three throw-away caches per profile.
void AddChromiumCaches(CatDef& d, const std::wstring& profileDir, const std::wstring& proc) {
    d.Add(JoinPath(profileDir, L"Cache"), proc);
    d.Add(JoinPath(profileDir, L"Code Cache"), proc);
    d.Add(JoinPath(profileDir, L"GPUCache"), proc);
}

std::vector<CatDef> Definitions() {
    std::wstring local = LocalAppData(), roaming = RoamingAppData(), progData = ProgramData(), win = WindowsDir();
    std::wstring sysDrive = win.size() >= 2 ? win.substr(0, 2) : L"C:";
    wchar_t tmp[MAX_PATH + 1] = {};
    GetTempPathW(MAX_PATH, tmp);
    std::wstring userTemp = tmp;
    while (!userTemp.empty() && (userTemp.back() == L'\\' || userTemp.back() == L'/')) userTemp.pop_back();

    std::vector<CatDef> v;
    auto cat = [&](const char* id, const char* name, const char* desc, bool on, bool caution) -> CatDef& {
        v.push_back(CatDef{id, name, desc, on, caution, {}, {}, {}});
        return v.back();
    };

    cat("user_temp", "Your temp files", "Leftovers apps put in your Temp folder. Safe to delete.", true, false).Add(userTemp);
    cat("win_temp", "Windows temp files", "Leftovers from Windows and installers. Safe to delete.", true, false).Add(JoinPath(win, L"Temp"));

    CatDef& crash = cat("crash", "Crash reports and memory dumps",
                        "Reports and memory dumps saved after apps or Windows crash. These can be several GB. Safe to delete.", true, false);
    crash.Add(JoinPath(local, L"CrashDumps"));
    crash.Add(JoinPath(progData, L"Microsoft\\Windows\\WER\\ReportArchive"));
    crash.Add(JoinPath(progData, L"Microsoft\\Windows\\WER\\ReportQueue"));
    crash.Add(JoinPath(progData, L"Microsoft\\Windows\\WER\\Temp"));
    crash.Add(JoinPath(local, L"Microsoft\\Windows\\WER\\ReportArchive"));
    crash.Add(JoinPath(local, L"Microsoft\\Windows\\WER\\ReportQueue"));
    crash.Add(JoinPath(win, L"Minidump"));
    crash.Add(JoinPath(win, L"LiveKernelReports"));
    crash.files.push_back(JoinPath(win, L"MEMORY.DMP"));

    CatDef& games = cat("game_logs", "Game logs and launcher caches",
                        "Log and crash files from Roblox, Fortnite, Valorant and the Riot Client, plus the Epic launcher's web cache.", true, false);
    games.Add(JoinPath(local, L"Roblox\\logs"));
    games.Add(JoinPath(local, L"FortniteGame\\Saved\\Logs"));
    games.Add(JoinPath(local, L"FortniteGame\\Saved\\Crashes"));
    games.Add(JoinPath(local, L"VALORANT\\Saved\\Logs"));
    games.Add(JoinPath(local, L"VALORANT\\Saved\\Crashes"));
    games.Add(JoinPath(local, L"Riot Games\\Riot Client\\Logs"));
    games.Add(JoinPath(local, L"EpicGamesLauncher\\Saved\\Logs"), L"epicgameslauncher.exe");
    for (auto& d : SubDirs(JoinPath(local, L"EpicGamesLauncher\\Saved"), IsEpicWebCache)) games.Add(d, L"epicgameslauncher.exe");

    CatDef& web = cat("browser", "Web browser caches",
                      "Saved copies of websites. You stay logged in and keep your history and passwords. A browser that's open is skipped, so close it first.",
                      true, false);
    struct B { const wchar_t* userData; const wchar_t* exe; };
    const B chromium[] = {{L"Google\\Chrome\\User Data", L"chrome.exe"}, {L"Microsoft\\Edge\\User Data", L"msedge.exe"},
                          {L"BraveSoftware\\Brave-Browser\\User Data", L"brave.exe"}, {L"Vivaldi\\User Data", L"vivaldi.exe"}};
    for (auto& b : chromium)
        for (auto& prof : SubDirs(JoinPath(local, b.userData), IsChromiumProfile)) AddChromiumCaches(web, prof, b.exe);
    for (const wchar_t* opera : {L"Opera Software\\Opera Stable", L"Opera Software\\Opera GX Stable"}) {
        AddChromiumCaches(web, JoinPath(local, opera), L"opera.exe");
        AddChromiumCaches(web, JoinPath(JoinPath(local, opera), L"Default"), L"opera.exe");
    }
    for (auto& prof : SubDirs(JoinPath(local, L"Mozilla\\Firefox\\Profiles"), AnyName)) web.Add(JoinPath(prof, L"cache2"), L"firefox.exe");

    CatDef& apps = cat("app_cache", "Discord cache", "Images and videos Discord saved from chats. It downloads them again when needed. Skipped while Discord is open.",
                       true, false);
    for (const wchar_t* d : {L"discord", L"discordptb", L"discordcanary"}) {
        std::wstring exe = std::wstring(d) + L".exe";
        AddChromiumCaches(apps, JoinPath(roaming, d), exe);
    }

    CatDef& drv = cat("driver_inst", "Old graphics driver installers",
                      "Driver files NVIDIA already installed. Your current driver keeps working.", true, false);
    drv.Add(JoinPath(progData, L"NVIDIA Corporation\\Downloader"));
    drv.Add(sysDrive + L"\\NVIDIA\\DisplayDriver");

    cat("do_cache", "Windows Update sharing cache", "Update files Windows keeps to share with other PCs. Safe to delete.", true, false)
        .Add(JoinPath(win, L"ServiceProfiles\\NetworkService\\AppData\\Local\\Microsoft\\Windows\\DeliveryOptimization\\Cache"));
    cat("wu_cache", "Old Windows Update downloads", "Already-installed update files. Windows Update is paused for a moment while they're removed.",
        false, false).Add(JoinPath(win, L"SoftwareDistribution\\Download"));
    CatDef& shader = cat("shader", "Graphics shader caches",
                         "Games rebuild these, so the first launch afterwards stutters. Only clear after a driver update or if a game is glitching.",
                         false, true);
    for (const wchar_t* d : {L"D3DSCache", L"NVIDIA\\DXCache", L"NVIDIA\\GLCache", L"AMD\\DxCache", L"AMD\\DxcCache", L"AMD\\VkCache", L"Intel\\ShaderCache"})
        shader.Add(JoinPath(local, d));
    cat("recycle", "Recycle Bin", "Files you deleted earlier. Emptying it is permanent.", false, true);
    return v;
}

// Refuse anything that is (or contains) a personal or system folder.
bool IsSafePath(const std::wstring& rootIn, const std::string& catId) {
    std::wstring root = LowerW(rootIn);
    while (!root.empty() && root.back() == L'\\') root.pop_back();
    if (root.size() < 8 || root.find(L":\\") != 1) return false;
    int depth = 0;
    for (wchar_t c : root) if (c == L'\\') depth++;
    if (depth < 2) return false;
    const KNOWNFOLDERID* personal[] = {&FOLDERID_Profile, &FOLDERID_Desktop, &FOLDERID_Documents, &FOLDERID_Downloads,
                                       &FOLDERID_Pictures, &FOLDERID_Music, &FOLDERID_Videos, &FOLDERID_LocalAppData,
                                       &FOLDERID_RoamingAppData, &FOLDERID_ProgramData, &FOLDERID_Windows, &FOLDERID_System,
                                       &FOLDERID_ProgramFiles, &FOLDERID_ProgramFilesX86, &FOLDERID_SkyDrive,
                                       &FOLDERID_SavedGames, &FOLDERID_PublicDesktop, &FOLDERID_PublicDocuments};
    for (auto* id : personal) {
        std::wstring p = LowerW(KnownFolder(*id));
        while (!p.empty() && p.back() == L'\\') p.pop_back();
        if (p.empty()) continue;
        if (root == p) return false;                                     // the folder itself
        if (p.size() > root.size() && p.compare(0, root.size(), root) == 0 && p[root.size()] == L'\\') return false;  // an ancestor of it
    }
    if (catId == "user_temp") {
        // The TEMP variable must really point at a Temp folder.
        bool hasTemp = false;
        size_t start = 0;
        while (start < root.size()) {
            size_t end = root.find(L'\\', start);
            std::wstring part = root.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
            if (part == L"temp" || part == L"tmp") hasTemp = true;
            if (end == std::wstring::npos) break;
            start = end + 1;
        }
        if (!hasTemp) return false;
    }
    return true;
}

// Where an open folder really is, after following junctions/symlinks anywhere in its path ("" = unknown).
std::wstring FinalPathOf(HANDLE h) {
    std::vector<wchar_t> buf(4096);
    DWORD n = GetFinalPathNameByHandleW(h, buf.data(), (DWORD)buf.size(), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (n == 0 || n >= buf.size()) return L"";
    std::wstring r(buf.data(), n);
    if (r.rfind(L"\\\\?\\UNC\\", 0) == 0) return L"";          // network share: never clean
    if (r.rfind(L"\\\\?\\", 0) == 0) r = r.substr(4);
    return r;
}

std::wstring FinalPath(const std::wstring& path) {
    HANDLE h = CreateFileW(LongPath(path).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return L"";
    std::wstring r = FinalPathOf(h);
    CloseHandle(h);
    return r;
}

// The path itself must pass, and so must the place it really points to (a Temp folder that is
// a junction to somewhere else is checked at its destination too).
bool IsSafeRoot(const std::wstring& root, const std::string& catId) {
    if (!IsSafePath(root, catId)) return false;
    std::wstring fin = FinalPath(root);
    if (fin.empty()) return false;
    return IsSafePath(fin, catId);
}

struct Stats { uint64_t bytes = 0, files = 0, skipped = 0, skippedBytes = 0; };

const DWORD kCloudAttrs = 0x00400000 /*RECALL_ON_DATA_ACCESS*/ | 0x00040000 /*RECALL_ON_OPEN*/ | FILE_ATTRIBUTE_OFFLINE;

// Temp folders: anything created or changed in the last 24 hours is kept, because an installer or
// updater that is still running (or waiting for a restart) may need it.
const double kTempKeepSeconds = 24 * 3600.0;
std::atomic<bool> g_keepRecent{true};   // set from the settings at the start of each scan or clean
double MinAgeFor(const std::string& catId) {
    return (g_keepRecent && (catId == "user_temp" || catId == "win_temp")) ? kTempKeepSeconds : 0.0;
}

uint64_t FileTimeU64(const FILETIME& f) { return ((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime; }

bool TooNew(const WIN32_FIND_DATAW& fd, double minAge) {
    if (minAge <= 0) return false;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    uint64_t newest = std::max(FileTimeU64(fd.ftCreationTime), FileTimeU64(fd.ftLastWriteTime));
    uint64_t limit = (uint64_t)(minAge * 10000000.0);
    return FileTimeU64(now) < newest + limit;
}

// Deletes through a handle opened on the item itself (never following a link), so a file or folder
// that was swapped for a junction or symlink after it was listed can't redirect the delete elsewhere.
bool DeleteByHandle(HANDLE h, DWORD attrs) {
    if (attrs & FILE_ATTRIBUTE_READONLY) {
        FILE_BASIC_INFO b{};
        b.FileAttributes = attrs & ~FILE_ATTRIBUTE_READONLY;
        if (!b.FileAttributes) b.FileAttributes = FILE_ATTRIBUTE_NORMAL;
        SetFileInformationByHandle(h, FileBasicInfo, &b, sizeof(b));
    }
    FILE_DISPOSITION_INFO di{};
    di.DeleteFile = TRUE;
    return SetFileInformationByHandle(h, FileDispositionInfo, &di, sizeof(di)) != 0;   // gone when the handle closes
}

void Walk(const std::wstring& dir, bool del, Stats& st, int depth, double minAge) {
    if (depth > 48) return;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(LongPath(JoinPath(dir, L"*")).c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr,
                                FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        std::wstring full = JoinPath(dir, fd.cFileName);
        bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        bool isLink = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        if (isDir) {
            // A temp folder used in the last 24 hours is probably still in use (an installer's working
            // folder, say): leave the whole thing alone.
            if (TooNew(fd, minAge)) { st.skipped++; continue; }
            // Open the folder itself (not what a link points to). While we hold it, nobody can rename it
            // or swap it for a link, so everything below is really inside this folder.
            const DWORD dirAccess = FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE;
            const DWORD dirFlags = FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT;
            HANDLE dh = INVALID_HANDLE_VALUE;
            bool canRemove = false;
            if (del) {
                dh = CreateFileW(LongPath(full).c_str(), dirAccess | DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, dirFlags, nullptr);
                canRemove = dh != INVALID_HANDLE_VALUE;
            }
            // Can't remove the folder itself (protected, or in use)? Still clean what's inside it.
            if (dh == INVALID_HANDLE_VALUE)
                dh = CreateFileW(LongPath(full).c_str(), dirAccess, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, dirFlags, nullptr);
            if (dh == INVALID_HANDLE_VALUE) { st.skipped++; continue; }
            BY_HANDLE_FILE_INFORMATION bi{};
            if (!GetFileInformationByHandle(dh, &bi) || !(bi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) { CloseHandle(dh); st.skipped++; continue; }
            if (isLink || (bi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                // Never walk into a junction or symlink: only remove the link itself.
                if (canRemove) DeleteByHandle(dh, bi.dwFileAttributes);
                CloseHandle(dh);
                continue;
            }
            Walk(full, del, st, depth + 1, minAge);
            if (canRemove) DeleteByHandle(dh, bi.dwFileAttributes);   // only works once it's empty
            CloseHandle(dh);
        } else {
            uint64_t size = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            if (fd.dwFileAttributes & kCloudAttrs) { st.skipped++; continue; }
            if (TooNew(fd, minAge)) { st.skipped++; st.skippedBytes += size; continue; }
            if (!del) { st.bytes += size; st.files++; continue; }
            const DWORD fileShare = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
            const DWORD fileFlags = FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS;
            HANDLE fh = CreateFileW(LongPath(full).c_str(), DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, fileShare, nullptr,
                                    OPEN_EXISTING, fileFlags, nullptr);
            if (fh == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED)   // may still be deletable
                fh = CreateFileW(LongPath(full).c_str(), DELETE | FILE_READ_ATTRIBUTES, fileShare, nullptr, OPEN_EXISTING, fileFlags, nullptr);
            bool ok = false;
            if (fh != INVALID_HANDLE_VALUE) {
                BY_HANDLE_FILE_INFORMATION bi{};
                if (GetFileInformationByHandle(fh, &bi) && !(bi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                    ok = DeleteByHandle(fh, bi.dwFileAttributes);
                CloseHandle(fh);
            }
            if (ok) { st.bytes += size; st.files++; }
            else { st.skipped++; st.skippedBytes += size; }   // in use, or not allowed
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// Cleans (or measures) one root folder. The root is held open while it's walked, and the folder
// actually opened is checked again, so the path can't be pointed somewhere else halfway through.
void WalkRoot(const std::wstring& root, bool del, Stats& st, const std::string& catId, std::vector<std::string>* log) {
    if (!DirExistsW(root)) return;
    if (!IsSafeRoot(root, catId)) {
        if (log) log->push_back("Skipped " + U(root) + " (failed the safety check)");
        return;
    }
    HANDLE h = CreateFileW(LongPath(root).c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    std::wstring fin = FinalPathOf(h);
    if (!fin.empty() && IsSafePath(fin, catId)) Walk(fin, del, st, 0, MinAgeFor(catId));
    else if (log) log->push_back("Skipped " + U(root) + " (failed the safety check)");
    CloseHandle(h);
}

void ServiceControl(const wchar_t* name, bool start) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return;
    SC_HANDLE svc = OpenServiceW(scm, name, SERVICE_START | SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (svc) {
        SERVICE_STATUS st{};
        if (start) StartServiceW(svc, 0, nullptr);
        else {
            ControlService(svc, SERVICE_CONTROL_STOP, &st);
            for (int i = 0; i < 40; i++) {
                if (QueryServiceStatus(svc, &st) && st.dwCurrentState == SERVICE_STOPPED) break;
                Sleep(250);
            }
        }
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
}

uint64_t RecycleBinSize() {
    SHQUERYRBINFO info{};
    info.cbSize = sizeof(info);
    if (SUCCEEDED(SHQueryRecycleBinW(nullptr, &info))) return (uint64_t)info.i64Size;
    return 0;
}

void InitCats() {
    std::lock_guard<std::mutex> lk(g_cm);
    if (!g_cats.empty()) return;
    for (auto& d : Definitions()) {
        CleanCategory c;
        c.id = d.id;
        c.name = d.name;
        c.desc = d.desc;
        c.checked = d.defaultOn;
        c.caution = d.caution;
        if (!d.roots.empty() || !d.files.empty()) {
            c.available = false;
            for (auto& r : d.roots) if (DirExistsW(r)) c.available = true;
            for (auto& f : d.files) if (GetFileAttributesW(LongPath(f).c_str()) != INVALID_FILE_ATTRIBUTES) c.available = true;
        }
        g_cats.push_back(c);
    }
}

void SetStateLine(const std::string& s) {
    std::lock_guard<std::mutex> lk(g_cm);
    g_state.log.push_back(s);
}

// Lower-case exe names that are running right now.
std::vector<std::wstring> RunningExes() {
    std::vector<std::wstring> out;
    for (auto& p : ListProcesses()) out.push_back(p.exe);
    return out;
}

std::string AppNameOf(const std::wstring& exe) {
    if (exe == L"chrome.exe") return "Chrome";
    if (exe == L"msedge.exe") return "Edge";
    if (exe == L"brave.exe") return "Brave";
    if (exe == L"vivaldi.exe") return "Vivaldi";
    if (exe == L"opera.exe") return "Opera";
    if (exe == L"firefox.exe") return "Firefox";
    if (exe.rfind(L"discord", 0) == 0) return "Discord";
    if (exe == L"epicgameslauncher.exe") return "the Epic Games Launcher";
    return U(exe);
}

// A single fixed file (like C:\Windows\MEMORY.DMP): never a link, deleted through its own handle.
bool HandleFile(const std::wstring& path, bool del, Stats& st) {
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(LongPath(path).c_str(), GetFileExInfoStandard, &fa)) return false;
    if (fa.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    uint64_t size = ((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
    if (!del) { st.bytes += size; st.files++; return true; }
    HANDLE fh = CreateFileW(LongPath(path).c_str(), DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    bool ok = false;
    if (fh != INVALID_HANDLE_VALUE) {
        BY_HANDLE_FILE_INFORMATION bi{};
        if (GetFileInformationByHandle(fh, &bi) && !(bi.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
            ok = DeleteByHandle(fh, bi.dwFileAttributes);
        CloseHandle(fh);
    }
    if (ok) { st.bytes += size; st.files++; }
    else { st.skipped++; st.skippedBytes += size; }
    return ok;
}

// Measures or cleans every folder and file of one category. Folders that belong to an app that's
// open right now are skipped; their app names go into *openApps.
void WalkCategory(const CatDef& d, bool del, Stats& st, const std::vector<std::wstring>& running,
                  std::vector<std::string>* openApps, std::vector<std::string>* log) {
    for (size_t i = 0; i < d.roots.size(); i++) {
        const std::wstring& proc = i < d.procs.size() ? d.procs[i] : std::wstring();
        if (!proc.empty() && std::find(running.begin(), running.end(), proc) != running.end()) {
            if (openApps && DirExistsW(d.roots[i])) {
                std::string n = AppNameOf(proc);
                if (std::find(openApps->begin(), openApps->end(), n) == openApps->end()) openApps->push_back(n);
            }
            continue;
        }
        WalkRoot(d.roots[i], del, st, d.id, log);
    }
    for (auto& f : d.files) HandleFile(f, del, st);
}

std::string JoinNames(const std::vector<std::string>& n) {
    std::string out;
    for (size_t i = 0; i < n.size(); i++) out += (i == 0 ? "" : i + 1 == n.size() ? " and " : ", ") + n[i];
    return out;
}

// Measures every category (the caller owns g_busy).
void ScanAll() {
    g_keepRecent = !CfgSnapshot().cleanRecent;
    {
        std::lock_guard<std::mutex> lk(g_cm);
        g_state.scanning = true;
    }
    auto defs = Definitions();
    auto running = RunningExes();
    for (size_t i = 0; i < defs.size(); i++) {
        auto& d = defs[i];
        {
            std::lock_guard<std::mutex> lk(g_cm);
            g_state.current = d.name;
            g_state.progress = (float)i / defs.size();
        }
        RequestRedraw();
        Stats st;
        std::vector<std::string> open;
        bool available = true;
        if (d.id == "recycle") {
            st.bytes = RecycleBinSize();
        } else {
            WalkCategory(d, false, st, running, &open, nullptr);
            available = false;
            for (auto& r : d.roots) if (DirExistsW(r)) available = true;
            for (auto& f : d.files) if (GetFileAttributesW(LongPath(f).c_str()) != INVALID_FILE_ATTRIBUTES) available = true;
        }
        std::lock_guard<std::mutex> lk(g_cm);
        for (auto& c : g_cats)
            if (c.id == d.id) {
                c.bytes = st.bytes;
                c.files = st.files;
                c.scanned = true;
                c.available = available;
                c.note = open.empty() ? "" : JoinNames(open) + (open.size() == 1 ? " is" : " are") + " open, so " +
                                                 (open.size() == 1 ? "its" : "their") + " cache is skipped. Close " +
                                                 (open.size() == 1 ? "it" : "them") + " and click Scan to include it.";
            }
    }
    std::lock_guard<std::mutex> lk(g_cm);
    g_state.scanning = false;
    g_state.scannedOnce = true;
    g_state.progress = 1;
    g_state.current.clear();
}

void ScanThread() {
    ScanAll();
    g_busy = false;
    RequestRedraw();
}

uint64_t CleanCategoryNow(const CatDef& d, Stats& st, std::vector<std::string>& log, const std::vector<std::wstring>& running) {
    if (d.id == "recycle") {
        uint64_t size = RecycleBinSize();
        if (SUCCEEDED(SHEmptyRecycleBinW(nullptr, nullptr, SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI | SHERB_NOSOUND))) {
            st.bytes += size;
            log.push_back("Emptied the Recycle Bin (" + FormatBytes(size) + ")");
        }
        return size;
    }
    if (d.id == "do_cache") {
        // Let Windows remove its own cache first; then sweep what's left.
        RunPowerShell("Delete-DeliveryOptimizationCache -Force -ErrorAction SilentlyContinue", 120000);
    }
    if (d.id == "wu_cache") ServiceControl(L"wuauserv", false), ServiceControl(L"bits", false);
    uint64_t before = st.bytes, skippedBefore = st.skipped;
    std::vector<std::string> open;
    WalkCategory(d, true, st, running, &open, &log);
    if (d.id == "wu_cache") ServiceControl(L"bits", true), ServiceControl(L"wuauserv", true);
    uint64_t freed = st.bytes - before;
    std::string line = d.name + ": freed " + FormatBytes(freed);
    if (st.skipped > skippedBefore) line += Fmt(" (%llu in use, kept)", (unsigned long long)(st.skipped - skippedBefore));
    if (!open.empty()) line += " - skipped " + JoinNames(open) + " because it's open";
    log.push_back(line);
    return freed;
}

void CleanThread() {
    g_keepRecent = !CfgSnapshot().cleanRecent;
    auto defs = Definitions();
    auto running = RunningExes();
    std::vector<std::string> ids;
    {
        std::lock_guard<std::mutex> lk(g_cm);
        for (auto& c : g_cats) if (c.checked && c.available) ids.push_back(c.id);
        g_state.log.clear();
        g_state.freed = g_state.deletedFiles = g_state.skippedFiles = g_state.skippedBytes = 0;
    }
    Stats st;
    int n = 0;
    for (auto& d : defs) {
        if (std::find(ids.begin(), ids.end(), d.id) == ids.end()) continue;
        {
            std::lock_guard<std::mutex> lk(g_cm);
            g_state.current = d.name;
            g_state.progress = ids.empty() ? 1.f : (float)n / ids.size();
        }
        RequestRedraw();
        std::vector<std::string> log;
        CleanCategoryNow(d, st, log, running);
        for (auto& l : log) SetStateLine(l);
        n++;
    }
    Log("Cleaner freed %s (%llu files deleted, %llu kept because they're in use or recent)", FormatBytes(st.bytes).c_str(),
        (unsigned long long)st.files, (unsigned long long)st.skipped);
    {
        std::lock_guard<std::mutex> lk(g_cm);
        g_state.freed = st.bytes;
        g_state.deletedFiles = st.files;
        g_state.skippedFiles = st.skipped;
        g_state.skippedBytes = st.skippedBytes;
        g_state.cleaning = false;
        g_state.cleanedOnce = true;
        g_state.progress = 1;
        g_state.current.clear();
    }
    Toast(Severity::Good, "Freed " + FormatBytes(st.bytes));
    RequestRedraw();
    // Measure again right away, so the page shows what's really left (not the old numbers).
    ScanAll();
    g_busy = false;
    RequestRedraw();
}

void StartupCleanThread() {
    Sleep(90 * 1000);   // let Windows and your startup apps finish loading first
    std::vector<std::string> log;
    internal::QuickCleanTemp(log);
}

} // namespace

std::vector<CleanCategory> GetCleanCategories() {
    InitCats();
    std::lock_guard<std::mutex> lk(g_cm);
    return g_cats;
}

void SetCleanChecked(const std::string& id, bool on) {
    InitCats();
    std::lock_guard<std::mutex> lk(g_cm);
    for (auto& c : g_cats) if (c.id == id) c.checked = on;
}

void StartCleanScan() {
    InitCats();
    bool expected = false;
    if (!g_busy.compare_exchange_strong(expected, true)) return;
    {
        std::lock_guard<std::mutex> lk(g_cm);
        g_state.scanning = true;
        g_state.progress = 0;
    }
    std::thread(ScanThread).detach();
}

void StartClean() {
    InitCats();
    bool expected = false;
    if (!g_busy.compare_exchange_strong(expected, true)) return;
    {
        std::lock_guard<std::mutex> lk(g_cm);
        g_state.cleaning = true;
        g_state.progress = 0;
    }
    std::thread(CleanThread).detach();
}

CleanState GetCleanState() { std::lock_guard<std::mutex> lk(g_cm); return g_state; }

Job& DeepCleanJob() { return g_dismJob; }

void StartDeepClean() {
    g_dismJob.Start([](Job& job) {
        job.SetStatus("Cleaning up old Windows components (this can take 5-15 minutes)...");
        Log("DISM component cleanup started");
        wchar_t sys[MAX_PATH] = {};
        GetSystemDirectoryW(sys, MAX_PATH);
        RunResult r = RunHidden(L"\"" + std::wstring(sys) + L"\\Dism.exe\" /Online /Cleanup-Image /StartComponentCleanup /NoRestart",
                                45 * 60 * 1000);
        bool ok = r.started && !r.timedOut && r.exitCode == 0;
        job.SetOk(ok);
        job.SetStatus(ok ? "Windows component cleanup finished." : "The cleanup didn't finish. You can try again later.");
        Log("DISM component cleanup finished with code %lu", (unsigned long)r.exitCode);
    });
}

void StartStartupClean() { std::thread(StartupCleanThread).detach(); }

void OpenDiskCleanup() {
    wchar_t sys[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring exe = std::wstring(sys) + L"\\cleanmgr.exe";
    ShellExecuteW(nullptr, L"open", exe.c_str(), L"/d C:", nullptr, SW_SHOWNORMAL);
}

uint64_t internal::QuickCleanTemp(std::vector<std::string>& log) {
    // Shares the cleaner's lock-out, so it never runs at the same time as a scan or clean.
    bool got = false;
    for (int i = 0; i < 600 && !got; i++) {
        bool expected = false;
        got = g_busy.compare_exchange_strong(expected, true);
        if (!got) Sleep(100);
    }
    if (!got) { log.push_back("Temp clean skipped: the Cleaner page is busy"); return 0; }
    g_keepRecent = !CfgSnapshot().cleanRecent;
    auto running = RunningExes();
    Stats st;
    for (auto& d : Definitions())
        if (d.id == "user_temp" || d.id == "win_temp" || d.id == "crash") CleanCategoryNow(d, st, log, running);
    g_busy = false;
    Log("Quick temp clean freed %s", FormatBytes(st.bytes).c_str());
    return st.bytes;
}

} // namespace sp
