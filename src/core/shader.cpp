// Shaders: the color math, the presets and the saved file (platform-neutral).
#include "shader.h"
#include "common.h"
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <algorithm>
#include <initializer_list>

namespace sp {

namespace {

const double kPi = 3.14159265358979323846;

float ClampF(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
double Clamp01(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

// Tanner Helland's black-body approximation: the color of a light at `kelvin`, 0..255 per channel.
void BlackBody(double kelvin, double out[3]) {
    double t = kelvin / 100.0;
    double r = t <= 66 ? 255.0 : 329.698727446 * std::pow(t - 60, -0.1332047592);
    double g = t <= 66 ? 99.4708025861 * std::log(t) - 161.1195681661 : 288.1221695283 * std::pow(t - 60, -0.0755148492);
    double b = t >= 66 ? 255.0 : t <= 19 ? 0.0 : 138.5177312231 * std::log(t - 10) - 305.0447927307;
    out[0] = std::max(1.0, std::min(255.0, r));
    out[1] = std::max(1.0, std::min(255.0, g));
    out[2] = std::max(1.0, std::min(255.0, b));
}

// Per-channel gains for temperature and tint. The brightest channel stays at 1, so white never clips.
void WhiteBalance(float temperature, float tint, double g[3]) {
    g[0] = g[1] = g[2] = 1.0;
    double t = ClampF(temperature, -1, 1);
    if (std::fabs(t) > 1e-4) {
        double kelvin = t > 0 ? 6500.0 - t * 3000.0 : 6500.0 - t * 3500.0;   // +1 = 3500 K (warm), -1 = 10000 K (cool)
        double ref[3], cur[3];
        BlackBody(6500.0, ref);
        BlackBody(kelvin, cur);
        double mx = 0;
        for (int i = 0; i < 3; i++) { g[i] = cur[i] / ref[i]; mx = std::max(mx, g[i]); }
        for (int i = 0; i < 3; i++) g[i] /= mx;
    }
    double n = ClampF(tint, -1, 1);
    if (n > 0) g[1] *= 1.0 - 0.25 * n;                          // magenta: less green
    else if (n < 0) { g[0] *= 1.0 + 0.25 * n; g[2] *= 1.0 + 0.25 * n; }   // green: less red and blue
}

struct Curve {
    double expo = 1, contrastK = 1, bright = 0, shadows = 0, highlights = 0, gammaExp = 1;
    double gain[3] = {1, 1, 1};
};

Curve MakeCurve(const ShaderParams& p) {
    Curve c;
    c.expo = std::pow(2.0, (double)ClampF(p.exposure, -1, 1));         // +-1 stop
    c.contrastK = std::pow(2.0, (double)ClampF(p.contrast, -1, 1));    // x0.5 .. x2 around middle gray
    c.bright = ClampF(p.brightness, -1, 1) * 0.25;
    c.shadows = ClampF(p.shadows, -1, 1) * 0.30 * 6.75;                // bump that peaks at 1/3 brightness
    c.highlights = ClampF(p.highlights, -1, 1) * 0.30 * 6.75;          // bump that peaks at 2/3 brightness
    c.gammaExp = std::pow(2.0, -(double)ClampF(p.gamma, -1, 1));
    double wb[3];
    WhiteBalance(p.temperature, p.tint, wb);
    const float rgb[3] = {p.red, p.green, p.blue};
    for (int i = 0; i < 3; i++) c.gain[i] = wb[i] * (1.0 + 0.5 * ClampF(rgb[i], -1, 1));
    return c;
}

double CurveAt(const Curve& c, int ch, double x) {
    double y = x * c.expo;
    y = (y - 0.5) * c.contrastK + 0.5 + c.bright;
    y = Clamp01(y);
    y += c.shadows * y * (1 - y) * (1 - y) + c.highlights * y * y * (1 - y);
    y = Clamp01(y);
    if (c.gammaExp != 1.0) y = std::pow(y, c.gammaExp);
    y *= c.gain[ch];
    return Clamp01(y);
}

ShaderPreset MakePreset(const char* name, std::initializer_list<std::pair<const char*, float>> values) {
    ShaderPreset p;
    p.name = name;
    p.builtIn = true;
    for (auto& v : values)
        for (auto& sl : ShaderSliders())
            if (!strcmp(sl.key, v.first)) p.p.*sl.field = v.second;
    return p;
}

std::string Num(float v) {
    std::string s = Fmt("%.3f", v);
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    if (s == "-0" || s.empty()) s = "0";
    return s;
}

bool ParseHotkey(const std::string& v, int* vk, int* mods) {
    auto parts = Split(v, ',');
    if (parts.size() != 2) return false;
    int k = atoi(Trim(parts[0]).c_str()), m = atoi(Trim(parts[1]).c_str());
    if (k < 0 || k > 254 || m < 0 || m > 7) return false;
    *vk = k;
    *mods = m;
    return true;
}

} // namespace

// ------------------------------------------------------------------ tables
const std::vector<ShaderSlider>& ShaderSliders() {
    static const std::vector<ShaderSlider> s = {
        {"br", "Brightness", "Lifts or lowers the whole picture.", &ShaderParams::brightness, -1, 1, SG_BASIC, 0},
        {"ct", "Contrast", "More difference between dark and bright parts.", &ShaderParams::contrast, -1, 1, SG_BASIC, 0},
        {"ex", "Exposure", "Brighter or darker like a camera, keeping blacks black.", &ShaderParams::exposure, -1, 1, SG_BASIC, 0},
        {"gm", "Gamma", "Brightens or darkens the middle tones.", &ShaderParams::gamma, -1, 1, SG_BASIC, 0},
        {"sh", "Shadows", "Brightens dark areas, so enemies in corners are easier to see.", &ShaderParams::shadows, -1, 1, SG_BASIC, 0},
        {"hl", "Highlights", "Tones down or brightens the brightest parts.", &ShaderParams::highlights, -1, 1, SG_BASIC, 0},
        {"sa", "Saturation", "How strong every color is. All the way left is black and white.", &ShaderParams::saturation, -1, 1,
         SG_COLOR, 0xA855F7},
        {"vb", "Vibrance", "A softer color boost than Saturation, for a more natural look.", &ShaderParams::vibrance, -1, 1, SG_COLOR,
         0xEC4899},
        {"hu", "Hue", "Shifts every color around the color wheel.", &ShaderParams::hue, 0, 360, SG_COLOR, 0xF59E0B},
        {"tp", "Temperature", "Warmer (orange) or cooler (blue).", &ShaderParams::temperature, -1, 1, SG_COLOR, 0xF97316},
        {"tn", "Tint", "Toward magenta or toward green.", &ShaderParams::tint, -1, 1, SG_COLOR, 0xD946EF},
        {"r", "Red", "More or less red.", &ShaderParams::red, -1, 1, SG_RGB, 0xEF4444},
        {"g", "Green", "More or less green.", &ShaderParams::green, -1, 1, SG_RGB, 0x22C55E},
        {"b", "Blue", "More or less blue.", &ShaderParams::blue, -1, 1, SG_RGB, 0x3B82F6},
    };
    return s;
}

const std::vector<ShaderPreset>& BuiltInShaderPresets() {
    static const std::vector<ShaderPreset> v = {
        MakePreset("Gaming", {{"br", 0.10f}, {"ct", 0.15f}, {"gm", 0.05f}, {"sh", 0.20f}, {"sa", 0.35f}, {"vb", 0.30f}}),
        MakePreset("See Enemies", {{"br", 0.10f}, {"ct", 0.05f}, {"gm", 0.20f}, {"sh", 0.60f}, {"sa", 0.25f}}),
        MakePreset("Vibrant", {{"ct", 0.10f}, {"sa", 0.60f}, {"vb", 0.50f}}),
        MakePreset("Filmic", {{"ct", 0.20f}, {"sh", -0.10f}, {"hl", -0.25f}, {"sa", -0.15f}, {"tp", 0.12f}}),
        MakePreset("Warm", {{"sa", 0.05f}, {"tp", 0.35f}}),
        MakePreset("Cool", {{"ct", 0.05f}, {"tp", -0.35f}}),
        MakePreset("Muted", {{"ct", -0.10f}, {"sa", -0.45f}}),
        MakePreset("Night Mode", {{"br", -0.08f}, {"hl", -0.20f}, {"tp", 0.75f}}),
        MakePreset("Black & White", {{"ct", 0.10f}, {"sa", -1.0f}}),
    };
    return v;
}

const char* ShaderGameName(int i) {
    static const char* names[kShaderGames] = {"Roblox", "Valorant", "Fortnite"};
    return i >= 0 && i < kShaderGames ? names[i] : "";
}

const wchar_t* ShaderGameExe(int i) {
    static const wchar_t* exes[kShaderGames] = {L"robloxplayerbeta.exe", L"valorant-win64-shipping.exe", L"fortniteclient-win64-shipping"};
    return i >= 0 && i < kShaderGames ? exes[i] : L"";
}

// ------------------------------------------------------------------ comparisons
bool SameParams(const ShaderParams& a, const ShaderParams& b) {
    for (auto& sl : ShaderSliders()) {
        float tol = sl.maxV > 2 ? 0.5f : 0.005f;
        if (std::fabs(a.*sl.field - b.*sl.field) >= tol) return false;
    }
    return true;
}

static bool HueInUse(float h) { return h >= 0.5f && h <= 359.5f; }

bool ParamsNeedMatrix(const ShaderParams& p) {
    return std::fabs(p.saturation) >= 0.005f || std::fabs(p.vibrance) >= 0.005f || HueInUse(p.hue);
}

bool ParamsNeedRamp(const ShaderParams& p) {
    const float v[] = {p.brightness, p.contrast, p.exposure, p.gamma, p.shadows, p.highlights,
                       p.temperature, p.tint, p.red, p.green, p.blue};
    for (float x : v) if (std::fabs(x) >= 0.005f) return true;
    return false;
}

bool ParamsAreNeutral(const ShaderParams& p) { return !ParamsNeedMatrix(p) && !ParamsNeedRamp(p); }

// ------------------------------------------------------------------ color math
void BuildGammaRamp(const ShaderParams& p, uint16_t ramp[3][256]) {
    Curve c = MakeCurve(p);
    for (int ch = 0; ch < 3; ch++) {
        int prev = 0;
        for (int i = 0; i < 256; i++) {
            long v = std::lround(CurveAt(c, ch, i / 255.0) * 65535.0);
            v = std::max<long>(prev, std::min<long>(65535, std::max<long>(0, v)));   // never decreasing
            ramp[ch][i] = (uint16_t)v;
            prev = (int)v;
        }
    }
}

bool RampIsIdentity(const uint16_t ramp[3][256]) {
    for (int ch = 0; ch < 3; ch++)
        for (int i = 0; i < 256; i++)
            if (ramp[ch][i] != (uint16_t)(i * 257)) return false;
    return true;
}

void BuildColorMatrix(const ShaderParams& p, float m[5][5]) {
    // Saturation (vibrance is a half-strength version of it) around the brightness of each color.
    double sat = (1.0 + ClampF(p.saturation, -1, 1)) * (1.0 + 0.5 * ClampF(p.vibrance, -1, 1));
    const double L[3] = {0.2126, 0.7152, 0.0722};
    double S[3][3];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) S[i][j] = (1.0 - sat) * L[j] + (i == j ? sat : 0.0);
    // Hue rotation around the gray axis (same matrix as SVG's feColorMatrix hueRotate).
    double h = std::fmod((double)p.hue, 360.0);
    if (!HueInUse((float)h)) h = 0;
    double th = h * kPi / 180.0, c = std::cos(th), s = std::sin(th);
    const double H[3][3] = {
        {0.213 + c * 0.787 - s * 0.213, 0.715 - c * 0.715 - s * 0.715, 0.072 - c * 0.072 + s * 0.928},
        {0.213 - c * 0.213 + s * 0.143, 0.715 + c * 0.285 + s * 0.140, 0.072 - c * 0.072 - s * 0.283},
        {0.213 - c * 0.213 - s * 0.787, 0.715 - c * 0.715 + s * 0.715, 0.072 + c * 0.928 + s * 0.072},
    };
    double A[3][3];   // out = A * in (column vectors)
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            A[i][j] = 0;
            for (int k = 0; k < 3; k++) A[i][j] += H[i][k] * S[k][j];
        }
    for (int i = 0; i < 5; i++)
        for (int j = 0; j < 5; j++) m[i][j] = 0.f;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) m[j][i] = (float)A[i][j];   // the Magnification API uses row vectors
    m[3][3] = 1.f;
    m[4][4] = 1.f;
}

