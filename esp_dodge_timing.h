#pragma once
#include <algorithm>
#include <vector>
#include <cstdint>
#include <atomic>
#include "esp_geometry.h"

namespace esp_dodge_timing
{
struct VKeySendReceipt
{
    int key=-1, player=-1;
    bool active=false, observed=false, accepted=false;
    unsigned calls=0;

    void record(int sentKey,int sentPlayer,bool result)
    {
        if (!active || key!=sentKey || player!=sentPlayer) return;
        observed=true;
        accepted=accepted || result;
        ++calls;
    }
};

template<class Submit>
VKeySendReceipt captureVKeySend(VKeySendReceipt &current,int key,int player,Submit submit)
{
    const auto previous=current;
    current={key,player,true};
    submit();
    const auto receipt=current;
    current=previous;
    return receipt;
}

struct InputRecovery
{
    unsigned pending=15;
    template<class Submit>
    bool flush(Submit submit)
    {
        constexpr int releases[]={10002,10201,10101,10203};
        for (unsigned i=0;i<4;++i)
            if ((pending&(1u<<i)) && submit(releases[i])) pending&=~(1u<<i);
        return pending==0;
    }
};

struct AttackInputGate
{
    std::atomic<bool> needsRelease{false};

    void begin(bool leftHeld) { needsRelease.store(leftHeld); }

    bool block(int vKey, bool enabled, bool dodgeOwnsInput, bool leftHeld)
    {
        if (vKey==10101)
        {

            if (!leftHeld) needsRelease.store(false);
            return false;
        }
        if (vKey!=101) return false;
        if (!enabled) { needsRelease.store(false); return false; }
        if (dodgeOwnsInput)
        {
            needsRelease.store(leftHeld);
            return true;
        }
        if (!leftHeld) needsRelease.store(false);
        return needsRelease.load();
    }
};

inline bool isAssistSkill(int skillType)
{
    return skillType==8 || skillType==23;
}

enum class AssistResponse { None, Guard, Dodge };

inline AssistResponse assistResponse(bool guardEnabled, bool dodgeEnabled, bool blockable, bool guardReady)
{
    if (guardEnabled && blockable && guardReady) return AssistResponse::Guard;
    if (dodgeEnabled) return AssistResponse::Dodge;
    return guardEnabled && blockable ? AssistResponse::Guard : AssistResponse::None;
}

inline bool validMovementInput(int mask, int manual)
{
    return mask>0 && mask<=15 && (mask&5)!=5 && (mask&10)!=10 && (manual&~mask)==0;
}

struct ActionState
{
    uintptr_t action = 0, skill = 0;
    int id = -1, activationFrame = -1;
    bool dash = false, active = false;
};

inline bool actionBegan(const ActionState &before, const ActionState &after)
{
    return after.active && (!before.active || before.action!=after.action ||
        before.activationFrame!=after.activationFrame);
}

inline bool ownedActionContinues(const ActionState &started, const ActionState &current, bool skillUsing)
{
    return current.active && ((started.action==current.action && started.activationFrame==current.activationFrame) ||
        (skillUsing && started.skill && started.skill==current.skill));
}

inline bool actionStarted(const ActionState &before, const ActionState &after, bool inputAck)
{
    return inputAck && after.dash && after.active && (actionBegan(before,after) || !before.dash);
}

struct InputLatency
{
    float means[2]{};
    float maxima[2]{};
    unsigned samples[2]{};

    void record(bool chained, float elapsedMs)
    {
        const unsigned index=chained ? 1 : 0;
        means[index]+=(elapsedMs-means[index])/static_cast<float>(++samples[index]);
        maxima[index]=std::max(maxima[index],elapsedMs);
    }

    bool known(bool chained) const { return samples[chained ? 1 : 0]>0; }
    float estimate(bool chained, float fallbackMs) const
    {

        return known(chained) ? means[chained ? 1 : 0] : fallbackMs;
    }
};

struct RootVelocity
{
    esp_geometry::Vec3 position{}, velocity{};
    uint64_t positionTick=0, measuredTick=0;

