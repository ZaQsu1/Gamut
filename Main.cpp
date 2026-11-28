// Gamut: changes screen colors only while a chosen game is in the foreground.
// No injection and no handles to the game process. Uses only window events,
// the system gamma ramp and (optionally) the GPU driver (NVIDIA or AMD) for saturation.

#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <d3d11.h>
#include <dxgi.h>

#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

static FILE* g_logFile = nullptr;

static void Log(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    OutputDebugStringA(buf);
    if (g_logFile) {
        fputs(buf, g_logFile);
        fflush(g_logFile);
    }
}

static void CopyStr(char* dst, size_t cap, const std::string& s) {
    snprintf(dst, cap, "%s", s.c_str());
}

static std::string ToUtf8(const wchar_t* w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return std::string();
    std::string s(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    return s;
}

static double Clamp(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static const int kCurvePts = 7;
static const float kCurveMax = 0.2f;

struct Curve {
    double ys[kCurvePts];
    double m[kCurvePts];

    void Prep(const float* offs) {
        const int n = kCurvePts;
        for (int i = 0; i < n; i++) {
            double off = Clamp(offs[i], -kCurveMax, kCurveMax);
            ys[i] = Clamp(static_cast<double>(i) / (n - 1) + off, 0.0, 1.0);
        }
        const double h = 1.0 / (n - 1);
        double d[kCurvePts - 1];
        for (int i = 0; i < n - 1; i++) d[i] = (ys[i + 1] - ys[i]) / h;
        m[0] = d[0];
        m[n - 1] = d[n - 2];
        for (int i = 1; i < n - 1; i++) {
            m[i] = (d[i - 1] * d[i] <= 0.0) ? 0.0 : 2.0 * d[i - 1] * d[i] / (d[i - 1] + d[i]);
        }
    }

    double At(double x) const {
        const int n = kCurvePts;
        const double h = 1.0 / (n - 1);
        if (x <= 0.0) return ys[0];
        if (x >= 1.0) return ys[n - 1];
        int k = static_cast<int>(x / h);
        if (k > n - 2) k = n - 2;
        double t = (x - k * h) / h;
        double t2 = t * t, t3 = t2 * t;
        double y = (2 * t3 - 3 * t2 + 1) * ys[k] + (t3 - 2 * t2 + t) * h * m[k] +
            (-2 * t3 + 3 * t2) * ys[k + 1] + (t3 - t2) * h * m[k + 1];
        return Clamp(y, 0.0, 1.0);
    }
};

static const int kNoVib = -1000;

struct Profile {
    char  name[64] = "";
    char  exe[128] = "";
    char  cls[128] = "";
    bool  enabled = true;
    float brightness = 0.0f;
    float contrast = 1.0f;
    float gamma = 1.0f;
    float temperature = 0.0f;
    float r = 1.0f, g = 1.0f, b = 1.0f;
    bool  useVibrance = false;
    int   vibrance = 50;
    float curve[kCurvePts] = {};
};

struct Preset {
    const char* name;
    float brightness, contrast, gamma, temperature;
    bool useVibrance;
    int vibrance;
};

static const Preset kPresets[] = {
    { "Neutral",                0.00f, 1.00f, 1.00f,  0.00f, false, 50 },
    { "Competitive (clarity)",  0.00f, 1.08f, 1.10f,  0.00f, true,  60 },
    { "Vivid",                  0.00f, 1.10f, 1.00f,  0.00f, true,  75 },
    { "Warm",                   0.00f, 1.00f, 1.00f,  0.35f, false, 50 },
    { "Cool",                   0.00f, 1.00f, 1.00f, -0.35f, false, 50 },
    { "Night",                 -0.05f, 0.95f, 1.00f,  0.50f, false, 50 },
};
static const int kPresetCount = static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0]));
static const int kPresetCompetitive = 1;

static void ApplyPreset(Profile& p, const Preset& s) {
    p.brightness = s.brightness;
    p.contrast = s.contrast;
    p.gamma = s.gamma;
    p.temperature = s.temperature;
    p.useVibrance = s.useVibrance;
    p.vibrance = s.vibrance;
    p.r = p.g = p.b = 1.0f;
    for (int i = 0; i < kCurvePts; i++) p.curve[i] = 0.0f;
}

struct KnownGame {
    const char* name;
    const char* exe;
    const char* cls;
};

static const KnownGame kKnownGames[] = {
    { "VALORANT",           "VALORANT-Win64-Shipping.exe",        "VALORANTUnrealWindow" },
    { "Counter Strike 2",   "cs2.exe",                            "" },
    { "Apex Legends",       "r5apex.exe",                         "" },
    { "Fortnite",           "FortniteClient-Win64-Shipping.exe",  "" },
    { "Overwatch 2",        "Overwatch.exe",                      "" },
    { "Rainbow Six Siege",  "RainbowSix.exe",                     "" },
    { "Rocket League",      "RocketLeague.exe",                   "" },
};
static const int kKnownCount = static_cast<int>(sizeof(kKnownGames) / sizeof(kKnownGames[0]));

static std::vector<Profile> g_profiles;
static bool g_ignoreSearch = true;
static bool g_livePreview = true;
static bool g_autoAdd = true;
static bool g_autostart = false;
static bool g_paused = false;

static std::wstring g_configPath;
static std::wstring g_backupPath;

static const char* ProfileLabel(const Profile& p) {
    if (p.name[0]) return p.name;
    if (p.exe[0]) return p.exe;
    return "(empty)";
}

static DWORD g_ownPid = 0;
static HWINEVENTHOOK g_hook = nullptr;
static WORD g_original[3][256];
static WORD g_target[3][256];
static bool g_active = false;
static volatile LONG g_shutdown = 0;

static int g_currentGame = -1;
static int g_selected = 0;
static std::string g_lastExe;
static std::string g_lastClass;
static bool g_settingsOpen = false;
static bool g_rampOk = true;
static DWORD g_rampError = 0;

static void InitPaths() {
    wchar_t buf[MAX_PATH] = L"";
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    std::wstring base = (n > 0 && n < MAX_PATH) ? std::wstring(buf) : std::wstring(L".");
    std::wstring dir = base + L"\\GameColors";
    CreateDirectoryW(dir.c_str(), nullptr);
    g_configPath = dir + L"\\config.ini";
    g_backupPath = dir + L"\\original_ramp.bin";
    g_logFile = _wfopen((dir + L"\\log.txt").c_str(), L"w");
}

static void SaveConfig() {
    std::string s;
    char line[160];
    s += std::string("ignore_search=") + (g_ignoreSearch ? "1" : "0") + "\n";
    s += std::string("live_preview=") + (g_livePreview ? "1" : "0") + "\n";
    s += std::string("auto_add=") + (g_autoAdd ? "1" : "0") + "\n";
    for (const Profile& p : g_profiles) {
        s += "\n[profile]\n";
        s += std::string("name=") + p.name + "\n";
        s += std::string("exe=") + p.exe + "\n";
        s += std::string("class=") + p.cls + "\n";
        s += std::string("enabled=") + (p.enabled ? "1" : "0") + "\n";
        snprintf(line, sizeof(line), "brightness=%.4f\n", p.brightness);      s += line;
        snprintf(line, sizeof(line), "contrast=%.4f\n", p.contrast);          s += line;
        snprintf(line, sizeof(line), "gamma=%.4f\n", p.gamma);                s += line;
        snprintf(line, sizeof(line), "temperature=%.4f\n", p.temperature);    s += line;
        snprintf(line, sizeof(line), "r=%.4f\n", p.r);                        s += line;
        snprintf(line, sizeof(line), "g=%.4f\n", p.g);                        s += line;
        snprintf(line, sizeof(line), "b=%.4f\n", p.b);                        s += line;
        snprintf(line, sizeof(line), "vibrance_on=%d\n", p.useVibrance ? 1 : 0); s += line;
        snprintf(line, sizeof(line), "vibrance=%d\n", p.vibrance);            s += line;
        snprintf(line, sizeof(line), "curve=%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f\n",
            p.curve[0], p.curve[1], p.curve[2], p.curve[3], p.curve[4], p.curve[5], p.curve[6]);
        s += line;
    }
    FILE* f = _wfopen(g_configPath.c_str(), L"wb");
    if (!f) return;
    fwrite(s.data(), 1, s.size(), f);
    fclose(f);
}

