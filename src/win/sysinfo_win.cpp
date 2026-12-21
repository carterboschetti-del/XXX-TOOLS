// Hardware/OS information (My PC page + Health Check).
#include "winutil.h"
#include "../core/system.h"
#include <wbemidl.h>
#include <oleauto.h>
#include <dxgi.h>
#include <winioctl.h>
#include <powrprof.h>
#include <ctime>
#include <thread>
#include <algorithm>
#include <functional>

namespace sp {

using namespace win;

// ------------------------------------------------------------------ WMI
namespace {
class Wmi {
public:
    ~Wmi() {
        if (svc_) svc_->Release();
        if (loc_) loc_->Release();
    }
    bool Open(const wchar_t* ns) {
        if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator, (LPVOID*)&loc_)))
            return false;
        BSTR bns = SysAllocString(ns);
        HRESULT hr = loc_->ConnectServer(bns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &svc_);
        SysFreeString(bns);
        if (FAILED(hr)) return false;
        CoSetProxyBlanket(svc_, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                          RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
        return true;
    }
    void Query(const wchar_t* wql, const std::function<void(IWbemClassObject*)>& fn) {
        if (!svc_) return;
        IEnumWbemClassObject* en = nullptr;
        BSTR lang = SysAllocString(L"WQL");
        BSTR q = SysAllocString(wql);
        HRESULT hr = svc_->ExecQuery(lang, q, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &en);
        SysFreeString(lang);
        SysFreeString(q);
        if (FAILED(hr) || !en) return;
        for (;;) {
            IWbemClassObject* obj = nullptr;
            ULONG got = 0;
            hr = en->Next(8000, 1, &obj, &got);
            if (FAILED(hr) || got == 0) break;
            fn(obj);
            obj->Release();
        }
        en->Release();
    }
    static std::wstring Str(IWbemClassObject* o, const wchar_t* prop) {
        VARIANT v;
        VariantInit(&v);
        std::wstring s;
        if (SUCCEEDED(o->Get(prop, 0, &v, nullptr, nullptr)) && v.vt == VT_BSTR && v.bstrVal) s = v.bstrVal;
        VariantClear(&v);
        return s;
    }
    static uint64_t Num(IWbemClassObject* o, const wchar_t* prop) {
        VARIANT v;
        VariantInit(&v);
        uint64_t r = 0;
        if (SUCCEEDED(o->Get(prop, 0, &v, nullptr, nullptr))) {
            switch (v.vt) {
            case VT_BSTR: if (v.bstrVal) r = _wcstoui64(v.bstrVal, nullptr, 10); break;
            case VT_I4: r = (uint64_t)(int64_t)v.lVal; break;
            case VT_UI4: r = v.ulVal; break;
            case VT_I2: r = (uint64_t)(int64_t)v.iVal; break;
            case VT_UI2: r = v.uiVal; break;
            case VT_UI1: r = v.bVal; break;
            case VT_I8: r = (uint64_t)v.llVal; break;
            case VT_UI8: r = v.ullVal; break;
            case VT_BOOL: r = v.boolVal ? 1 : 0; break;
            default: break;
            }
        }
        VariantClear(&v);
        return r;
    }
private:
    IWbemLocator* loc_ = nullptr;
    IWbemServices* svc_ = nullptr;
};

struct ComScope {
    bool ok;
    ComScope() { ok = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)); }
    ~ComScope() { if (ok) CoUninitialize(); }
};

// D3DKMT (gdi32) structures for the hardware-accelerated GPU scheduling caps.
typedef UINT KmtHandle;
struct KmtOpenFromLuid { LUID AdapterLuid; KmtHandle hAdapter; };
struct KmtQueryInfo { KmtHandle hAdapter; UINT Type; void* pData; UINT DataSize; };
struct KmtClose { KmtHandle hAdapter; };
typedef LONG(APIENTRY* PfnOpenFromLuid)(KmtOpenFromLuid*);
typedef LONG(APIENTRY* PfnQueryInfo)(const KmtQueryInfo*);
typedef LONG(APIENTRY* PfnClose)(const KmtClose*);
constexpr UINT KMTQAITYPE_WDDM_2_7_CAPS_ = 70;

