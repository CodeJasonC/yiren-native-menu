#include "menu/internal.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

using namespace theme;
using namespace ui;

namespace menu
{
namespace settings
{
static std::mutex s_fileMutex;

static std::wstring ConfigPath()
{
    wchar_t appData[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
    std::wstring dir;
    if (n > 0 && n < MAX_PATH)
        dir.assign(appData, n);
    else
    {
        wchar_t modulePath[MAX_PATH] = {};
        HMODULE module = nullptr;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                   GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&ConfigPath), &module) &&
            module && GetModuleFileNameW(module, modulePath, MAX_PATH))
        {
            dir = modulePath;
            size_t slash = dir.find_last_of(L"\\/");
            if (slash != std::wstring::npos)
                dir.resize(slash);
        }
    }
    if (dir.empty())
        dir = L".";
    dir += L"\\NebulaEsp";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\settings.ini";
}

static int ReadInt(const std::wstring &path, const wchar_t *section, const wchar_t *key, int fallback)
{
    return (int)GetPrivateProfileIntW(section, key, fallback, path.c_str());
}

static void WriteInt(const std::wstring &path, const wchar_t *section, const wchar_t *key, int value)
{
    wchar_t text[32];
    swprintf(text, sizeof(text) / sizeof(text[0]), L"%d", value);
    WritePrivateProfileStringW(section, key, text, path.c_str());
}

