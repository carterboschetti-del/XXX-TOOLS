// App frame: sidebar navigation, page routing, toasts and global dialogs.
#include "ui.h"
#include "widgets.h"
#include "pages.h"
#include "theme.h"
#include "../core/update.h"
#include "../core/settings.h"
#include "../core/system.h"
#include "../core/tweaks.h"
#include "../core/games.h"
#include "../core/input.h"
#include "../core/shader.h"
#include "../core/timer.h"
#include "../core/voice.h"
#include "imgui_internal.h"
#include <algorithm>
#include <atomic>

namespace sp {
namespace ui {

static int g_page = PAGE_HOME;
static int g_framesSinceNav = 0;

void GoTo(int page) {
    if (page < 0 || page >= PAGE_COUNT) return;
    g_page = page;
    g_framesSinceNav = 0;
    Cfg().lastPage = page;
    MarkSettingsDirty();
}
int CurrentPage() { return g_page; }

void Init() {
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;   // no imgui.ini next to the exe
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    g_page = std::max(0, std::min((int)PAGE_COUNT - 1, Cfg().lastPage));
    ApplyTheme();
    LoadBackgroundFromSettings();
}

static const ImWchar* TextRanges() {
    static ImVector<ImWchar> ranges;
    if (ranges.empty()) {
        ImFontGlyphRangesBuilder b;
        b.AddRanges(ImGui::GetIO().Fonts->GetGlyphRangesDefault());
        const ImWchar extra[] = {0x2010, 0x2027, 0x2190, 0x2193, 0x2122, 0x2122, 0x2248, 0x2248, 0x2264, 0x2265, 0x25CF, 0x25CF, 0};
        b.AddRanges(extra);
        b.BuildRanges(&ranges);
    }
    return ranges.Data;
}

static const ImWchar* IconRanges() {
    static ImVector<ImWchar> ranges;
    if (ranges.empty()) {
        const unsigned cps[] = {IC_HOME, IC_BOOST, IC_TWEAKS, IC_WIFI, IC_CLEAN, IC_STARTUP, IC_MOUSE, IC_KEYBOARD, IC_PC,
                                IC_SETTINGS, IC_CHECK, IC_WARN, IC_INFO, IC_BOLT, IC_REFRESH, IC_ADD, IC_EDIT, IC_PLAY,
                                IC_STOP, IC_RECORD, IC_UP, IC_DOWN, IC_GAME, IC_FOLDER, IC_UNDO, IC_SHIELD, IC_CLOCK,
                                IC_TARGET, IC_COPY, IC_CLOSE, IC_SHADER, IC_THEME, IC_PHOTO, IC_EYE, IC_SAVE, IC_PASTE, IC_TIMER, IC_MIC, IC_HEADPHONE};
        ImFontGlyphRangesBuilder b;
        for (unsigned c : cps) b.AddChar((ImWchar)c);
        b.BuildRanges(&ranges);
    }
    return ranges.Data;
}

void BuildFonts(float scale) {
    g_scale = scale;
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    std::string regular = FontPath("segoeui.ttf");
    std::string semibold = FontPath("seguisb.ttf");
    std::string bold = FontPath("segoeuib.ttf");
    std::string icons = FontPath("SegoeIcons.ttf");      // Windows 11
    if (!FileExists(icons)) icons = FontPath("segmdl2.ttf");   // Windows 10
    if (!FileExists(semibold)) semibold = bold;
    bool haveIcons = FileExists(icons);

    auto load = [&](const std::string& path, float size, bool withIcons) -> ImFont* {
        ImFontConfig cfg;
        cfg.OversampleH = 2;
        cfg.OversampleV = 1;
        ImFont* f = nullptr;
        if (FileExists(path)) f = io.Fonts->AddFontFromFileTTF(path.c_str(), size * scale, &cfg, TextRanges());
        if (!f) {
            ImFontConfig dc;
            dc.SizePixels = std::max(13.f, size * scale);
            f = io.Fonts->AddFontDefault(&dc);
        }
        if (withIcons && haveIcons) {
            ImFontConfig ic;
            ic.MergeMode = true;
            ic.PixelSnapH = true;
            ic.GlyphMinAdvanceX = size * scale;
            ic.GlyphOffset = ImVec2(0, size * scale * 0.14f);
            io.Fonts->AddFontFromFileTTF(icons.c_str(), size * scale * 0.92f, &ic, IconRanges());
        }
        return f;
    };
    F.body = load(regular, 16.5f, true);
    F.bold = load(semibold, 16.5f, true);
    F.small = load(regular, 14.f, false);
    F.h2 = load(semibold, 19.5f, true);
    F.title = load(bold, 28.f, false);
    F.big = load(bold, 40.f, false);
    F.icons = haveIcons;
    io.FontDefault = F.body;
}

void ApplyStyle(float scale) {
    ImGuiStyle& s = ImGui::GetStyle();
    s = ImGuiStyle();
    ImGui::StyleColorsDark(&s);
    s.WindowPadding = ImVec2(0, 0);
    s.WindowRounding = 0;
    s.WindowBorderSize = 0;
    s.ChildRounding = 12;
    s.ChildBorderSize = 1;
    s.FrameRounding = 7;
    s.FramePadding = ImVec2(10, 7);
    s.ItemSpacing = ImVec2(10, 10);
    s.ItemInnerSpacing = ImVec2(8, 6);
    s.CellPadding = ImVec2(10, 8);
    s.ScrollbarSize = 12;
    s.ScrollbarRounding = 8;
    s.GrabRounding = 8;
    s.GrabMinSize = 14;
    s.PopupRounding = 10;
    s.PopupBorderSize = 1;
    s.TabRounding = 8;
    s.IndentSpacing = 18;
    ApplyStyleColors();
    s.ScaleAllSizes(scale);
}

bool WantsAnimation() { return g_animating || g_framesSinceNav < 3; }

// ------------------------------------------------------------------ sidebar
static void Sidebar() {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, SidebarColor());
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(14), S(18)));
    ImGui::BeginChild("##sidebar", ImVec2(S(228), 0), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar();

    // Logo
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float sz = (float)(int)(S((float)kLogoSize) + 0.5f);
    p = ImVec2((float)(int)p.x, (float)(int)p.y);   // whole pixels, so the picture isn't blurred
    if (void* tex = LogoTexture()) {
        dl->AddImageRounded((ImTextureID)tex, p, ImVec2(p.x + sz, p.y + sz), ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, S(9));
        dl->AddRect(p, ImVec2(p.x + sz, p.y + sz), IM_COL32(255, 255, 255, 28), S(9));   // soft edge on dark backgrounds
    } else {
        dl->AddRectFilled(p, ImVec2(p.x + sz, p.y + sz), col::accent, S(9));
    }
    ImGui::Dummy(ImVec2(sz, sz));
    ImGui::SameLine(0, S(10));
    ImGui::BeginGroup();
    ImGui::PushFont(F.h2);
    ImGui::TextUnformatted("XXX-TOOLS");
    ImGui::PopFont();
    ImGui::PushFont(F.small);
    TextColored(col::faint, "PC optimizer");
    ImGui::PopFont();
    ImGui::EndGroup();
    Gap(S(14));

    HealthReport hr = GetHealthReport();
    int crit = 0;
    for (auto& it : hr.items) if (it.sev == Severity::Critical) crit++;
    ClickerStatus cs = GetClickerStatus();
    MacroStatus ms = GetMacroStatus();
    BoostStatus bs = GetBoostStatus();
    ShaderHostInfo sh = GetShaderHostInfo();
    TimerResInfo ti = GetTimerResInfo();
    bool voiceOn = GetVoiceStatus().running;

    struct Item { int page; unsigned icon; const char* label; std::string badge; ImU32 badgeCol; };
    Item items[] = {
        {PAGE_HOME, IC_HOME, "Home", crit ? std::to_string(crit) : "", col::bad},
        {PAGE_BOOST, IC_BOOST, "Game Boost", bs.active ? "ON" : "", col::accentHi},
        {PAGE_TWEAKS, IC_TWEAKS, "Windows Tweaks", "", 0},
        {PAGE_NETWORK, IC_WIFI, "Network", "", 0},
        {PAGE_CLEANER, IC_CLEAN, "Cleaner", "", 0},
        {PAGE_STARTUP, IC_STARTUP, "Startup Apps", "", 0},
        {PAGE_CLICKER, IC_MOUSE, "Auto Clicker", cs.running ? "ON" : "", col::accentHi},
        {PAGE_MACROS, IC_KEYBOARD, "Macros", ms.recording ? "REC" : ms.playing ? "ON" : "", col::accentHi},
        {PAGE_VOICE, IC_MIC, "Voice Changer", voiceOn ? "ON" : "", col::accentHi},
        {PAGE_TIMER, IC_TIMER, "Timer Resolution", ti.holding ? "ON" : "", col::accentHi},
        {PAGE_SHADERS, IC_SHADER, "Shaders", sh.showing.empty() ? "" : "ON", col::accentHi},
        {PAGE_THEMES, IC_THEME, "Themes", "", 0},
        {PAGE_SPECS, IC_PC, "My PC", "", 0},
        {PAGE_SETTINGS, IC_SETTINGS, "Settings", "", 0},
    };
    // Row height from the room there is: 15 pages, two section labels and (if it fits) the Boost box.
    float spacing = ImGui::GetStyle().ItemSpacing.y;
    float labelsH = 2 * (S(4) + spacing + F.small->FontSize + spacing);
    float room = ImGui::GetWindowHeight() - ImGui::GetCursorPosY() - S(18) - labelsH;
    int rows = (int)(sizeof(items) / sizeof(items[0]));
    float navH = (room - S(64) - S(18)) / rows - spacing;          // keep the Boost box
    if (navH < S(30)) navH = room / rows - spacing;                 // or drop it
    navH = std::max(S(24), std::min(S(40), navH));
    for (auto& it : items) {
        if (it.page == PAGE_CLICKER) { Gap(S(4)); SectionLabel("  TOOLS"); }
        if (it.page == PAGE_SPECS) { Gap(S(4)); SectionLabel("  MORE"); }
        std::string icon = Icon(it.icon);
        if (NavItem(icon.c_str(), it.label, g_page == it.page, it.badge.c_str(), it.badgeCol, navH)) GoTo(it.page);
    }

    // Boost status at the bottom of the sidebar (left out when there's no room for it)
    float bottomH = S(64);
    float y = ImGui::GetWindowHeight() - bottomH - S(18);
    if (ImGui::GetCursorPosY() > y + S(4)) {
        ImGui::EndChild();
        ImGui::PopStyleColor();
        return;
    }
    ImGui::SetCursorPosY(y);
    ImVec2 bp = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    dl->AddRectFilled(bp, ImVec2(bp.x + w, bp.y + bottomH), col::card, S(10));
    ImGui::SetCursorScreenPos(ImVec2(bp.x + S(12), bp.y + S(10)));
    ImGui::BeginGroup();
    Settings& cfg = Cfg();
    ImU32 dc = bs.active ? col::accentHi : cfg.autoBoost ? col::tip : col::faint;
    Dot(dc, S(4.5f));
    ImGui::SameLine(0, S(8));
    ImGui::PushFont(F.bold);
    ImGui::TextUnformatted(bs.active ? "Boost is on" : cfg.autoBoost ? "Auto Boost ready" : "Auto Boost off");
    ImGui::PopFont();
    ImGui::PushFont(F.small);
    std::string sub = bs.active ? bs.game : cfg.autoBoost ? "Waiting for a game" : "Turn on in Game Boost";
    TextColored(col::muted, "%s", sub.c_str());
    ImGui::PopFont();
    ImGui::EndGroup();
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

// ------------------------------------------------------------------ toasts
static void Toasts() {
    auto toasts = ActiveToasts();
    if (toasts.empty()) return;
    ImGuiViewport* vp = ImGui::GetMainViewport();
    float y = vp->WorkPos.y + vp->WorkSize.y - S(20);
    double now = NowSeconds();
    for (int i = (int)toasts.size() - 1; i >= 0; i--) {
        auto& t = toasts[i];
        float age = (float)(now - t.born);
        float alpha = std::min(1.f, std::min(age * 5.f, (5.f - age) * 2.f));
        ImGui::PushFont(F.bold);
        float wrap = S(360);
        ImVec2 ts = ImGui::CalcTextSize(t.text.c_str(), nullptr, false, wrap);
        ImGui::PopFont();
        ImVec2 size(ts.x + S(56), ts.y + S(26));
        ImVec2 pos(vp->WorkPos.x + vp->WorkSize.x - size.x - S(20), y - size.y);
        y -= size.y + S(10);
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), WithAlpha(col::cardHi, alpha), S(10));
        dl->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), WithAlpha(SevColor(t.sev), alpha * 0.6f), S(10), 0, 1.f);
        dl->AddCircleFilled(ImVec2(pos.x + S(22), pos.y + size.y * 0.5f), S(5), WithAlpha(SevColor(t.sev), alpha));
        dl->AddText(F.bold, F.bold->FontSize, ImVec2(pos.x + S(38), pos.y + S(13)), WithAlpha(col::text, alpha), t.text.c_str(),
                    nullptr, wrap);
        g_animating = true;
    }
}

