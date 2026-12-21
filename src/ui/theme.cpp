// Themes: the app's palette (worked out from five picked colors) and the background picture.
#include "theme.h"
#include "widgets.h"
#include "../core/settings.h"
#include "../core/common.h"
#include <cmath>
#include <mutex>
#include <thread>
#include <algorithm>
#include <cstring>

namespace sp {
namespace ui {

namespace {

struct RGBf { float r, g, b; };
RGBf F3(unsigned hex) { return {((hex >> 16) & 255) / 255.f, ((hex >> 8) & 255) / 255.f, (hex & 255) / 255.f}; }
unsigned Q(float v) { return (unsigned)std::lround(std::max(0.f, std::min(1.f, v)) * 255.f); }
unsigned Hex(RGBf c) { return (Q(c.r) << 16) | (Q(c.g) << 8) | Q(c.b); }
unsigned Mix(unsigned a, unsigned b, float t) {
    RGBf x = F3(a), y = F3(b);
    return Hex({x.r + (y.r - x.r) * t, x.g + (y.g - x.g) * t, x.b + (y.b - x.b) * t});
}
float Luma(unsigned hex) { RGBf c = F3(hex); return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; }

ThemeColors g_theme = {0xF5F5F5, 0x0A0A0A, 0x131313, 0x050505, 0xF2F2F2};

bool SameColors(const ThemeColors& a, const ThemeColors& b) {
    return a.accent == b.accent && a.bg == b.bg && a.panel == b.panel && a.sidebar == b.sidebar && a.text == b.text;
}

void SetPalette(const ThemeColors& t) {
    using namespace col;
    bool light = Luma(t.bg) > 0.5f;
    bg = rgb(t.bg);
    sidebar = rgb(t.sidebar);
    card = rgb(t.panel);
    text = rgb(t.text);
    accent = rgb(t.accent);
    accentSoft = rgb(t.accent, 40);
    white = rgb(0xFFFFFF);
    knobOn = rgb(Luma(t.accent) > 0.6f ? 0x0A0A0A : 0xFFFFFF);
    if (SameColors(t, DefaultThemeColors())) {
        // "Black & White": the default. Everything that was red is white; red is left for real problems.
        accentSoft = rgb(0xFFFFFF, 30);
        cardHi = rgb(0x1A1A1A); border = rgb(0x272727); hover = rgb(0x1E1E1E);
        accentHi = rgb(0xFFFFFF); accentLo = rgb(0xC9C9C9); onAccent = rgb(0x0A0A0A);
        muted = rgb(0xA6A6A6); faint = rgb(0x6E6E6E); tip = rgb(0xD4D4D8); toggleOff = rgb(0x3A3A3A);
        good = rgb(0x34D399); warn = rgb(0xFBBF24); bad = rgb(0xF87171);
        frame = rgb(0x0F0F0F); frameHi = rgb(0x191919); frameAct = rgb(0x222222);
        btn = rgb(0x272727); btnHi = rgb(0x303030); btnAct = rgb(0x3A3A3A); ghostAct = rgb(0x2A2A2A);
        dangerBg = rgb(0x3A1F24); dangerHi = rgb(0x4A262C); dangerAct = rgb(0x572C33);
        goodBtn = rgb(0x1F5D46); goodBtnHi = rgb(0x23704F); goodBtnAct = rgb(0x1B4F3C);
        grid = rgb(0x1F1F1F); activeCard = rgb(0x1C1C1C);
        scroll = rgb(0x2A2A2A); scrollHi = rgb(0x383838); scrollAct = rgb(0x464646);
        tableHeader = rgb(0x171717); tableLine = rgb(0x1D1D1D); pillText = rgb(0x0A0A0A);
        return;
    }
    if (SameColors(t, JagThemeColors())) {
        // The secret Jag theme: the original hand-tuned red and black.
        cardHi = rgb(0x1A1A1A); border = rgb(0x2A2323); hover = rgb(0x241A1B);
        accentHi = rgb(0xFF5A5F); accentLo = rgb(0xB8262B); onAccent = rgb(0xFFFFFF);
        muted = rgb(0xA9A1A1); faint = rgb(0x716868); tip = rgb(0xD4D4D8); toggleOff = rgb(0x3A3434);
        good = rgb(0x34D399); warn = rgb(0xFBBF24); bad = rgb(0xF87171);
        frame = rgb(0x0F0F0F); frameHi = rgb(0x1A1515); frameAct = rgb(0x231A1A);
        btn = rgb(0x2A2323); btnHi = rgb(0x332A2A); btnAct = rgb(0x3D3030); ghostAct = rgb(0x33262A);
        dangerBg = rgb(0x3A1F24); dangerHi = rgb(0x4A262C); dangerAct = rgb(0x572C33);
        goodBtn = rgb(0x1F5D46); goodBtnHi = rgb(0x23704F); goodBtnAct = rgb(0x1B4F3C);
        grid = rgb(0x241D1D); activeCard = rgb(0x241011);
        scroll = rgb(0x2C2727); scrollHi = rgb(0x3A3131); scrollAct = rgb(0x473838);
        tableHeader = rgb(0x181414); tableLine = rgb(0x1F1A1A); pillText = rgb(0x0A0A0A);
        return;
    }
    unsigned goodHex = light ? 0x059669 : 0x34D399, warnHex = light ? 0xB45309 : 0xFBBF24, badHex = light ? 0xDC2626 : 0xF87171;
    good = rgb(goodHex);
    warn = rgb(warnHex);
    bad = rgb(badHex);
    cardHi = rgb(Mix(t.panel, t.text, 0.035f));
    unsigned b0 = Mix(Mix(t.panel, t.text, light ? 0.12f : 0.075f), t.accent, 0.04f);
    border = rgb(b0);
    hover = rgb(Mix(Mix(t.panel, t.accent, 0.09f), t.text, 0.02f));
    accentHi = rgb(light ? Mix(t.accent, 0x000000, 0.18f) : Mix(t.accent, 0xFFFFFF, 0.22f));
    accentLo = rgb(Mix(t.accent, 0x000000, 0.2f));
    onAccent = rgb(Luma(t.accent) > 0.6f ? 0x111111 : 0xFFFFFF);
    muted = rgb(Mix(Mix(t.text, t.bg, 0.30f), t.accent, 0.03f));
    faint = rgb(Mix(t.text, t.bg, light ? 0.45f : 0.52f));
    tip = rgb(Mix(t.text, t.bg, 0.12f));
    toggleOff = rgb(Mix(t.panel, t.text, light ? 0.22f : 0.15f));
    unsigned fr = light ? Mix(t.panel, t.text, 0.04f) : Mix(t.bg, t.panel, 0.55f);
    frame = rgb(fr);
    frameHi = rgb(Mix(fr, t.accent, 0.06f));
    frameAct = rgb(Mix(fr, t.accent, 0.11f));
    btn = rgb(b0);
    btnHi = rgb(Mix(b0, t.text, 0.05f));
    btnAct = rgb(Mix(b0, t.text, 0.10f));
    ghostAct = rgb(Mix(t.panel, t.accent, 0.16f));
    dangerBg = rgb(Mix(t.panel, badHex, 0.15f));
    dangerHi = rgb(Mix(t.panel, badHex, 0.22f));
    dangerAct = rgb(Mix(t.panel, badHex, 0.28f));
    if (light) { goodBtn = rgb(goodHex); goodBtnHi = rgb(Mix(goodHex, 0x000000, 0.1f)); goodBtnAct = rgb(Mix(goodHex, 0x000000, 0.2f)); }
    else { goodBtn = rgb(Mix(t.panel, goodHex, 0.35f)); goodBtnHi = rgb(Mix(t.panel, goodHex, 0.42f)); goodBtnAct = rgb(Mix(t.panel, goodHex, 0.30f)); }
    grid = rgb(Mix(t.panel, t.text, 0.06f));
    activeCard = rgb(Mix(t.panel, t.accent, 0.10f));
    scroll = rgb(Mix(t.bg, t.text, 0.12f));
    scrollHi = rgb(Mix(t.bg, t.text, 0.18f));
    scrollAct = rgb(Mix(t.bg, t.text, 0.24f));
    tableHeader = rgb(Mix(t.panel, t.text, 0.03f));
    tableLine = rgb(Mix(t.panel, t.text, 0.05f));
    pillText = rgb(light ? 0xFFFFFF : 0x0A0A0A);
}

std::string DataFile(const std::string& name) {
#ifdef _WIN32
    return AppDataDir() + "\\" + name;
#else
    return AppDataDir() + "/" + name;
#endif
}

// ---- background picture state
struct Background {
    std::mutex m;
    int gen = 0;                       // newest load request
    bool loading = false;
    bool ready = false, failed = false;   // a finished load waiting for the UI thread
    std::vector<unsigned char> readyPx;
    int readyW = 0, readyH = 0;
    // UI thread only:
    void* tex = nullptr;
    int w = 0, h = 0;
    std::vector<unsigned char> small;  // small copy, used for the blur
    int sw = 0, sh = 0;
    void* blurTex = nullptr;
    int blurDone = -1;
};
Background g_bg;

void StartLoad(const std::string& path) {
    int gen;
    {
        std::lock_guard<std::mutex> lk(g_bg.m);
        gen = ++g_bg.gen;
        g_bg.loading = true;
        g_bg.ready = false;
    }
    std::thread([path, gen] {
        std::vector<unsigned char> px;
        int w = 0, h = 0;
        bool ok = LoadImageRGBA(path, 2560, &px, &w, &h) && w > 0 && h > 0 && px.size() >= (size_t)w * h * 4;
        std::lock_guard<std::mutex> lk(g_bg.m);
        if (gen != g_bg.gen) return;   // a newer picture was picked meanwhile
        g_bg.ready = true;
        g_bg.failed = !ok;
        g_bg.readyPx = std::move(px);
        g_bg.readyW = w;
        g_bg.readyH = h;
        g_bg.loading = false;
        RequestRedraw();
    }).detach();
}

void ReleaseTextures() {
    if (g_bg.tex) { ReleaseTexture(g_bg.tex); g_bg.tex = nullptr; }
    if (g_bg.blurTex) { ReleaseTexture(g_bg.blurTex); g_bg.blurTex = nullptr; }
    g_bg.w = g_bg.h = 0;
    g_bg.small.clear();
    g_bg.sw = g_bg.sh = 0;
    g_bg.blurDone = -1;
}

// Average f x f blocks: a small copy that blurs quickly.
void MakeSmall(const std::vector<unsigned char>& px, int w, int h) {
    int f = std::max(1, (int)std::ceil(std::max(w, h) / 480.0));
    int sw = std::max(1, w / f), sh = std::max(1, h / f);
    g_bg.small.assign((size_t)sw * sh * 4, 0);
    for (int y = 0; y < sh; y++)
        for (int x = 0; x < sw; x++) {
            unsigned sum[4] = {0, 0, 0, 0};
            for (int dy = 0; dy < f; dy++)
                for (int dx = 0; dx < f; dx++) {
                    const unsigned char* p = &px[((size_t)(y * f + dy) * w + (x * f + dx)) * 4];
                    for (int c = 0; c < 4; c++) sum[c] += p[c];
                }
            unsigned char* o = &g_bg.small[((size_t)y * sw + x) * 4];
            for (int c = 0; c < 4; c++) o[c] = (unsigned char)(sum[c] / (unsigned)(f * f));
        }
    g_bg.sw = sw;
    g_bg.sh = sh;
}

// One box-blur pass along rows (horizontal) or columns, radius r, edges clamped.
void BoxPass(std::vector<unsigned char>& img, int w, int h, int r, bool horizontal) {
    int n = horizontal ? w : h, lines = horizontal ? h : w;
    std::vector<unsigned char> line((size_t)n * 4);
    for (int l = 0; l < lines; l++) {
        auto at = [&](int i) -> unsigned char* {
            int x = horizontal ? i : l, y = horizontal ? l : i;
            return &img[((size_t)y * w + x) * 4];
        };
        for (int i = 0; i < n; i++) memcpy(&line[(size_t)i * 4], at(i), 4);
        int acc[4] = {0, 0, 0, 0};
        for (int k = -r; k <= r; k++) {
            int idx = std::max(0, std::min(n - 1, k));
            for (int c = 0; c < 4; c++) acc[c] += line[(size_t)idx * 4 + c];
        }
        int span = 2 * r + 1;
        for (int i = 0; i < n; i++) {
            unsigned char* o = at(i);
            for (int c = 0; c < 4; c++) o[c] = (unsigned char)(acc[c] / span);
            int addI = std::min(n - 1, i + r + 1), subI = std::max(0, i - r);
            for (int c = 0; c < 4; c++) acc[c] += line[(size_t)addI * 4 + c] - line[(size_t)subI * 4 + c];
        }
    }
}

void RebuildBlur(int amount) {
    if (g_bg.blurTex) { ReleaseTexture(g_bg.blurTex); g_bg.blurTex = nullptr; }
    g_bg.blurDone = amount;
    if (amount <= 0 || g_bg.small.empty()) return;
    std::vector<unsigned char> img = g_bg.small;
    int r = std::max(1, (int)std::lround(amount * 1.6));
    for (int pass = 0; pass < 3; pass++) {   // three box blurs look like a smooth (gaussian) blur
        BoxPass(img, g_bg.sw, g_bg.sh, r, true);
        BoxPass(img, g_bg.sw, g_bg.sh, r, false);
    }
    g_bg.blurTex = CreateTextureRGBA(img.data(), g_bg.sw, g_bg.sh);
}

} // namespace

// ------------------------------------------------------------------ colors
ThemeColors DefaultThemeColors() { return {0xF5F5F5, 0x0A0A0A, 0x131313, 0x050505, 0xF2F2F2}; }
ThemeColors JagThemeColors() { return {0xE5383B, 0x0A0A0A, 0x131313, 0x050505, 0xF2F2F2}; }

const std::vector<ThemePreset>& ThemePresets() {
    static const std::vector<ThemePreset> v = {
        {"Black & White", DefaultThemeColors()},
        {"Ice Blue", {0x3B82F6, 0x090C12, 0x111722, 0x05070B, 0xEEF2F7}},
        {"Toxic Green", {0xA3E635, 0x0A0C09, 0x121611, 0x050704, 0xF1F5EE}},
        {"Purple Haze", {0xA855F7, 0x0C0911, 0x15111D, 0x07050A, 0xF3EFF8}},
        {"Hot Pink", {0xEC4899, 0x0D090B, 0x171115, 0x080506, 0xF7EFF3}},
        {"Sunset", {0xF97316, 0x0D0A08, 0x17120F, 0x080605, 0xF7F2EE}},
        {"Gold", {0xEAB308, 0x0B0A07, 0x15130E, 0x060504, 0xF6F3EA}},
        {"Cyan", {0x22D3EE, 0x080C0D, 0x101719, 0x040708, 0xEDF6F7}},
        {"Midnight", {0x6366F1, 0x0F1117, 0x171A23, 0x0B0D12, 0xE8EAF0}},
        {"Snow (light)", {0xE5383B, 0xF4F4F5, 0xFFFFFF, 0xE9E9EC, 0x18181B}},
    };
    return v;
}

unsigned ParseHexColor(const std::string& in, unsigned fallback) {
    std::string s = Trim(in);
    if (!s.empty() && s[0] == '#') s = s.substr(1);
    if (s.size() != 6) return fallback;
    unsigned v = 0;
    for (char ch : s) {
        int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
        if (d < 0) return fallback;
        v = v * 16 + (unsigned)d;
    }
    return v;
}

std::string HexColor(unsigned rgb) { return Fmt("#%06X", rgb & 0xFFFFFF); }

ThemeColors ThemeFromSettings() {
    const Settings& c = Cfg();
    ThemeColors d = DefaultThemeColors();
    return {ParseHexColor(c.themeAccent, d.accent), ParseHexColor(c.themeBg, d.bg), ParseHexColor(c.themePanel, d.panel),
            ParseHexColor(c.themeSidebar, d.sidebar), ParseHexColor(c.themeText, d.text)};
}

void ThemeToSettings(const ThemeColors& t, const std::string& name) {
    Settings& c = Cfg();
    c.themeAccent = HexColor(t.accent);
    c.themeBg = HexColor(t.bg);
    c.themePanel = HexColor(t.panel);
    c.themeSidebar = HexColor(t.sidebar);
    c.themeText = HexColor(t.text);
    c.themeName = name;
    MarkSettingsDirty();
    ApplyTheme();
}

void UsePresetTheme(const ThemePreset& p) {
    Cfg().jagMode = false;
    ThemeToSettings(p.c, p.name);
}

// The code is checked by its hash, so it can't be read out of the app.
bool CheckModCode(const std::string& code) {
    std::string c;
    for (char ch : Trim(code)) c += (char)toupper((unsigned char)ch);
    uint64_t h = 0xcbf29ce484222325ull;   // FNV-1a 64
    for (unsigned char ch : c) { h ^= ch; h *= 0x100000001b3ull; }
    return h == 0xcda40917d4b2f56dull;
}

bool JagUnlocked() { return Cfg().secretUnlocked; }
bool JagModeOn() { return Cfg().secretUnlocked && Cfg().jagMode; }

void UseJagTheme() {
    if (!Cfg().secretUnlocked) return;
    Cfg().jagMode = true;
    ThemeToSettings(JagThemeColors(), "Jag");
}

bool BloodVisible() { return JagModeOn() && Cfg().jagBlood; }

void ApplyStyleColors() {
    bool light = Luma(g_theme.bg) > 0.5f;
    ImVec4* c = ImGui::GetStyle().Colors;
    c[ImGuiCol_Text] = V4(col::text);
    c[ImGuiCol_TextDisabled] = V4(col::faint);
    c[ImGuiCol_WindowBg] = V4(col::bg);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = V4(col::cardHi);
    c[ImGuiCol_Border] = V4(col::border);
    c[ImGuiCol_FrameBg] = V4(col::frame);
    c[ImGuiCol_FrameBgHovered] = V4(col::frameHi);
    c[ImGuiCol_FrameBgActive] = V4(col::frameAct);
    c[ImGuiCol_Button] = V4(col::btn);
    c[ImGuiCol_ButtonHovered] = V4(col::btnHi);
    c[ImGuiCol_ButtonActive] = V4(col::btnAct);
    c[ImGuiCol_Header] = V4(col::accentSoft);
    c[ImGuiCol_HeaderHovered] = V4(col::rgb(g_theme.accent, 60));
    c[ImGuiCol_HeaderActive] = V4(col::rgb(g_theme.accent, 90));
    c[ImGuiCol_CheckMark] = V4(col::accent);
    c[ImGuiCol_SliderGrab] = V4(col::accent);
    c[ImGuiCol_SliderGrabActive] = V4(col::accentHi);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = V4(col::scroll);
    c[ImGuiCol_ScrollbarGrabHovered] = V4(col::scrollHi);
    c[ImGuiCol_ScrollbarGrabActive] = V4(col::scrollAct);
    c[ImGuiCol_Separator] = V4(col::border);
    c[ImGuiCol_TableHeaderBg] = V4(col::tableHeader);
    c[ImGuiCol_TableBorderStrong] = V4(col::border);
    c[ImGuiCol_TableBorderLight] = V4(col::tableLine);
    c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt] = V4(light ? col::rgb(0x000000, 8) : col::rgb(0xFFFFFF, 6));
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, light ? 0.35f : 0.6f);
    c[ImGuiCol_TitleBg] = V4(col::card);
    c[ImGuiCol_TitleBgActive] = V4(col::card);
    c[ImGuiCol_TitleBgCollapsed] = V4(col::card);
    c[ImGuiCol_PlotLines] = V4(col::accent);
    c[ImGuiCol_PlotHistogram] = V4(col::accent);
    c[ImGuiCol_NavHighlight] = V4(col::accent);
    c[ImGuiCol_TextSelectedBg] = V4(col::rgb(g_theme.accent, 90));
}

