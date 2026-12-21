#include "widgets.h"
#include "theme.h"
#include "imgui_internal.h"
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <algorithm>

namespace sp {
namespace ui {

Fonts F;
float g_scale = 1.f;
bool g_animating = false;

ImVec4 V4(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); }

ImU32 WithAlpha(ImU32 c, float a) {
    ImU32 alpha = (ImU32)(std::max(0.f, std::min(1.f, a)) * ((c >> IM_COL32_A_SHIFT) & 0xFF));
    return (c & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
}

static ImU32 Lerp(ImU32 a, ImU32 b, float t) {
    ImVec4 x = V4(a), y = V4(b);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t,
                                                 x.w + (y.w - x.w) * t));
}

ImU32 SevColor(Severity s) {
    switch (s) {
    case Severity::Critical: return col::bad;
    case Severity::Warning: return col::warn;
    case Severity::Tip: return col::tip;
    default: return col::good;
    }
}

const char* SevLabel(Severity s) {
    switch (s) {
    case Severity::Critical: return "Fix this";
    case Severity::Warning: return "Should fix";
    case Severity::Tip: return "Tip";
    default: return "Good";
    }
}

std::string Icon(unsigned cp) {
    if (!F.icons) return std::string();
    char buf[5] = {0};
    if (cp < 0x80) buf[0] = (char)cp;
    else if (cp < 0x800) { buf[0] = (char)(0xC0 | (cp >> 6)); buf[1] = (char)(0x80 | (cp & 0x3F)); }
    else { buf[0] = (char)(0xE0 | (cp >> 12)); buf[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); buf[2] = (char)(0x80 | (cp & 0x3F)); }
    return buf;
}

// ------------------------------------------------------------------ layout
void PageHeader(const char* title, const char* subtitle) {
    ImGui::PushFont(F.title);
    ImGui::PushStyleColor(ImGuiCol_Text, col::text);
    ImGui::TextUnformatted(title);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    if (subtitle && *subtitle) {
        ImGui::PushStyleColor(ImGuiCol_Text, col::muted);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
        ImGui::TextWrapped("%s", subtitle);
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }
    Gap(S(14));
}

bool BeginCard(const char* id, float width, ImU32 bgCol) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, bgCol ? bgCol : PanelColor());
    ImGui::PushStyleColor(ImGuiCol_Border, col::border);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, S(12));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(18), S(16)));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.f);
    bool open = ImGui::BeginChild(id, ImVec2(width, 0),
                                  ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding,
                                  ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
    return open;
}

void EndCard(bool gapAfter) {
    ImGui::EndChild();
    if (gapAfter) Gap(S(14));
}

void CardTitle(const char* title, const char* subtitle, unsigned icon) {
    ImGui::PushFont(F.h2);
    if (icon && F.icons) {
        ImGui::PushStyleColor(ImGuiCol_Text, col::accent);
        ImGui::TextUnformatted(Icon(icon).c_str());
        ImGui::PopStyleColor();
        ImGui::SameLine(0, S(10));
    }
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
    if (subtitle && *subtitle) {
        ImGui::PushStyleColor(ImGuiCol_Text, col::muted);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
        ImGui::TextWrapped("%s", subtitle);
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }
    Gap(S(6));
}

void SectionLabel(const char* text) {
    ImGui::PushFont(F.small);
    ImGui::PushStyleColor(ImGuiCol_Text, col::faint);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void Gap(float px) { ImGui::Dummy(ImVec2(0, px)); }

// Width for two cards side by side. Measured from the left edge of the content
// region so the second card of a row gets the same width as the first.
float HalfWidth() {
    float full = ImGui::GetWindowContentRegionMax().x - ImGui::GetWindowContentRegionMin().x;
    return (full - S(14)) * 0.5f;
}

// ------------------------------------------------------------------ text
void TextColored(ImU32 c, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    ImGui::PushStyleColor(ImGuiCol_Text, c);
    ImGui::TextV(fmt, ap);
    ImGui::PopStyleColor();
    va_end(ap);
}

void TextMuted(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    ImGui::PushStyleColor(ImGuiCol_Text, col::muted);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
    ImGui::TextWrappedV(fmt, ap);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    va_end(ap);
}

void TextWrappedColored(ImU32 c, const std::string& s, float wrapWidth) {
    float w = wrapWidth > 0 ? wrapWidth : ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleColor(ImGuiCol_Text, c);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w);
    ImGui::TextUnformatted(s.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

void TextBold(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    ImGui::PushFont(F.bold);
    ImGui::TextV(fmt, ap);
    ImGui::PopFont();
    va_end(ap);
}

void Tooltip(const char* text) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(10), S(8)));
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(S(340));
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
        ImGui::PopStyleVar();
    }
}