bool MatrixIsIdentity(const float m[5][5]) {
    for (int i = 0; i < 5; i++)
        for (int j = 0; j < 5; j++)
            if (std::fabs(m[i][j] - (i == j ? 1.f : 0.f)) > 1e-4f) return false;
    return true;
}

void ApplyShaderToColor(const ShaderParams& p, float rgb[3]) {
    float m[5][5];
    BuildColorMatrix(p, m);
    double mid[3];
    for (int j = 0; j < 3; j++) mid[j] = Clamp01(rgb[0] * m[0][j] + rgb[1] * m[1][j] + rgb[2] * m[2][j] + m[4][j]);
    Curve c = MakeCurve(p);
    for (int j = 0; j < 3; j++) rgb[j] = (float)CurveAt(c, j, mid[j]);
}

// ------------------------------------------------------------------ text formats
std::string SerializeParams(const ShaderParams& p) {
    std::string out;
    for (auto& sl : ShaderSliders()) {
        float v = p.*sl.field;
        if (std::fabs(v) < 0.0005f) continue;
        if (!out.empty()) out += ",";
        out += sl.key;
        out += "=";
        out += Num(v);
    }
    return out;
}

ShaderParams ParseParams(const std::string& s) {
    ShaderParams p;
    for (auto& part : Split(s, ',')) {
        size_t eq = part.find('=');
        if (eq == std::string::npos) continue;
        std::string k = Trim(part.substr(0, eq)), vs = Trim(part.substr(eq + 1));
        if (vs.empty()) continue;
        char* end = nullptr;
        double v = strtod(vs.c_str(), &end);
        if (end == vs.c_str() || !std::isfinite(v)) continue;
        for (auto& sl : ShaderSliders())
            if (k == sl.key) p.*sl.field = ClampF((float)v, sl.minV, sl.maxV);
    }
    if (p.hue >= 360.f) p.hue = 0.f;
    return p;
}

