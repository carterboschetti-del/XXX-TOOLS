// XXX-TOOLS UI (Dear ImGui). Platform-neutral: the same code runs in the
// Windows app and in the Linux preview harness used for screenshots.
#pragma once

namespace sp {
namespace ui {

void Init();                       // call once after ImGui::CreateContext()
void BuildFonts(float dpiScale);   // (re)build the font atlas for a DPI scale
void ApplyStyle(float dpiScale);
void Frame();                      // draws the whole app for this frame
bool WantsAnimation();             // true while something on screen is animating
void SayHello();                   // "Hello!" over the window on the next frame you see, then it fades away
void GoTo(int page);
int CurrentPage();

} // namespace ui
} // namespace sp
