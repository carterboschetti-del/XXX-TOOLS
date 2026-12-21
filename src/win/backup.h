// Backup store: remembers the ORIGINAL value of everything XXX-TOOLS changes,
// so any group of changes (or all of them) can be undone later.
// Saved to %APPDATA%\XXX-TOOLS\backup.txt.
#pragma once
#include "winutil.h"

namespace sp {
namespace backup {

void Load();

// Registry writes that remember the original value the first time.
bool SetDword(const char* group, HKEY root, const std::wstring& sub, const std::wstring& name, DWORD v, REGSAM view = 0);
bool SetString(const char* group, HKEY root, const std::wstring& sub, const std::wstring& name, const std::wstring& v, REGSAM view = 0);
bool SetRaw(const char* group, HKEY root, const std::wstring& sub, const std::wstring& name, DWORD type,
            const BYTE* data, DWORD size, REGSAM view = 0);

// Restores every value saved under `group` (deletes values that did not exist before).
bool RestoreGroup(const char* group, std::vector<std::string>* log);
bool HasGroup(const char* group);
// Restores one saved value (whatever its group) and forgets it. Returns false if none was saved.
bool RestoreValue(HKEY root, const std::wstring& sub, const std::wstring& name, REGSAM view = 0);
std::vector<std::string> Groups();
int Count();

// Free-form saved values (power plan GUIDs, service start types, ...).
void SetExtra(const std::string& key, const std::string& value, bool onlyIfMissing = true);
bool GetExtra(const std::string& key, std::string& out);
void ClearExtra(const std::string& key);
std::vector<std::pair<std::string, std::string>> ExtrasWithPrefix(const std::string& prefix);

} // namespace backup
} // namespace sp