static bool LoadConfig() {
    FILE* f = _wfopen(g_configPath.c_str(), L"rb");
    if (!f) return false;
    std::string data;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) data.append(buf, n);
    fclose(f);

    g_profiles.clear();
    size_t cur = static_cast<size_t>(-1);
    size_t pos = 0;
    while (pos < data.size()) {
        size_t end = data.find('\n', pos);
        if (end == std::string::npos) end = data.size();
        std::string line = data.substr(pos, end - pos);
        pos = end + 1;
        while (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        if (line == "[profile]") {
            g_profiles.emplace_back();
            cur = g_profiles.size() - 1;
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq);
        std::string val = line.substr(eq + 1);

        if (cur == static_cast<size_t>(-1)) {
            if (key == "ignore_search") g_ignoreSearch = (val == "1");
            else if (key == "live_preview") g_livePreview = (val == "1");
            else if (key == "auto_add") g_autoAdd = (val == "1");
            continue;
        }
        Profile& p = g_profiles[cur];
        float v = static_cast<float>(atof(val.c_str()));
        if (key == "name") CopyStr(p.name, sizeof(p.name), val);
        else if (key == "exe") CopyStr(p.exe, sizeof(p.exe), val);
        else if (key == "class") CopyStr(p.cls, sizeof(p.cls), val);
        else if (key == "enabled") p.enabled = (val == "1");
        else if (key == "brightness") p.brightness = v;
        else if (key == "contrast") p.contrast = v;
        else if (key == "gamma") p.gamma = v;
        else if (key == "temperature") p.temperature = v;
        else if (key == "r") p.r = v;
        else if (key == "g") p.g = v;
        else if (key == "b") p.b = v;
        else if (key == "vibrance_on") p.useVibrance = (val == "1");
        else if (key == "vibrance") p.vibrance = atoi(val.c_str());
        else if (key == "curve") {
            sscanf(val.c_str(), "%f,%f,%f,%f,%f,%f,%f", &p.curve[0], &p.curve[1], &p.curve[2],
                &p.curve[3], &p.curve[4], &p.curve[5], &p.curve[6]);
        }
    }
    return true;
}

static void AddKnownProfile(const KnownGame& kg) {
    Profile p;
    CopyStr(p.name, sizeof(p.name), kg.name);
    CopyStr(p.exe, sizeof(p.exe), kg.exe);
    CopyStr(p.cls, sizeof(p.cls), kg.cls);
    ApplyPreset(p, kPresets[kPresetCompetitive]);
    g_profiles.push_back(p);
    SaveConfig();
    Log("[auto] added profile for %s\n", kg.name);
}

static const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* kRunValue = L"GameColors";

static bool IsAutostart() {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    LONG r = RegQueryValueExW(k, kRunValue, nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

static void SetAutostart(bool on) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    if (on) {
        wchar_t path[MAX_PATH] = L"";
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        std::wstring v = L"\"" + std::wstring(path) + L"\"";
        RegSetValueExW(k, kRunValue, 0, REG_SZ, reinterpret_cast<const BYTE*>(v.c_str()),
            static_cast<DWORD>((v.size() + 1) * sizeof(wchar_t)));
    }
    else {
        RegDeleteValueW(k, kRunValue);
    }
    RegCloseKey(k);
}

//   NVIDIA: the digital vibrance functions are NOT in the public NVAPI SDK. They are reached through
//           nvapi_QueryInterface with known function ids (the same approach other vibrance tools use).

enum GpuKind { GPU_NONE, GPU_NVIDIA, GPU_AMD };
static GpuKind g_gpu = GPU_NONE;
static int g_satMin = 0, g_satMax = 100, g_satDefault = 50;
static int g_origVibrance = kNoVib;
static bool g_vibActive = false;
static int g_vibTarget = 0;

struct NvDvcInfoEx {
    unsigned int version;
    int currentLevel;
    int minLevel;
    int maxLevel;
    int defaultLevel;
};

typedef void* (__cdecl* NvQueryInterfaceFn)(unsigned int id);
typedef int(__cdecl* NvInitializeFn)();
typedef int(__cdecl* NvEnumDisplayFn)(unsigned int index, void** handle);
typedef int(__cdecl* NvDvcFn)(void* handle, unsigned int outputId, NvDvcInfoEx* info);

static bool g_nvOk = false;
static NvDvcFn g_nvGet = nullptr;
static NvDvcFn g_nvSet = nullptr;
static void* g_nvDisplay = nullptr;

static bool NvGet(NvDvcInfoEx& info) {
    if (!g_nvOk) return false;
    memset(&info, 0, sizeof(info));
    info.version = static_cast<unsigned int>(sizeof(info)) | 0x10000u;
    return g_nvGet(g_nvDisplay, 0, &info) == 0;
}

static bool NvSetLevel(int level) {
    NvDvcInfoEx info;
    if (!NvGet(info)) return false;
    if (level < info.minLevel) level = info.minLevel;
    if (level > info.maxLevel) level = info.maxLevel;
    info.currentLevel = level;
    return g_nvSet(g_nvDisplay, 0, &info) == 0;
}

static bool NvInit() {
    HMODULE dll = LoadLibraryW(L"nvapi64.dll");
    if (!dll) return false;
    NvQueryInterfaceFn query = reinterpret_cast<NvQueryInterfaceFn>(GetProcAddress(dll, "nvapi_QueryInterface"));
    if (!query) return false;
    NvInitializeFn init = reinterpret_cast<NvInitializeFn>(query(0x0150E828));
    NvEnumDisplayFn enumDisplay = reinterpret_cast<NvEnumDisplayFn>(query(0x9ABDD40D));
    g_nvGet = reinterpret_cast<NvDvcFn>(query(0x0E45002D));
    g_nvSet = reinterpret_cast<NvDvcFn>(query(0x4A82C2B1));
    if (!init || !enumDisplay || !g_nvGet || !g_nvSet) return false;
    if (init() != 0) return false;
    if (enumDisplay(0, &g_nvDisplay) != 0 || !g_nvDisplay) return false;
    g_nvOk = true;
    NvDvcInfoEx info;
    if (!NvGet(info)) { g_nvOk = false; return false; }
    g_satMin = info.minLevel;
    g_satMax = info.maxLevel;
    g_satDefault = info.defaultLevel;
    return true;
}

struct AdlAdapterInfo {
    int iSize;
    int iAdapterIndex;
    char strUDID[256];
    int iBusNumber;
    int iDeviceNumber;
    int iFunctionNumber;
    int iVendorID;
    char strAdapterName[256];
    char strDisplayName[256];
    int iPresent;
    int iExist;
    char strDriverPath[256];
    char strDriverPathExt[256];
    char strPNPString[256];
    int iOSDisplayIndex;
};

struct AdlDisplayId {
    int iDisplayLogicalIndex;
    int iDisplayPhysicalIndex;
    int iDisplayLogicalAdapterIndex;
    int iDisplayPhysicalAdapterIndex;
};

struct AdlDisplayInfo {
    AdlDisplayId displayID;
    int iDisplayControllerIndex;
    char strDisplayName[256];
    char strDisplayManufacturerName[256];
    int iDisplayType;
    int iDisplayOutputType;
    int iDisplayConnector;
    int iDisplayInfoMask;
    int iDisplayInfoValue;
};

typedef void* (__stdcall* AdlMallocFn)(int);
typedef int (*AdlControlCreateFn)(AdlMallocFn, int);
typedef int (*AdlControlDestroyFn)();
typedef int (*AdlNumAdaptersFn)(int*);
typedef int (*AdlAdapterInfoFn)(AdlAdapterInfo*, int);
typedef int (*AdlDisplayInfoFn)(int, int*, AdlDisplayInfo**, int);
typedef int (*AdlColorGetFn)(int, int, int, int*, int*, int*, int*, int*);
typedef int (*AdlColorSetFn)(int, int, int, int);

static const int kAdlColorSaturation = (1 << 2);

static HMODULE g_adlDll = nullptr;
static AdlControlDestroyFn g_adlDestroy = nullptr;
static AdlColorGetFn g_adlColorGet = nullptr;
static AdlColorSetFn g_adlColorSet = nullptr;
static int g_adlAdapter = -1;
static int g_adlDisplay = -1;

static void* __stdcall AdlAlloc(int size) {
    return malloc(static_cast<size_t>(size));
}

static bool AmdInit() {
    g_adlDll = LoadLibraryW(L"atiadlxx.dll");
    if (!g_adlDll) return false;

    AdlControlCreateFn create = reinterpret_cast<AdlControlCreateFn>(GetProcAddress(g_adlDll, "ADL_Main_Control_Create"));
    g_adlDestroy = reinterpret_cast<AdlControlDestroyFn>(GetProcAddress(g_adlDll, "ADL_Main_Control_Destroy"));
    AdlNumAdaptersFn numAdapters = reinterpret_cast<AdlNumAdaptersFn>(GetProcAddress(g_adlDll, "ADL_Adapter_NumberOfAdapters_Get"));
    AdlAdapterInfoFn adapterInfo = reinterpret_cast<AdlAdapterInfoFn>(GetProcAddress(g_adlDll, "ADL_Adapter_AdapterInfo_Get"));
    AdlDisplayInfoFn displayInfo = reinterpret_cast<AdlDisplayInfoFn>(GetProcAddress(g_adlDll, "ADL_Display_DisplayInfo_Get"));
    g_adlColorGet = reinterpret_cast<AdlColorGetFn>(GetProcAddress(g_adlDll, "ADL_Display_Color_Get"));
    g_adlColorSet = reinterpret_cast<AdlColorSetFn>(GetProcAddress(g_adlDll, "ADL_Display_Color_Set"));
    if (!create || !g_adlDestroy || !numAdapters || !adapterInfo || !displayInfo || !g_adlColorGet || !g_adlColorSet)
        return false;
    if (create(AdlAlloc, 1) != 0) return false;

    bool found = false;
    int count = 0;
    if (numAdapters(&count) == 0 && count > 0) {
        AdlAdapterInfo* adapters = static_cast<AdlAdapterInfo*>(calloc(static_cast<size_t>(count), sizeof(AdlAdapterInfo)));
        if (adapters) {
            if (adapterInfo(adapters, static_cast<int>(sizeof(AdlAdapterInfo)) * count) == 0) {
                for (int i = 0; i < count && !found; i++) {
                    int adapterIdx = adapters[i].iAdapterIndex;
                    int displays = 0;
                    AdlDisplayInfo* info = nullptr;
                    if (displayInfo(adapterIdx, &displays, &info, 0) != 0 || !info) continue;
                    for (int j = 0; j < displays; j++) {
                        const int need = 0x1 | 0x2;
                        if ((info[j].iDisplayInfoValue & need) != need) continue;
                        if (info[j].displayID.iDisplayLogicalAdapterIndex != adapterIdx) continue;
                        int displayIdx = info[j].displayID.iDisplayLogicalIndex;
                        int cur = 0, def = 0, mn = 0, mx = 0, step = 0;
                        if (g_adlColorGet(adapterIdx, displayIdx, kAdlColorSaturation, &cur, &def, &mn, &mx, &step) == 0) {
                            g_adlAdapter = adapterIdx;
                            g_adlDisplay = displayIdx;
                            g_satMin = mn;
                            g_satMax = mx;
                            g_satDefault = def;
                            found = true;
                            break;
                        }
                    }
                    free(info);
                }
            }
            free(adapters);
        }
    }
    if (!found) { g_adlDestroy(); return false; }
    return true;
}

static bool SatAvailable() { return g_gpu != GPU_NONE; }

static const char* SatName() {
    if (g_gpu == GPU_NVIDIA) return "NVIDIA digital vibrance";
    if (g_gpu == GPU_AMD) return "AMD color saturation";
    return "not available";
}

static void SatInit() {
    if (NvInit()) {
        g_gpu = GPU_NVIDIA;
    }
    else if (AmdInit()) {
        g_gpu = GPU_AMD;
    }
    Log("[gpu] saturation backend: %s (range %d to %d, default %d)\n", SatName(), g_satMin, g_satMax, g_satDefault);
}

static void SatShutdown() {
    if (g_gpu == GPU_AMD && g_adlDestroy) g_adlDestroy();
}

static bool SatGet(int& level) {
    if (g_gpu == GPU_NVIDIA) {
        NvDvcInfoEx info;
        if (!NvGet(info)) return false;
        level = info.currentLevel;
        return true;
    }
    if (g_gpu == GPU_AMD) {
        int cur = 0, def = 0, mn = 0, mx = 0, step = 0;
        if (g_adlColorGet(g_adlAdapter, g_adlDisplay, kAdlColorSaturation, &cur, &def, &mn, &mx, &step) != 0) return false;
        level = cur;
        return true;
    }
    return false;
}

static bool SatSet(int level) {
    if (level < g_satMin) level = g_satMin;
    if (level > g_satMax) level = g_satMax;
    if (g_gpu == GPU_NVIDIA) return NvSetLevel(level);
    if (g_gpu == GPU_AMD) return g_adlColorSet(g_adlAdapter, g_adlDisplay, kAdlColorSaturation, level) == 0;
    return false;
}

static int LevelFromPercent(int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    return g_satMin + static_cast<int>(pct / 100.0 * (g_satMax - g_satMin) + 0.5);
}

// Device context of the primary display. Some drivers accept the gamma ramp calls only on a DC
// created for the display device itself, others only on the screen DC, so both are tried.
struct DisplayDc {
    HDC dc = nullptr;
    bool created = false;
    DisplayDc() {
        DISPLAY_DEVICEW dd{};
        dd.cb = sizeof(dd);
        for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); i++) {
            if (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) {
                dc = CreateDCW(L"DISPLAY", dd.DeviceName, nullptr, nullptr);
                created = (dc != nullptr);
                break;
            }
            dd.cb = sizeof(dd);
        }
    }
    ~DisplayDc() {
        if (dc && created) DeleteDC(dc);
    }
};