std::string SanitizePresetName(const std::string& in) {
    std::string o;
    for (unsigned char ch : in) {
        if (ch < 32 || ch == 127 || ch == '|' || ch == '=' || ch == ';' || ch == ',') continue;
        if (ch == ' ' && !o.empty() && o.back() == ' ') continue;   // no double spaces
        o += (char)ch;
    }
    o = Trim(o);
    if (o.size() > 32) {
        size_t n = 32;
        while (n > 0 && ((unsigned char)o[n] & 0xC0) == 0x80) n--;   // don't cut a letter in half
        o = Trim(o.substr(0, n));
    }
    return o;
}

const ShaderPreset* FindShaderPreset(const ShaderState& s, const std::string& name) {
    if (name.empty()) return nullptr;
    for (auto& p : BuiltInShaderPresets()) if (IEquals(p.name, name)) return &p;
    for (auto& p : s.userPresets) if (IEquals(p.name, name)) return &p;
    return nullptr;
}

std::vector<std::string> AllShaderPresetNames(const ShaderState& s) {
    std::vector<std::string> v;
    for (auto& p : BuiltInShaderPresets()) v.push_back(p.name);
    for (auto& p : s.userPresets) v.push_back(p.name);
    return v;
}

std::string UniquePresetName(const ShaderState& s, const std::string& wanted) {
    std::string base = SanitizePresetName(wanted);
    if (base.empty()) base = "My preset";
    if (!FindShaderPreset(s, base)) return base;
    for (int i = 2; i < 1000; i++) {
        std::string n = SanitizePresetName(base.substr(0, 28) + " " + std::to_string(i));
        if (!FindShaderPreset(s, n)) return n;
    }
    return base;
}