    bool sample(esp_geometry::Vec3 current, uint64_t now, float minimumMs)
    {
        if (!positionTick)
        {
            position=current;
            positionTick=now;
            return false;
        }
        const auto elapsed=now-positionTick;
        if (elapsed<=1 || elapsed<minimumMs) return false;
        auto delta=current-position;
        delta.y=0;
        const auto measured=delta*(1000.0f/static_cast<float>(elapsed));
        const bool valid=elapsed<250 && esp_geometry::finite(measured) && esp_geometry::length(measured)<120.0f;
        if (valid)
        {
            velocity=measured;
            measuredTick=now;
        }
        else measuredTick=0;
        position=current;
        positionTick=now;
        return valid;
    }

    bool known(uint64_t now) const { return measuredTick && now-measuredTick<=100; }
};

inline esp_geometry::Vec3 predictionVelocity(bool nativeKnown, esp_geometry::Vec3 nativeVelocity,
                                            esp_geometry::Vec3 observedVelocity, bool variableMoveActive=false)
{

    const bool nativeMoving=esp_geometry::length(nativeVelocity)>.01f;
    return nativeKnown && (nativeMoving || variableMoveActive) ? nativeVelocity : observedVelocity;
}

struct ColliderMotion
{
    esp_geometry::Vec3 position{}, root{}, velocity{}, rootVelocity{};
    esp_geometry::Quat rotation{}, rotationRate{0,0,0,0};
    double sampleMs=-1, measuredMs=-1;
    float measuredIntervalMs=0;
    int64_t animationTick=-1;

    void sample(esp_geometry::Vec3 current, esp_geometry::Quat currentRotation,
                esp_geometry::Vec3 currentRoot, double nowMs, float inputFrameMs, int64_t currentTick=-1)
    {
        const double elapsed=nowMs-sampleMs;
        const bool tickKnown=currentTick>=0 && animationTick>=0;
        if (sampleMs>=0 && (elapsed<=0 || (tickKnown ? currentTick==animationTick : elapsed<inputFrameMs))) return;

        if (sampleMs>=0 && elapsed<=100 && (!tickKnown || currentTick>animationTick))
        {
            const float rate=1000.0f/static_cast<float>(elapsed);
            velocity=(current-position)*rate;
            rootVelocity=(currentRoot-root)*rate;
            auto previous=rotation;
            if (currentRotation.x*previous.x+currentRotation.y*previous.y+
                currentRotation.z*previous.z+currentRotation.w*previous.w<0)
                previous={-previous.x,-previous.y,-previous.z,-previous.w};
            rotationRate={(currentRotation.x-previous.x)*rate,(currentRotation.y-previous.y)*rate,
                          (currentRotation.z-previous.z)*rate,(currentRotation.w-previous.w)*rate};
            measuredMs=nowMs;
            measuredIntervalMs=static_cast<float>(elapsed);
        }
        else measuredMs=-1;
        position=current; rotation=currentRotation; root=currentRoot; sampleMs=nowMs;
        animationTick=currentTick;
    }

    bool known(double nowMs) const { return measuredMs>=0 && nowMs-measuredMs<=100; }

    esp_geometry::Quat predictRotation(esp_geometry::Quat current, float aheadMs) const
    {
        const float seconds=aheadMs/1000.0f;
        esp_geometry::Quat result{current.x+rotationRate.x*seconds,current.y+rotationRate.y*seconds,
                                  current.z+rotationRate.z*seconds,current.w+rotationRate.w*seconds};
        const float length=std::sqrt(result.x*result.x+result.y*result.y+result.z*result.z+result.w*result.w);
        return {result.x/length,result.y/length,result.z/length,result.w/length};
    }
};

struct VariableMotion
{
    int count=0, appliedIndex=-1, blend=0;
    bool position=false;
    double phase=0, framesPerMs=0;