static bool GetRamp(WORD ramp[3][256]) {
    {
        DisplayDc d;
        if (d.dc && GetDeviceGammaRamp(d.dc, ramp)) return true;
        g_rampError = GetLastError();
    }
    HDC dc = GetDC(nullptr);
    BOOL ok = dc && GetDeviceGammaRamp(dc, ramp);
    if (!ok) g_rampError = GetLastError();
    if (dc) ReleaseDC(nullptr, dc);
    return ok != FALSE;
}

static bool SetRamp(WORD ramp[3][256]) {
    {
        DisplayDc d;
        if (d.dc && SetDeviceGammaRamp(d.dc, ramp)) return true;
        g_rampError = GetLastError();
    }
    HDC dc = GetDC(nullptr);
    BOOL ok = dc && SetDeviceGammaRamp(dc, ramp);
    if (!ok) g_rampError = GetLastError();
    if (dc) ReleaseDC(nullptr, dc);
    return ok != FALSE;
}

// Pipeline per channel: curve, contrast and brightness, gamma, temperature and channel gains.
static void BuildRamp(const Profile& src, WORD ramp[3][256]) {
    // Hard limits regardless of what is in the config file.
    const double brightness = Clamp(src.brightness, -0.2, 0.2);
    const double contrast = Clamp(src.contrast, 0.7, 1.3);
    const double gamma = Clamp(src.gamma, 0.6, 1.8);
    const double temp = Clamp(src.temperature, -1.0, 1.0);
    double gains[3] = { Clamp(src.r, 0.7, 1.0), Clamp(src.g, 0.7, 1.0), Clamp(src.b, 0.7, 1.0) };

    if (temp > 0.0) {
        gains[2] *= 1.0 - 0.30 * temp;
        gains[1] *= 1.0 - 0.10 * temp;
    }
    else if (temp < 0.0) {
        gains[0] *= 1.0 - 0.30 * (-temp);
        gains[1] *= 1.0 - 0.10 * (-temp);
    }

    Curve curve;
    curve.Prep(src.curve);

    for (int c = 0; c < 3; c++) {
        for (int i = 0; i < 256; i++) {
            double x = i / 255.0;
            x = curve.At(x);
            x = (x - 0.5) * contrast + 0.5 + brightness;
            x = Clamp(x, 0.0, 1.0);
            x = std::pow(x, 1.0 / gamma);
            x = Clamp(x * gains[c], 0.0, 1.0);
            ramp[c][i] = static_cast<WORD>(x * 65535.0 + 0.5);
        }
    }
}

// Backup file: original ramp (3 x 256 words) followed by the original vibrance level.
static bool SaveBackup(const std::wstring& path, const WORD ramp[3][256], int vib) {
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) return false;
    size_t n = fwrite(ramp, sizeof(WORD), 3 * 256, f);
    fwrite(&vib, sizeof(int), 1, f);
    fclose(f);
    return n == 3 * 256;
}

static bool LoadBackup(const std::wstring& path, WORD ramp[3][256], int& vib) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    size_t n = fread(ramp, sizeof(WORD), 3 * 256, f);
    vib = kNoVib;
    if (n == 3 * 256) {
        int v = kNoVib;
        if (fread(&v, sizeof(int), 1, f) == 1) vib = v;
    }
    fclose(f);
    return n == 3 * 256;
}

static int MaxRampDiff(const WORD a[3][256], const WORD b[3][256]) {
    int maxDiff = 0;
    for (int c = 0; c < 3; c++) {
        for (int i = 0; i < 256; i++) {
            int d = abs(static_cast<int>(a[c][i]) - static_cast<int>(b[c][i]));
            if (d > maxDiff) maxDiff = d;
        }
    }
    return maxDiff;
}