struct ProcPowerInfo { ULONG Number, MaxMhz, CurrentMhz, MhzLimit, MaxIdleState, CurrentIdleState; };
} // namespace

static std::mutex g_siMutex;
static SysInfo g_si;
static std::atomic<bool> g_siScanning{false};

bool SysInfoScanning() { return g_siScanning.load(); }
SysInfo GetSysInfo() { std::lock_guard<std::mutex> lk(g_siMutex); return g_si; }

static void HagsCaps(const LUID& luid, int& supported, int& enabled) {
    supported = enabled = -1;
    HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
    if (!gdi) return;
    auto open = (PfnOpenFromLuid)(void*)GetProcAddress(gdi, "D3DKMTOpenAdapterFromLuid");
    auto query = (PfnQueryInfo)(void*)GetProcAddress(gdi, "D3DKMTQueryAdapterInfo");
    auto close = (PfnClose)(void*)GetProcAddress(gdi, "D3DKMTCloseAdapter");
    if (!open || !query || !close) return;
    KmtOpenFromLuid o{};
    o.AdapterLuid = luid;
    if (open(&o) != 0) return;
    UINT caps = 0;
    KmtQueryInfo q{o.hAdapter, KMTQAITYPE_WDDM_2_7_CAPS_, &caps, sizeof(caps)};
    if (query(&q) == 0) {
        supported = (caps & 1) ? 1 : 0;
        enabled = (caps & 2) ? 1 : 0;
    }
    KmtClose c{o.hAdapter};
    close(&c);
}

static int DaysSinceCimDate(const std::wstring& cim) {
    if (cim.size() < 8) return -1;
    struct tm t = {};
    t.tm_year = _wtoi(cim.substr(0, 4).c_str()) - 1900;
    t.tm_mon = _wtoi(cim.substr(4, 2).c_str()) - 1;
    t.tm_mday = _wtoi(cim.substr(6, 2).c_str());
    t.tm_hour = 12;
    time_t then = mktime(&t);
    if (then <= 0) return -1;
    return (int)((time(nullptr) - then) / 86400);
}

static void ParseVenDev(const std::wstring& pnp, uint32_t& ven, uint32_t& dev) {
    std::wstring u = pnp;
    for (auto& c : u) c = (wchar_t)towupper(c);
    size_t v = u.find(L"VEN_"), d = u.find(L"DEV_");
    ven = v != std::wstring::npos ? (uint32_t)wcstoul(u.substr(v + 4, 4).c_str(), nullptr, 16) : 0;
    dev = d != std::wstring::npos ? (uint32_t)wcstoul(u.substr(d + 4, 4).c_str(), nullptr, 16) : 0;
}