std::string ShaderStateToText(const ShaderState& s) {
    std::string o = "# XXX-TOOLS Shaders - shared by XXX-TOOLS and its background shader process.\n";
    o += Fmt("enabled=%d\nused=%d\n", s.enabled ? 1 : 0, s.used ? 1 : 0);
    o += "preset=" + s.preset + "\n";
    o += "params=" + SerializeParams(s.params) + "\n";
    o += Fmt("keepRunning=%d\nstartWithWindows=%d\nonlyInGames=%d\n", s.keepRunning ? 1 : 0, s.startWithWindows ? 1 : 0,
             s.onlyInGames ? 1 : 0);
    for (int i = 0; i < kShaderGames; i++) o += Fmt("game%d=", i) + s.gamePreset[i] + "\n";
    o += Fmt("hkToggle=%d,%d\nhkNext=%d,%d\n", s.hkToggleVk, s.hkToggleMods, s.hkNextVk, s.hkNextMods);
    for (auto& u : s.userPresets) o += "user=" + u.name + "|" + SerializeParams(u.p) + "\n";
    return o;
}

ShaderState ShaderStateFromText(const std::string& text) {
    ShaderState s;
    for (auto& raw : Split(text, '\n')) {
        std::string line = Trim(raw);
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = Trim(line.substr(0, eq)), v = Trim(line.substr(eq + 1));
        if (k == "enabled") s.enabled = v == "1";
        else if (k == "used") s.used = v == "1";
        else if (k == "preset") s.preset = SanitizePresetName(v);
        else if (k == "params") s.params = ParseParams(v);
        else if (k == "keepRunning") s.keepRunning = v == "1";
        else if (k == "startWithWindows") s.startWithWindows = v == "1";
        else if (k == "onlyInGames") s.onlyInGames = v == "1";
        else if (k.size() == 5 && k.compare(0, 4, "game") == 0 && k[4] >= '0' && k[4] < '0' + kShaderGames)
            s.gamePreset[k[4] - '0'] = SanitizePresetName(v);
        else if (k == "hkToggle") ParseHotkey(v, &s.hkToggleVk, &s.hkToggleMods);
        else if (k == "hkNext") ParseHotkey(v, &s.hkNextVk, &s.hkNextMods);
        else if (k == "user") {
            size_t bar = v.find('|');
            ShaderPreset p;
            p.name = SanitizePresetName(v.substr(0, bar));
            if (bar != std::string::npos) p.p = ParseParams(v.substr(bar + 1));
            if (!p.name.empty() && !FindShaderPreset(s, p.name) && s.userPresets.size() < 200) s.userPresets.push_back(p);
        }
    }
    return s;
}