void ApplyTheme() {
    g_theme = ThemeFromSettings();
    SetPalette(g_theme);
    if (ImGui::GetCurrentContext()) ApplyStyleColors();
    SetWindowColors(g_theme.sidebar, g_theme.text, Luma(g_theme.bg) <= 0.5f);
    RequestRedraw();
}

// ------------------------------------------------------------------ background picture
void LoadBackgroundFromSettings() {
    std::string name = Cfg().bgPicture;
    if (!name.empty()) StartLoad(DataFile(name));
}

bool ChooseBackgroundPicture(std::string* msg) {
    std::string src;
    if (!PickImageFile(&src) || src.empty()) return false;   // cancelled
    std::string ext;
    size_t dot = src.find_last_of('.'), slash = src.find_last_of("\\/");
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) ext = ToLower(src.substr(dot));
    if (ext.empty() || ext.size() > 6) ext = ".img";
    std::string name = "background" + ext, dst = DataFile(name);
    if (!IEquals(src, dst)) {
        if (!CopyFileUtf8(src, dst)) {
            if (msg) *msg = "Couldn't copy that picture into the XXX-TOOLS folder.";
            return false;
        }
        // Remove an older picture saved with a different file type.
        for (const char* e : {".png", ".jpg", ".jpeg", ".bmp", ".gif", ".webp", ".tif", ".tiff", ".jfif", ".heic", ".img"})
            if (ext != e) DeleteFileUtf8(DataFile(std::string("background") + e));
    }
    Cfg().bgPicture = name;
    Cfg().bgShow = true;
    MarkSettingsDirty();
    StartLoad(dst);
    if (msg) *msg = "Background picture set.";
    return true;
}

