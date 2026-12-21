// XXX-TOOLS - updates that install themselves (see core/update.h for the idea).
//
// Getting it: shortly after start and then every 3 hours XXX-TOOLS reads update/version.txt from the GitHub repo
// (github.com/<SP_UPDATE_REPO>/raw/main/..., over HTTPS with WinHTTP; GitHub redirects to its file server). If that's
// newer, it downloads XXX-TOOLS.exe, its .sig and notes.txt from update/<version>/, checks the signature straight
// away (a bad download is thrown away) and saves them in the updates folder, the exe last so the folder never holds
// a half-written one. Each version has its own folder, so GitHub's few-minutes file cache can't mix versions.
//
// A new version is three files in %APPDATA%\XXX-TOOLS\updates: XXX-TOOLS.exe, XXX-TOOLS.exe.sig and notes.txt.
// It is only installed if it is newer than this copy and its signature checks out against the XXX-TOOLS
// update key below (ECDSA P-256 over SHA-256, checked with Windows' own crypto, CNG). XXX-TOOLS runs as
// administrator, so this stops anything else that lands in that folder from ever being run.
//
// Installing: the checked bytes are saved as XXX-TOOLS.new.exe next to XXX-TOOLS.exe and XXX-TOOLS closes as
// usual (Boost, Wi-Fi and so on are put back). As the very last step it renames itself to XXX-TOOLS.old.exe
// (Windows allows renaming a running program), puts the new file in its place and starts it with
// --after-update. Same path, so shortcuts and the "Start with Windows" task keep working. If anything fails
// the old file is put back and started again. The new version deletes XXX-TOOLS.old.exe shortly after.
#include "../core/update.h"
#include "../core/common.h"
#include "../core/settings.h"
#include "internal.h"
#include "winutil.h"
#include <bcrypt.h>
#include <winhttp.h>
#include <algorithm>
#include <functional>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>

namespace sp {
using namespace win;

namespace {

// The public half of the XXX-TOOLS update key: X then Y, 32 bytes each (big-endian).
// New key in 2.5.0 (the private half of the old one was lost); tools/publish_update.py signs with the private half.
const unsigned char kUpdateKey[64] = {
    0xdd, 0xb5, 0x63, 0x9a, 0xa4, 0xe2, 0xc7, 0x1c, 0xae, 0x74, 0x68, 0x60, 0x6f, 0x7a, 0x81, 0xc0,
    0x62, 0x04, 0x15, 0xbe, 0x43, 0xfc, 0x45, 0x57, 0xa4, 0x79, 0xf9, 0x58, 0x75, 0x15, 0x6d, 0x9a,
    0xdd, 0x98, 0x99, 0xf4, 0x40, 0xad, 0xae, 0xe3, 0xb4, 0x18, 0xa5, 0x9b, 0xd9, 0xae, 0xd1, 0x17,
    0xf8, 0x2b, 0xff, 0xa2, 0xec, 0x8a, 0x47, 0x86, 0x1c, 0x58, 0x62, 0x05, 0xbc, 0x71, 0xbc, 0xe5,
};

const wchar_t* kExeName = L"XXX-TOOLS.exe";

struct Ver { unsigned v[4] = {0, 0, 0, 0}; };

struct Stamp {
    bool exists = false;
    uint64_t size = 0, time = 0;
    bool operator==(const Stamp& o) const { return exists == o.exists && size == o.size && time == o.time; }
};

std::mutex g_mx;
UpdateInfo g_info;                  // what the app shows
bool g_haveSeen = false;            // g_seen* describe the files behind g_info
Stamp g_seenExe, g_seenSig, g_seenNotes;
std::string g_fromVersion;          // this run was started by an update from this version
bool g_triedAndFailed = false;      // ...but it's still the same version: installing didn't work
std::string g_failedVersion;        // automatic installs skip this version (it didn't work before)
std::atomic<bool> g_watching{false};

struct Pending {
    bool on = false;
    bool hidden = false;
    std::wstring newPath;
} g_pending;

// ------------------------------------------------------------------ small helpers
bool ParseVer(const std::string& s, Ver* out) {
    Ver v;
    int n = sscanf(s.c_str(), "%u.%u.%u.%u", &v.v[0], &v.v[1], &v.v[2], &v.v[3]);
    if (n < 2) return false;
    *out = v;
    return true;
}
int Cmp(const Ver& a, const Ver& b) {
    for (int i = 0; i < 4; i++)
        if (a.v[i] != b.v[i]) return a.v[i] < b.v[i] ? -1 : 1;
    return 0;
}
std::string VerText(const Ver& v) {
    char b[48];
    if (v.v[3]) snprintf(b, sizeof(b), "%u.%u.%u.%u", v.v[0], v.v[1], v.v[2], v.v[3]);
    else snprintf(b, sizeof(b), "%u.%u.%u", v.v[0], v.v[1], v.v[2]);
    return b;
}
Ver ThisVersion() {
    Ver v;
    ParseVer(SP_APP_VERSION, &v);
    return v;
}

// Product version of an exe, only if it says it's XXX-TOOLS.
bool ExeVersion(const std::wstring& path, Ver* out) {
    if (VersionField(path, L"ProductName") != L"XXX-TOOLS") return false;
    DWORD dummy = 0, size = GetFileVersionInfoSizeW(path.c_str(), &dummy);
    if (!size) return false;
    std::vector<BYTE> buf(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, buf.data())) return false;
    VS_FIXEDFILEINFO* fi = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(buf.data(), L"\\", (LPVOID*)&fi, &len) || !fi || len < sizeof(*fi) || fi->dwSignature != 0xFEEF04BD) return false;
    out->v[0] = HIWORD(fi->dwProductVersionMS);
    out->v[1] = LOWORD(fi->dwProductVersionMS);
    out->v[2] = HIWORD(fi->dwProductVersionLS);
    out->v[3] = LOWORD(fi->dwProductVersionLS);
    return true;
}