std::string PresetCode(const ShaderPreset& p) { return "XXT1;" + SanitizePresetName(p.name) + ";" + SerializeParams(p.p); }

bool PresetFromCode(const std::string& codeIn, ShaderPreset* out) {
    std::string code = Trim(codeIn);
    if (code.compare(0, 5, "XXT1;") != 0) return false;
    size_t semi = code.find(';', 5);
    if (semi == std::string::npos) return false;
    ShaderPreset p;
    p.name = SanitizePresetName(code.substr(5, semi - 5));
    if (p.name.empty()) p.name = "Shared preset";
    p.p = ParseParams(code.substr(semi + 1));
    *out = p;
    return true;
}

// ------------------------------------------------------------------ what to show
bool EffectiveShader(const ShaderState& s, const bool builtInRunning[kShaderGames], bool anyGame, ShaderParams* out,
                     std::string* label) {
    if (!s.enabled) return false;
    for (int i = 0; i < kShaderGames; i++) {
        if (!builtInRunning[i] || s.gamePreset[i].empty()) continue;
        if (const ShaderPreset* p = FindShaderPreset(s, s.gamePreset[i])) {
            *out = p->p;
            if (label) *label = p->name + " (" + ShaderGameName(i) + ")";
            return true;
        }
    }
    if (s.onlyInGames && !anyGame) return false;
    *out = s.params;
    if (label) *label = s.preset.empty() ? std::string("Your settings") : s.preset;
    return true;
}

} // namespace sp