void Load()
{
    std::lock_guard<std::mutex> lock(s_fileMutex);
    std::wstring path = ConfigPath();
    S.esp = ReadInt(path, L"Vision", L"Enabled", S.esp ? 1 : 0) != 0;
    S.espBones = ReadInt(path, L"Vision", L"Bones", S.espBones ? 1 : 0) != 0;
    S.espBox = ReadInt(path, L"Vision", L"Box", S.espBox ? 1 : 0) != 0;
    S.espHealth = ReadInt(path, L"Vision", L"Health", S.espHealth ? 1 : 0) != 0;
    S.espEnergy = ReadInt(path, L"Vision", L"Energy", S.espEnergy ? 1 : 0) != 0;
    S.espShift = ReadInt(path, L"Vision", L"Shift", S.espShift ? 1 : 0) != 0;
    S.espSkills = ReadInt(path, L"Vision", L"Skills", S.espSkills ? 1 : 0) != 0;
    S.espDistance = ReadInt(path, L"Vision", L"Distance", S.espDistance ? 1 : 0) != 0;
    S.espState = ReadInt(path, L"Vision", L"State", S.espState ? 1 : 0) != 0;
    S.espAttack = ReadInt(path, L"Vision", L"Attack", S.espAttack ? 1 : 0) != 0;
    S.espHitboxes = ReadInt(path, L"Vision", L"Hitboxes", S.espHitboxes ? 1 : 0) != 0;
    S.espEscape = ReadInt(path, L"Vision", L"Escape", S.espEscape ? 1 : 0) != 0;
    S.espAttackPhase = ReadInt(path, L"Vision", L"AttackPhase", S.espAttackPhase ? 1 : 0) != 0;
    S.autoBackStep = ReadInt(path, L"Vision", L"AutoBackStep", S.autoBackStep ? 1 : 0) != 0;
    S.autoBlueTop = ReadInt(path, L"Vision", L"AutoBlueTop", S.autoBlueTop ? 1 : 0) != 0;
    S.autoParry = ReadInt(path, L"Vision", L"AutoParry", S.autoParry ? 1 : 0) != 0;
    S.autoOffense = ReadInt(path, L"Vision", L"AutoOffense", S.autoOffense ? 1 : 0) != 0;
    S.autoGrab = ReadInt(path, L"Vision", L"AutoGrab", S.autoGrab ? 1 : 0) != 0;
    S.autoCounter = ReadInt(path, L"Vision", L"AutoCounter", S.autoCounter ? 1 : 0) != 0;
    S.autoInterruptGrab = ReadInt(path, L"Vision", L"AutoInterruptGrab",
        S.autoInterruptGrab ? 1 : 0) != 0;
    S.autoBreakOnEscape = ReadInt(path, L"Vision", L"AutoBreakOnEscape",
        S.autoBreakOnEscape ? 1 : 0) != 0;
    S.autoPunishDodge = ReadInt(path, L"Vision", L"AutoPunishDodge",
        S.autoPunishDodge ? 1 : 0) != 0;
    S.autoPunishDodgeGap = ReadInt(path, L"Vision", L"AutoPunishDodgeGap",
        S.autoPunishDodgeGap ? 1 : 0) != 0;
    S.autoCounterMinEndurance = std::clamp(
        ReadInt(path, L"Vision", L"AutoCounterMinEndurance", S.autoCounterMinEndurance),
        0, 5);
    S.skillParamEnabled = ReadInt(path, L"Vision", L"SkillParamEnabled",
                                   S.skillParamEnabled ? 1 : 0) != 0;
    S.autoDefendAssist = ReadInt(path, L"Vision", L"AutoDefendAssist",
        S.autoDefendAssist ? 1 : 0) != 0;
    S.autoDodgeAssist = ReadInt(path, L"Vision", L"AutoDodgeAssist", S.autoDodgeAssist ? 1 : 0) != 0;
    S.skillParamCharacter = ReadInt(path, L"Vision", L"SkillParamCharacter",
                                    S.skillParamCharacter);
    S.skillParamSkill = ReadInt(path, L"Vision", L"SkillParamSkill",
                                S.skillParamSkill);
    S.skillParamAngle = std::clamp(ReadInt(path, L"Vision", L"SkillParamAngle360",
                                           S.skillParamAngle), 1, 360);
    S.skillParamRange = std::clamp(ReadInt(path, L"Vision", L"SkillParamRange",
                                           S.skillParamRange), 1, 20);
    S.skillParamSpeed = std::clamp(ReadInt(path, L"Vision", L"SkillParamSpeed",
                                           S.skillParamSpeed), 0, 200);
    S.aiPilot = ReadInt(path, L"Vision", L"AIPilot", S.aiPilot ? 1 : 0) != 0;

    S.pveEnabled = false;
    S.espFly = false;
    S.damageHook = false;
    S.attackRange = false;

    int r = std::clamp(ReadInt(path, L"Vision", L"BoneR", 255), 0, 255);
    int g = std::clamp(ReadInt(path, L"Vision", L"BoneG", 51), 0, 255);
    int b = std::clamp(ReadInt(path, L"Vision", L"BoneB", 51), 0, 255);
    S.espBoneCol[0] = r / 255.0f;
    S.espBoneCol[1] = g / 255.0f;
    S.espBoneCol[2] = b / 255.0f;
    S.espBoneCol[3] = 1.0f;

    int n = ReadInt(path, L"Hotkeys", L"Menu", S.menuVK);
    if (n > 0 && n < 0xFF) S.menuVK = n;
    n = ReadInt(path, L"Hotkeys", L"Vision", S.visionVK);
    if (n > 0 && n < 0xFF) S.visionVK = n;
    n = ReadInt(path, L"Hotkeys", L"EndGame", S.endGameVK);
    if (n > 0 && n < 0xFF) S.endGameVK = n;
}