void HelpMarker(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, col::faint);
    ImGui::TextUnformatted(F.icons ? Icon(IC_INFO).c_str() : "(?)");
    ImGui::PopStyleColor();
    Tooltip(text);
}

// ------------------------------------------------------------------ controls
bool Button(const char* label, ButtonKind kind, ImVec2 size, bool enabled) {
    ImU32 b = col::accent, bh = col::accentHi, ba = col::accentLo, t = col::onAccent;
    switch (kind) {
    case BTN_SECONDARY: b = col::btn; bh = col::btnHi; ba = col::btnAct; t = col::text; break;
    case BTN_DANGER: b = col::dangerBg; bh = col::dangerHi; ba = col::dangerAct; t = col::bad; break;
    case BTN_GHOST: b = col::rgb(0x000000, 0); bh = col::hover; ba = col::ghostAct; t = col::accentHi; break;
    case BTN_GOOD: b = col::goodBtn; bh = col::goodBtnHi; ba = col::goodBtnAct; t = col::white; break;
    default: break;
    }
    ImGui::PushStyleColor(ImGuiCol_Button, b);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, bh);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ba);
    ImGui::PushStyleColor(ImGuiCol_Text, t);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(16), S(9)));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, S(8));
    if (!enabled) ImGui::BeginDisabled();
    ImGui::PushFont(F.bold);
    bool r = ImGui::Button(label, size);
    ImGui::PopFont();
    if (!enabled) ImGui::EndDisabled();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);
    return r && enabled;
}

bool SmallButton(const char* label, ButtonKind kind, bool enabled) {
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(10), S(5)));
    ImU32 b = kind == BTN_PRIMARY ? col::accent : kind == BTN_DANGER ? col::dangerBg : col::btn;
    ImU32 bh = kind == BTN_PRIMARY ? col::accentHi : kind == BTN_DANGER ? col::dangerHi : col::btnHi;
    ImU32 t = kind == BTN_PRIMARY ? col::onAccent : kind == BTN_DANGER ? col::bad : col::text;
    if (kind == BTN_GHOST) { b = col::rgb(0, 0); bh = col::hover; t = col::accentHi; }
    ImGui::PushStyleColor(ImGuiCol_Button, b);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, bh);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, bh);
    ImGui::PushStyleColor(ImGuiCol_Text, t);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, S(6));
    if (!enabled) ImGui::BeginDisabled();
    bool r = ImGui::Button(label);
    if (!enabled) ImGui::EndDisabled();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);
    return r && enabled;
}

bool Toggle(const char* id, bool* v, bool enabled) {
    ImGuiID sid = ImGui::GetID(id);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = S(24), w = S(44), r = h * 0.5f;
    ImGui::PushID(id);
    bool clicked = ImGui::InvisibleButton("##toggle", ImVec2(w, h));
    bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    if (clicked && enabled) *v = !*v;
    ImGuiStorage* st = ImGui::GetStateStorage();
    float target = *v ? 1.f : 0.f;
    float t = st->GetFloat(sid, target);
    float step = ImGui::GetIO().DeltaTime * 10.f;
    if (std::fabs(target - t) > 0.001f) {
        t += std::max(-step, std::min(step, target - t));
        g_animating = true;
    } else t = target;
    st->SetFloat(sid, t);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImU32 bgc = Lerp(col::toggleOff, col::accent, t);
    if (hovered && enabled) bgc = Lerp(bgc, col::white, 0.08f);
    if (!enabled) bgc = WithAlpha(bgc, 0.35f);
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), bgc, r);
    float kx = p.x + r + t * (w - 2 * r);
    ImU32 knob = Lerp(col::white, col::knobOn, t);   // dark knob on a light (white) accent
    dl->AddCircleFilled(ImVec2(kx, p.y + r), r - S(3.5f), enabled ? knob : WithAlpha(knob, 0.5f), 24);
    return clicked && enabled;
}