    int frameAt(double aheadMs) const { return static_cast<int>(std::floor(phase+aheadMs*framesPerMs+.5)); }

    template<class Direction, class Speed>
    esp_geometry::Vec3 velocityAt(int index, Direction direction, Speed speed) const
    {
        if (index>=count && (index!=count || blend<=1)) return {};
        esp_geometry::Vec3 sum{};
        float speedSum=0;
        int samples=0;
        for (int i=index; i>index-blend && i>=0; --i)
            if (i<count) { sum=sum+direction(i); speedSum+=speed(i); ++samples; }
        return samples ? sum*(speedSum/(samples*samples)) : esp_geometry::Vec3{};
    }

    template<class Direction, class Speed>
    esp_geometry::Vec3 displacement(double aheadMs, Direction direction, Speed speed) const
    {
        if (position)
            return direction(std::min(count-1,frameAt(aheadMs)))-
                (appliedIndex>=0 ? direction(appliedIndex) : esp_geometry::Vec3{});
        esp_geometry::Vec3 delta{};
        double cursor=phase, end=phase+aheadMs*framesPerMs;
        for (int index=frameAt(0); cursor<end && index<=count; ++index)
        {
            const double next=std::min(end,index+.5);
            const float seconds=static_cast<float>((next-cursor)/framesPerMs/1000.0);
            delta=delta+velocityAt(index,direction,speed)*seconds;
            cursor=next;
        }
        return delta;
    }
};

inline esp_geometry::Vec3 relativeColliderDisplacement(esp_geometry::Vec3 rootDelta,
                                                       const ColliderMotion &motion,float aheadMs)
{
    return rootDelta+(motion.velocity-motion.rootVelocity)*(aheadMs/1000.0f);
}

struct WindowKey
{
    uintptr_t skill=0, clip=0;
    int motion=0, direction=0;
    int64_t speed=0;
    bool operator==(const WindowKey &other) const
    {
        return skill==other.skill && clip==other.clip && motion==other.motion &&
            direction==other.direction && speed==other.speed;
    }
};

struct AttackEpoch
{
    uintptr_t clip=0;
    uint64_t playback=0, window=0;
    bool operator==(const AttackEpoch &other) const
    {
        return clip==other.clip && playback==other.playback && window==other.window;
    }
    bool operator!=(const AttackEpoch &other) const { return !(*this==other); }
};

struct EffectiveWindow
{
    WindowKey key;
    float beginMs=0, endMs=0, latencyMs=0;
    unsigned samples=0;
    bool known=false, beginKnown=false;
    bool protectionVerified=false;
    float successfulContactMs=0;
    unsigned successfulContacts=0;