// ------------------------------------------------------------------ updates
// A slim bar at the top of every page when a new version is waiting (and a toast after updating).
static bool g_updateLater = false;

static void UpdateBanner() {
    static bool toasted = false;
    UpdateInfo u = GetUpdateInfo();
    if (!toasted && !u.justUpdatedFrom.empty()) {
        toasted = true;
        if (u.lastTryFailed) Toast(Severity::Warning, "The update couldn't be installed, so this is still " SP_APP_VERSION ". See Settings > Updates.");
        else Toast(Severity::Good, "Updated to XXX-TOOLS " SP_APP_VERSION ". See what's new in Settings > Updates.");
    }
    if (!u.ready || u.lastTryFailed || g_updateLater) return;
    BeginCard("##updatebar", 0, col::activeCard);
    ImGui::AlignTextToFramePadding();
    StatusIcon(Severity::Good, S(22));
    ImGui::SameLine(0, S(10));
    ImGui::AlignTextToFramePadding();
    TextBold("XXX-TOOLS %s is ready.", u.version.c_str());
    ImGui::SameLine();
    std::string first = u.notes.substr(0, u.notes.find('\n'));
    if (first.size() > 90) first = first.substr(0, 87) + "...";
    ImGui::AlignTextToFramePadding();
    TextColored(col::muted, "%s", first.c_str());
    float bw = S(120);
    ImGui::SameLine(ImGui::GetContentRegionMax().x - bw * 2 - S(10));
    std::string msg;
    if (Button("Update now", BTN_PRIMARY, ImVec2(bw, 0)) && !InstallUpdateNow(&msg)) Toast(Severity::Warning, msg);
    ImGui::SameLine(0, S(10));
    if (Button("Later", BTN_GHOST, ImVec2(bw, 0))) g_updateLater = true;
    EndCard();
}