std::vector<MonitorInfo> QueryMonitors() {
    std::vector<MonitorInfo> out;
    UINT32 np = 0, nm = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) == ERROR_SUCCESS && np > 0) {
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(np);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(nm);
        if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths.data(), &nm, modes.data(), nullptr) == ERROR_SUCCESS) {
            for (UINT32 i = 0; i < np; i++) {
                DISPLAYCONFIG_SOURCE_DEVICE_NAME src{};
                src.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
                src.header.size = sizeof(src);
                src.header.adapterId = paths[i].sourceInfo.adapterId;
                src.header.id = paths[i].sourceInfo.id;
                if (DisplayConfigGetDeviceInfo(&src.header) != ERROR_SUCCESS) continue;
                DISPLAYCONFIG_TARGET_DEVICE_NAME tgt{};
                tgt.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
                tgt.header.size = sizeof(tgt);
                tgt.header.adapterId = paths[i].targetInfo.adapterId;
                tgt.header.id = paths[i].targetInfo.id;
                DisplayConfigGetDeviceInfo(&tgt.header);
                MonitorInfo m;
                m.gdiName = U(src.viewGdiDeviceName);
                m.friendlyName = U(tgt.monitorFriendlyDeviceName);
                if (m.friendlyName.empty()) {
                    auto tech = tgt.outputTechnology;
                    bool internal = tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL ||
                                    tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED ||
                                    tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED;
                    m.friendlyName = internal ? "Built-in screen" : "Monitor";
                }
                bool dup = false;
                for (auto& e : out) if (e.gdiName == m.gdiName) dup = true;
                if (!dup) out.push_back(m);
            }
        }
    }
    // Fall back to the GDI list if DisplayConfig is unavailable.
    if (out.empty()) {
        DISPLAY_DEVICEW dd{};
        dd.cb = sizeof(dd);
        for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); i++) {
            if (dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) {
                MonitorInfo m;
                m.gdiName = U(dd.DeviceName);
                m.friendlyName = "Monitor";
                out.push_back(m);
            }
            dd.cb = sizeof(dd);
        }
    }
    for (auto& m : out) {
        std::wstring gdi = W(m.gdiName);
        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        if (EnumDisplaySettingsExW(gdi.c_str(), ENUM_CURRENT_SETTINGS, &dm, 0)) {
            m.width = (int)dm.dmPelsWidth;
            m.height = (int)dm.dmPelsHeight;
            m.hz = (int)dm.dmDisplayFrequency;
        }
        int maxHz = m.hz;
        for (DWORD i = 0;; i++) {
            DEVMODEW md{};
            md.dmSize = sizeof(md);
            if (!EnumDisplaySettingsExW(gdi.c_str(), i, &md, 0)) break;
            if ((int)md.dmPelsWidth == m.width && (int)md.dmPelsHeight == m.height && !(md.dmDisplayFlags & DM_INTERLACED) &&
                md.dmBitsPerPel >= 24 && (int)md.dmDisplayFrequency > maxHz && md.dmDisplayFrequency < 1000)
                maxHz = (int)md.dmDisplayFrequency;
        }
        m.maxHz = maxHz;
        DISPLAY_DEVICEW dd{};
        dd.cb = sizeof(dd);
        for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); i++) {
            if (IEqualsW(dd.DeviceName, gdi)) {
                m.primary = (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) != 0;
                m.gpuName = U(dd.DeviceString);
            }
            dd.cb = sizeof(dd);
        }
    }
    return out;
}

static std::string BusName(int bus) {
    switch (bus) {
    case 17: return "NVMe";
    case 11: return "SATA";
    case 7: return "USB";
    case 3: return "ATA";
    case 10: return "SAS";
    case 8: return "RAID";
    case 12: return "SD card";
    case 16: return "Storage Spaces";
    default: return "";
    }
}

static void ScanDisks(SysInfo& si) {
    wchar_t winDir[MAX_PATH] = {};
    GetWindowsDirectoryW(winDir, MAX_PATH);
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; i++) {
        if (!(mask & (1u << i))) continue;
        wchar_t root[4] = {(wchar_t)(L'A' + i), L':', L'\\', 0};
        if (GetDriveTypeW(root) != DRIVE_FIXED) continue;
        DiskInfo d;
        d.letter = U(std::wstring(root, 2));
        ULARGE_INTEGER avail{}, total{}, totalFree{};
        if (GetDiskFreeSpaceExW(root, &avail, &total, &totalFree)) { d.total = total.QuadPart; d.free = totalFree.QuadPart; }
        wchar_t label[MAX_PATH + 1] = {};
        if (GetVolumeInformationW(root, label, MAX_PATH, nullptr, nullptr, nullptr, nullptr, 0)) d.label = U(label);
        d.system = towupper(winDir[0]) == (wchar_t)(L'A' + i);
        wchar_t dev[8] = {L'\\', L'\\', L'.', L'\\', (wchar_t)(L'A' + i), L':', 0};
        HANDLE h = CreateFileW(dev, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            STORAGE_PROPERTY_QUERY q{};
            q.PropertyId = StorageDeviceSeekPenaltyProperty;
            q.QueryType = PropertyStandardQuery;
            DEVICE_SEEK_PENALTY_DESCRIPTOR spd{};
            DWORD ret = 0;
            if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), &spd, sizeof(spd), &ret, nullptr) &&
                ret >= sizeof(spd))
                d.ssd = spd.IncursSeekPenalty ? 0 : 1;
            q.PropertyId = StorageDeviceProperty;
            std::vector<BYTE> buf(2048);
            if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), buf.data(), (DWORD)buf.size(), &ret, nullptr)) {
                auto* desc = (STORAGE_DEVICE_DESCRIPTOR*)buf.data();
                auto field = [&](DWORD off) -> std::string {
                    if (!off || off >= ret) return "";
                    return Trim(std::string((const char*)buf.data() + off));
                };
                std::string vendor = field(desc->VendorIdOffset), product = field(desc->ProductIdOffset);
                d.model = Trim(vendor.empty() ? product : vendor + " " + product);
                d.bus = BusName((int)desc->BusType);
                if (desc->BusType == 17) d.ssd = 1;   // NVMe is always solid state
            }
            CloseHandle(h);
        }
        si.disks.push_back(d);
    }
}

