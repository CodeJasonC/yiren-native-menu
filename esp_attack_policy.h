#pragma once
#include "esp_dodge_timing.h"

namespace esp_attack_policy
{
struct Classification
{
    bool assist, qer, grab, normal, skill, dodgeable, qe, ultimate;
};

enum class Action { Guard, Grab, Counter, AntiInterrupt, BlueTop, SelfCancel, OwnSkillBreak, DodgePunish };

inline bool ownsManualAttack(Action action)
{
    return action==Action::Grab || action==Action::Counter || action==Action::DodgePunish;
}

inline bool matchesAttackAction(Action kind,int requestedKey,int skillKey,int skillType,bool blockingAttack)
{
    if (kind==Action::Counter && (blockingAttack || skillType==10)) return true;
    if (kind==Action::Grab && skillType==7) return true;
    return skillKey==requestedKey;
}

struct BlueTopPhase
{
    uint64_t window=0, request=0;
    int stage=-2, key=0;
    bool pending=false, started=false;
    double failedClockMs=-1;
    unsigned attempts=0;

    bool matches(uint64_t currentWindow,int currentStage) const
    { return window==currentWindow && stage==currentStage; }

    bool ready(uint64_t currentWindow,int currentStage,double clockMs,float inputFrameMs) const
    {
        return !matches(currentWindow,currentStage) || (!pending && !started &&
            (failedClockMs<0 || (inputFrameMs>0 && clockMs-failedClockMs>=inputFrameMs)));
    }

    void queued(uint64_t currentWindow,int currentStage,uint64_t id,int vKey)
    {
        if (!matches(currentWindow,currentStage)) *this={};
        window=currentWindow; stage=currentStage; request=id; key=vKey;
        pending=true; started=false; ++attempts;
    }

    bool confirm(uint64_t id)
    {
        if (request!=id || !pending) return false;
        pending=false; started=true; failedClockMs=-1;
        return true;
    }

    bool fail(uint64_t id,double clockMs)
    {
        if (request!=id || !pending) return false;
        pending=false; failedClockMs=clockMs;
        return true;
    }
};

struct QECandidate
{
    int key=0, slot=0;
    uintptr_t skill=0;
    float startupMs=0, hitAheadMs=-1;
};

inline const QECandidate *selectQE(const std::vector<QECandidate> &skills,float latestStartupMs=-1,
                                  bool requireHit=false,int failedKey=0)
{
    const QECandidate *best=nullptr;
    for (const auto &skill : skills)
    {
        if ((latestStartupMs>=0 && skill.startupMs>latestStartupMs) ||
            (requireHit && skill.hitAheadMs<0)) continue;
        if (!best) { best=&skill; continue; }
        if ((skill.hitAheadMs>=0)!=(best->hitAheadMs>=0))
        { if (skill.hitAheadMs>=0) best=&skill; continue; }
        if (failedKey && (skill.key==failedKey)!=(best->key==failedKey))
        { if (skill.key!=failedKey) best=&skill; continue; }
        if (skill.startupMs<best->startupMs || (skill.startupMs==best->startupMs &&
            skill.hitAheadMs>=0 && skill.hitAheadMs<best->hitAheadMs)) best=&skill;
    }
    return best;
}

inline bool offenseAllowed(bool pendingDodge,bool imminentContact,bool ultimateActive)
{ return !pendingDodge && !imminentContact && !ultimateActive; }

inline bool contactRequiresDefense(double hitClockMs,double endClockMs,double clockMs,float leadMs,bool guarded)
{ return endClockMs>clockMs && hitClockMs-clockMs<=leadMs && !guarded; }

template<class Settings>
bool actionEnabled(const Settings &settings, Action action)
{
    if (action==Action::Guard) return settings.autoParry;
    if (action==Action::AntiInterrupt) return settings.autoInterruptGrab;
    if (action==Action::BlueTop) return settings.autoBlueTop;
    if (action==Action::SelfCancel) return settings.autoParry || settings.autoBackStep;
    if (action==Action::OwnSkillBreak) return settings.autoBreakOnEscape;
    if (action==Action::DodgePunish) return settings.autoPunishDodge;
    return settings.autoOffense && (action==Action::Grab ? settings.autoGrab : settings.autoCounter);
}

template<class Attack>
Classification classify(const Attack &attack)
{
    const bool assist=attack.assistOrigin || esp_dodge_timing::isAssistSkill(attack.skillType);
    const bool qer=attack.skillType==2 || attack.skillType==3 || attack.actionId==103 ||
        attack.actionId==104 || attack.actionId==105 || attack.actionId==204 || attack.actionId==211;
    const bool grab=attack.attackType==1 || attack.attackType==2 || attack.attackType==3 ||
        attack.actionId==102 || attack.skillType==7;
    const bool normal=!grab && !assist && (attack.actionId==101 || (!qer && attack.skillType==1));
    const bool skill=qer || assist;
    const bool ultimate=attack.skillType==3 || attack.actionId==105;
    const bool qe=!assist && !grab && !ultimate &&
        (attack.skillType==2 || attack.actionId==103 || attack.actionId==104);
    return {assist,qer,grab,normal,skill,normal || skill || attack.nativeLive,qe,ultimate};
}

template<class Settings, class Attack>
bool blueTopPreferred(const Settings &settings, const Attack &attack, bool qeReady,
                      bool activeBlueTop, bool alreadyAttempted)
{
    const auto kind=classify(attack);
    return settings.autoBlueTop && (kind.normal || kind.qe) &&
        (activeBlueTop || (qeReady && !alreadyAttempted));
}

template<class Settings, class Attack>
bool guardEnabled(const Settings &settings, const Attack &attack)
{
    const auto kind=classify(attack);
    return settings.autoParry && kind.skill && !kind.grab && !kind.normal && !kind.ultimate &&
        (!kind.assist || settings.autoDefendAssist);
}

template<class Settings, class Attack>
bool dodgeEnabled(const Settings &settings, const Attack &attack, bool guardReady, bool blueTopPriority=false)
{
    if (!settings.autoBackStep) return false;
    const auto kind=classify(attack);
    if (blueTopPriority && (kind.normal || kind.qe)) return false;
    if (kind.ultimate) return !kind.assist || settings.autoDodgeAssist;
    if (!kind.assist) return !(guardReady && guardEnabled(settings,attack));
    return esp_dodge_timing::assistResponse(settings.autoParry && settings.autoDefendAssist,
        settings.autoDodgeAssist,!kind.grab,guardReady)==esp_dodge_timing::AssistResponse::Dodge;
}
}