// ------------------------------------------------------------------ hello
// "Hello!" over the window when it opens (at launch, or from the tray), then it fades away. Timed with ImGui's
// clock, which only runs while the window is drawn, so it plays when you can actually see it.
static std::atomic<bool> g_helloPending{true};   // true at launch
static double g_helloStart = -1;

void SayHello() { g_helloPending = true; }

static void HelloOverlay() {
    const double fadeIn = 0.25, hold = 1.2, fadeOut = 0.9;
    if (g_helloPending.exchange(false)) g_helloStart = ImGui::GetTime();
    if (g_helloStart < 0) return;
    double t = ImGui::GetTime() - g_helloStart;
    if (t > fadeIn + hold + fadeOut) {
        g_helloStart = -1;
        return;
    }
    float a = t < fadeIn ? (float)(t / fadeIn) : t < fadeIn + hold ? 1.f : (float)(1.0 - (t - fadeIn - hold) / fadeOut);
    a = a * a * (3.f - 2.f * a);   // smoothstep: eases in and out
    float rise = (float)(t / (fadeIn + hold + fadeOut)) * S(14);

    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const char* hello = "Hello!";
    std::string sub = std::string("XXX-TOOLS ") + SP_APP_VERSION;
    ImVec2 hs = F.big->CalcTextSizeA(F.big->FontSize, FLT_MAX, 0.f, hello);
    ImVec2 ss = F.body->CalcTextSizeA(F.body->FontSize, FLT_MAX, 0.f, sub.c_str());
    ImVec2 size(std::max(hs.x, ss.x) + S(80), hs.y + ss.y + S(44));
    ImVec2 c(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f - rise);
    ImVec2 p0(c.x - size.x * 0.5f, c.y - size.y * 0.5f), p1(c.x + size.x * 0.5f, c.y + size.y * 0.5f);
    dl->AddRectFilled(vp->WorkPos, ImVec2(vp->WorkPos.x + vp->WorkSize.x, vp->WorkPos.y + vp->WorkSize.y), WithAlpha(IM_COL32(0, 0, 0, 255), a * 0.35f));
    dl->AddRectFilled(p0, p1, WithAlpha(col::cardHi, a * 0.97f), S(18));
    dl->AddRect(p0, p1, WithAlpha(col::accent, a * 0.55f), S(18), 0, S(1.5f));
    dl->AddText(F.big, F.big->FontSize, ImVec2(c.x - hs.x * 0.5f, p0.y + S(20)), WithAlpha(col::accentHi, a), hello);
    dl->AddText(F.body, F.body->FontSize, ImVec2(c.x - ss.x * 0.5f, p0.y + S(24) + hs.y), WithAlpha(col::muted, a), sub.c_str());
    g_animating = true;
}