static void RestoreOriginal() {
    bool ok = g_rampOk ? SetRamp(g_original) : true;
    g_active = false;
    if (g_vibActive) {
        if (g_origVibrance != kNoVib) SatSet(g_origVibrance);
        g_vibActive = false;
    }
    Log("[restore] gamma ramp -> %s\n", ok ? "OK" : "ERROR");
}

static int EffectiveIndex() {
    if (g_settingsOpen && g_livePreview && g_selected >= 0 && g_selected < static_cast<int>(g_profiles.size()))
        return g_selected;
    if (g_paused) return -1;
    return g_currentGame;
}

static void Reconcile() {
    if (g_shutdown) return;
    int idx = EffectiveIndex();
    if (idx < 0 || idx >= static_cast<int>(g_profiles.size())) {
        if (g_active || g_vibActive) RestoreOriginal();
        return;
    }
    const Profile& p = g_profiles[static_cast<size_t>(idx)];

    if (g_rampOk) {
        WORD ramp[3][256];
        BuildRamp(p, ramp);
        if (!g_active || memcmp(ramp, g_target, sizeof(ramp)) != 0) {
            memcpy(g_target, ramp, sizeof(ramp));
            bool ok = SetRamp(g_target);
            g_active = ok;
            Log("[apply] profile %d, gamma ramp -> %s (error %lu)\n", idx, ok ? "OK" : "REJECTED", g_rampError);
        }
    }

    bool wantVib = SatAvailable() && p.useVibrance;
    int wantLevel = LevelFromPercent(p.vibrance);
    if (wantVib && (!g_vibActive || g_vibTarget != wantLevel)) {
        bool ok = SatSet(wantLevel);
        if (ok) { g_vibActive = true; g_vibTarget = wantLevel; }
        Log("[apply] saturation level %d -> %s\n", wantLevel, ok ? "OK" : "ERROR");
    }
    else if (!wantVib && g_vibActive) {
        if (g_origVibrance != kNoVib) SatSet(g_origVibrance);
        g_vibActive = false;
    }
}

static int FindProfile(const std::string& exe, const std::string& cls) {
    for (size_t i = 0; i < g_profiles.size(); i++) {
        const Profile& p = g_profiles[i];
        if (!p.enabled || p.exe[0] == '\0') continue;
        if (_stricmp(p.exe, exe.c_str()) != 0) continue;
        if (p.cls[0] != '\0' && strcmp(p.cls, cls.c_str()) != 0) continue;
        return static_cast<int>(i);
    }
    return -1;
}

static bool HasProfileFor(const std::string& exe, const std::string& cls) {
    for (const Profile& p : g_profiles) {
        if (p.exe[0] == '\0') continue;
        if (_stricmp(p.exe, exe.c_str()) != 0) continue;
        if (p.cls[0] != '\0' && strcmp(p.cls, cls.c_str()) != 0) continue;
        return true;
    }
    return false;
}

static const KnownGame* FindKnown(const std::string& exe, const std::string& cls) {
    for (int i = 0; i < kKnownCount; i++) {
        const KnownGame& kg = kKnownGames[i];
        if (_stricmp(kg.exe, exe.c_str()) != 0) continue;
        if (kg.cls[0] != '\0' && strcmp(kg.cls, cls.c_str()) != 0) continue;
        return &kg;
    }
    return nullptr;
}

static void Cleanup() {
    if (InterlockedExchange(&g_shutdown, 1) != 0) return;
    if (g_active || g_vibActive) RestoreOriginal();
    DeleteFileW(g_backupPath.c_str());
}

static void OnTimer() {
    if (g_shutdown) return;
    static int tick = 0;
    tick++;

    if (g_active) {
        WORD current[3][256];
        if (GetRamp(current) && MaxRampDiff(current, g_target) > 600) {
            bool ok = SetRamp(g_target);
            Log("[reapply] gamma ramp changed externally -> %s\n", ok ? "OK" : "REJECTED");
        }
    }
    if (g_vibActive && tick % 4 == 0) {
        int level = 0;
        if (SatGet(level) && level != g_vibTarget) {
            bool ok = SatSet(g_vibTarget);
            Log("[reapply] saturation changed externally -> %s\n", ok ? "OK" : "ERROR");
        }
    }
}

// Executable name from the system process list. Does not open a handle to the process.
static std::string ExeNameFromPid(DWORD pid) {
    std::string result = "?";
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return result;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snap, &entry)) {
        do {
            if (entry.th32ProcessID == pid) {
                result = ToUtf8(entry.szExeFile);
                break;
            }
        } while (Process32NextW(snap, &entry));
    }
    CloseHandle(snap);
    return result;
}

static bool IsTransient(const std::string& exe, const std::string& cls) {
    if (cls == "ForegroundStaging" || cls == "Shell_TrayWnd") return true;
    if (_stricmp(exe.c_str(), "Medal.exe") == 0) return true;
    if (g_ignoreSearch && (_stricmp(exe.c_str(), "SearchHost.exe") == 0 ||
        _stricmp(exe.c_str(), "StartMenuExperienceHost.exe") == 0)) return true;
    return false;
}

static void HandleForeground(HWND hwnd) {
    if (!hwnd || g_shutdown) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);  // PID only, no OpenProcess
    if (pid == g_ownPid) return;

    wchar_t clsW[256] = L"";
    GetClassNameW(hwnd, clsW, 256);
    std::string cls = ToUtf8(clsW);
    std::string exe = ExeNameFromPid(pid);

    bool transient = IsTransient(exe, cls);
    Log("[fg] %s | %s%s\n", exe.c_str(), cls.c_str(), transient ? " (ignored)" : "");
    if (transient) return;

    g_lastExe = exe;
    g_lastClass = cls;

    if (g_autoAdd && !HasProfileFor(exe, cls)) {
        if (const KnownGame* kg = FindKnown(exe, cls)) AddKnownProfile(*kg);
    }

    g_currentGame = FindProfile(exe, cls);
    Reconcile();
}

static void CALLBACK OnForeground(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG, LONG, DWORD, DWORD) {
    if (event == EVENT_SYSTEM_FOREGROUND) HandleForeground(hwnd);
}

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static IDXGISwapChain* g_swap = nullptr;
static ID3D11RenderTargetView* g_rtv = nullptr;

template <class T> static void SafeRelease(T*& p) {
    if (p) { p->Release(); p = nullptr; }
}

static void CreateRtv() {
    ID3D11Texture2D* bb = nullptr;
    g_swap->GetBuffer(0, IID_PPV_ARGS(&bb));
    if (bb) {
        g_dev->CreateRenderTargetView(bb, nullptr, &g_rtv);
        bb->Release();
    }
}

static bool CreateD3D(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    D3D_FEATURE_LEVEL levels[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    D3D_FEATURE_LEVEL got;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2,
        D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &got, &g_ctx);
    if (FAILED(hr)) {
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2,
            D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &got, &g_ctx);
    }
    if (FAILED(hr)) return false;
    CreateRtv();
    return true;
}

static void DestroyD3D() {
    SafeRelease(g_rtv);
    SafeRelease(g_swap);
    SafeRelease(g_ctx);
    SafeRelease(g_dev);
}

#define HEX(h) ImVec4(static_cast<float>(((h) >> 16) & 0xFF) / 255.0f, \
                      static_cast<float>(((h) >> 8) & 0xFF) / 255.0f, \
                      static_cast<float>((h) & 0xFF) / 255.0f, 1.0f)

namespace ui {
    static const ImVec4 bg = HEX(0x101113);
    static const ImVec4 sidebar = HEX(0x0C0D0F);
    static const ImVec4 card = HEX(0x16181B);
    static const ImVec4 cardBorder = HEX(0x25282C);
    static const ImVec4 control = HEX(0x1E2125);
    static const ImVec4 controlHover = HEX(0x282C31);
    static const ImVec4 text = HEX(0xE7E8EA);
    static const ImVec4 textDim = HEX(0x9BA0A7);
    static const ImVec4 textFaint = HEX(0x686D74);
    static const ImVec4 accent = HEX(0x86B7A3);
    static const ImVec4 accentHover = HEX(0x9AC6B3);
    static const ImVec4 onAccent = HEX(0x0D1411);
    static const ImVec4 warn = HEX(0xD6A85A);
    static const ImVec4 danger = HEX(0xC97B7B);
}

static const char* kAppName = "Gamut";

static void DrawGamutMark(ImDrawList* dl, ImVec2 p, float size, ImU32 col) {
    const float k = size / 256.0f;
    auto P = [&](float x, float y) { return ImVec2(p.x + x * k, p.y + y * k); };
    const float th = 24.0f * k;
    const float pi = 3.14159265f;
    dl->PathArcTo(P(128.0f, 128.0f), 96.0f * k, -pi * 0.25f, -pi * 2.0f, 64);
    dl->PathStroke(col, ImDrawFlags_None, th);
    dl->AddBezierCubic(P(110.0f, 164.0f), P(156.0f, 164.0f), P(156.0f, 128.0f), P(235.4f, 128.0f), col, th);
    dl->AddCircleFilled(P(110.0f, 164.0f), 24.0f * k, col, 24);
}