    bool hasSuccessfulContact() const
    {
        return successfulContacts && !protectionVerified && successfulContactMs>=beginMs &&
            (!known || successfulContactMs<endMs);
    }
    bool hasTimingTarget() const { return known || hasSuccessfulContact(); }
    float targetPhaseMs() const
    {
        return hasSuccessfulContact() ? successfulContactMs : (beginMs+endMs)*0.5f;
    }
};

inline bool protectionCovers(const EffectiveWindow &window, float elapsedMs, float aheadMs, bool closed)
{
    const float atHit=elapsedMs+aheadMs;
    return !closed && window.known && window.protectionVerified && atHit>=window.beginMs && atHit<window.endMs;
}

inline bool recordSuccessfulContact(EffectiveWindow &profile, float elapsedMs)
{

    if (!profile.beginKnown || profile.protectionVerified || elapsedMs<profile.beginMs ||
        (profile.known && elapsedMs>=profile.endMs)) return false;
    profile.successfulContactMs+=(elapsedMs-profile.successfulContactMs)/
        static_cast<float>(++profile.successfulContacts);
    return true;
}

inline bool recordWindow(EffectiveWindow &profile, float begin, float end, float latency,
                         bool protectionVerified=false, bool endObserved=true)
{
    if (!endObserved) return false;

    if (profile.protectionVerified && !protectionVerified) return false;
    if (profile.known && profile.protectionVerified!=protectionVerified) profile.samples=0;
    const float weight=1.0f/static_cast<float>(++profile.samples);
    profile.beginMs+=(begin-profile.beginMs)*weight;
    profile.endMs+=(end-profile.endMs)*weight;
    profile.latencyMs+=(latency-profile.latencyMs)*weight;
    profile.known=true;
    profile.beginKnown=true;
    profile.protectionVerified=protectionVerified;
    return true;
}

inline float animationTickDuration(float nativeMs, float observedMs)
{
    return nativeMs>0 ? nativeMs : observedMs;
}

inline EffectiveWindow sharedMotionWindow(const std::vector<EffectiveWindow> &profiles,
                                          uintptr_t skill, int direction, int64_t speed)
{
    EffectiveWindow shared;
    bool found=false;
    float successfulTotal=0;
    unsigned successfulContacts=0;
    const bool verified=std::any_of(profiles.begin(),profiles.end(),[&](const auto &profile) {
        return profile.known && profile.protectionVerified && profile.key.skill==skill && profile.key.speed==speed;
    });
    for (const auto &profile : profiles)
    {
        if (!profile.hasTimingTarget() || profile.key.skill!=skill || profile.key.speed!=speed) continue;
        if (verified && !profile.protectionVerified) continue;
        if (!found)
        {
            shared=profile;
            shared.known=false;
            found=true;
        }
        else
        {
            if (shared.key.clip!=profile.key.clip || shared.key.motion!=profile.key.motion) return {};
            shared.beginMs=std::max(shared.beginMs,profile.beginMs);
            shared.latencyMs=std::max(shared.latencyMs,profile.latencyMs);
        }
        if (profile.known)
        {
            shared.endMs=shared.known ? std::min(shared.endMs,profile.endMs) : profile.endMs;
            shared.known=true;
        }
        if (profile.hasSuccessfulContact())
        {
            successfulTotal+=profile.successfulContactMs*profile.successfulContacts;
            successfulContacts+=profile.successfulContacts;
        }
    }
    if (!found || (shared.known && shared.endMs<=shared.beginMs)) return {};
    if (!shared.known) shared.endMs=shared.beginMs;
    shared.successfulContacts=successfulContacts;
    shared.successfulContactMs=successfulContacts ? successfulTotal/successfulContacts : 0;
    if (!shared.hasTimingTarget()) return {};
    shared.key.direction=direction;
    return shared;
}

inline double startupObservationDeadline(double requestMs, float inputLatencyMs, float inputFrameMs)
{
    return requestMs+inputLatencyMs+inputFrameMs;
}

inline float contactSearchLead(const std::vector<EffectiveWindow> &profiles, float inputLatencyMs, float frameMs)
{
    float lead=inputLatencyMs*2.0f+frameMs;
    for (const auto &profile : profiles)
        if (profile.beginKnown)
            lead=std::max(lead,inputLatencyMs+
                (profile.hasTimingTarget() ? profile.targetPhaseMs() : profile.beginMs)+frameMs);
    return lead;
}

struct MotionScale
{
    float tick=0;
    esp_geometry::Vec3 scale{1,1,1};
    bool enabled=true;
    bool known=true;
    bool runtime=false;
    bool linear=false;
    bool keepVelocity=false;
    bool noMoveChange=false;
    esp_geometry::Vec3 velocity{};
    float acceleration=0, secondsPerTick=0, speedRate=1;
    uintptr_t argument=0;
    int modifyType=-1;
};

inline esp_geometry::Vec3 linearMotionVelocity(const MotionScale &command, float tick)
{
    const float speed=esp_geometry::length(command.velocity);
    if (!(speed>0)) return {};
    const float seconds=std::max(0.0f,tick-command.tick)*command.secondsPerTick;
    return command.velocity*(std::max(0.0f,speed+command.acceleration*seconds)/speed);
}

inline esp_geometry::Vec3 linearMotionDisplacement(const MotionScale &command, float from, float to)
{
    const float speed=esp_geometry::length(command.velocity);
    if (!(speed>0)) return {};
    const auto distance=[&](float tick) {
        float seconds=std::max(0.0f,tick-command.tick)*command.secondsPerTick;
        if (command.acceleration<0) seconds=std::min(seconds,-speed/command.acceleration);
        return speed*seconds+0.5f*command.acceleration*seconds*seconds;
    };
    return command.velocity*((distance(to)-distance(from))*command.speedRate/speed);
}

inline bool motionCommandsUnchanged(const std::vector<MotionScale> &commands, float from, float to)
{
    return std::none_of(commands.begin(),commands.end(),[&](const auto &command) {
        return !command.noMoveChange && command.tick>from && command.tick<=to;
    });
}


template<class Visit>
bool motionIntervals(const std::vector<MotionScale> &commands, float from, float to, Visit visit)
{
    MotionScale active;
    active.enabled=commands.empty();
    const auto activate=[&](MotionScale command) {
        if (command.noMoveChange) return;
        if (command.keepVelocity)
        {
            if (command.known && active.known && active.enabled && !active.linear) return;
            command.known=command.known && active.known && (!active.enabled || active.linear);
            command.velocity=active.enabled ? linearMotionVelocity(active,command.tick) : esp_geometry::Vec3{};
        }
        active=command;
    };
    float cursor=from;
    auto append=[&](float end) {
        if (end>cursor && !active.known) return false;
        if (active.enabled && end>cursor)
        {
            if (!visit(active,cursor,end)) return false;
        }
        cursor=end;
        return true;
    };
    for (const auto &command : commands)
    {
        if (command.tick<=from) { activate(command); continue; }
        if (command.tick>=to) break;
        if (!append(command.tick)) return false;
        activate(command);
    }
    return append(to);
}

template<class Sample>
bool curveDisplacement(const std::vector<MotionScale> &commands, float from, float to,
                       Sample sample, esp_geometry::Vec3 &delta)
{
    delta={};
    return motionIntervals(commands,from,to,[&](const MotionScale &active,float begin,float end) {
        if (active.linear)
        {
            delta=delta+linearMotionDisplacement(active,begin,end);
            return true;
        }
        esp_geometry::Vec3 a,b;
        if (!sample(begin,a) || !sample(end,b)) return false;
        const auto d=b-a;
        delta=delta+esp_geometry::Vec3{d.x*active.scale.x,d.y*active.scale.y,d.z*active.scale.z};
        return true;
    });
}

inline bool attemptExpired(double nowMs, double deadlineMs, bool timed,
                           bool samePlayback, bool actionConfirmed, bool inputAccepted=false)
{
    return timed && !actionConfirmed && ((!samePlayback && !inputAccepted) || nowMs>=deadlineMs);
}

inline bool contactMovedBeyondWindow(double hitClockMs,double requestClockMs,float latencyMs,
                                     float endMs,bool endKnown,bool movementOnly)
{
    return endKnown && !movementOnly && hitClockMs>=requestClockMs+latencyMs+endMs;
}

inline bool dodgePhaseAvailable(bool nativeReady, bool pending, bool handled, bool failed)
{
    return nativeReady && !pending && !handled && !failed;
}

inline bool geometryFallbackAllowed(bool timedWaiting, bool timedClear, float impactMs, bool currentAttack=false)
{
    return !timedWaiting && (currentAttack || !timedClear || impactMs<=0);
}

inline bool shouldDefendPhase(bool blockable, bool contactKnown, float hitAheadMs, float leadMs,
                              bool pending, bool covered, bool waitingForDodge)
{
    return blockable && contactKnown && hitAheadMs>=0 && hitAheadMs<=leadMs &&
        !pending && !covered && !waitingForDodge;
}

struct GuardPlan
{
    uint64_t request=0, playback=0;
    uintptr_t actor=0, clip=0;
    int actionId=-1, stage=-1;
    bool skillObject=false, active=false, sent=false, started=false;
    double queuedClockMs=0, sentClockMs=0, hitClockMs=0, releaseClockMs=0;
    bool assist=false;
};

struct GuardTiming
{
    uintptr_t local=0;
    int instanceId=-1;
    uint64_t sequence=0;
    unsigned samples=0;
    float latencyMs=0, sampleGapMs=0, frameMs=0;
    double sampleClockMs=0;
    GuardPlan plan;

