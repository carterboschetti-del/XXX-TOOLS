// XXX-TOOLS - updates without downloading.
//
// New versions are published in a GitHub repo (SP_UPDATE_REPO in common.h): update/version.txt says the newest
// version and update/<version>/ holds its files. XXX-TOOLS asks GitHub shortly after it starts and then every
// 3 hours, downloads a newer version and puts it in %APPDATA%\XXX-TOOLS\updates as
// three files: XXX-TOOLS.exe, XXX-TOOLS.exe.sig (its signature) and notes.txt (what's new). Files can also be
// put there by hand (or by Claude through the Claude desktop app).
// XXX-TOOLS checks the folder every few seconds, and installs the new version when it starts, or straight
// away while it's hidden in the tray and nothing is running, or when you click "Update now".
// It only installs a file that's newer and signed with the XXX-TOOLS update key, so nothing else
// dropped there or served from the internet can run as administrator.
#pragma once
#include <string>

namespace sp {

struct UpdateInfo {
    bool ready = false;              // a newer, correctly signed version is waiting
    std::string version;             // e.g. "2.2.0"
    std::string notes;               // what's new (from notes.txt)
    std::string problem;             // an update file is there but can't be used, in plain words
    std::string justUpdatedFrom;     // this run started right after updating from this version
    bool lastTryFailed = false;      // installing the waiting version didn't work last time
    std::string whatsNew;            // notes of the version that's running (kept after it was installed)
    std::string folder;              // the updates folder

    // ---- online (GitHub)
    bool onlineSetUp = false;        // this build knows where updates are published
    bool checking = false;           // asking GitHub right now
    float download = -1;             // 0-1 while a new version downloads, -1 otherwise
    std::string downloading;         // the version being downloaded
    std::string online;              // what the last check found, in plain words
    bool onlineOk = false;           // the last check worked and there was nothing new
    double lastCheck = 0;            // when GitHub was last asked (unix time), 0 = not yet
    std::string page;                // the web page new versions come from
};

UpdateInfo GetUpdateInfo();
void StartUpdateWatcher();                    // checks the folder now, then every 5 seconds; GitHub every 3 hours
void CheckForUpdatesNow();                    // ask GitHub right away (Settings > Updates > Check now)
bool InstallUpdateNow(std::string* msg);      // closes XXX-TOOLS and starts the new version
void OpenUpdatesFolder();

} // namespace sp