static float g_dpi = 1.0f;
static bool g_dpiDirty = false;
static ImFont* g_fontRegular = nullptr;
static ImFont* g_fontBold = nullptr;
static HWND g_settingsHwnd = nullptr;
static bool g_closeRequested = false;

static float S(float v) { return v * g_dpi; }
static ImU32 Col(const ImVec4& c) { return ImGui::ColorConvertFloat4ToU32(c); }
static ImVec4 WithAlpha(const ImVec4& c, float a) { return ImVec4(c.x, c.y, c.z, a); }

static void LoadFonts() {
    g_fontRegular = nullptr;
    g_fontBold = nullptr;
    wchar_t winDir[MAX_PATH] = L"";
    if (GetWindowsDirectoryW(winDir, MAX_PATH) == 0) return;
    std::wstring dir = std::wstring(winDir) + L"\\Fonts\\";
    std::wstring regular = dir + L"segoeui.ttf";
    std::wstring bold = dir + L"segoeuib.ttf";
    ImGuiIO& io = ImGui::GetIO();
    if (GetFileAttributesW(regular.c_str()) != INVALID_FILE_ATTRIBUTES)
        g_fontRegular = io.Fonts->AddFontFromFileTTF(ToUtf8(regular.c_str()).c_str(), 15.0f);
    if (GetFileAttributesW(bold.c_str()) != INVALID_FILE_ATTRIBUTES)
        g_fontBold = io.Fonts->AddFontFromFileTTF(ToUtf8(bold.c_str()).c_str(), 15.0f);
}

static void ApplyTheme() {
    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = ui::text;
    c[ImGuiCol_TextDisabled] = ui::textFaint;
    c[ImGuiCol_WindowBg] = ui::bg;
    c[ImGuiCol_ChildBg] = ui::card;
    c[ImGuiCol_PopupBg] = ui::card;
    c[ImGuiCol_Border] = ui::cardBorder;
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg] = ui::control;
    c[ImGuiCol_FrameBgHovered] = ui::controlHover;
    c[ImGuiCol_FrameBgActive] = ui::controlHover;
    c[ImGuiCol_Button] = ui::control;
    c[ImGuiCol_ButtonHovered] = ui::controlHover;
    c[ImGuiCol_ButtonActive] = ui::controlHover;
    c[ImGuiCol_Header] = ui::control;
    c[ImGuiCol_HeaderHovered] = ui::controlHover;
    c[ImGuiCol_HeaderActive] = ui::controlHover;
    c[ImGuiCol_SliderGrab] = ui::accent;
    c[ImGuiCol_SliderGrabActive] = ui::accentHover;
    c[ImGuiCol_CheckMark] = ui::accent;
    c[ImGuiCol_Separator] = ui::cardBorder;
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = WithAlpha(ui::textFaint, 0.45f);
    c[ImGuiCol_ScrollbarGrabHovered] = WithAlpha(ui::textFaint, 0.70f);
    c[ImGuiCol_ScrollbarGrabActive] = ui::textFaint;
    c[ImGuiCol_TextSelectedBg] = WithAlpha(ui::accent, 0.35f);

    st.WindowRounding = 0.0f;
    st.ChildRounding = 0.0f;
    st.FrameRounding = 0.0f;
    st.PopupRounding = 0.0f;
    st.GrabRounding = 0.0f;
    st.ScrollbarRounding = 0.0f;
    st.TabRounding = 0.0f;
    st.WindowBorderSize = 0.0f;
    st.ChildBorderSize = 1.0f;
    st.PopupBorderSize = 1.0f;
    st.FrameBorderSize = 1.0f;
    st.WindowPadding = ImVec2(16.0f, 16.0f);
    st.FramePadding = ImVec2(12.0f, 8.0f);
    st.ItemSpacing = ImVec2(10.0f, 12.0f);
    st.ItemInnerSpacing = ImVec2(8.0f, 6.0f);
    st.ScrollbarSize = 10.0f;
    st.GrabMinSize = 16.0f;
    st.ScaleAllSizes(g_dpi);

    st.FontSizeBase = 15.0f;
    st.FontScaleDpi = g_dpi;
}

static void TextWrappedColor(const ImVec4& col, const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

static void TextDim(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    TextWrappedColor(ui::textDim, buf);
}

static void TextFaint(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    TextWrappedColor(ui::textFaint, buf);
}

static void LabelSmall(const char* t) {
    ImGui::PushFont(g_fontBold, 11.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, ui::textFaint);
    ImGui::TextUnformatted(t);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

static void Heading(const char* t, float size) {
    ImGui::PushFont(g_fontBold, size);
    ImGui::TextUnformatted(t);
    ImGui::PopFont();
}

static bool ButtonPrimary(const char* label, ImVec2 size = ImVec2(0, 0)) {
    ImGui::PushStyleColor(ImGuiCol_Button, ui::accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ui::accentHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ui::accent);
    ImGui::PushStyleColor(ImGuiCol_Text, ui::onAccent);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(18.0f), S(9.0f)));
    bool r = ImGui::Button(label, size);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);
    return r;
}

static bool ButtonSecondary(const char* label, ImVec2 size = ImVec2(0, 0)) {
    ImGui::PushStyleColor(ImGuiCol_Button, ui::control);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ui::controlHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ui::controlHover);
    ImGui::PushStyleColor(ImGuiCol_Text, ui::text);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(16.0f), S(9.0f)));
    bool r = ImGui::Button(label, size);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);
    return r;
}

static bool ButtonGhost(const char* label, const ImVec4& color) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ui::control);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ui::controlHover);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(14.0f), S(8.0f)));
    bool r = ImGui::Button(label, ImVec2(0, 0));
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);
    return r;
}

static bool Toggle(const char* label, bool* v, bool enabled = true) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = S(18.0f), w = S(18.0f), gap = S(10.0f);
    ImVec2 ts = ImGui::CalcTextSize(label);
    float rowH = h > ts.y ? h : ts.y;
    ImGui::PushID(label);
    bool pressed = ImGui::InvisibleButton("##toggle", ImVec2(w + gap + ts.x, rowH)) && enabled;
    ImGui::PopID();
    if (pressed) *v = !*v;
    bool hovered = enabled && ImGui::IsItemHovered();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    float y0 = p.y + (rowH - h) * 0.5f;
    ImVec4 fill = hovered ? ui::controlHover : ui::control;
    ImVec4 edge = *v ? ui::accent : WithAlpha(ui::textFaint, 0.60f);
    float fade = enabled ? 1.0f : 0.4f;
    dl->AddRectFilled(ImVec2(p.x, y0), ImVec2(p.x + w, y0 + h), Col(WithAlpha(fill, fade)));
    dl->AddRect(ImVec2(p.x, y0), ImVec2(p.x + w, y0 + h), Col(WithAlpha(edge, fade)));
    if (*v) {
        const float in = S(4.0f);
        dl->AddRectFilled(ImVec2(p.x + in, y0 + in), ImVec2(p.x + w - in, y0 + h - in), Col(WithAlpha(ui::accent, fade)));
    }
    dl->AddText(ImVec2(p.x + w + gap, p.y + (rowH - ts.y) * 0.5f), Col(WithAlpha(ui::text, fade)), label);
    return pressed;
}

static void RowLabel(const char* label) {
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, ui::textDim);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    ImGui::SameLine(ImGui::GetCursorStartPos().x + S(172.0f));
    ImGui::SetNextItemWidth(-FLT_MIN);
}

static bool SliderRow(const char* label, float* v, float lo, float hi, const char* fmt) {
    RowLabel(label);
    std::string id = std::string("##") + label;
    return ImGui::SliderFloat(id.c_str(), v, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp);
}

static bool SliderRowInt(const char* label, int* v, int lo, int hi, const char* fmt) {
    RowLabel(label);
    std::string id = std::string("##") + label;
    return ImGui::SliderInt(id.c_str(), v, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp);
}

static bool InputRow(const char* label, char* buf, size_t cap) {
    RowLabel(label);
    std::string id = std::string("##") + label;
    return ImGui::InputText(id.c_str(), buf, cap);
}

static bool CardBegin(const char* id) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(24.0f), S(22.0f)));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::card);
    ImGui::PushStyleColor(ImGuiCol_Border, ui::cardBorder);
    bool open = ImGui::BeginChild(id, ImVec2(0, 0),
        ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
    return open;
}

static void CardEnd() {
    ImGui::EndChild();
    ImGui::Dummy(ImVec2(0, S(8.0f)));
}