bool SettingRow(const char* id, const char* title, const char* desc, bool* v, bool enabled, const char* badge, ImU32 badgeCol) {
    float avail = ImGui::GetContentRegionAvail().x;
    float toggleW = S(44);
    float textW = avail - toggleW - S(20);
    ImVec2 start = ImGui::GetCursorPos();
    ImGui::BeginGroup();
    ImGui::PushFont(F.bold);
    if (!enabled) ImGui::PushStyleColor(ImGuiCol_Text, col::faint);
    ImGui::TextUnformatted(title);
    if (!enabled) ImGui::PopStyleColor();
    ImGui::PopFont();
    if (badge && *badge) {
        ImGui::SameLine(0, S(8));
        Pill(badge, badgeCol ? badgeCol : col::accent);
    }
    if (desc && *desc) TextWrappedColored(col::muted, desc, textW);
    ImGui::EndGroup();
    float groupH = ImGui::GetItemRectSize().y;
    ImVec2 end = ImGui::GetCursorPos();
    ImGui::SetCursorPos(ImVec2(start.x + avail - toggleW, start.y + std::max(0.f, (groupH - S(24)) * 0.5f)));
    bool changed = Toggle(id, v, enabled);
    ImGui::SetCursorPos(end);
    Gap(S(4));
    return changed;
}

bool LinkText(const char* label) {
    ImGui::PushStyleColor(ImGuiCol_Text, col::accentHi);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    bool hovered = ImGui::IsItemHovered();
    if (hovered) {
        ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(a.x, b.y), b, col::accentHi, 1.f);
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    return hovered && ImGui::IsMouseClicked(0);
}

void Pill(const char* text, ImU32 c, bool filled) {
    ImGui::PushFont(F.small);
    ImVec2 ts = ImGui::CalcTextSize(text);
    ImVec2 pad(S(8), S(2));
    ImVec2 p = ImGui::GetCursorScreenPos();
    float lineH = ImGui::GetTextLineHeight();
    p.y += S(1);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 b(p.x + ts.x + pad.x * 2, p.y + ts.y + pad.y * 2);
    dl->AddRectFilled(p, b, filled ? c : WithAlpha(c, 0.16f), S(20));
    dl->AddText(ImVec2(p.x + pad.x, p.y + pad.y), filled ? col::pillText : c, text);
    ImGui::Dummy(ImVec2(b.x - p.x, std::max(lineH, b.y - p.y)));
    ImGui::PopFont();
}

void Dot(ImU32 c, float radius) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = ImGui::GetTextLineHeight();
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + radius, p.y + h * 0.5f), radius, c, 16);
    ImGui::Dummy(ImVec2(radius * 2, h));
}

void StatusIcon(Severity s, float size) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImU32 c = SevColor(s);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 center(p.x + size * 0.5f, p.y + size * 0.5f);
    dl->AddCircleFilled(center, size * 0.5f, WithAlpha(c, 0.18f), 24);
    float k = size * 0.22f;
    if (s == Severity::Good) {
        dl->AddLine(ImVec2(center.x - k, center.y), ImVec2(center.x - k * 0.25f, center.y + k * 0.8f), c, S(2.2f));
        dl->AddLine(ImVec2(center.x - k * 0.25f, center.y + k * 0.8f), ImVec2(center.x + k * 1.1f, center.y - k * 0.8f), c, S(2.2f));
    } else if (s == Severity::Tip) {
        dl->AddCircleFilled(ImVec2(center.x, center.y - k * 0.9f), S(1.8f), c);
        dl->AddLine(ImVec2(center.x, center.y - k * 0.2f), ImVec2(center.x, center.y + k * 1.0f), c, S(2.2f));
    } else {
        dl->AddLine(ImVec2(center.x, center.y - k * 1.0f), ImVec2(center.x, center.y + k * 0.25f), c, S(2.4f));
        dl->AddCircleFilled(ImVec2(center.x, center.y + k * 0.95f), S(1.8f), c);
    }
    ImGui::Dummy(ImVec2(size, size));
}

