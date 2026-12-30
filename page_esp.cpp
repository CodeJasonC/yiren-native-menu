#include "menu/internal.h"
#include "imgui_shared.h"
#include <windows.h>

using namespace theme;
using namespace ui;


namespace menu
{
void VisionPage()
{
    if (BeginGroup("##vision_master", icon::Eye, "Vision"))
    {
        ImGui::TextUnformatted("总开关");
        ImGui::Dummy(ImVec2(0, dp(2)));
        if (HotkeyCheckbox("启用 ESP", &S.esp, &S.visionVK, &S.captureVisionKey))
            settings::Save();
    }
    EndGroup();

    ImGui::Dummy(ImVec2(0, dp(2)));
    if (BeginGroup("##vision_features", icon::Layers, "显示内容"))
    {
        if (BeginColumns("##vision_flags", 0.5f))
        {
            if (CheckboxColor("显示骨骼", &S.espBones, S.espBoneCol)) settings::Save();
            if (Checkbox("显示方框", &S.espBox)) settings::Save();
            if (Checkbox("显示血量", &S.espHealth)) settings::Save();
            if (Checkbox("显示精力", &S.espEnergy)) settings::Save();
            if (Checkbox("显示受击闪恢复", &S.espShift)) settings::Save();
            if (Checkbox("显示攻击碰撞体", &S.espHitboxes)) settings::Save();
            NextColumn();
            if (Checkbox("显示技能状态", &S.espSkills)) settings::Save();
            if (Checkbox("显示距离", &S.espDistance)) settings::Save();
            if (Checkbox("显示状态", &S.espState)) settings::Save();
            if (Checkbox("显示攻击信息", &S.espAttack)) settings::Save();
            if (Checkbox("显示脱离方向", &S.espEscape)) settings::Save();
            if (Checkbox("显示攻击阶段", &S.espAttackPhase)) settings::Save();
            EndColumns();
        }
    }
    EndGroup();

}

void PVEPage()
{
    if (BeginGroup("##pve_master", icon::Shield, "PVE 总开关"))
    {
        if (Checkbox("启用 PVE 功能", &S.pveEnabled) && !S.pveEnabled)
        {
            S.espFly = false;
            S.damageHook = false;
            S.attackRange = false;
            settings::Save();
        }
    }
    EndGroup();

    ImGui::Dummy(ImVec2(0, dp(2)));
    ImGui::BeginDisabled(!S.pveEnabled);
    if (BeginGroup("##pve_fly", icon::Keyboard, "飞天"))
    {
        int key=VK_F6;
        if (HotkeyCheckbox("启用飞天", &S.espFly, &key)) settings::Save();
    }
    EndGroup();

    ImGui::Dummy(ImVec2(0, dp(2)));
    if (BeginGroup("##pve_damage", icon::Zap, "伤害倍数"))
    {
        int key=VK_F7;
        if (HotkeyCheckbox("启用伤害倍数", &S.damageHook, &key)) settings::Save();
    }
    EndGroup();

    ImGui::Dummy(ImVec2(0, dp(2)));
    if (BeginGroup("##pve_range", icon::Zap, "范围扩大"))
    {
        int key=VK_F8;
        if (HotkeyCheckbox("启用范围扩大", &S.attackRange, &key)) settings::Save();
    }
    EndGroup();
    ImGui::EndDisabled();
}
}
