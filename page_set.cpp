#include "menu/internal.h"

using namespace theme;
using namespace ui;

namespace menu
{
void SetPage()
{
    if (BeginGroup("##set_hotkeys", icon::Keyboard, "热键设置"))
    {
        HotkeyRow("菜单显示", &S.menuVK, &S.captureMenuKey, icon::Keyboard);
        ImGui::Dummy(ImVec2(0, dp(3)));
        HotkeyRow("显示开关", &S.visionVK, &S.captureVisionKey, icon::Eye);
        ImGui::Dummy(ImVec2(0, dp(3)));
        HotkeyRow("结束游戏", &S.endGameVK, &S.captureEndGameKey, icon::Warning);
    }
    EndGroup();
}
}