void Spinner(float radius, ImU32 c) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float t = (float)ImGui::GetTime();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 center(p.x + radius, p.y + radius);
    float start = t * 6.f;
    dl->PathArcTo(center, radius - S(2), start, start + 4.2f, 24);
    dl->PathStroke(c, 0, S(2.5f));
    ImGui::Dummy(ImVec2(radius * 2, radius * 2));
    g_animating = true;
}

void Progress(float frac, float width, float height, ImU32 c) {
    frac = std::max(0.f, std::min(1.f, frac));
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + height), col::btn, height * 0.5f);
    if (frac > 0) dl->AddRectFilled(p, ImVec2(p.x + std::max(height, width * frac), p.y + height), c, height * 0.5f);
    ImGui::Dummy(ImVec2(width, height));
}

void Sparkline(const std::vector<float>& v, ImVec2 size, ImU32 c, float maxV) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(size);
    if (v.size() < 2) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    size_t n = v.size();
    float step = size.x / (float)(60 - 1);
    float x0 = p.x + size.x - step * (float)(n - 1);
    std::vector<ImVec2> pts;
    for (size_t i = 0; i < n; i++) {
        float val = std::max(0.f, std::min(maxV, v[i])) / maxV;
        pts.push_back(ImVec2(x0 + step * i, p.y + size.y - val * size.y));
    }
    for (size_t i = 0; i + 1 < n; i++) {
        ImVec2 a = pts[i], b = pts[i + 1];
        dl->AddQuadFilled(a, b, ImVec2(b.x, p.y + size.y), ImVec2(a.x, p.y + size.y), WithAlpha(c, 0.13f));
    }
    dl->AddPolyline(pts.data(), (int)pts.size(), c, 0, S(1.6f));
}

void Meter(const char* label, float pct, const std::string& value, ImU32 c, const std::vector<float>* hist) {
    float w = ImGui::GetContentRegionAvail().x;
    ImGui::PushFont(F.small);
    ImGui::PushStyleColor(ImGuiCol_Text, col::muted);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::PushFont(F.h2);
    ImGui::TextUnformatted(value.c_str());
    ImGui::PopFont();
    if (hist) Sparkline(*hist, ImVec2(w, S(34)), c);
    Gap(S(4));
    Progress(pct / 100.f, w, S(5), c);
}

void ScoreRing(int score, float radius) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 center(p.x + radius, p.y + radius);
    ImU32 c = score >= 85 ? col::good : score >= 60 ? col::warn : col::bad;
    float thick = S(9);
    const float a0 = 3.14159f * 0.75f, span = 3.14159f * 1.5f;
    dl->PathArcTo(center, radius - thick * 0.5f, a0, a0 + span, 48);
    dl->PathStroke(col::btn, 0, thick);
    dl->PathArcTo(center, radius - thick * 0.5f, a0, a0 + span * (score / 100.f), 48);
    dl->PathStroke(c, 0, thick);
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", score);
    ImGui::PushFont(F.big);
    ImVec2 ts = ImGui::CalcTextSize(buf);
    dl->AddText(ImVec2(center.x - ts.x * 0.5f, center.y - ts.y * 0.6f), col::text, buf);
    ImGui::PopFont();
    ImGui::PushFont(F.small);
    const char* sub = "out of 100";
    ImVec2 ss = ImGui::CalcTextSize(sub);
    dl->AddText(ImVec2(center.x - ss.x * 0.5f, center.y + ts.y * 0.42f), col::muted, sub);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(radius * 2, radius * 2));
}