static void SectionHeader(const char* label, const char* title, const char* desc) {
    LabelSmall(label);
    ImGui::Dummy(ImVec2(0, S(2.0f)));
    Heading(title, 20.0f);
    if (desc && desc[0]) TextWrappedColor(ui::textDim, desc);
    ImGui::Dummy(ImVec2(0, S(6.0f)));
}

static bool CurveEditor(float* offs, ImVec2 size) {
    bool changed = false;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##curve", size);
    ImVec2 p1(p0.x + size.x, p0.y + size.y);
    const int n = kCurvePts;
    const float pad = S(16.0f);
    ImVec2 q0(p0.x + pad, p0.y + pad), q1(p1.x - pad, p1.y - pad);
    const float qw = q1.x - q0.x, qh = q1.y - q0.y;

    static int drag = -1;
    ImVec2 mouse = ImGui::GetIO().MousePos;
    int nearest = 0;
    {
        float mx = (mouse.x - q0.x) / qw;
        float bestD = 1e9f;
        for (int i = 0; i < n; i++) {
            float d = std::fabs(mx - static_cast<float>(i) / (n - 1));
            if (d < bestD) { bestD = d; nearest = i; }
        }
    }
    if (ImGui::IsItemActivated()) drag = nearest;
    if (drag >= 0 && ImGui::IsItemActive()) {
        float y = 1.0f - (mouse.y - q0.y) / qh;
        float x = static_cast<float>(drag) / (n - 1);
        float off = y - x;
        if (off < -kCurveMax) off = -kCurveMax;
        if (off > kCurveMax) off = kCurveMax;
        if (offs[drag] != off) { offs[drag] = off; changed = true; }
    }
    if (!ImGui::IsItemActive()) drag = -1;
    const int hot = drag >= 0 ? drag : (ImGui::IsItemHovered() ? nearest : -1);

    dl->AddRectFilled(p0, p1, Col(ui::control));
    for (int k = 0; k <= 4; k++) {
        float gx = q0.x + qw * k / 4.0f;
        float gy = q0.y + qh * k / 4.0f;
        ImU32 gc = Col(WithAlpha(ui::textFaint, 0.22f));
        dl->AddLine(ImVec2(gx, q0.y), ImVec2(gx, q1.y), gc);
        dl->AddLine(ImVec2(q0.x, gy), ImVec2(q1.x, gy), gc);
    }
    dl->AddLine(ImVec2(q0.x, q1.y), ImVec2(q1.x, q0.y), Col(WithAlpha(ui::textFaint, 0.55f)), S(1.0f));

    Curve curve;
    curve.Prep(offs);
    ImVec2 prev(0, 0);
    for (int s = 0; s <= 64; s++) {
        double x = s / 64.0;
        double y = curve.At(x);
        ImVec2 pt(q0.x + static_cast<float>(x) * qw, q1.y - static_cast<float>(y) * qh);
        if (s > 0) dl->AddLine(prev, pt, Col(ui::accent), S(2.5f));
        prev = pt;
    }
    for (int i = 0; i < n; i++) {
        float x = static_cast<float>(i) / (n - 1);
        float y = x + offs[i];
        if (y < 0.0f) y = 0.0f;
        if (y > 1.0f) y = 1.0f;
        ImVec2 c(q0.x + x * qw, q1.y - y * qh);
        if (i == hot) {
            const float ho = S(8.0f), hi = S(5.0f);
            dl->AddRectFilled(ImVec2(c.x - ho, c.y - ho), ImVec2(c.x + ho, c.y + ho), Col(WithAlpha(ui::accent, 0.25f)));
            dl->AddRectFilled(ImVec2(c.x - hi, c.y - hi), ImVec2(c.x + hi, c.y + hi), Col(ui::accent));
        }
        else {
            const float lo = S(4.0f);
            dl->AddRectFilled(ImVec2(c.x - lo, c.y - lo), ImVec2(c.x + lo, c.y + lo), Col(ui::text));
        }
    }
    dl->AddRect(p0, p1, Col(ui::cardBorder));
    return changed;
}

static void TestStrip() {
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = S(18.0f), gap = S(6.0f);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(w, h * 2.0f + gap));
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const int steps = 16;
    const float cw = w / steps;
    for (int i = 0; i < steps; i++) {
        int v = i * 255 / (steps - 1);
        dl->AddRectFilled(ImVec2(p.x + i * cw, p.y), ImVec2(p.x + (i + 1) * cw, p.y + h),
            IM_COL32(v, v, v, 255));
    }
    static const ImU32 swatch[8] = {
        IM_COL32(220, 60, 60, 255),  IM_COL32(230, 140, 50, 255), IM_COL32(230, 200, 60, 255), IM_COL32(70, 190, 100, 255),
        IM_COL32(60, 190, 200, 255), IM_COL32(70, 110, 225, 255), IM_COL32(150, 90, 210, 255), IM_COL32(215, 85, 160, 255)
    };
    const int sc = 8;
    const float sw = w / sc;
    for (int i = 0; i < sc; i++) {
        dl->AddRectFilled(ImVec2(p.x + i * sw, p.y + h + gap), ImVec2(p.x + (i + 1) * sw, p.y + 2.0f * h + gap),
            swatch[i]);
    }
}

static void AddProfileFromLast() {
    Profile p;
    CopyStr(p.exe, sizeof(p.exe), g_lastExe.empty() ? std::string("game.exe") : g_lastExe);
    CopyStr(p.cls, sizeof(p.cls), g_lastClass);
    CopyStr(p.name, sizeof(p.name), g_lastExe.empty() ? std::string("New game") : g_lastExe);
    g_profiles.push_back(p);
    g_selected = static_cast<int>(g_profiles.size()) - 1;
}