    bool sample(uintptr_t actor, int instance, double now, float inputFrameMs)
    {
        frameMs=inputFrameMs;
        const bool changed=local!=actor || instanceId!=instance;
        if (changed)
        {
            local=actor;
            instanceId=instance;
            samples=0;
            latencyMs=0;
            sampleClockMs=0;
            plan={};
        }
        sampleGapMs=sampleClockMs>0 ? static_cast<float>(now-sampleClockMs) : inputFrameMs;
        if (inputFrameMs>0) sampleGapMs=std::min(sampleGapMs,inputFrameMs);
        sampleClockMs=now;
        return changed;
    }

    float leadMs(float inputFrameMs, bool reserveInputFrame=true) const
    {
        if (!samples && inputFrameMs<=0) return -1;
        const float latency=samples ? latencyMs : inputFrameMs;
        return reserveInputFrame ? std::max(latency,inputFrameMs)+std::max(inputFrameMs,sampleGapMs) : latency+sampleGapMs;
    }

    uint64_t arm(GuardPlan next, bool held, double now)
    {
        const bool same=plan.active && plan.actor==next.actor && plan.clip==next.clip &&
            plan.playback==next.playback && plan.actionId==next.actionId && plan.stage==next.stage;
        if (same && (held || !plan.sent))
        {
            plan.hitClockMs=next.hitClockMs;
            plan.releaseClockMs=plan.sent && !plan.started ?
                std::max(next.releaseClockMs,plan.sentClockMs+frameMs) : next.releaseClockMs;
            return plan.request;
        }
        next.request=++sequence;
        next.queuedClockMs=now;
        next.active=true;
        next.sent=next.started=held;
        plan=next;
        return plan.request;
    }