void RemoveBackgroundPicture() {
    {
        std::lock_guard<std::mutex> lk(g_bg.m);
        g_bg.gen++;   // drop a load that's still running
        g_bg.loading = false;
        g_bg.ready = false;
    }
    ReleaseTextures();
    std::string name = Cfg().bgPicture;
    if (!name.empty()) DeleteFileUtf8(DataFile(name));
    Cfg().bgPicture.clear();
    MarkSettingsDirty();
}

void UpdateBackground() {
    bool took = false, failed = false;
    std::vector<unsigned char> px;
    int w = 0, h = 0;
    {
        std::lock_guard<std::mutex> lk(g_bg.m);
        if (g_bg.ready) {
            took = true;
            failed = g_bg.failed;
            px.swap(g_bg.readyPx);
            w = g_bg.readyW;
            h = g_bg.readyH;
            g_bg.ready = false;
        }
    }
    if (took) {
        ReleaseTextures();
        if (!failed) {
            g_bg.tex = CreateTextureRGBA(px.data(), w, h);
            if (g_bg.tex) {
                g_bg.w = w;
                g_bg.h = h;
                MakeSmall(px, w, h);
            } else failed = true;
        }
        if (failed) {
            // Forget it, so the warning doesn't come back every time XXX-TOOLS starts.
            Toast(Severity::Warning, "Couldn't open the background picture. Try a PNG or JPG.");
            Cfg().bgPicture.clear();
            MarkSettingsDirty();
        }
    }
    int want = std::max(0, std::min(10, Cfg().bgBlur));
    if (g_bg.tex && g_bg.blurDone != want) RebuildBlur(want);
}