void Save()
{
    std::lock_guard<std::mutex> lock(s_fileMutex);
    std::wstring path = ConfigPath();
    WriteInt(path, L"Vision", L"Enabled", S.esp ? 1 : 0);
    WriteInt(path, L"Vision", L"Bones", S.espBones ? 1 : 0);
    WriteInt(path, L"Vision", L"Box", S.espBox ? 1 : 0);
    WriteInt(path, L"Vision", L"Health", S.espHealth ? 1 : 0);
    WriteInt(path, L"Vision", L"Energy", S.espEnergy ? 1 : 0);
    WriteInt(path, L"Vision", L"Shift", S.espShift ? 1 : 0);
    WriteInt(path, L"Vision", L"Skills", S.espSkills ? 1 : 0);
    WriteInt(path, L"Vision", L"Distance", S.espDistance ? 1 : 0);
    WriteInt(path, L"Vision", L"State", S.espState ? 1 : 0);
    WriteInt(path, L"Vision", L"Attack", S.espAttack ? 1 : 0);
    WriteInt(path, L"Vision", L"Hitboxes", S.espHitboxes ? 1 : 0);
    WriteInt(path, L"Vision", L"Escape", S.espEscape ? 1 : 0);
    WriteInt(path, L"Vision", L"AttackPhase", S.espAttackPhase ? 1 : 0);
    WriteInt(path, L"Vision", L"AutoBackStep", S.autoBackStep ? 1 : 0);
    WriteInt(path, L"Vision", L"AutoBlueTop", S.autoBlueTop ? 1 : 0);
    WriteInt(path, L"Vision", L"AutoDefendAssist", S.autoDefendAssist ? 1 : 0);
    WriteInt(path, L"Vision", L"AutoDodgeAssist", S.autoDodgeAssist ? 1 : 0);
    WriteInt(path, L"Vision", L"AutoParry", S.autoParry ? 1 : 0);
    WriteInt(path, L"Vision", L"AutoOffense", S.autoOffense ? 1 : 0);
    WriteInt(path, L"Vision", L"AutoGrab", S.autoGrab ? 1 : 0);
    WriteInt(path, L"Vision", L"AutoCounter", S.autoCounter ? 1 : 0);
    WriteInt(path, L"Vision", L"AutoInterruptGrab", S.autoInterruptGrab ? 1 : 0);
    WriteInt(path, L"Vision", L"AutoBreakOnEscape", S.autoBreakOnEscape ? 1 : 0);
    WriteInt(path, L"Vision", L"AutoPunishDodge", S.autoPunishDodge ? 1 : 0);
    WriteInt(path, L"Vision", L"AutoPunishDodgeGap", S.autoPunishDodgeGap ? 1 : 0);
    WriteInt(path, L"Vision", L"AutoCounterMinEndurance", S.autoCounterMinEndurance);
    WriteInt(path, L"Vision", L"SkillParamEnabled", S.skillParamEnabled ? 1 : 0);
    WriteInt(path, L"Vision", L"SkillParamCharacter", S.skillParamCharacter);
    WriteInt(path, L"Vision", L"SkillParamSkill", S.skillParamSkill);
    WriteInt(path, L"Vision", L"SkillParamAngle360", S.skillParamAngle);
    WriteInt(path, L"Vision", L"SkillParamRange", S.skillParamRange);
    WriteInt(path, L"Vision", L"SkillParamSpeed", S.skillParamSpeed);
    WriteInt(path, L"Vision", L"AIPilot", S.aiPilot ? 1 : 0);
    WriteInt(path, L"Vision", L"Fly", S.espFly ? 1 : 0);
    WriteInt(path, L"Vision", L"DamageHook", S.damageHook ? 1 : 0);
    WriteInt(path, L"Vision", L"AttackRange", S.attackRange ? 1 : 0);
    auto toByte = [](float v) {
        if (!(v >= 0.0f)) return 0;
        if (v > 1.0f) v = 1.0f;
        return (int)(v * 255.0f + 0.5f);
    };
    WriteInt(path, L"Vision", L"BoneR", toByte(S.espBoneCol[0]));
    WriteInt(path, L"Vision", L"BoneG", toByte(S.espBoneCol[1]));
    WriteInt(path, L"Vision", L"BoneB", toByte(S.espBoneCol[2]));
    WriteInt(path, L"Hotkeys", L"Menu", S.menuVK);
    WriteInt(path, L"Hotkeys", L"Vision", S.visionVK);
    WriteInt(path, L"Hotkeys", L"EndGame", S.endGameVK);
}
}

static const char *KeyName(int vk)
{
    static char out[64];
    if (vk == VK_PAUSE) return "Pause";
    if (vk == 0)
    {
        strcpy_s(out, "None");
        return out;
    }
    if (vk == VK_XBUTTON1)
    {
        strcpy_s(out, "鼠标下侧键");
        return out;
    }
    if (vk == VK_XBUTTON2)
    {
        strcpy_s(out, "鼠标上侧键");
        return out;
    }
    UINT scan = MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_VSC);
    wchar_t wide[64] = {};
    if (scan && GetKeyNameTextW((LONG)(scan << 16), wide, IM_ARRAYSIZE(wide)) > 0)
    {
        if (WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, sizeof(out), nullptr, nullptr) > 0)
            return out;
    }
    snprintf(out, sizeof(out), "VK 0x%02X", vk & 0xFF);
    return out;
}