    bool valid(uint64_t request, double now) const
    {
        return plan.active && plan.request==request && now<plan.releaseClockMs;
    }

    bool dispatch(uint64_t request, double now)
    {
        if (!valid(request,now) || plan.sent) return false;
        plan.sent=true;
        plan.sentClockMs=now;
        plan.releaseClockMs=std::max(plan.releaseClockMs,now+frameMs);
        return true;
    }

    bool holdingContact(double now) const
    {
        return valid(plan.request,now) && plan.sent;
    }

    bool awaitingStartup(double now) const
    {
        return holdingContact(now) && !plan.started;
    }

    bool actionStarted(uintptr_t actor, int actionId, bool blocking, double now)
    {
        if (actor!=local || actionId!=203 || !blocking || !valid(plan.request,now) ||
            !plan.sent || plan.started || now<plan.queuedClockMs) return false;
        plan.started=true;
        latencyMs=static_cast<float>(now-plan.queuedClockMs);
        ++samples;
        return true;
    }

    bool sourceChanged(uintptr_t actor)
    {

        if (!plan.active || plan.skillObject || plan.actor!=actor) return false;
        plan.active=false;
        return true;
    }
};

inline bool hasUpcomingAttack(int lastAttackTick, int currentTick, int nextTicksAway, bool activeNow)
{
    return activeNow || nextTicksAway<0 || lastAttackTick>=currentTick+nextTicksAway;
}

struct AttackFrame
{
    int tick = 0;
    uintptr_t data = 0;
    bool active = false;
    bool sweeping = false;
};

struct AttackWindow
{
    int startTick = 0;
    int endTick = 0;
    bool sweeping = false;
    int closeTick = -1;
};


inline std::vector<AttackWindow> attackWindows(const std::vector<AttackFrame> &frames,
                                              int clipEndTick)
{
    std::vector<AttackWindow> windows;
    AttackWindow current;
    bool open = false;
    for (const AttackFrame &frame : frames)
    {
        if (open && (!frame.active || frame.tick-current.endTick>2))
        {
            current.closeTick=frame.tick;
            windows.push_back(current);
            open=false;
        }
        if (!frame.active) continue;
        if (!open)
        {
            current={frame.tick,frame.tick,frame.sweeping,-1};
            open=true;
        }
        else
        {
            current.endTick=frame.tick;
            current.sweeping=current.sweeping || frame.sweeping;
        }
    }
    if (open)
    {
        current.closeTick=clipEndTick>current.endTick ? clipEndTick : -1;
        windows.push_back(current);
    }
    return windows;
}

enum class ContactResult { Clear, Hit, Unknown };
struct ContactEvidence
{
    ContactResult result;
    explicit ContactEvidence(bool complete) : result(complete ? ContactResult::Clear : ContactResult::Unknown) {}