bool BackgroundLoading() { std::lock_guard<std::mutex> lk(g_bg.m); return g_bg.loading; }
bool HasBackgroundPicture() { return g_bg.tex != nullptr && !Cfg().bgPicture.empty(); }

void* BackgroundTexture(int* w, int* h) {
    if (w) *w = g_bg.w;
    if (h) *h = g_bg.h;
    return g_bg.tex;
}

bool PictureVisible() { return HasBackgroundPicture() && Cfg().bgShow; }
bool BackgroundLayerActive() { return PictureVisible() || BloodVisible(); }

void DrawPicture(ImDrawList* dl, ImVec2 a, ImVec2 b);

void DrawAppBackground() {
    if (!BackgroundLayerActive()) return;
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImVec2 a = vp->Pos, b(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (PictureVisible()) DrawPicture(dl, a, b);
    else dl->AddRectFilled(a, b, col::bg);
    if (BloodVisible()) DrawBlood(dl, ImVec2(a.x + S(228), a.y), b, 1.f);   // right of the sidebar
}

void DrawPicture(ImDrawList* dl, ImVec2 a, ImVec2 b) {
    bool blurred = g_bg.blurTex && Cfg().bgBlur > 0;
    void* tex = blurred ? g_bg.blurTex : g_bg.tex;
    float iw = (float)(blurred ? g_bg.sw : g_bg.w), ih = (float)(blurred ? g_bg.sh : g_bg.h);
    if (!tex || iw <= 0 || ih <= 0) return;
    ImGuiViewport* vp = ImGui::GetMainViewport();
    // Fill the window and crop the rest, keeping the picture's shape.
    float scale = std::max(vp->Size.x / iw, vp->Size.y / ih);
    float cropX = (iw * scale - vp->Size.x) * 0.5f / (iw * scale), cropY = (ih * scale - vp->Size.y) * 0.5f / (ih * scale);
    dl->AddImage((ImTextureID)tex, a, b, ImVec2(cropX, cropY), ImVec2(1.f - cropX, 1.f - cropY));
    float dim = std::max(0, std::min(90, Cfg().bgDim)) / 100.f;
    if (dim > 0) dl->AddRectFilled(a, b, WithAlpha(col::bg, dim));
}

ImU32 PanelColor() {
    if (!PictureVisible()) return col::card;
    float see = std::max(0, std::min(60, Cfg().bgSeeThrough)) / 100.f;
    return WithAlpha(col::card, 1.f - see);
}

ImU32 SidebarColor() {
    if (!PictureVisible()) return col::sidebar;
    float see = std::max(0, std::min(60, Cfg().bgSeeThrough)) / 100.f;
    return WithAlpha(col::sidebar, std::max(0.55f, 1.f - see * 0.8f));
}

// ------------------------------------------------------------------ blood (Jag theme)
// Just a little: three short runs of drips along the top edge and a few small splatters. Drawn the same
// every time (fixed shapes), scaled with the DPI, under the panels.
namespace {

struct Drip { float dx, len, w; };
struct DripRun { float x; float width; std::vector<Drip> drips; };
struct Splat { float x, y, r; int dots; unsigned seed; };

const std::vector<DripRun>& DripRuns() {
    static const std::vector<DripRun> v = {
        {0.06f, 92, {{-30, 46, 5.f}, {-6, 98, 6.5f}, {22, 28, 4.f}}},
        {0.51f, 70, {{-16, 62, 5.5f}, {14, 24, 4.f}}},
        {0.86f, 116, {{-42, 34, 4.5f}, {-12, 122, 7.f}, {18, 70, 5.f}, {44, 20, 3.5f}}},
    };
    return v;
}

const std::vector<Splat>& Splats() {
    static const std::vector<Splat> v = {
        {0.94f, 0.93f, 8.f, 11, 7u}, {0.035f, 0.62f, 6.f, 8, 21u}, {0.62f, 0.975f, 4.5f, 6, 33u},
    };
    return v;
}

unsigned NextRand(unsigned& s) { s = s * 1664525u + 1013904223u; return s >> 8; }
float Rand01(unsigned& s) { return (NextRand(s) & 0xFFFF) / 65535.f; }

// A four-sided shape with a top color and a bottom color (drips are darker at the top).
void GradQuad(ImDrawList* dl, ImVec2 tl, ImVec2 tr, ImVec2 br, ImVec2 bl, ImU32 top, ImU32 bottom) {
    ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    dl->PrimReserve(6, 4);
    ImDrawIdx i0 = (ImDrawIdx)dl->_VtxCurrentIdx;
    dl->PrimWriteIdx(i0); dl->PrimWriteIdx((ImDrawIdx)(i0 + 1)); dl->PrimWriteIdx((ImDrawIdx)(i0 + 2));
    dl->PrimWriteIdx(i0); dl->PrimWriteIdx((ImDrawIdx)(i0 + 2)); dl->PrimWriteIdx((ImDrawIdx)(i0 + 3));
    dl->PrimWriteVtx(tl, uv, top);
    dl->PrimWriteVtx(tr, uv, top);
    dl->PrimWriteVtx(br, uv, bottom);
    dl->PrimWriteVtx(bl, uv, bottom);
}

} // namespace

void DrawBlood(ImDrawList* dl, ImVec2 a, ImVec2 b, float alpha) {
    if (alpha <= 0.f) return;
    float W = b.x - a.x, H = b.y - a.y, u = S(1.f);
    auto C = [&](int r, int g, int bl, float al) { return IM_COL32(r, g, bl, (int)(std::max(0.f, std::min(1.f, al * alpha)) * 255)); };
    ImU32 deep = C(70, 5, 9, 0.92f), mid = C(108, 9, 15, 0.92f), wet = C(150, 22, 28, 0.55f);
    // Runs of drips from the top edge: a wavy pool line, then the drips with a drop at the end.
    for (auto& run : DripRuns()) {
        float cx = a.x + run.x * W;
        unsigned seed = (unsigned)(run.x * 10000.f) + 5u;
        for (float x = -run.width * 0.5f; x <= run.width * 0.5f; x += 8.f) {
            float edge = 1.f - std::fabs(x) / (run.width * 0.5f);          // thinner toward the ends
            float r = (4.f + 6.f * edge) * (0.8f + 0.4f * Rand01(seed));
            dl->AddCircleFilled(ImVec2(cx + x * u, a.y + (r * 0.35f - 2.f) * u), r * u, deep, 14);
        }
        for (auto& d : run.drips) {
            float x = cx + d.dx * u, w = d.w * u, len = d.len * u;
            GradQuad(dl, ImVec2(x - w * 0.62f, a.y), ImVec2(x + w * 0.62f, a.y), ImVec2(x + w * 0.42f, a.y + len),
                     ImVec2(x - w * 0.42f, a.y + len), deep, mid);
            dl->AddCircleFilled(ImVec2(x, a.y + len), w * 0.62f, mid, 16);
            dl->AddCircleFilled(ImVec2(x - w * 0.2f, a.y + len - w * 0.2f), w * 0.17f, wet, 8);
            dl->AddLine(ImVec2(x - w * 0.25f, a.y + 4.f * u), ImVec2(x - w * 0.2f, a.y + len - w * 0.6f), C(140, 20, 26, 0.35f), 1.f);
        }
    }
    // Small splatters: one blob and a few droplets and streaks around it.
    for (auto& sp : Splats()) {
        ImVec2 c(a.x + sp.x * W, a.y + sp.y * H);
        unsigned seed = sp.seed;
        dl->AddCircleFilled(c, sp.r * u, deep, 18);
        dl->AddCircleFilled(ImVec2(c.x + sp.r * 0.45f * u, c.y - sp.r * 0.3f * u), sp.r * 0.6f * u, deep, 14);
        for (int i = 0; i < sp.dots; i++) {
            float ang = Rand01(seed) * 6.2832f, dist = sp.r * (1.6f + 2.6f * Rand01(seed)), r = 0.8f + 2.4f * Rand01(seed);
            ImVec2 p(c.x + std::cos(ang) * dist * u, c.y + std::sin(ang) * dist * u);
            dl->AddCircleFilled(p, r * u, i % 3 == 0 ? mid : deep, 10);
            if (i % 4 == 1) {   // a short streak pointing away from the blob
                ImVec2 q(c.x + std::cos(ang) * (dist - 3.5f * r) * u, c.y + std::sin(ang) * (dist - 3.5f * r) * u);
                dl->AddLine(q, p, deep, r * 0.9f * u);
            }
        }
    }
}

} // namespace ui
} // namespace sp