static bool DrawUi() {
    bool dirty = false;
    int deleteIdx = -1;
    ImGuiIO& io = ImGui::GetIO();

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("##root", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);

    int count = static_cast<int>(g_profiles.size());
    if (count > 0 && g_selected >= count) g_selected = count - 1;
    if (count > 0 && g_selected < 0) g_selected = 0;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::sidebar);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(18.0f), S(24.0f)));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
    ImGui::BeginChild("sidebar", ImVec2(S(260.0f), 0), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor();

    {
        const float logo = S(28.0f);
        const float y0 = ImGui::GetCursorPosY();
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        DrawGamutMark(dl, p, logo, Col(ui::accent));
        ImGui::Dummy(ImVec2(logo, logo));
        ImGui::SameLine(0, S(10.0f));
        ImGui::SetCursorPosY(y0 + S(3.0f));
        Heading(kAppName, 17.0f);
        ImGui::SetCursorPosY(y0 + logo + S(32.0f));
    }

    LabelSmall("GAMES");
    ImGui::Dummy(ImVec2(0, S(2.0f)));

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(S(8.0f), S(4.0f)));
    const float rowW = ImGui::GetContentRegionAvail().x;
    for (int i = 0; i < count; i++) {
        ImGui::PushID(i);
        const Profile& pr = g_profiles[static_cast<size_t>(i)];
        const ImVec2 size(rowW, S(38.0f));
        bool pressed = ImGui::InvisibleButton("##row", size);
        bool hovered = ImGui::IsItemHovered();
        bool selected = (g_selected == i);
        ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (selected || hovered)
            dl->AddRectFilled(mn, mx, Col(selected ? ui::control : WithAlpha(ui::control, 0.55f)));

        const char* label = ProfileLabel(pr);
        ImVec4 tc = pr.enabled ? (selected ? ui::text : ui::textDim) : ui::textFaint;
        ImVec2 ts = ImGui::CalcTextSize(label);
        dl->PushClipRect(ImVec2(mn.x, mn.y), ImVec2(mx.x - S(30.0f), mx.y), true);
        dl->AddText(ImVec2(mn.x + S(14.0f), mn.y + (size.y - ts.y) * 0.5f), Col(tc), label);
        dl->PopClipRect();
        if (!g_paused && g_currentGame == i)
        {
            const ImVec2 dc(mx.x - S(16.0f), mn.y + size.y * 0.5f);
            const float dr = S(3.5f);
            dl->AddRectFilled(ImVec2(dc.x - dr, dc.y - dr), ImVec2(dc.x + dr, dc.y + dr), Col(ui::accent));
        }
        if (pressed) { g_selected = i; dirty = true; }
        ImGui::PopID();
    }
    ImGui::PopStyleVar();

    ImGui::Dummy(ImVec2(0, S(10.0f)));
    if (ButtonSecondary("Add game", ImVec2(rowW, 0))) {
        AddProfileFromLast();
        dirty = true;
    }
    ImGui::Dummy(ImVec2(0, S(14.0f)));
    TextFaint("Right click the tray icon to pause or exit.");
    ImGui::EndChild();

    ImGui::SameLine(0, 0);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(48.0f), S(40.0f)));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
    ImGui::BeginChild("main", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();

    const float avail = ImGui::GetContentRegionAvail().x;
    const float colW = avail < S(800.0f) ? avail : S(800.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
    ImGui::BeginChild("column", ImVec2(colW, 0), ImGuiChildFlags_None, ImGuiWindowFlags_None);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();

    count = static_cast<int>(g_profiles.size());
    if (count == 0 || g_selected < 0 || g_selected >= count) {
        ImGui::Dummy(ImVec2(0, S(70.0f)));
        Heading("Colors that follow", 34.0f);
        Heading("your game.", 34.0f);
        ImGui::Dummy(ImVec2(0, S(4.0f)));
        TextDim("Add a game and pick a preset. The profile switches on when the game comes to the front and off again when you leave.");
        ImGui::Dummy(ImVec2(0, S(14.0f)));
        if (ButtonPrimary("Add game")) {
            AddProfileFromLast();
            dirty = true;
        }
    }
    else {
        Profile& p = g_profiles[static_cast<size_t>(g_selected)];
        const bool active = !g_paused && g_currentGame == g_selected;

        LabelSmall("PROFILE");
        ImGui::Dummy(ImVec2(0, S(2.0f)));
        const float saveW = S(92.0f);
        Heading(ProfileLabel(p), 30.0f);
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - saveW);
        if (ButtonPrimary("Save", ImVec2(saveW, 0))) SaveConfig();

        if (g_paused) {
            ImGui::TextColored(ui::warn, "Paused from the tray menu");
        }
        else if (active) {
            ImGui::TextColored(ui::accent, "Active now");
        }
        else {
            ImGui::PushStyleColor(ImGuiCol_Text, ui::textDim);
            ImGui::TextUnformatted("Waiting for this game to come to the front");
            ImGui::PopStyleColor();
        }
        ImGui::Dummy(ImVec2(0, S(18.0f)));

        if (!g_rampOk) {
            if (CardBegin("limited")) {
                SectionHeader("NOTICE", "Limited mode",
                    "This system does not allow reading the gamma ramp, so brightness, contrast, gamma, "
                    "temperature and the curve are off. Saturation can still work.");
                TextFaint("Windows error code %lu", g_rampError);
            }
            CardEnd();
        }

        if (CardBegin("match")) {
            SectionHeader("MATCH", "Game detection", "The profile switches on when this window is in front.");
            if (InputRow("Name", p.name, sizeof(p.name))) dirty = true;
            if (InputRow("Executable", p.exe, sizeof(p.exe))) dirty = true;
            if (InputRow("Window class", p.cls, sizeof(p.cls))) dirty = true;
            if (Toggle("Enabled", &p.enabled)) dirty = true;
            ImGui::Dummy(ImVec2(0, S(2.0f)));
            if (ButtonSecondary("Use last active window")) {
                CopyStr(p.exe, sizeof(p.exe), g_lastExe);
                CopyStr(p.cls, sizeof(p.cls), g_lastClass);
                if (!p.name[0]) CopyStr(p.name, sizeof(p.name), g_lastExe);
                dirty = true;
            }
            ImGui::SameLine(0, S(14.0f));
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(ui::textFaint, "%s | %s", g_lastExe.c_str(), g_lastClass.c_str());
        }
        CardEnd();

        if (CardBegin("image")) {
            SectionHeader("LOOK", "Image", "Applied to the whole screen while this game is in front.");
            RowLabel("Preset");
            if (ImGui::BeginCombo("##preset", "Apply a preset")) {
                for (int i = 0; i < kPresetCount; i++) {
                    if (ImGui::Selectable(kPresets[i].name)) {
                        ApplyPreset(p, kPresets[i]);
                        dirty = true;
                    }
                }
                ImGui::EndCombo();
            }
            if (SliderRow("Brightness", &p.brightness, -0.2f, 0.2f, "%.3f")) dirty = true;
            if (SliderRow("Contrast", &p.contrast, 0.7f, 1.3f, "%.3f")) dirty = true;
            if (SliderRow("Gamma", &p.gamma, 0.6f, 1.8f, "%.3f")) dirty = true;
            if (SliderRow("Temperature", &p.temperature, -1.0f, 1.0f, "%.2f")) dirty = true;
            ImGui::Dummy(ImVec2(0, S(4.0f)));
            TestStrip();
            ImGui::Dummy(ImVec2(0, S(2.0f)));
            TextFaint("Turn on live preview in General to see changes on this strip.");
            ImGui::Dummy(ImVec2(0, S(2.0f)));
            if (ButtonGhost("Reset values", ui::textDim)) {
                ApplyPreset(p, kPresets[0]);
                dirty = true;
            }
        }
        CardEnd();

        if (CardBegin("saturation")) {
            const bool sat = SatAvailable();
            SectionHeader("COLOR", "Saturation",
                sat ? "A driver setting, like digital vibrance on NVIDIA or color saturation on AMD."
                : "Not available. This needs an NVIDIA or AMD driver.");
            if (Toggle("Control saturation", &p.useVibrance, sat)) dirty = true;
            ImGui::Dummy(ImVec2(0, S(2.0f)));
            ImGui::BeginDisabled(!sat || !p.useVibrance);
            if (SliderRowInt("Level", &p.vibrance, 0, 100, "%d%%")) dirty = true;
            ImGui::EndDisabled();
            if (sat) {
                TextFaint("%s. 50 percent is the driver default. Driver value %d (range %d to %d, default %d).",
                    SatName(), LevelFromPercent(p.vibrance), g_satMin, g_satMax, g_satDefault);
            }
        }
        CardEnd();

        if (CardBegin("curve")) {
            SectionHeader("TONE", "Curve", "Shape how dark and bright areas are mapped.");
            if (CurveEditor(p.curve, ImVec2(S(300.0f), S(220.0f)))) dirty = true;
            ImGui::SameLine(0, S(24.0f));
            ImGui::BeginGroup();
            TextDim("Drag a point up or down. Points stay inside a safe range.");
            ImGui::Dummy(ImVec2(0, S(6.0f)));
            if (ButtonSecondary("Reset curve")) {
                for (int i = 0; i < kCurvePts; i++) p.curve[i] = 0.0f;
                dirty = true;
            }
            ImGui::EndGroup();
        }
        CardEnd();

        if (CardBegin("advanced")) {
            static bool showGains = false;
            SectionHeader("ADVANCED", "Channel gains", "Fine tune red, green and blue separately.");
            if (!showGains) {
                if (ButtonSecondary("Show channel gains")) showGains = true;
            }
            else {
                if (SliderRow("Red", &p.r, 0.7f, 1.0f, "%.3f")) dirty = true;
                if (SliderRow("Green", &p.g, 0.7f, 1.0f, "%.3f")) dirty = true;
                if (SliderRow("Blue", &p.b, 0.7f, 1.0f, "%.3f")) dirty = true;
                if (ButtonGhost("Hide", ui::textDim)) showGains = false;
            }
        }
        CardEnd();

        if (CardBegin("general")) {
            SectionHeader("GENERAL", "App settings", "These apply to every game.");
            if (Toggle("Live preview while this window is open", &g_livePreview)) dirty = true;
            ImGui::Dummy(ImVec2(0, S(2.0f)));
            Toggle("Ignore Start menu and search", &g_ignoreSearch);
            ImGui::Dummy(ImVec2(0, S(2.0f)));
            Toggle("Add known games automatically", &g_autoAdd);
            ImGui::Dummy(ImVec2(0, S(2.0f)));
            if (Toggle("Start with Windows", &g_autostart)) SetAutostart(g_autostart);
            ImGui::Dummy(ImVec2(0, S(2.0f)));
            TextFaint("GPU saturation backend: %s", SatName());
        }
        CardEnd();

        ImGui::Dummy(ImVec2(0, S(6.0f)));
        if (ButtonGhost("Delete this game", ui::danger)) deleteIdx = g_selected;
        ImGui::Dummy(ImVec2(0, S(32.0f)));
    }

    ImGui::EndChild();
    ImGui::EndChild();
    ImGui::End();

    if (deleteIdx >= 0 && deleteIdx < static_cast<int>(g_profiles.size())) {
        g_profiles.erase(g_profiles.begin() + deleteIdx);
        if (g_selected >= static_cast<int>(g_profiles.size())) g_selected = static_cast<int>(g_profiles.size()) - 1;
        dirty = true;
    }
    return dirty;
}