    bool observe(ContactResult next, bool approximate=false)
    {
        if (result==ContactResult::Hit) return true;
        if (!approximate && next==ContactResult::Hit) result=ContactResult::Hit;
        else if (approximate || next==ContactResult::Unknown) result=ContactResult::Unknown;
        return result==ContactResult::Hit;
    }
};
struct Contact
{
    ContactResult result = ContactResult::Clear;
    float aheadMs = -1.0f;
};

template<class Query>
Contact firstContact(float startMs, float endMs, float tickMs, Query query)
{
    float previous=std::max(0.0f,startMs);
    for (float ahead=std::max(0.0f,startMs); ahead<endMs; ahead+=tickMs)
    {
        const ContactResult result=query(ahead);
        if (result==ContactResult::Unknown) return {result,ahead};
        if (result==ContactResult::Hit)
        {
            float low=previous,high=ahead;
            while (high-low>tickMs/16.0f)
            {
                const float middle=(low+high)*0.5f;
                const ContactResult refined=query(middle);

                if (refined==ContactResult::Unknown) return {result,high};
                if (refined==ContactResult::Hit) high=middle;
                else low=middle;
            }
            return {result,high};
        }
        previous=ahead;
    }
    return {};
}

struct DispatchWindow
{
    float preferredInMs;
    float latestInMs;
    bool movementOnly=false;
};

inline DispatchWindow dispatchWindow(float hitAheadMs, float inputLatencyMs,
                                     float effectiveBeginMs, float effectiveEndMs,
                                      bool calibrating=false, bool allowMovementOnly=false,
                                      float calibrationBeginMs=0, float targetPhaseMs=-1,
                                      bool allowImmediateEscape=false)
{
    DispatchWindow result;
    if (calibrating)
        result={hitAheadMs-inputLatencyMs-calibrationBeginMs,hitAheadMs-inputLatencyMs};
    else if (allowMovementOnly && hitAheadMs-inputLatencyMs-effectiveBeginMs<0 &&
        hitAheadMs>inputLatencyMs)
        result={0.0f,hitAheadMs-inputLatencyMs,true};
    else result={hitAheadMs-inputLatencyMs-(targetPhaseMs>=0 ? targetPhaseMs : (effectiveBeginMs+effectiveEndMs)*0.5f),
                 hitAheadMs-inputLatencyMs-effectiveBeginMs};
    if (allowImmediateEscape && result.latestInMs<0) return {0,0,true};
    return result;
}
}