Stamp StampOf(const std::wstring& p) {
    Stamp s;
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &fa) || (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return s;
    s.exists = true;
    s.size = ((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
    s.time = FileTimeToU64(fa.ftLastWriteTime);
    return s;
}
double SecondsSince(uint64_t fileTime) {
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    uint64_t n = FileTimeToU64(now);
    return n > fileTime ? (n - fileTime) / 1e7 : 0.0;
}

std::wstring UpdatesDir() {
    std::wstring d = JoinPath(W(AppDataDir()), L"updates");
    CreateDirectoryW(d.c_str(), nullptr);
    return d;
}
std::wstring MyExe() {
    wchar_t b[2048];
    DWORD n = GetModuleFileNameW(nullptr, b, 2048);
    return std::wstring(b, n);
}
std::wstring FailedMarker() { return JoinPath(W(AppDataDir()), L"update-failed.txt"); }
std::wstring WhatsNewFile() { return JoinPath(W(AppDataDir()), L"whats-new.txt"); }

// 128 hex characters -> the 64-byte signature (r then s).
bool ParseSig(const std::string& raw, unsigned char sig[64]) {
    std::string hex;
    for (char c : raw)
        if (isxdigit((unsigned char)c)) hex += c;
        else if (!isspace((unsigned char)c)) return false;
    if (hex.size() != 128) return false;
    for (int i = 0; i < 64; i++) {
        unsigned x = 0;
        if (sscanf(hex.c_str() + i * 2, "%2x", &x) != 1) return false;
        sig[i] = (unsigned char)x;
    }
    return true;
}
bool ReadSig(const std::wstring& path, unsigned char sig[64]) {
    std::string raw;
    return ReadFileBytes(path, raw) && ParseSig(raw, sig);
}

// Is data signed with the XXX-TOOLS update key?
bool SignatureOk(const std::string& data, const unsigned char sig[64]) {
    struct Handles {
        BCRYPT_ALG_HANDLE sha = nullptr, ecdsa = nullptr;
        BCRYPT_HASH_HANDLE hash = nullptr;
        BCRYPT_KEY_HANDLE key = nullptr;
        ~Handles() {
            if (hash) BCryptDestroyHash(hash);
            if (key) BCryptDestroyKey(key);
            if (sha) BCryptCloseAlgorithmProvider(sha, 0);
            if (ecdsa) BCryptCloseAlgorithmProvider(ecdsa, 0);
        }
    } h;
    unsigned char digest[32];
    if (BCryptOpenAlgorithmProvider(&h.sha, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return false;
    if (BCryptCreateHash(h.sha, &h.hash, nullptr, 0, nullptr, 0, 0) != 0) return false;
    const size_t chunk = 1 << 20;
    for (size_t off = 0; off < data.size(); off += chunk) {
        ULONG n = (ULONG)std::min(chunk, data.size() - off);
        if (BCryptHashData(h.hash, (PUCHAR)data.data() + off, n, 0) != 0) return false;
    }
    if (BCryptFinishHash(h.hash, digest, sizeof(digest), 0) != 0) return false;

    struct {
        BCRYPT_ECCKEY_BLOB hdr;
        unsigned char xy[64];
    } blob;
    blob.hdr.dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
    blob.hdr.cbKey = 32;
    memcpy(blob.xy, kUpdateKey, 64);
    if (BCryptOpenAlgorithmProvider(&h.ecdsa, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) != 0) return false;
    if (BCryptImportKeyPair(h.ecdsa, nullptr, BCRYPT_ECCPUBLIC_BLOB, &h.key, (PUCHAR)&blob, sizeof(blob), 0) != 0) return false;
    unsigned char s[64];
    memcpy(s, sig, 64);
    return BCryptVerifySignature(h.key, nullptr, digest, sizeof(digest), s, sizeof(s), 0) == 0;
}

std::string ReadNotes(const std::wstring& path) {
    std::string t;
    if (!ReadFileBytes(path, t)) return std::string();
    if (t.size() >= 3 && (unsigned char)t[0] == 0xEF && (unsigned char)t[1] == 0xBB && (unsigned char)t[2] == 0xBF) t.erase(0, 3);
    std::string out;
    for (char c : t)
        if (c != '\r') out += c;
    out = Trim(out);
    if (out.size() > 3000) out = out.substr(0, 3000) + "...";
    return out;
}

void Publish(UpdateInfo next) {
    std::lock_guard<std::mutex> lk(g_mx);
    next.justUpdatedFrom = g_fromVersion;
    next.lastTryFailed = g_triedAndFailed || (next.ready && next.version == g_failedVersion);
    next.whatsNew = g_info.whatsNew;
    bool changed = next.ready != g_info.ready || next.version != g_info.version || next.problem != g_info.problem || next.notes != g_info.notes;
    g_info = next;
    if (changed) RequestRedraw();
}

// Look at the updates folder (on the watcher thread, or once before the window opens).
void CheckFolder() {
    std::wstring dir = UpdatesDir();
    std::wstring exe = JoinPath(dir, kExeName), sigPath = exe + L".sig", notesPath = JoinPath(dir, L"notes.txt");
    Stamp se = StampOf(exe), ss = StampOf(sigPath), sn = StampOf(notesPath);
    {
        std::lock_guard<std::mutex> lk(g_mx);
        if (g_haveSeen && se == g_seenExe && ss == g_seenSig && sn == g_seenNotes) return;   // nothing new
    }
    auto remember = [&](bool yes) {
        std::lock_guard<std::mutex> lk(g_mx);
        g_haveSeen = yes;
        g_seenExe = se;
        g_seenSig = ss;
        g_seenNotes = sn;
    };
    UpdateInfo next;
    next.folder = U(dir);
    if (!se.exists) {
        remember(true);
        Publish(next);
        return;
    }
    // Still arriving? Check again in a moment before calling anything a problem.
    bool settled = SecondsSince(se.time) > 10 && (!ss.exists || SecondsSince(ss.time) > 10);
    Ver got, cur = ThisVersion();
    if (!ExeVersion(exe, &got)) {
        if (settled) next.problem = "The XXX-TOOLS.exe in the updates folder isn't a working copy of XXX-TOOLS, so it won't be installed.";
        remember(settled);
        Publish(next);
        return;
    }
    if (Cmp(got, cur) <= 0) {
        // Already installed (or older): tidy up. The notes of the version that's running are kept as "what's new".
        DeleteFileW(exe.c_str());
        DeleteFileW(sigPath.c_str());
        if (Cmp(got, cur) == 0 && sn.exists) {
            MoveFileExW(notesPath.c_str(), WhatsNewFile().c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED);
            std::lock_guard<std::mutex> lk(g_mx);
            g_info.whatsNew = ReadNotes(WhatsNewFile());
        } else {
            DeleteFileW(notesPath.c_str());
        }
        Log("Updates: removed version %s from the updates folder (this is %s)", VerText(got).c_str(), SP_APP_VERSION);
        remember(false);
        Publish(next);
        return;
    }
    unsigned char sig[64];
    if (!ss.exists || !ReadSig(sigPath, sig)) {
        if (settled) next.problem = "XXX-TOOLS " + VerText(got) + " is in the updates folder without its signature file, so it can't be checked and won't be installed.";
        remember(settled);
        Publish(next);
        return;
    }
    std::string data;
    if (!ReadFileBytes(exe, data) || !SignatureOk(data, sig)) {
        if (settled) next.problem = "XXX-TOOLS " + VerText(got) + " in the updates folder isn't signed with the XXX-TOOLS key, so it won't be installed.";
        remember(settled);
        Publish(next);
        return;
    }
    next.ready = true;
    next.version = VerText(got);
    next.notes = ReadNotes(notesPath);
    remember(true);
    {
        std::lock_guard<std::mutex> lk(g_mx);
        if (!g_failedVersion.empty() && g_failedVersion != next.version) {   // a different version came: try it normally
            g_failedVersion.clear();
            DeleteFileW(FailedMarker().c_str());
        }
        if (g_triedAndFailed && g_failedVersion.empty()) {   // remember that this one didn't work
            g_failedVersion = next.version;
            WriteFileBytes(FailedMarker(), next.version);
        }
    }
    Log("Updates: XXX-TOOLS %s is ready to install", next.version.c_str());
    Publish(next);
}

// XXX-TOOLS.old*.exe from the last update (deleting fails while an old Shaders helper still runs it: try again later).
void CleanOldCopies() {
    std::wstring dir = ParentDir(MyExe());
    for (auto& f : ListFiles(dir, L"XXX-TOOLS.old*.exe")) DeleteFileW(JoinPath(dir, f).c_str());
    for (auto& f : ListFiles(dir, L"XXX-TOOLS.failed*.exe")) DeleteFileW(JoinPath(dir, f).c_str());
}

std::wstring FreeName(const std::wstring& dir, const wchar_t* stem) {
    for (int i = 1; i < 100; i++) {
        wchar_t name[64];
        if (i == 1) swprintf(name, 64, L"%ls.exe", stem);
        else swprintf(name, 64, L"%ls%d.exe", stem, i);
        std::wstring p = JoinPath(dir, name);
        if (!FileExistsW(p) || DeleteFileW(p.c_str())) return p;
    }
    return JoinPath(dir, std::wstring(stem) + L"-" + std::to_wstring(GetTickCount64()) + L".exe");
}

bool Launch(const std::wstring& exe, const std::wstring& args) {
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    std::wstring dir = ParentDir(exe);
    for (DWORD flags : {(DWORD)CREATE_BREAKAWAY_FROM_JOB, (DWORD)0}) {   // don't get closed along with a task's job
        std::vector<wchar_t> buf(cmd.begin(), cmd.end());
        buf.push_back(0);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(exe.c_str(), buf.data(), nullptr, nullptr, FALSE, flags, nullptr, dir.c_str(), &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return true;
        }
    }
    return false;
}

// Checks the update again and saves it next to XXX-TOOLS.exe as XXX-TOOLS.new.exe.
bool Prepare(bool hidden, std::string* msg) {
    std::wstring dir = UpdatesDir(), exe = JoinPath(dir, kExeName);
    std::string data;
    unsigned char sig[64];
    if (!ReadFileBytes(exe, data)) { *msg = "There's no update waiting."; return false; }
    if (!ReadSig(exe + L".sig", sig) || !SignatureOk(data, sig)) { *msg = "The update isn't signed with the XXX-TOOLS key, so it won't be installed."; return false; }
    std::wstring newPath = JoinPath(ParentDir(MyExe()), L"XXX-TOOLS.new.exe");
    if (!WriteFileBytes(newPath, data)) {
        *msg = "Couldn't save the new version next to XXX-TOOLS.exe (error " + std::to_string(GetLastError()) + ").";
        return false;
    }
    Ver got;
    if (!ExeVersion(newPath, &got) || Cmp(got, ThisVersion()) <= 0) {   // check the very bytes that will run
        DeleteFileW(newPath.c_str());
        *msg = "The update isn't newer than this version.";
        return false;
    }
    g_pending.on = true;
    g_pending.hidden = hidden;
    g_pending.newPath = newPath;
    Log("Updates: installing XXX-TOOLS %s (this is %s)", VerText(got).c_str(), SP_APP_VERSION);
    return true;
}


// ------------------------------------------------------------------ online (GitHub)
std::mutex g_om;                    // guards the online status below
bool g_checking = false;
float g_dl = -1;
std::string g_dlVersion, g_online;
bool g_onlineOk = false;
double g_lastCheck = 0;
HANDLE g_checkNow = nullptr;
std::atomic<bool> g_onlineStarted{false};

bool OnlineSetUp() { return strstr(SP_UPDATE_REPO, "OWNER/") == nullptr; }

struct HttpResult {
    int status = 0;                 // HTTP status, 0 = couldn't connect
    std::string body;
    DWORD error = 0;
};

// HTTPS GET from github.com. Redirects (to GitHub's download servers) are followed by WinHTTP.
HttpResult HttpGet(const std::wstring& path, size_t maxBytes, const std::function<void(uint64_t, uint64_t)>& progress = nullptr) {
    struct H {
        HINTERNET s = nullptr, c = nullptr, r = nullptr;
        ~H() {
            if (r) WinHttpCloseHandle(r);
            if (c) WinHttpCloseHandle(c);
            if (s) WinHttpCloseHandle(s);
        }
    } h;
    HttpResult res;
    std::wstring agent = W(std::string("XXX-TOOLS/") + SP_APP_VERSION);
    h.s = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!h.s) h.s = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!h.s) { res.error = GetLastError(); return res; }
    WinHttpSetTimeouts(h.s, 15000, 15000, 15000, 30000);
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(h.s, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;   // older Windows 10 without TLS 1.3 in WinHTTP
        WinHttpSetOption(h.s, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }
    h.c = WinHttpConnect(h.s, L"github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!h.c) { res.error = GetLastError(); return res; }
    h.r = WinHttpOpenRequest(h.c, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                             WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH);
    if (!h.r) { res.error = GetLastError(); return res; }
    if (!WinHttpSendRequest(h.r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(h.r, nullptr)) {
        res.error = GetLastError();
        return res;
    }
    DWORD status = 0, len = sizeof(status);
    WinHttpQueryHeaders(h.r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &len,
                        WINHTTP_NO_HEADER_INDEX);
    res.status = (int)status;
    if (status != 200) return res;
    DWORD total = 0;
    len = sizeof(total);
    if (!WinHttpQueryHeaders(h.r, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &total, &len,
                             WINHTTP_NO_HEADER_INDEX))
        total = 0;
    if (total > maxBytes) { res.status = -1; return res; }
    if (total) res.body.reserve(total);
    char buf[64 * 1024];
    for (;;) {
        DWORD got = 0;
        if (!WinHttpReadData(h.r, buf, sizeof(buf), &got)) { res.error = GetLastError(); res.status = 0; return res; }
        if (!got) break;
        res.body.append(buf, got);
        if (res.body.size() > maxBytes) { res.status = -1; return res; }
        if (progress) progress(res.body.size(), total);
    }
    return res;
}

std::wstring RepoFilePath(const std::string& file) { return W(std::string("/") + SP_UPDATE_REPO + "/raw/main/update/" + file); }

// Asks GitHub for the newest version and downloads it into the updates folder if it's newer.
void CheckOnline() {
    {
        std::lock_guard<std::mutex> lk(g_om);
        if (g_checking) return;
        g_checking = true;
        g_dl = -1;
    }
    RequestRedraw();
    auto finish = [](const std::string& msg, bool ok) {
        {
            std::lock_guard<std::mutex> lk(g_om);
            g_checking = false;
            g_dl = -1;
            g_dlVersion.clear();
            g_online = msg;
            g_onlineOk = ok;
            g_lastCheck = UnixNow();
        }
        RequestRedraw();
    };
    if (!OnlineSetUp()) return finish("Online updates aren't set up in this copy.", false);
    auto noNet = [](const HttpResult& r) {
        return r.status == 0 ? std::string("Couldn't reach GitHub (no internet?). XXX-TOOLS tries again later.")
                             : Fmt("GitHub answered with an error (%d). XXX-TOOLS tries again later.", r.status);
    };
    HttpResult v = HttpGet(RepoFilePath("version.txt"), 256);
    if (v.status == 404) return finish("No versions have been published on GitHub yet.", true);
    if (v.status != 200) {
        Log("Updates: GitHub check failed (status %d, error %lu)", v.status, v.error);
        return finish(noNet(v), false);
    }
    Ver latest;
    if (!ParseVer(Trim(v.body), &latest)) return finish("GitHub's version file didn't make sense, so nothing was downloaded.", false);
    if (Cmp(latest, ThisVersion()) <= 0) return finish("You're up to date.", true);
    std::string lv = VerText(latest);

    // Already downloaded and waiting?
    std::wstring dir = UpdatesDir(), exe = JoinPath(dir, kExeName);
    Ver have;
    if (FileExistsW(exe) && ExeVersion(exe, &have) && Cmp(have, latest) >= 0) {
        CheckFolder();
        return finish("XXX-TOOLS " + VerText(have) + " is downloaded and waiting to install.", true);
    }
    {
        std::lock_guard<std::mutex> lk(g_om);
        g_dl = 0;
        g_dlVersion = lv;
    }
    RequestRedraw();
    std::string folder = lv + "/";   // VerText: digits and dots only
    HttpResult sig = HttpGet(RepoFilePath(folder + "XXX-TOOLS.exe.sig"), 4096);
    HttpResult notes = HttpGet(RepoFilePath(folder + "notes.txt"), 64 * 1024);   // optional
    double lastDraw = 0;
    HttpResult bin = HttpGet(RepoFilePath(folder + "XXX-TOOLS.exe"), 64u << 20, [&](uint64_t got, uint64_t total) {
        if (!total) return;
        {
            std::lock_guard<std::mutex> lk(g_om);
            g_dl = (float)((double)got / (double)total);
        }
        if (NowSeconds() - lastDraw > 0.1) {
            lastDraw = NowSeconds();
            RequestRedraw();
        }
    });
    if (sig.status != 200 || bin.status != 200) {
        Log("Updates: downloading %s failed (exe %d, sig %d, error %lu)", lv.c_str(), bin.status, sig.status, bin.error ? bin.error : sig.error);
        return finish(noNet(bin.status != 200 ? bin : sig), false);
    }
    unsigned char s[64];
    if (!ParseSig(sig.body, s) || !SignatureOk(bin.body, s)) {
        Log("Updates: the XXX-TOOLS %s download isn't signed with the XXX-TOOLS key: thrown away", lv.c_str());
        return finish("The XXX-TOOLS " + lv + " on GitHub isn't signed with the XXX-TOOLS key, so it was thrown away.", false);
    }
    // notes and signature first, the exe last (renamed into place), so the folder never holds a half-written exe
    std::wstring part = JoinPath(dir, L"download.part");
    bool saved = WriteFileBytes(JoinPath(dir, L"notes.txt"), notes.status == 200 ? notes.body : "XXX-TOOLS " + lv) &&
                 WriteFileBytes(exe + L".sig", sig.body) && WriteFileBytes(part, bin.body) &&
                 MoveFileExW(part.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING);
    if (!saved) {
        DeleteFileW(part.c_str());
        return finish("Couldn't save the new version (is the disk full?).", false);
    }
    Log("Updates: downloaded XXX-TOOLS %s from GitHub", lv.c_str());
    CheckFolder();
    finish("Downloaded XXX-TOOLS " + lv + ".", true);
}

void StartOnlineChecks() {
    if (g_onlineStarted.exchange(true)) return;
    g_checkNow = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::thread([] {
        DWORD wait = 20 * 1000;   // let XXX-TOOLS start up first
        for (;;) {
            bool asked = WaitForSingleObject(g_checkNow, wait) == WAIT_OBJECT_0;
            if (asked || CfgSnapshot().autoUpdate) CheckOnline();
            wait = 3 * 60 * 60 * 1000;   // then every 3 hours
        }
    }).detach();
}

} // namespace

// ================================================================== app side
UpdateInfo GetUpdateInfo() {
    UpdateInfo u;
    {
        std::lock_guard<std::mutex> lk(g_mx);
        u = g_info;
    }
    std::lock_guard<std::mutex> lk(g_om);
    u.onlineSetUp = OnlineSetUp();
    u.checking = g_checking;
    u.download = g_dl;
    u.downloading = g_dlVersion;
    u.online = g_online;
    u.onlineOk = g_onlineOk;
    u.lastCheck = g_lastCheck;
    u.page = std::string("github.com/") + SP_UPDATE_REPO;
    return u;
}

void CheckForUpdatesNow() {
    StartOnlineChecks();
    if (g_checkNow) SetEvent(g_checkNow);
}

void StartUpdateWatcher() {
    if (g_watching.exchange(true)) return;
    StartOnlineChecks();
    std::thread([] {
        for (int tick = 0;; tick++) {
            CheckFolder();
            if (tick < 30 || tick % 12 == 0) CleanOldCopies();   // often for the first few minutes, then once a minute
            Sleep(5000);
        }
    }).detach();
}

bool InstallUpdateNow(std::string* msg) {
    std::string m;
    if (g_pending.on) return true;
    if (!Prepare(internal::MainWindowHidden(), &m)) {
        if (msg) *msg = m;
        Log("Updates: %s", m.c_str());
        return false;
    }
    if (msg) *msg = "Installing...";
    QuitApp();
    return true;
}

void OpenUpdatesFolder() { OpenPath(U(UpdatesDir())); }

namespace internal {

void UpdateNoteStart(const std::string& updatedFrom) {
    std::string failed;
    if (ReadFileBytes(FailedMarker(), failed)) failed = Trim(failed);
    std::string whatsNew = ReadNotes(WhatsNewFile());
    std::lock_guard<std::mutex> lk(g_mx);
    g_failedVersion = failed;
    g_info.whatsNew = whatsNew;
    if (updatedFrom.empty()) return;
    g_fromVersion = updatedFrom;
    Ver from;
    if (ParseVer(updatedFrom, &from) && Cmp(from, ThisVersion()) >= 0) {
        g_triedAndFailed = true;   // started again as the same version: the new one couldn't be put in place
        Log("Updates: the update couldn't be installed, still on %s", SP_APP_VERSION);
    } else {
        Log("Updates: updated from %s to %s", updatedFrom.c_str(), SP_APP_VERSION);
        DeleteFileW(FailedMarker().c_str());
        g_failedVersion.clear();
    }
}

bool UpdateInstallAtStart(HANDLE* single, bool hidden) {
    // A copy left from an update that never finished (power cut?) is not used.
    std::wstring leftover = JoinPath(ParentDir(MyExe()), L"XXX-TOOLS.new.exe");
    if (FileExistsW(leftover)) DeleteFileW(leftover.c_str());
    if (!CfgSnapshot().autoUpdate || g_triedAndFailed) return false;
    CheckFolder();
    UpdateInfo u = GetUpdateInfo();
    if (!u.ready || u.lastTryFailed) return false;
    std::string msg;
    if (!Prepare(hidden, &msg)) {
        Log("Updates: %s", msg.c_str());
        return false;
    }
    return FinishPendingUpdate(single);
}

bool UpdateWantsIdleInstall() {
    if (g_pending.on || g_triedAndFailed || !CfgSnapshot().autoUpdate) return false;
    std::lock_guard<std::mutex> lk(g_mx);
    return g_info.ready && g_info.version != g_failedVersion;
}

bool FinishPendingUpdate(HANDLE* single) {
    if (!g_pending.on) return false;
    g_pending.on = false;
    std::wstring me = MyExe(), dir = ParentDir(me);
    std::wstring old = FreeName(dir, L"XXX-TOOLS.old");
    bool swapped = false;
    if (MoveFileExW(me.c_str(), old.c_str(), 0)) {
        if (MoveFileExW(g_pending.newPath.c_str(), me.c_str(), 0)) swapped = true;
        else {
            Log("Updates: couldn't put the new version in place (error %lu)", GetLastError());
            MoveFileExW(old.c_str(), me.c_str(), 0);
        }
    } else {
        Log("Updates: couldn't rename XXX-TOOLS.exe to make room (error %lu)", GetLastError());
    }
    if (!swapped) DeleteFileW(g_pending.newPath.c_str());
    if (single && *single) {   // let the new copy start as the only one
        CloseHandle(*single);
        *single = nullptr;
    }
    std::wstring args = L"--after-update " + W(SP_APP_VERSION) + (g_pending.hidden ? L" --minimized" : L"");
    if (Launch(me, args)) return true;
    DWORD err = GetLastError();
    if (swapped) {   // the new version won't start (blocked by antivirus?): put this version back and start it
        Log("Updates: the new version wouldn't start (error %lu), putting %s back", err, SP_APP_VERSION);
        std::wstring bad = FreeName(dir, L"XXX-TOOLS.failed");
        if (MoveFileExW(me.c_str(), bad.c_str(), 0) && MoveFileExW(old.c_str(), me.c_str(), 0)) Launch(me, args);
        else Launch(old, args);
    } else {
        Log("Updates: couldn't start XXX-TOOLS again (error %lu)", err);
    }
    return true;
}

} // namespace internal
} // namespace sp