static void RenderFrame() {
    if (g_dpiDirty) {
        g_dpiDirty = false;
        g_dpi = ImGui_ImplWin32_GetDpiScaleForHwnd(g_settingsHwnd);
        ApplyTheme();
    }

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    bool dirty = DrawUi();
    ImGui::Render();

    const float clear[4] = { ui::bg.x, ui::bg.y, ui::bg.z, 1.0f };
    g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
    g_ctx->ClearRenderTargetView(g_rtv, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    HRESULT hr = g_swap->Present(1, 0);
    if (hr == DXGI_STATUS_OCCLUDED) Sleep(20);

    if (dirty) {
        g_currentGame = FindProfile(g_lastExe, g_lastClass);
        Reconcile();
    }
}

static const wchar_t* kSettingsClass = L"GameColorsSettings";

static LRESULT CALLBACK SettingsProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return TRUE;
    switch (msg) {
    case WM_SIZE:
        if (g_dev && g_swap && wp != SIZE_MINIMIZED) {
            SafeRelease(g_rtv);
            g_swap->ResizeBuffers(0, LOWORD(lp), HIWORD(lp), DXGI_FORMAT_UNKNOWN, 0);
            CreateRtv();
        }
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO* mm = reinterpret_cast<MINMAXINFO*>(lp);
        mm->ptMinTrackSize.x = static_cast<LONG>(S(820.0f));
        mm->ptMinTrackSize.y = static_cast<LONG>(S(560.0f));
        return 0;
    }
    case WM_DPICHANGED: {
        const RECT* r = reinterpret_cast<const RECT*>(lp);
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
            SWP_NOZORDER | SWP_NOACTIVATE);
        g_dpiDirty = true;
        return 0;
    }
    case WM_SYSCOMMAND:
        if ((wp & 0xfff0) == SC_KEYMENU) return 0;
        break;
    case WM_CLOSE:
        g_closeRequested = true;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void StyleTitleBar(HWND hwnd) {
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
    COLORREF caption = RGB(0x10, 0x11, 0x13);
    DwmSetWindowAttribute(hwnd, 35, &caption, sizeof(caption));
    DwmSetWindowAttribute(hwnd, 34, &caption, sizeof(caption));
    COLORREF textColor = RGB(0xE7, 0xE8, 0xEA);
    DwmSetWindowAttribute(hwnd, 36, &textColor, sizeof(textColor));
}

static void OpenSettings() {
    if (g_settingsHwnd) {
        ShowWindow(g_settingsHwnd, SW_RESTORE);
        SetForegroundWindow(g_settingsHwnd);
        return;
    }

    float scale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY));
    int width = static_cast<int>(1000.0f * scale);
    int height = static_cast<int>(820.0f * scale);
    int maxW = static_cast<int>(GetSystemMetrics(SM_CXSCREEN) * 0.92f);
    int maxH = static_cast<int>(GetSystemMetrics(SM_CYSCREEN) * 0.90f);
    if (width > maxW) width = maxW;
    if (height > maxH) height = maxH;

    g_settingsHwnd = CreateWindowExW(0, kSettingsClass, L"Gamut", WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, width, height,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_settingsHwnd) return;
    StyleTitleBar(g_settingsHwnd);
    if (!CreateD3D(g_settingsHwnd)) {
        Log("Could not create the DirectX 11 device\n");
        DestroyWindow(g_settingsHwnd);
        g_settingsHwnd = nullptr;
        return;
    }
    ShowWindow(g_settingsHwnd, SW_SHOWDEFAULT);
    UpdateWindow(g_settingsHwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    LoadFonts();
    ImGui_ImplWin32_Init(g_settingsHwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);
    g_dpi = ImGui_ImplWin32_GetDpiScaleForHwnd(g_settingsHwnd);
    ApplyTheme();

    g_autostart = IsAutostart();
    if (g_selected >= static_cast<int>(g_profiles.size())) g_selected = static_cast<int>(g_profiles.size()) - 1;
    if (g_selected < 0 && !g_profiles.empty()) g_selected = 0;
    g_settingsOpen = true;
    Reconcile();
}

static void CloseSettings() {
    g_closeRequested = false;
    if (!g_settingsHwnd) return;
    SaveConfig();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    DestroyD3D();
    DestroyWindow(g_settingsHwnd);
    g_settingsHwnd = nullptr;
    g_settingsOpen = false;
    Reconcile();
}

static const wchar_t* kTrayClass = L"GameColorsTray";
static const UINT WM_TRAY = WM_APP + 1;
static UINT g_wmTaskbarCreated = 0;
static HWND g_trayHwnd = nullptr;
static NOTIFYICONDATAW g_nid{};

static void AddTrayIcon() {
    g_nid = NOTIFYICONDATAW{};
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_trayHwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
    lstrcpynW(g_nid.szTip, L"Gamut", ARRAYSIZE(g_nid.szTip));
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

static void ShowTrayMenu(HWND hwnd) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, 1, L"Settings");
    AppendMenuW(menu, MF_STRING | (g_paused ? MF_CHECKED : 0), 2, L"Pause");
    AppendMenuW(menu, MF_STRING, 3, L"Exit");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
    if (cmd == 1) {
        OpenSettings();
    }
    else if (cmd == 2) {
        g_paused = !g_paused;
        Reconcile();
    }
    else if (cmd == 3) {
        PostQuitMessage(0);
    }
}

static LRESULT CALLBACK TrayProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_wmTaskbarCreated != 0 && msg == g_wmTaskbarCreated) {
        AddTrayIcon();
        return 0;
    }
    switch (msg) {
    case WM_TRAY:
        if (lp == WM_LBUTTONUP || lp == WM_LBUTTONDBLCLK) OpenSettings();
        else if (lp == WM_RBUTTONUP) ShowTrayMenu(hwnd);
        return 0;
    case WM_ENDSESSION:
        if (wp) Cleanup();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void HandleMessage(MSG& msg) {
    if (msg.message == WM_TIMER && msg.hwnd == nullptr) {
        OnTimer();
        return;
    }
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    ImGui_ImplWin32_EnableDpiAwareness();
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\GameColorsSingleton");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    g_ownPid = GetCurrentProcessId();
    InitPaths();

    bool firstRun = !LoadConfig();
    if (firstRun) {
        AddKnownProfile(kKnownGames[0]);
    }

    SatInit();

    if (LoadBackup(g_backupPath, g_original, g_origVibrance)) {
        Log("Restoring colors from the previous session backup\n");
        SetRamp(g_original);
        if (SatAvailable() && g_origVibrance != kNoVib) SatSet(g_origVibrance);
    }
    else {
        int cur = 0;
        g_origVibrance = (SatAvailable() && SatGet(cur)) ? cur : kNoVib;
        if (!GetRamp(g_original)) {
            g_rampOk = false;
            Log("[ramp] GetDeviceGammaRamp failed (error %lu), gamma ramp features are disabled\n", g_rampError);
            for (int c = 0; c < 3; c++)
                for (int i = 0; i < 256; i++) g_original[c][i] = static_cast<WORD>(i * 257);
        }
        if (!SaveBackup(g_backupPath, g_original, g_origVibrance)) {
            Log("[backup] could not save the backup file\n");
        }
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = hInst;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    wc.hIconSm = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);

    wc.lpfnWndProc = TrayProc;
    wc.lpszClassName = kTrayClass;
    RegisterClassExW(&wc);

    wc.lpfnWndProc = SettingsProc;
    wc.lpszClassName = kSettingsClass;
    RegisterClassExW(&wc);

    g_wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_trayHwnd = CreateWindowExW(0, kTrayClass, L"GameColorsTray", WS_OVERLAPPED, 0, 0, 0, 0,
        nullptr, nullptr, hInst, nullptr);
    AddTrayIcon();

    g_hook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
        OnForeground, 0, 0, WINEVENT_OUTOFCONTEXT);
    if (!g_hook) Log("Could not install the window event hook\n");

    SetTimer(nullptr, 0, 250, nullptr);
    HandleForeground(GetForegroundWindow());

    if (firstRun) OpenSettings();

    MSG msg;
    bool running = true;
    while (running) {
        if (g_settingsHwnd) {
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) { running = false; break; }
                HandleMessage(msg);
            }
            if (!running) break;
            if (g_closeRequested) { CloseSettings(); continue; }
            if (g_settingsHwnd) {
                if (IsIconic(g_settingsHwnd)) WaitMessage();
                else RenderFrame();
            }
        }
        else {
            BOOL r = GetMessageW(&msg, nullptr, 0, 0);
            if (r <= 0) break;
            HandleMessage(msg);
        }
    }

    if (g_settingsHwnd) CloseSettings();
    if (g_hook) UnhookWinEvent(g_hook);
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    DestroyWindow(g_trayHwnd);
    Cleanup();
    SatShutdown();
    if (g_logFile) fclose(g_logFile);
    if (mutex) CloseHandle(mutex);
    return 0;
}
