#include "menu/internal.h"
#include "intro_skip.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>

extern std::atomic<int> g_uiLocalEndurance;
extern std::atomic<int> g_uiLocalEnduranceMax;
extern std::atomic<int> g_uiLocalEnduranceItemValue;

using namespace theme;
using namespace ui;

namespace menu
{
void HelperPage()
{
    if (BeginGroup("##helper_quickstart", icon::Sparkle, "快速开局"))
    {
        if (Button("跳过剧情CG", icon::Zap, Btn_Ghost, ImVec2(-1, 0)))
            intro_skip::Request();
        ImGui::Dummy(ImVec2(0, dp(4)));
        if (Button("跳过新手教程", icon::Flag, Btn_Ghost, ImVec2(-1, 0)))
            intro_skip::RequestTutorialSkip();
    }
    EndGroup();
}

void CombatPage()
{
    if (BeginGroup("##combat_auto", icon::Game, "自动进攻"))
    {
        if (Checkbox("自动进攻", &S.autoOffense)) settings::Save();
        ImGui::BeginDisabled(!S.autoOffense);
        if (Checkbox("自动擒拿", &S.autoGrab)) settings::Save();
        if (Checkbox("自动防御反击", &S.autoCounter)) settings::Save();
        ImGui::BeginDisabled(!S.autoCounter);
        char label[64] = {};
        snprintf(label, sizeof(label), "少于 %d 颗体力直接解", S.autoCounterMinEndurance);
        float threshold = static_cast<float>(S.autoCounterMinEndurance);
        if (Slider(label, &threshold, 0.0f, 5.0f, ""))
        {
            S.autoCounterMinEndurance = static_cast<int>(std::lround(threshold));
            settings::Save();
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if (Checkbox("自动反中断擒拿", &S.autoInterruptGrab)) settings::Save();
        if (Checkbox("自动蓝顶", &S.autoBlueTop)) settings::Save();
        if (Checkbox("自动断招", &S.autoBreakOnEscape)) settings::Save();
        if (Checkbox("普攻抓垫步", &S.autoPunishDodge)) settings::Save();
        ImGui::BeginDisabled(!S.autoPunishDodge);
        if (Checkbox("使用垫步", &S.autoPunishDodgeGap)) settings::Save();
        ImGui::EndDisabled();
    }
    EndGroup();
}

void EvadePage()
{
    if (BeginGroup("##evade_auto", icon::Zap, "自动闪避"))
    {
        if (Checkbox("自动闪避", &S.autoBackStep)) settings::Save();
        ImGui::BeginDisabled(!S.autoBackStep);
        if (Checkbox("自动闪避身外身", &S.autoDodgeAssist)) settings::Save();
        ImGui::EndDisabled();
    }
    EndGroup();
}

void BlockPage()
{
    if (BeginGroup("##block_auto", icon::Shield, "自动格挡"))
    {
        if (Checkbox("自动格挡", &S.autoParry)) settings::Save();
        ImGui::BeginDisabled(!S.autoParry);
        if (Checkbox("自动防御身外身", &S.autoDefendAssist)) settings::Save();
        ImGui::EndDisabled();
    }
    EndGroup();
}
}