// ------------------------------------------------------------------ frame
void Frame() {
    std::lock_guard<std::recursive_mutex> lk(CfgMutex());
    g_animating = false;
    g_framesSinceNav++;

    UpdateBackground();
    DrawAppBackground();
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    bool picture = BackgroundLayerActive();
    if (picture) ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 0));   // let the picture / blood show through
    ImGui::Begin("##root", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar);
    if (picture) ImGui::PopStyleColor();
    Sidebar();
    ImGui::SameLine(0, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(30), S(24)));
    ImGui::BeginChild("##content", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    UpdateBanner();
    ImGui::PushID(g_page);
    switch (g_page) {
    case PAGE_HOME: PageHome(); break;
    case PAGE_BOOST: PageBoost(); break;
    case PAGE_TWEAKS: PageTweaks(); break;
    case PAGE_NETWORK: PageNetwork(); break;
    case PAGE_CLEANER: PageCleaner(); break;
    case PAGE_STARTUP: PageStartup(); break;
    case PAGE_CLICKER: PageClicker(); break;
    case PAGE_MACROS: PageMacros(); break;
    case PAGE_SPECS: PageSpecs(); break;
    case PAGE_SETTINGS: PageSettings(); break;
    case PAGE_SHADERS: PageShaders(); break;
    case PAGE_THEMES: PageThemes(); break;
    case PAGE_TIMER: PageTimer(); break;
    case PAGE_VOICE: PageVoice(); break;
    default: PageHome(); break;
    }
    ImGui::PopID();
    Gap(S(10));
    ImGui::EndChild();
    DrawOptimizeDialog();
    DrawGlobalModals();
    ImGui::End();
    Toasts();
    HelloOverlay();
    SetLiveMonitorFast(g_page == PAGE_HOME);
}

} // namespace ui
} // namespace sp