static bool CaptureHotkey(int *vk, bool *capturing)
{
    if (!vk || !capturing || !*capturing)
        return false;
    for (int code = 1; code < 0xFF; ++code)
    {
        if (code == VK_LBUTTON || code == VK_RBUTTON || code == VK_MBUTTON)
            continue;
        if ((GetAsyncKeyState(code) & 1) == 0)
            continue;
        if (code == VK_ESCAPE)
            *capturing = false;
        else
        {
            *vk = code;
            *capturing = false;
            settings::Save();
            return true;
        }
        break;
    }
    return false;
}

static bool HotkeyButton(const char *label, int *vk, bool *capturing, unsigned icon, bool fullWidth)
{
    if (!vk || !capturing)
        return false;
    char text[160];
    if (!label[0])
        snprintf(text, sizeof(text), "%s", *capturing ? "..." : KeyName(*vk));
    else if (*capturing)
        snprintf(text, sizeof(text), "%s: press a key... (Esc cancels)", label);
    else
        snprintf(text, sizeof(text), "%s: %s", label, KeyName(*vk));
    const ImVec2 size=!label[0] ? ImVec2(std::max(dp(70),Measure(F.semibold,dp(kTextS),text).x+dp(20)),dp(22)) :
        fullWidth ? ImVec2(-1,0) : ImVec2(0,0);
    if (Button(text, icon, *capturing ? Btn_Primary : Btn_Ghost, size))
    {
        *capturing = true;
        return false;
    }
    return CaptureHotkey(vk, capturing);
}

bool HotkeyRow(const char *label, int *vk, bool *capturing, unsigned icon)
{
    return HotkeyButton(label, vk, capturing, icon, true);
}

bool HotkeyChip(const char *label, int *vk, bool *capturing, unsigned icon)
{
    return HotkeyButton(label, vk, capturing, icon, false);
}

bool HotkeyCheckbox(const char *label, bool *value, int *vk, bool *capturing)
{
    bool changed=false;
    const char *keyText=capturing && *capturing ? "..." : KeyName(*vk);
    const ImVec2 keyTextSize=Measure(F.semibold,dp(kTextS),keyText);
    const float keyWidth=std::max(dp(70),keyTextSize.x+dp(20));
    ImGui::PushID(label);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding,ImVec2(dp(4),0));
    if (ImGui::BeginTable("##hotkey_toggle",3,ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings))
    {
        ImGui::TableSetupColumn("##label",ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("##key",ImGuiTableColumnFlags_WidthFixed,keyWidth);
        ImGui::TableSetupColumn("##toggle",ImGuiTableColumnFlags_WidthFixed,dp(28));
        ImGui::TableNextRow(0,dp(30));
        ImGui::TableNextColumn();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY()+dp(6));
        ImGui::TextUnformatted(label);
        ImGui::TableNextColumn();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY()+dp(4));
        if (capturing) changed=HotkeyButton("",vk,capturing,0,false);
        else
        {
            const ImVec2 position=ImGui::GetCursorScreenPos();
            const ImVec2 end(position.x+keyWidth,position.y+dp(22));
            ImGui::Dummy(ImVec2(keyWidth,dp(22)));
            ImDrawList *draw=ImGui::GetWindowDrawList();
            draw->AddRectFilled(position,end,Col(P.field),dp(5));
            draw->AddRect(position,end,Col(P.borderStrong),dp(5));
            draw->AddText(F.semibold,dp(kTextS),ImVec2(position.x+(keyWidth-keyTextSize.x)*.5f,
                position.y+(dp(22)-keyTextSize.y)*.5f),Col(P.textDim),keyText);
        }
        ImGui::TableNextColumn();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY()+dp(7));
        changed=ToggleMini("##enabled",value) || changed;
        ImGui::EndTable();
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
    return changed;
}
}