static void ScanGpus(SysInfo& si, Wmi& wmi, bool wmiOk) {
    IDXGIFactory1* factory = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory)) && factory) {
        IDXGIAdapter1* ad = nullptr;
        for (UINT i = 0; factory->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; i++) {
            DXGI_ADAPTER_DESC1 desc{};
            ad->GetDesc1(&desc);
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) { ad->Release(); continue; }
            GpuInfo g;
            g.name = U(desc.Description);
            g.vendorId = desc.VendorId;
            g.deviceId = desc.DeviceId;
            g.vramBytes = desc.DedicatedVideoMemory;
            g.sharedBytes = desc.SharedSystemMemory;
            if (desc.VendorId == 0x1414) g.basicDisplayDriver = true;
            if (desc.VendorId == 0x8086) g.integrated = !IContains(g.name, "Arc") || desc.DedicatedVideoMemory < (512ull << 20);
            else if (desc.VendorId == 0x1002) g.integrated = desc.DedicatedVideoMemory < (1ull << 30);
            else if (desc.VendorId == 0x5143) g.integrated = true;   // Qualcomm
            IDXGIOutput* out = nullptr;
            for (UINT o = 0; ad->EnumOutputs(o, &out) != DXGI_ERROR_NOT_FOUND; o++) {
                DXGI_OUTPUT_DESC od{};
                out->GetDesc(&od);
                if (od.AttachedToDesktop) {
                    g.outputs++;
                    MONITORINFO mi{};
                    mi.cbSize = sizeof(mi);
                    if (GetMonitorInfoW(od.Monitor, &mi) && (mi.dwFlags & MONITORINFOF_PRIMARY)) g.drivesMainScreen = true;
                }
                out->Release();
            }
            HagsCaps(desc.AdapterLuid, g.hagsSupported, g.hagsEnabled);
            // Skip duplicates (same GPU listed twice on some hybrid systems).
            bool dup = false;
            for (auto& e : si.gpus) if (e.vendorId == g.vendorId && e.deviceId == g.deviceId && e.name == g.name) dup = true;
            if (!dup) si.gpus.push_back(g);
            ad->Release();
        }
        factory->Release();
    }
    if (!wmiOk) return;
    wmi.Query(L"SELECT Name, PNPDeviceID, DriverVersion, DriverDate, ConfigManagerErrorCode FROM Win32_VideoController",
              [&](IWbemClassObject* o) {
                  std::wstring name = Wmi::Str(o, L"Name");
                  std::wstring pnp = Wmi::Str(o, L"PNPDeviceID");
                  uint32_t ven = 0, dev = 0;
                  ParseVenDev(pnp, ven, dev);
                  int err = (int)Wmi::Num(o, L"ConfigManagerErrorCode");
                  bool basic = IContains(U(name), "Basic Display");
                  GpuInfo* match = nullptr;
                  for (auto& g : si.gpus)
                      if ((g.vendorId == ven && g.deviceId == dev && ven) || (basic && g.basicDisplayDriver)) match = &g;
                  if (!match) {
                      if (pnp.rfind(L"PCI\\", 0) != 0 && !basic) return;   // virtual adapters (remote desktop etc.)
                      GpuInfo g;
                      g.name = U(name.empty() ? L"Unknown graphics device" : name);
                      g.vendorId = ven;
                      g.deviceId = dev;
                      si.gpus.push_back(g);
                      match = &si.gpus.back();
                  }
                  if (basic) {
                      match->basicDisplayDriver = true;
                      match->vendorId = ven ? ven : match->vendorId;
                      match->name = "Microsoft Basic Display Adapter (no driver)";
                  }
                  match->problemCode = err;
                  match->driverVersion = U(Wmi::Str(o, L"DriverVersion"));
                  std::wstring date = Wmi::Str(o, L"DriverDate");
                  if (date.size() >= 8) {
                      match->driverDate = U(date.substr(0, 4) + L"-" + date.substr(4, 2) + L"-" + date.substr(6, 2));
                      match->driverAgeDays = DaysSinceCimDate(date);
                  }
              });
}