bool NavItem(const char* icon, const char* label, bool selected, const char* badge, ImU32 badgeCol, float height) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    float h = height > 0 ? height : S(40);
    ImGui::PushID(label);
    bool clicked = ImGui::InvisibleButton("##nav", ImVec2(w, h));
    bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (selected) {
        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col::accentSoft, S(9));
        dl->AddRectFilled(ImVec2(p.x, p.y + S(10)), ImVec2(p.x + S(3), p.y + h - S(10)), col::accent, S(2));
    } else if (hovered) {
        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col::hover, S(9));
    }
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImU32 tc = selected ? col::text : (hovered ? col::text : col::muted);
    float x = p.x + S(14);
    if (icon && *icon) {
        ImVec2 is = ImGui::CalcTextSize(icon);
        dl->AddText(ImVec2(x, p.y + (h - is.y) * 0.5f + S(1)), selected ? col::accentHi : tc, icon);
        x += S(28);
    }
    ImGui::PushFont(selected ? F.bold : F.body);
    ImVec2 ls = ImGui::CalcTextSize(label);
    dl->AddText(ImVec2(x, p.y + (h - ls.y) * 0.5f), tc, label);
    ImGui::PopFont();
    if (badge && *badge) {
        ImGui::PushFont(F.small);
        ImVec2 bs = ImGui::CalcTextSize(badge);
        float bx = p.x + w - bs.x - S(24);
        float by = p.y + (h - bs.y) * 0.5f;
        dl->AddRectFilled(ImVec2(bx - S(7), by - S(2)), ImVec2(bx + bs.x + S(7), by + bs.y + S(2)), WithAlpha(badgeCol, 0.2f), S(10));
        dl->AddText(ImVec2(bx, by), badgeCol, badge);
        ImGui::PopFont();
    }
    return clicked;
}

bool Segmented(const char* id, int* value, const char* const* labels, int count, float width) {
    ImGui::PushID(id);
    float total = width > 0 ? width : ImGui::GetContentRegionAvail().x;
    float segW = total / count;
    float h = ImGui::GetFrameHeight() + S(4);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + total, p.y + h), col::frame, S(9));
    bool changed = false;
    for (int i = 0; i < count; i++) {
        ImGui::SetCursorScreenPos(ImVec2(p.x + segW * i, p.y));
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##seg", ImVec2(segW, h))) { if (*value != i) changed = true; *value = i; }
        bool hov = ImGui::IsItemHovered();
        ImGui::PopID();
        ImVec2 a(p.x + segW * i + S(3), p.y + S(3)), b(p.x + segW * (i + 1) - S(3), p.y + h - S(3));
        if (*value == i) dl->AddRectFilled(a, b, col::accent, S(7));
        else if (hov) dl->AddRectFilled(a, b, col::hover, S(7));
        ImGui::PushFont(*value == i ? F.bold : F.body);
        ImVec2 ts = ImGui::CalcTextSize(labels[i]);
        dl->AddText(ImVec2((a.x + b.x - ts.x) * 0.5f, (a.y + b.y - ts.y) * 0.5f), *value == i ? col::onAccent : col::muted, labels[i]);
        ImGui::PopFont();
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h));
    ImGui::Dummy(ImVec2(total, 0));
    ImGui::PopID();
    return changed;
}

bool StepperInt(const char* id, int* v, int minV, int maxV, int step, float width) {
    ImGui::PushID(id);
    ImGui::SetNextItemWidth(width);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(10), S(7)));
    bool changed = ImGui::InputInt("##v", v, step, step * 10);
    ImGui::PopStyleVar();
    if (*v < minV) *v = minV;
    if (*v > maxV) *v = maxV;
    ImGui::PopID();
    return changed;
}

void JobStatus(Job& job, bool showLines) {
    if (job.Running()) {
        Spinner(S(9), col::accent);
        ImGui::SameLine(0, S(8));
        std::string st = job.Status();
        TextColored(col::muted, "%s", st.empty() ? "Working..." : st.c_str());
        float p = job.Progress();
        if (p >= 0) Progress(p, ImGui::GetContentRegionAvail().x, S(5), col::accent);
    } else if (job.Finished()) {
        std::string st = job.Status();
        if (!st.empty()) {
            StatusIcon(job.Ok() ? Severity::Good : Severity::Warning, S(20));
            ImGui::SameLine(0, S(8));
            TextWrappedColored(job.Ok() ? col::text : col::warn, st);
        }
    }
    if (showLines && (job.Running() || job.Finished())) {
        for (auto& l : job.Lines()) {
            ImGui::PushFont(F.small);
            TextWrappedColored(col::muted, "  \xE2\x80\xA2 " + l);
            ImGui::PopFont();
        }
    }
}

} // namespace ui
} // namespace sp