static void ScanSysInfo() {
    ComScope com;
    SysInfo si;
    Wmi wmi;
    bool wmiOk = wmi.Open(L"ROOT\\CIMV2");

    // ---- CPU
    std::wstring cpuName;
    RegGetString(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString", cpuName);
    si.cpuName = Trim(U(cpuName));
    DWORD mhz = 0;
    if (RegGetDword(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"~MHz", mhz)) si.baseMhz = (int)mhz;
    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len);
    if (len) {
        std::vector<BYTE> buf(len);
        if (GetLogicalProcessorInformationEx(RelationProcessorCore, (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf.data(), &len)) {
            for (DWORD off = 0; off < len;) {
                auto* info = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)(buf.data() + off);
                if (info->Relationship == RelationProcessorCore) {
                    si.cores++;
                    for (WORD g = 0; g < info->Processor.GroupCount; g++) {
                        KAFFINITY m = info->Processor.GroupMask[g].Mask;
                        while (m) { si.threads += (int)(m & 1); m >>= 1; }
                    }
                }
                off += info->Size;
            }
        }
    }
    {
        typedef LONG(WINAPI * CnpiFn)(int, PVOID, ULONG, PVOID, ULONG);
        HMODULE pp = LoadLibraryW(L"powrprof.dll");
        auto cnpi = pp ? (CnpiFn)(void*)GetProcAddress(pp, "CallNtPowerInformation") : nullptr;
        if (cnpi && si.threads > 0) {
            std::vector<ProcPowerInfo> ppi((size_t)si.threads);
            if (cnpi(11 /*ProcessorInformation*/, nullptr, 0, ppi.data(), (ULONG)(ppi.size() * sizeof(ProcPowerInfo))) == 0)
                si.maxMhz = (int)ppi[0].MaxMhz;
        }
    }

    // ---- RAM
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    GlobalMemoryStatusEx(&ms);
    si.ramTotal = ms.ullTotalPhys;
    if (wmiOk) {
        wmi.Query(L"SELECT Capacity, Speed, ConfiguredClockSpeed, Manufacturer, PartNumber, DeviceLocator FROM Win32_PhysicalMemory",
                  [&](IWbemClassObject* o) {
                      RamStick s;
                      s.bytes = Wmi::Num(o, L"Capacity");
                      s.speedMhz = (int)Wmi::Num(o, L"Speed");
                      s.configuredMhz = (int)Wmi::Num(o, L"ConfiguredClockSpeed");
                      s.maker = Trim(U(Wmi::Str(o, L"Manufacturer")));
                      s.part = Trim(U(Wmi::Str(o, L"PartNumber")));
                      s.slot = Trim(U(Wmi::Str(o, L"DeviceLocator")));
                      if (s.bytes) si.sticks.push_back(s);
                  });
    }

    // ---- GPUs, monitors, disks
    ScanGpus(si, wmi, wmiOk);
    si.monitors = QueryMonitors();
    ScanDisks(si);

    // ---- OS
    const wchar_t* cv = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    std::wstring product, display;
    RegGetString(HKEY_LOCAL_MACHINE, cv, L"ProductName", product);
    RegGetString(HKEY_LOCAL_MACHINE, cv, L"DisplayVersion", display);
    DWORD ubr = 0;
    RegGetDword(HKEY_LOCAL_MACHINE, cv, L"UBR", ubr);
    si.osBuild = (int)BuildNumber();
    si.win11 = si.osBuild >= 22000;
    si.osName = U(product);
    if (si.win11) {
        size_t p = si.osName.find("Windows 10");
        if (p != std::string::npos) si.osName.replace(p, 10, "Windows 11");
    }
    si.osVersion = U(display) + Fmt(" (build %d.%u)", si.osBuild, (unsigned)ubr);

    // ---- Computer model, form factor
    int pcType = 0;
    if (wmiOk) {
        wmi.Query(L"SELECT Manufacturer, Model, PCSystemType FROM Win32_ComputerSystem", [&](IWbemClassObject* o) {
            si.maker = Trim(U(Wmi::Str(o, L"Manufacturer")));
            si.model = Trim(U(Wmi::Str(o, L"Model")));
            pcType = (int)Wmi::Num(o, L"PCSystemType");
        });
        wmi.Query(L"SELECT Manufacturer, Product FROM Win32_BaseBoard", [&](IWbemClassObject* o) {
            si.board = Trim(U(Wmi::Str(o, L"Manufacturer")) + " " + U(Wmi::Str(o, L"Product")));
        });
    }
    SYSTEM_POWER_STATUS ps{};
    if (GetSystemPowerStatus(&ps)) {
        si.hasBattery = ps.BatteryFlag != 128 && ps.BatteryFlag != 255;
        si.onBattery = si.hasBattery && ps.ACLineStatus == 0;
        si.batteryPct = ps.BatteryLifePercent <= 100 ? ps.BatteryLifePercent : -1;
    }
    si.laptop = pcType == 2 || si.hasBattery;
    SYSTEM_POWER_CAPABILITIES caps{};
    // AoAc ("always on, always connected" = modern standby) is byte 20 of the struct;
    // older SDK headers call it spare2[2].
    if (GetPwrCapabilities(&caps)) si.modernStandby = ((const BYTE*)&caps)[20] != 0;

    // ---- Page file
    std::wstring paging;
    if (RegGetString(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management",
                     L"PagingFiles", paging)) {
        bool any = false;
        for (wchar_t c : paging) if (c != 0 && c != L' ') { any = true; break; }
        si.pagefileDisabled = !any;
    }

    si.ready = true;
    {
        std::lock_guard<std::mutex> lk(g_siMutex);
        g_si = si;
    }
    Log("Hardware scan done: %s, %d GPU(s), %s RAM", si.cpuName.c_str(), (int)si.gpus.size(), FormatBytes(si.ramTotal).c_str());
}

void StartSysInfoScan() {
    bool expected = false;
    if (!g_siScanning.compare_exchange_strong(expected, true)) return;
    std::thread([] {
        ScanSysInfo();
        g_siScanning = false;
        RequestRedraw();
    }).detach();
}

// ------------------------------------------------------------------ Defender quick scan
static Job g_defenderJob;
Job& DefenderJob() { return g_defenderJob; }

void StartDefenderScan() {
    g_defenderJob.Start([](Job& job) {
        std::wstring exe = JoinPath(EnvVar(L"ProgramFiles"), L"Windows Defender\\MpCmdRun.exe");
        if (!FileExistsW(exe)) {
            job.SetStatus("Microsoft Defender's scanner wasn't found. Opening Windows Security instead.");
            OpenUrl("windowsdefender://threat");
            job.SetOk(false);
            return;
        }
        job.SetStatus("Scanning for malware (quick scan, a few minutes)...");
        Log("Started Microsoft Defender quick scan");
        RunResult r = RunHidden(L"\"" + exe + L"\" -Scan -ScanType 1", 30 * 60 * 1000);
        if (!r.started || r.timedOut) {
            job.SetStatus("The scan didn't finish. Open Windows Security to scan manually.");
            job.SetOk(false);
        } else if (r.exitCode == 0) {
            job.SetStatus("Scan finished: no threats found.");
        } else if (r.exitCode == 2) {
            job.SetStatus("Defender found threats! Open Windows Security > Protection history to review them.");
            job.SetOk(false);
            OpenUrl("windowsdefender://history");
        } else {
            job.SetStatus("Defender couldn't run (another antivirus may be in charge). Use your antivirus to scan.");
            job.SetOk(false);
        }
        Log("Defender scan finished with code %lu", (unsigned long)r.exitCode);
    });
}

} // namespace sp
