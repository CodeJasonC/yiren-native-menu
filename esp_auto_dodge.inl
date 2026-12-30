
CombatCollider translatedDodgeCollider(const CombatCollider &current, V3 displacement)
{
    CombatCollider predicted=current;
    predicted.shape.position=predicted.shape.position+displacement;
    auto fixed=[](float value) { return static_cast<int64_t>(std::llround(static_cast<double>(value)*4294967296.0)); };
    predicted.position.x+=fixed(displacement.x);
    predicted.position.y+=fixed(displacement.y);
    predicted.position.z+=fixed(displacement.z);
    return predicted;
}

CombatCollider predictDodgeCollider(const CombatCollider &current, float aheadMs,const V3 *rootDelta=nullptr)
{
    const V3 displacement=rootDelta ? esp_dodge_timing::relativeColliderDisplacement(*rootDelta,current.motion,aheadMs) :
        current.motion.velocity*(aheadMs/1000.0f);
    CombatCollider predicted=translatedDodgeCollider(current,displacement);
    auto fixed=[](float value) { return static_cast<int64_t>(std::llround(static_cast<double>(value)*4294967296.0)); };
    const Q4 next=current.motion.predictRotation(current.shape.rotation,aheadMs);
    predicted.shape.rotation=next;
    predicted.rotation={fixed(next.x),fixed(next.y),fixed(next.z),fixed(next.w)};
    return predicted;
}

bool localBackStepReady(void *localPlayer, SkillInfo *available=nullptr, const wchar_t **reason=nullptr)
{
    if (reason) *reason=L"input_api_unavailable";
    if (!localPlayer || !checkSkillCanUseMethod || !canUseSkillVKeyMethod || !offActorVKeyCom) return false;
    if (!canUseLocalVKey(localPlayer,201,nullptr,reason)) return false;
    if (reason) *reason=L"skill_model_unavailable";
    const auto skills=getActorSkillInfos(localPlayer,4,16);
    for (const SkillInfo &skill : skills)
    {
        if (skill.binding!=L"空格" || skill.usingSkill || !skill.cdKnown ||
            !std::isfinite(skill.cd) || skill.cd>.001f) continue;
        void *args[]={nullptr};
        void *exception=nullptr;
        void *result=runtimeInvoke(checkSkillCanUseMethod,reinterpret_cast<void *>(skill.runtimeKey),args,&exception);
        void *value=!exception && result ? objectUnbox(result) : nullptr;
        if (value && readAt<uint8_t>(value,0)!=0)
        {
            if (available) *available=skill;
            if (reason) *reason=L"ready";
            return true;
        }
    }
    return false;
}

void logDodgeUnavailable(const CombatSample &enemy, void *localPlayer, const wchar_t *reason)
{
    auto &history=combatHistory[enemy.actor];
    if (history.dodgeUnavailableWindow==enemy.dodgeWindow) return;
    history.dodgeUnavailableWindow=enemy.dodgeWindow;
    const auto action=readDodgeAction(localPlayer);
    combatLogBuffer+=L"ESP dodge unavailable actor="+getActorDisplayName(enemy.actor)+
        L" tick="+std::to_wstring(GetTickCount64())+L" skill="+std::to_wstring(enemy.attack.skillId)+
        L" window="+std::to_wstring(enemy.dodgeWindow)+L" reason="+reason+
        L" local_action_id="+std::to_wstring(action.id)+L" local_action="+getActorActionName(localPlayer)+L"\r\n";
}

bool localNormalAttackReady(void *localPlayer)
{
    if (!checkSkillCanUseMethod)
        return false;
    const auto skills=getActorSkillInfos(localPlayer,-1,128);
    for (const SkillInfo &skill : skills)
    {
        if (skill.usingSkill)
            continue;
        if (getSkillActionId(reinterpret_cast<void *>(skill.runtimeKey))!=101)
            continue;
        if (skill.cdKnown && (!std::isfinite(skill.cd) || skill.cd>.001f))
            continue;
        void *args[]={nullptr};
        void *exception=nullptr;
        void *result=runtimeInvoke(checkSkillCanUseMethod,
                                   reinterpret_cast<void *>(skill.runtimeKey),args,&exception);
        void *value=!exception && result ? objectUnbox(result) : nullptr;
        if (value && readAt<uint8_t>(value,0)!=0)
            return true;
    }
    return false;
}

bool nativeQESkillReady(void *localPlayer,void *skill,int vKey,bool requireLocalGate)
{
    if (!skill || !checkSkillCanUseMethod ||
        (offSkillIsUsing && readAt<uint8_t>(skill,offSkillIsUsing))) return false;
    void *args[]={nullptr};
    void *exception=nullptr;
    void *result=runtimeInvoke(checkSkillCanUseMethod,skill,args,&exception);
    void *value=!exception && result ? objectUnbox(result) : nullptr;
    return value && readAt<uint8_t>(value,0)!=0 &&
        (!requireLocalGate || canUseLocalVKey(localPlayer,vKey,nullptr));
}

bool localQESkillContact(void *localPlayer,void *skill,int vKey,const CombatSample &enemy,float &hitAheadMs,
                         float startupMs=-1)
{
    if (!getActionInfoMethod || !getStateMotionMethod || !getSkillDefaultIndexMethod ||
        !getActorMotionClipMethod || !nativeAnimationTickField || !nativeInputFrameField) return false;
    void *manager=invokeObject(dataConfigManagerGetInstance,nullptr);
    void *args[]={&vKey};
    void *exception=nullptr;
    void *info=manager ? runtimeInvoke(getActionInfoMethod,manager,args,&exception) : nullptr;
    void *indexValue=invokeObject(getSkillDefaultIndexMethod,skill);
    if (!info || exception || !indexValue) return false;
    int index=std::max(0,readAt<int>(objectUnbox(indexValue),0)-1);
    void *stateArgs[]={&index};
    void *motionValue=runtimeInvoke(getStateMotionMethod,info,stateArgs,&exception);
    if (exception || !motionValue) return false;
    int motionId=readAt<int>(objectUnbox(motionValue),0);
    void *clip=nullptr;
    void *clipArgs[]={&motionId,&clip};
    void *found=runtimeInvoke(getActorMotionClipMethod,localPlayer,clipArgs,&exception);
    if (exception || !found || !readAt<uint8_t>(objectUnbox(found),0) || !clip) return false;
    int64_t tickRaw=0, inputRaw=0;
    fieldStaticGetValue(nativeAnimationTickField,&tickRaw);
    fieldStaticGetValue(nativeInputFrameField,&inputRaw);
    const float tickMs=fixScalar(tickRaw)*1000.0f;
    const float inputMs=startupMs>=0 ? startupMs : fixScalar(inputRaw)*1000.0f;
    if (!(tickMs>0 && inputMs>0)) return false;
    std::vector<CombatCollider> hurt;
    int activeCount=0;
    const bool hurtComplete=readCombatColliders(enemy.actor,true,hurt,activeCount);
    if (hurt.empty()) return false;
    V3 root;
    Q4 rotation;
    if (!combatRoot(localPlayer,root,rotation)) return false;
    CombatSample planned;
    planned.actor=localPlayer;
    planned.clip=clip;
    planned.position=root;
    planned.animationTick=0;
    planned.animationMsPerTick=tickMs;
    DodgeRootTrajectory ownPath,targetPath;
    readDodgeRootTrajectory(planned,esp_geometry::rotate(rotation,{0,0,1}),ownPath,true);
    V3 targetForward;
    const bool targetPathKnown=enemy.animationTimingKnown && skillParamInitialForward(enemy,targetForward) &&
        readDodgeRootTrajectory(enemy,targetForward,targetPath);
    const auto timeline=readClipAttackWindows(clip);
    int budget=192;
    uintptr_t loadedData=0;
    bool shapesComplete=false;
    std::vector<CombatCollider> attacks;
    for (const auto &window : timeline.windows)
    {
        if (window.closeTick<0) continue;
        const auto contact=esp_dodge_timing::firstContact(window.startTick*tickMs,window.closeTick*tickMs,tickMs,
            [&](float ahead) {
                V3 ownDelta,targetDelta;
                if (!dodgeRootDisplacement(ownPath,ahead/tickMs,ownDelta)) return Overlap::Unknown;
                const float targetAhead=static_cast<float>(std::max(0.0,DodgeClockMs()-enemy.sampleClockMs))+inputMs+ahead;
                if (!variableMovementOffset(enemy,targetAhead,targetDelta) &&
                    !(targetPathKnown && dodgeRootDisplacement(targetPath,targetAhead/enemy.animationMsPerTick,targetDelta)))
                {
                    if (!esp_dodge_timing::motionCommandsUnchanged(targetPath.commands,targetPath.currentTick,
                        targetPath.currentTick+targetAhead/tickMs) ||
                        !(enemy.nativeVelocityKnown || enemy.measuredVelocityKnown)) return Overlap::Unknown;
                    targetDelta=esp_dodge_timing::predictionVelocity(enemy.nativeVelocityKnown,enemy.nativeVelocity,
                        enemy.measuredVelocity,enemy.variableMoveActive)*(targetAhead/1000.0f);
                }
                uintptr_t data=0;
                for (const auto &frame : timeline.frames)
                {
                    if (frame.tick*tickMs>ahead) break;
                    data=frame.active ? frame.data : 0;
                }
                if (data!=loadedData)
                {
                    attacks.clear();
                    shapesComplete=data && readConfigColliders(localPlayer,reinterpret_cast<void *>(data),false,attacks);
                    loadedData=data;
                }
                esp_dodge_timing::ContactEvidence evidence(shapesComplete && hurtComplete);
                for (const auto &attack : attacks)
                    for (const auto &body : hurt)
                    {
                        bool approximate=false;
                        if (evidence.observe(combatOverlap(translatedDodgeCollider(attack,ownDelta-targetDelta),body,{},budget,approximate),approximate))
                            return Overlap::Hit;
                    }
                return evidence.result;
            });
        if (contact.result==Overlap::Hit) { hitAheadMs=inputMs+contact.aheadMs; return true; }
        if (budget<=0) break;
    }
    return false;
}

float qeStartupMs(uintptr_t skill,float inputFrameMs) const
{
    const auto it=qeStartLatency.find(skill);
    return it==qeStartLatency.end() ? inputFrameMs : it->second.estimate(false,inputFrameMs);
}

std::vector<esp_attack_policy::QECandidate> readyQESkills(void *localPlayer,bool requireLocalGate,
                                                        const CombatSample *target=nullptr)
{
    std::vector<esp_attack_policy::QECandidate> result;
    void *model=getActorModel(localPlayer);
    if (!model) return result;
    int64_t frame=0;
    if (nativeInputFrameField) fieldStaticGetValue(nativeInputFrameField,&frame);
    const float inputFrameMs=fixScalar(frame)*1000.0f;
    const auto skills=getActorSkillInfos(localPlayer,2,16);
    for (int slot=0;slot<2;++slot)
    {
        void *skill=findActorSkillModelBySlot(model,slot);
        const int vKey=skill ? getSkillActionId(skill) : 0;
        if (vKey<=0) continue;
        const SkillInfo *info=nullptr;
        for (const auto &candidate : skills)
            if (candidate.runtimeKey==reinterpret_cast<uintptr_t>(skill)) { info=&candidate; break; }
        if (info && (info->usingSkill ||
            (info->cdKnown && (!std::isfinite(info->cd) || info->cd>.001f)))) continue;
        if (!nativeQESkillReady(localPlayer,skill,vKey,requireLocalGate)) continue;
        esp_attack_policy::QECandidate candidate{vKey,slot,reinterpret_cast<uintptr_t>(skill)};
        candidate.startupMs=qeStartupMs(candidate.skill,inputFrameMs);
        if (target) localQESkillContact(localPlayer,skill,vKey,*target,candidate.hitAheadMs,candidate.startupMs);
        result.push_back(candidate);
    }
    return result;
}

bool findReadyQESkill(void *localPlayer,int &outVKey,const wchar_t **outSlot,
                      bool requireLocalGate=false,uintptr_t *outSkill=nullptr)
{
    const auto skills=readyQESkills(localPlayer,requireLocalGate);
    if (skills.empty()) return false;
    const auto &skill=skills.front();
    outVKey=skill.key;
    if (outSlot) *outSlot=skill.slot==0 ? L"Q" : L"E";
    if (outSkill) *outSkill=skill.skill;
    return true;
}

bool queueAntiInterruptQESkill(void *localPlayer,int &outVKey,const wchar_t **outSlot)
{
    if (!menu::S.autoInterruptGrab || !findReadyQESkill(localPlayer,outVKey,outSlot)) return false;
    queueAutoVKey(outVKey,0,esp_attack_policy::Action::AntiInterrupt);
    return true;
}

esp_dodge_timing::ActionState readDodgeAction(void *localPlayer)
{
    esp_dodge_timing::ActionState state;
    void *action=localPlayer && offActorCurrAction ? readAt<void *>(localPlayer,offActorCurrAction) : nullptr;
    if (!action) return state;
    state.action=reinterpret_cast<uintptr_t>(action);
    state.skill=combatFields.actionSkill ? readAt<uintptr_t>(action,combatFields.actionSkill) : 0;
    state.id=combatFields.actionId ? readAt<int>(action,combatFields.actionId) : -1;
    state.activationFrame=combatFields.actionActiveFrame ? readAt<int>(action,combatFields.actionActiveFrame) : -1;
    state.active=combatFields.actionActive && readAt<uint8_t>(action,combatFields.actionActive)!=0;
    state.dash=dashActionClass && isAssignableTo(readAt<void *>(action,0),dashActionClass);
    return state;
}

esp_dodge_timing::WindowKey localDodgeWindowKey(void *localPlayer, uintptr_t skill, int direction)
{
    const auto &f=combatFields;
    void *motion=f.actorMotion ? readAt<void *>(localPlayer,f.actorMotion) : nullptr;
    void *timeline=motion && f.motionTimeline ? readAt<void *>(motion,f.motionTimeline) : nullptr;
    return {skill,timeline ? readAt<uintptr_t>(timeline,f.timelineClip) : 0,
        timeline && f.timelineMotionId ? readAt<int>(timeline,f.timelineMotionId) : 0,direction,
        timeline && f.timelineSpeed ? readAt<int64_t>(timeline,f.timelineSpeed) : 0};
}

bool localDodgeMoving(void *localPlayer)
{
    void *move=offActorMoveCom ? readAt<void *>(localPlayer,offActorMoveCom) : nullptr;
    void *active=move ? invokeObject(currentMoveCurveActiveMethod,move) : nullptr;
    if (active && readAt<uint8_t>(objectUnbox(active),0))
    {
        void *curve=invokeObject(currentMoveCurveMethod,move);
        if (curve && !combatFields.curvePlaneSpeed)
        {
            void *field=findFieldInChain(readAt<void *>(curve,0),"curPlaneSpeed");
            if (field) combatFields.curvePlaneSpeed=fieldGetOffset(field);
        }
        if (curve && combatFields.curvePlaneSpeed)
            return readAt<int64_t>(curve,combatFields.curvePlaneSpeed)!=0;
        if (curve && combatFields.curveTime && combatFields.curveDuration)
        {
            const int64_t duration=readAt<int64_t>(curve,combatFields.curveDuration);
            if (duration>0) return readAt<int64_t>(curve,combatFields.curveTime)<duration;
        }
        return true;
    }
    void *speed=move ? invokeObject(currentMoveSpeedMethod,move) : nullptr;
    if (!speed) return false;
    const auto velocity=readAt<FVector3>(objectUnbox(speed),0);
    return velocity.x!=0 || velocity.y!=0 || velocity.z!=0;
}

int dodgeDirectionKey(void *localPlayer, int mask)
{
    V3 forward,right,root;
    Q4 rotation;
    if (!getCameraMovementBasis(forward,right) || !combatRoot(localPlayer,root,rotation)) return mask;
    const V3 direction=right*(((mask&8) ? 1.0f : 0.0f)-((mask&2) ? 1.0f : 0.0f))+
        forward*(((mask&1) ? 1.0f : 0.0f)-((mask&4) ? 1.0f : 0.0f));
    const V3 actorForward=esp_geometry::rotate(rotation,{0,0,1});
    const float angle=std::atan2(esp_geometry::cross(actorForward,direction).y,
                               esp_geometry::dot(actorForward,direction));
    return (static_cast<int>(std::lround(angle/(esp_geometry::pi/4)))+8)%8;
}

const DodgeEffectiveWindow *dodgeWindowForDirection(uintptr_t skill, int direction, int64_t speed,
                                                   DodgeEffectiveWindow &shared)
{
    const DodgeEffectiveWindow *partial=nullptr, *detected=nullptr;
    for (auto it=dodgeEffectiveWindows.rbegin();it!=dodgeEffectiveWindows.rend();++it)
        if (it->key.skill==skill && it->key.direction==direction && it->key.speed==speed)
        {
            if (it->known && it->protectionVerified) return &*it;
            if (it->known && !detected) detected=&*it;
            if (!partial) partial=&*it;
        }
    shared=esp_dodge_timing::sharedMotionWindow(dodgeEffectiveWindows,skill,direction,speed);
    if (shared.known && shared.protectionVerified) return &shared;
    if (detected && detected->hasSuccessfulContact()) return detected;
    if (shared.hasSuccessfulContact() && (!detected ||
        (shared.key.clip==detected->key.clip && shared.key.motion==detected->key.motion))) return &shared;
    return detected ? detected : shared.hasTimingTarget() ? &shared : partial;
}

DodgeProtection readLocalDodgeProtection(void *localPlayer)
{
    DodgeProtection state;
    void *model=getActorModel(localPlayer);
    if (!model || !getLocalInvincibleMethod || !getLocalHurtEnabledMethod) return state;
    void *invincible=invokeObject(getLocalInvincibleMethod,model);
    void *hurt=invokeObject(getLocalHurtEnabledMethod,localPlayer);
    if (!invincible || !hurt) return state;
    state.known=true;
    state.invincible=readAt<uint8_t>(objectUnbox(invincible),0)!=0;
    state.hurtEnabled=readAt<uint8_t>(objectUnbox(hurt),0)!=0;
    state.active=state.invincible || !state.hurtEnabled;
    return state;
}

void rememberDodgeWindow(const DodgeWindowObservation &observation, const esp_dodge_timing::WindowKey &key,
                          float begin, float end, bool verified, bool endObserved=true)
{
    if (end<=begin) return;

    auto &profiles=verified ? dodgeProtectionWindows : dodgeEffectiveWindows;
    auto entry=std::find_if(profiles.begin(),profiles.end(),
        [&](const auto &profile) { return profile.key==key; });
    DodgeEffectiveWindow updated;
    if (entry!=profiles.end()) updated=*entry;
    else updated.key=key;
    if (!esp_dodge_timing::recordWindow(updated,begin,end,observation.latencyMs,verified,endObserved)) return;
    if (entry!=profiles.end()) profiles.erase(entry);
    profiles.push_back(updated);
    combatLogBuffer+=(verified ? std::wstring(L"ESP dodge protection window request=") :
        std::wstring(L"ESP dodge effective window request="))+std::to_wstring(observation.request)+
        L" tick="+std::to_wstring(GetTickCount64())+L" result=closed begin_ms="+std::to_wstring(begin)+
        L" end_ms="+std::to_wstring(end)+L" local_clip="+std::to_wstring(key.clip)+
        L" local_motion="+std::to_wstring(key.motion)+L" direction="+std::to_wstring(key.direction)+
        L" speed_raw="+std::to_wstring(key.speed)+L" samples="+std::to_wstring(updated.samples)+
        L" profile_begin_ms="+std::to_wstring(updated.beginMs)+L" profile_end_ms="+std::to_wstring(updated.endMs)+
        L" profile_latency_ms="+std::to_wstring(updated.latencyMs)+
        L" protection_verified="+std::to_wstring(verified ? 1 : 0)+L" source="+
        (verified ? L"native_protection_state\r\n" : L"running_perfect_dash_aoe\r\n");
}

void rearmUncoveredDodge(DodgeWindowObservation &observation, double windowEndClockMs)
{
    if (observation.rearmed || observation.plannedHitClockMs<=windowEndClockMs) return;
    auto entry=combatHistory.find(reinterpret_cast<void *>(observation.enemy));
    if (entry==combatHistory.end()) return;
    auto &history=entry->second;
    if (history.phase!=AttackPhase::Windup || history.dodgeWindow!=observation.enemyWindow ||
        history.dodgeAttempts>=2) return;
    if (observation.enemyClip && history.skillDodgeEpoch!=esp_dodge_timing::AttackEpoch{
        observation.enemyClip,observation.enemyPlayback,observation.enemyWindow}) return;
    history.dodgeRequested=false;
    if (observation.enemyClip && observation.enemyStage>=0)
    {
        history.skillDodgeHandledStages&=~(1u<<observation.enemyStage);
        if (history.skillDodgeStage==observation.enemyStage) history.skillDodgeRequested=false;
    }
    observation.rearmed=true;
    combatLogBuffer+=L"ESP dodge rearmed request="+std::to_wstring(observation.request)+
        L" window="+std::to_wstring(observation.enemyWindow)+L" hit_in_ms="+
        std::to_wstring(observation.plannedHitClockMs-windowEndClockMs)+
        L" reason=window_ended_before_attack\r\n";
}

double dodgeStartupDeadline(double requestClockMs, float inputLatencyMs)
{
    int64_t frame=0;
    if (nativeInputFrameField) fieldStaticGetValue(nativeInputFrameField,&frame);
    return esp_dodge_timing::startupObservationDeadline(requestClockMs,inputLatencyMs,fixScalar(frame)*1000.0f);
}

void observeLocalDodgeWindow(void *localPlayer, ULONGLONG now)
{
    auto &observation=dodgeWindowObservation;
    if (!observation.request || !dashActionClass) return;
    const auto action=readDodgeAction(localPlayer);
    const auto key=localDodgeWindowKey(localPlayer,observation.skill,observation.direction);
    const auto protection=readLocalDodgeProtection(localPlayer);
    observation.protectionKnown=protection.known;
    observation.protectionActive=protection.active;
    const float elapsed=static_cast<float>(DodgeClockMs()-observation.actionClockMs);
    if (!action.dash || !action.active || action.action!=observation.action.action ||
        action.activationFrame!=observation.action.activationFrame ||
        ((observation.beginMs>=0 || observation.protectionBeginMs>=0) && !(observation.key==key)))
    {
        void *klass=action.action ? readAt<void *>(reinterpret_cast<void *>(action.action),0) : nullptr;
        const bool naturalEnd=klass && ((freeIdleActionClass && isAssignableTo(klass,freeIdleActionClass)) ||
            (freeRunActionClass && isAssignableTo(klass,freeRunActionClass)));
        if (naturalEnd && observation.protectionBeginMs>=0 && !observation.protectionClosed &&
            protection.known && !protection.active)
            rememberDodgeWindow(observation,observation.key,observation.protectionBeginMs,elapsed,true);
        if (naturalEnd && protection.known && !protection.active)
            rearmUncoveredDodge(observation,DodgeClockMs());
        combatLogBuffer+=L"ESP dodge effective window request="+std::to_wstring(observation.request)+
            L" tick="+std::to_wstring(now)+L" elapsed_ms="+std::to_wstring(elapsed)+
            L" result="+(naturalEnd ? std::wstring(L"action_ended") : std::wstring(L"end_unobserved"))+
            L" local_action_id="+std::to_wstring(action.id)+
            L" protection_known="+std::to_wstring(protection.known ? 1 : 0)+
            L" protected_now="+std::to_wstring(protection.active ? 1 : 0)+
            L" protection_begin_ms="+std::to_wstring(observation.protectionBeginMs)+
            L" protection_window_closed="+std::to_wstring(observation.protectionClosed ? 1 : 0)+
            L" perfect_aoe_closed="+std::to_wstring(observation.aoeClosed ? 1 : 0)+
            L" planned_contact_elapsed_ms="+std::to_wstring(observation.plannedHitClockMs>0 ?
                observation.plannedHitClockMs-observation.actionClockMs : -1.0)+
            L" end_vs_planned_contact_ms="+std::to_wstring(observation.plannedHitClockMs>0 ?
                DodgeClockMs()-observation.plannedHitClockMs : -1.0)+
            L" begin_observed="+std::to_wstring(observation.beginMs>=0.0f ? 1 : 0)+L"\r\n";
        observation={};
        return;
    }
    if (observation.baselineProtection && protection.known && !protection.active)
        observation.baselineProtection=false;
    if (protection.known && !observation.baselineProtection && !observation.protectionClosed)
    {
        if (protection.active && observation.protectionBeginMs<0)
        {
            observation.protectionBeginMs=elapsed;
            observation.key=key;
            combatLogBuffer+=L"ESP dodge protection request="+std::to_wstring(observation.request)+
                L" tick="+std::to_wstring(now)+L" result=opened begin_ms="+std::to_wstring(elapsed)+
                L" invincible="+std::to_wstring(protection.invincible ? 1 : 0)+
                L" hurt_enabled="+std::to_wstring(protection.hurtEnabled ? 1 : 0)+L"\r\n";
        }
        else if (!protection.active && observation.protectionBeginMs>=0)
        {
            rememberDodgeWindow(observation,key,observation.protectionBeginMs,elapsed,true);
            observation.protectionClosed=true;
            rearmUncoveredDodge(observation,observation.actionClockMs+elapsed);
        }
    }
    if (!getActorScriptMethod || !getRunningAoeArgsMethod || !combatFields.aoeSearchType) return;
    void *script=invokeObject(getActorScriptMethod,localPlayer);
    if (!script) return;
    void *exception=nullptr;
    void *running=runtimeInvoke(getRunningAoeArgsMethod,script,nullptr,&exception);
    if (exception) return;
    const int count=running ? readAt<int>(running,0x18) : 0;
    void *items=running ? readAt<void *>(running,0x10) : nullptr;
    if (count<0 || count>256 || (count && !items)) return;
    bool effective=false;
    for (int i=0;i<count;++i)
    {
        void *arg=readAt<void *>(items,0x20+static_cast<size_t>(i)*sizeof(void *));
        if (!arg) continue;
        const int search=readAt<int>(arg,combatFields.aoeSearchType);
        effective=effective || search==4 || search==5;
    }
    if (effective && observation.beginMs<0.0f && !observation.aoeClosed)
    {
        observation.beginMs=elapsed;
        observation.key=key;
        auto profile=std::find_if(dodgeEffectiveWindows.begin(),dodgeEffectiveWindows.end(),
            [&](const auto &entry) { return entry.key==key; });
        if (profile==dodgeEffectiveWindows.end())
            dodgeEffectiveWindows.push_back({key,elapsed,elapsed,observation.latencyMs,0,false,true});
        combatLogBuffer+=L"ESP dodge effective window request="+std::to_wstring(observation.request)+
            L" tick="+std::to_wstring(now)+L" result=opened begin_ms="+
            std::to_wstring(elapsed)+L" local_clip="+std::to_wstring(key.clip)+
            L" local_motion="+std::to_wstring(key.motion)+L" direction="+std::to_wstring(key.direction)+
            L" speed_raw="+std::to_wstring(key.speed)+L" source=running_perfect_dash_aoe\r\n";
    }
    else if (!effective && observation.beginMs>=0.0f && !observation.aoeClosed && elapsed>observation.beginMs)
    {
        const bool consumed=observation.protectionBeginMs>=0;
        rememberDodgeWindow(observation,key,observation.beginMs,elapsed,false,!consumed);
        if (consumed)
        {
            auto profile=std::find_if(dodgeEffectiveWindows.begin(),dodgeEffectiveWindows.end(),
                [&](const auto &entry) { return entry.key==key; });
            const bool contactRecorded=profile!=dodgeEffectiveWindows.end() &&
                esp_dodge_timing::recordSuccessfulContact(*profile,observation.protectionBeginMs);
            combatLogBuffer+=L"ESP dodge effective window request="+std::to_wstring(observation.request)+
                L" tick="+std::to_wstring(now)+L" result=consumed begin_ms="+std::to_wstring(observation.beginMs)+
                L" end_lower_bound_ms="+std::to_wstring(elapsed)+L" profile_updated=0"+
                L" success_contact_recorded="+std::to_wstring(contactRecorded)+
                L" success_contact_ms="+std::to_wstring(contactRecorded ? profile->successfulContactMs : -1.0f)+
                L" success_contact_samples="+std::to_wstring(contactRecorded ? profile->successfulContacts : 0)+
                L" source=perfect_dodge_consumed\r\n";
        }
        observation.aoeClosed=true;
        if (!consumed) rearmUncoveredDodge(observation,observation.actionClockMs+elapsed);
    }
}

bool skillParamSelected(const CombatSample &enemy, bool requireAttackPhase)
{
    const auto &settings=menu::S;
    if (!settings.autoBackStep || !settings.skillParamEnabled || !enemy.actor || settings.skillParamSkill<=0 ||
        settings.skillParamCharacter<=0)
        return false;
    if (requireAttackPhase &&
        enemy.phase!=AttackPhase::Windup && enemy.phase!=AttackPhase::Active)
        return false;

    bool target=false;
    const int actorConfigId=getActorConfigId(enemy.actor);
    if (actorConfigId>0)
        target=actorConfigId==settings.skillParamCharacter;
    else
        target=getActorDisplayName(enemy.actor).find(L"冯宝宝")!=std::wstring::npos;
    if (!target)
        return false;

    if (enemy.attack.skillId!=settings.skillParamSkill &&
        (enemy.attack.skillName.empty() ||
         enemy.attack.skillName.find(L"猛龙过江")==std::wstring::npos))
        return false;
    return true;
}

bool skillParamGeometryMatch(const CombatSample &enemy, const V3 &localPosition,
                             const V3 &forward, float &distance, float &travelMs, float &angle,
                             bool ignoreRangeAndAngle=false)
{
    const auto &settings=menu::S;
    V3 delta=localPosition-enemy.position;
    delta.y=0;
    distance=esp_geometry::length(delta);
    if (!std::isfinite(distance) || distance<0.01f ||
        (!ignoreRangeAndAngle && distance>static_cast<float>(settings.skillParamRange)))
        return false;

    V3 normalizedForward=forward;
    normalizedForward.y=0;
    if (esp_geometry::length(normalizedForward)<0.01f)
        return false;
    normalizedForward=esp_geometry::unit(normalizedForward);
    const V3 toLocal=esp_geometry::unit(delta);
    const float dot=std::max(-1.0f,std::min(1.0f,esp_geometry::dot(normalizedForward,toLocal)));
    angle=std::acos(dot)*180.0f/3.14159265f;
    if (!ignoreRangeAndAngle && angle>static_cast<float>(settings.skillParamAngle)*0.5f)
        return false;

    float speed=std::max(1.0f,static_cast<float>(settings.skillParamSpeed));
    if (enemy.clipMoveSpeedKnown)
        speed=enemy.clipMoveSpeed;
    travelMs=distance/speed*1000.0f;
    return true;
}

bool skillParamInitialForward(const CombatSample &enemy, V3 &forward)
{
    if (enemy.skillForwardValid && esp_geometry::length(enemy.skillForward)>0.01f)
    {
        forward=enemy.skillForward;
        forward.y=0;
        forward=esp_geometry::unit(forward);
        return true;
    }
    V3 enemyPosition;
    Q4 enemyRotation;
    if (!combatRoot(enemy.actor,enemyPosition,enemyRotation))
        return false;
    forward=esp_geometry::rotate(enemyRotation,{0,0,1});
    forward.y=0;
    if (esp_geometry::length(forward)<0.01f)
        return false;
    forward=esp_geometry::unit(forward);
    return true;
}

bool skillParamAttackMatch(const CombatSample &enemy, const V3 &localPosition,
                           float &distance, float &travelMs, float &angle)
{
    if (!skillParamSelected(enemy,true))
        return false;
    V3 forward;
    if (!skillParamInitialForward(enemy,forward))
        return false;
    return skillParamGeometryMatch(enemy,localPosition,forward,distance,travelMs,angle);
}

bool skillParamAnyStageMatch(const CombatSample &enemy, const V3 &localPosition)
{
    if (!skillParamSelected(enemy,true))
        return false;
    V3 forward;
    if (!skillParamInitialForward(enemy,forward))
        return false;
    const V3 directions[2]={forward,{-forward.x,-forward.y,-forward.z}};
    float distance=0.0f, travelMs=0.0f, angle=0.0f;
    for (const V3 &direction : directions)
        if (skillParamGeometryMatch(enemy,localPosition,direction,distance,travelMs,angle))
            return true;
    return false;
}

struct SkillDodgeCandidate
{
    int stage = 0;
    float distance = 0.0f;
    float travelMs = 0.0f;
    float angle = 0.0f;
    float startMs = 0.0f;
    float endMs = 0.0f;
    float durationMs = 0.0f;
    float rawDurationMs = 0.0f;
    float rawEndMs = 0.0f;
    float leadMs = 0.0f;
    float arrivalDelayMs = 0.0f;
    float hitAheadMs = 0.0f;
    float sendInMs = 0.0f;
    float latestSendInMs = 0.0f;
    bool effectiveWindowKnown = false;
    bool contactKnown = false;
    bool contactClear = false;
    V3 motionDelta;
    float motionTimeOffsetMs=0;
    double clockMs=0;
    const wchar_t *timingSource = L"startup_only_estimate";
    const wchar_t *motionSource = L"unknown";
    int key = 0;
    size_t nextStage=0;
    V3 direction;
};

bool skillParamStageCandidate(const CombatSample &enemy, const V3 &localPosition,
                              const std::vector<CombatCollider> &hurt,
                              SkillDodgeCandidate &candidate, size_t minimumStage=0, bool selected=true)
{
    if ((selected && !skillParamSelected(enemy,true)) ||
        !enemy.clip || !enemy.animationTimingKnown ||
        enemy.animationTick<0 || !(enemy.animationMsPerTick>0.01f)) return false;
    if (hurt.empty()) { logAutoDodgeStatus(L"local_hurt_geometry_unavailable"); return false; }
    const auto timeline=readClipAttackWindows(enemy.clip);
    if (timeline.windows.empty()) return false;
    V3 forward;
    if (!skillParamInitialForward(enemy,forward)) return false;
    const float msPerTick=enemy.animationMsPerTick;
    const float currentAge=enemy.animationAgeMs;
    const int currentTick=enemy.animationTick;
    auto &history=combatHistory[enemy.actor];
    const esp_dodge_timing::AttackEpoch epoch{reinterpret_cast<uintptr_t>(enemy.clip),enemy.playback,enemy.dodgeWindow};
    if (history.skillDodgeEpoch!=epoch)
    {
        history.skillDodgeEpoch=epoch;
        history.skillDodgeStage=-1;
        history.skillDodgeRequested=false;
        history.skillDodgeAttempts=0;
        history.skillDodgeExpiredStages=0;
        history.skillDodgeHandledStages=0;
        history.skillDodgeFirstDistance=esp_geometry::length(localPosition-enemy.position);
    }
    auto &motionForecast=forecastAttackMotion(enemy);
    const auto &path=motionForecast.path;
    const bool rootKnown=motionForecast.known;
    const V3 velocity=esp_dodge_timing::predictionVelocity(enemy.nativeVelocityKnown,enemy.nativeVelocity,
        enemy.measuredVelocityKnown ? enemy.measuredVelocity : enemy.skillVelocity,enemy.variableMoveActive);
    const bool velocityKnown=enemy.stationaryRootKnown || enemy.nativeVelocityKnown ||
        enemy.measuredVelocityKnown || enemy.skillVelocityValid;
    const bool returning=selected && timeline.windows.size()==1 && velocityKnown &&
        esp_geometry::dot(velocity,forward)<-0.35f*esp_geometry::length(velocity);
    for (size_t stage=minimumStage;stage<timeline.windows.size() && stage<32;++stage)
    {
        const auto &window=timeline.windows[stage];
        if (!esp_dodge_timing::hasUpcomingAttack(window.endTick,currentTick,
            enemy.predictionTicksAway,enemy.activeNow)) continue;
        SkillDodgeCandidate current;
        current.clockMs=enemy.sampleClockMs;
        current.stage=returning ? 1 : static_cast<int>(stage);
        current.nextStage=stage+1;
        current.key=static_cast<int>(stage)+(returning && timeline.windows.size()==1 ? 2 : 0);
        current.direction=selected && current.stage==1 ? forward*-1.0f : forward;
        if (!selected && velocityKnown && esp_geometry::length(velocity)>0)
            current.direction=esp_geometry::unit(velocity);
        current.startMs=(window.startTick-currentTick)*msPerTick-currentAge;
        current.rawDurationMs=(window.endTick-window.startTick+1)*msPerTick;
        current.rawEndMs=(window.endTick+1-currentTick)*msPerTick-currentAge;
        if (window.closeTick<0) { logAutoDodgeStatus(L"skill_attack_close_unknown"); continue; }
        current.endMs=(window.closeTick-currentTick)*msPerTick-currentAge;
        if (current.endMs<=0.0f) continue;
        current.durationMs=current.endMs-current.startMs;
        if (!skillParamGeometryMatch(enemy,localPosition,current.direction,current.distance,
                                     current.travelMs,current.angle,true)) continue;
        current.motionSource=rootKnown ? path.source : L"observed_velocity";
        current.motionTimeOffsetMs=fixScalar(path.runtimeTimeOffset)*1000.0f;
        uintptr_t loadedData=0;
        bool shapesComplete=false;
        std::vector<CombatCollider> attackShapes;
        int budget=192;
        const wchar_t *unknownReason=L"none";
        auto contact=esp_dodge_timing::firstContact(current.startMs,current.endMs,msPerTick,
            [&](float ahead) {
                const float localAhead=static_cast<float>(std::max(0.0,enemy.sampleClockMs+ahead-localDodgeForecast.clockMs));
                if (localDodgeCovers(reinterpret_cast<void *>(dodgeInputLatencyLocal),localAhead))
                    return esp_dodge_timing::ContactResult::Clear;
                uintptr_t frameData=0;
                for (const auto &frame : timeline.frames)
                {
                    if ((frame.tick-currentTick)*msPerTick-currentAge>ahead) break;
                    frameData=frame.active ? frame.data : 0;
                }
                if (!frameData) { unknownReason=L"attack_frame_unavailable"; return esp_dodge_timing::ContactResult::Unknown; }
                if (frameData!=loadedData)
                {
                    attackShapes.clear();
                    shapesComplete=readConfigColliders(enemy.actor,reinterpret_cast<void *>(frameData),false,attackShapes);
                    if (attackShapes.empty())
                    { unknownReason=L"attack_shapes_unavailable"; return esp_dodge_timing::ContactResult::Unknown; }
                    loadedData=frameData;
                }
                V3 displacement{};
                bool motionUnavailable=false;
                const bool curveSampled=attackRootOffset(enemy,ahead,displacement,&current.motionSource,&motionUnavailable);
                if (!curveSampled)
                {
                    if (motionUnavailable)
                    { unknownReason=L"future_motion_unavailable"; return esp_dodge_timing::ContactResult::Unknown; }
                    const bool velocityApplies=esp_dodge_timing::motionCommandsUnchanged(
                        path.commands,path.currentTick,path.currentTick+ahead/msPerTick);
                    const bool stationaryFallback=ahead>0.0f && ahead<=100.0f &&
                        velocityKnown && esp_geometry::length(velocity)<0.01f &&
                        std::wstring(path.source)==L"stationary_then_clip_curve";
                    if (velocityApplies && velocityKnown)
                    {
                        displacement=velocity*(ahead/1000.0f);
                        current.motionSource=enemy.nativeVelocityKnown ?
                            (enemy.variableMoveActive ? L"native_variable_velocity" : L"native_move_velocity") : L"observed_velocity";
                    }
                    else if (stationaryFallback)
                    {



                        displacement={};
                        current.motionSource=L"stationary_hold";
                    }
                    else if (ahead>0)
                    { unknownReason=L"future_motion_unavailable"; return esp_dodge_timing::ContactResult::Unknown; }
                }
                displacement=displacement-localMovementOffset(enemy.sampleClockMs+ahead);
                esp_dodge_timing::ContactEvidence evidence(shapesComplete);
                if (!shapesComplete) unknownReason=L"attack_shapes_incomplete";
                for (const auto &attack : attackShapes)
                    for (const auto &body : hurt)
                    {
                        bool approximate=false;
                        const auto overlap=combatOverlap(translatedDodgeCollider(attack,displacement),body,{},budget,approximate);
                        if (approximate || overlap==Overlap::Unknown) unknownReason=L"native_shape_query_unavailable";
                        if (evidence.observe(overlap,approximate)) return esp_dodge_timing::ContactResult::Hit;
                    }
                return evidence.result;
            });





        if (contact.result==esp_dodge_timing::ContactResult::Clear &&
            enemy.skillObject && enemy.predictionComplete && !enemy.predicted.empty() &&
            !hurt.empty())
        {
            bool nearPredicted=false;
            for (const auto &attack : enemy.predicted)
            {
                for (const auto &body : hurt)
                {
                    const V3 delta=esp_geometry::boundCenter(attack.shape)-
                        esp_geometry::boundCenter(body.shape);
                    const float reach=esp_geometry::boundRadius(attack.shape)+
                        esp_geometry::boundRadius(body.shape)+0.30f;
                    if (esp_geometry::dot(delta,delta)<=reach*reach)
                    {
                        nearPredicted=true;
                        break;
                    }
                }
                if (nearPredicted) break;
            }
            if (nearPredicted)
            {
                contact.result=esp_dodge_timing::ContactResult::Hit;
                contact.aheadMs=std::max(0.0f,enemy.predictionLeadMs);
                current.motionSource=L"predicted_proximity";
            }
        }
        current.contactKnown=contact.result==esp_dodge_timing::ContactResult::Hit;
        current.contactClear=contact.result==esp_dodge_timing::ContactResult::Clear;
        if (!current.contactKnown)
        {
            logAutoDodgeStatus(contact.result==esp_dodge_timing::ContactResult::Unknown ?
                L"skill_contact_geometry_unknown" : L"skill_no_contact_in_stage");
            if (contact.result==esp_dodge_timing::ContactResult::Unknown && history.predictionFailureWindow!=enemy.dodgeWindow)
            {
                history.predictionFailureWindow=enemy.dodgeWindow;
                const auto unknownCommand=std::find_if(path.commands.begin(),path.commands.end(),[&](const auto &command) {
                    return !command.known && command.tick>=path.currentTick;
                });
                void *unknownArg=unknownCommand!=path.commands.end() ?
                    reinterpret_cast<void *>(unknownCommand->argument) : nullptr;
                combatLogBuffer+=L"ESP dodge prediction unavailable actor="+getActorDisplayName(enemy.actor)+
                    L" skill="+std::to_wstring(enemy.attack.skillId)+L" window="+std::to_wstring(enemy.dodgeWindow)+
                    L" stage="+std::to_wstring(current.stage+1)+L" reason="+unknownReason+
                    L" animation_tick="+std::to_wstring(currentTick)+L" start_ms="+std::to_wstring(current.startMs)+
                    L" motion_source="+current.motionSource+
                    L" motion_time_offset_ms="+std::to_wstring(current.motionTimeOffsetMs)+
                    L" motion_commands="+std::to_wstring(path.commands.size())+
                    L" unknown_motion_commands="+std::to_wstring(std::count_if(path.commands.begin(),path.commands.end(),
                        [](const auto &command) { return !command.known; }))+
                    L" runtime_linear="+std::to_wstring(std::any_of(path.commands.begin(),path.commands.end(),
                        [](const auto &command) { return command.runtime && command.linear; }))+
                    L" unknown_command_tick="+std::to_wstring(unknownCommand!=path.commands.end() ? unknownCommand->tick : -1)+
                    L" unknown_modify_type="+std::to_wstring(unknownCommand!=path.commands.end() ? unknownCommand->modifyType : -1)+
                    L" unknown_vxz="+std::to_wstring(unknownArg && combatFields.moveSpeed ?
                        fixScalar(readAt<int64_t>(unknownArg,combatFields.moveSpeed)) : 0)+
                    L" unknown_friction_rate="+std::to_wstring(unknownArg && combatFields.moveFrictionRate ?
                        fixScalar(readAt<int64_t>(unknownArg,combatFields.moveFrictionRate)) : 0)+
                    L" unknown_input_direction="+std::to_wstring(unknownArg && combatFields.moveInputDirection ?
                        readAt<uint8_t>(unknownArg,combatFields.moveInputDirection) : 0)+
                    L" native_velocity_known="+std::to_wstring(enemy.nativeVelocityKnown ? 1 : 0)+
                    L" native_vx="+std::to_wstring(enemy.nativeVelocity.x)+
                    L" native_vz="+std::to_wstring(enemy.nativeVelocity.z)+
                    L" measured_velocity_known="+std::to_wstring(enemy.measuredVelocityKnown ? 1 : 0)+
                    L" measured_vx="+std::to_wstring(enemy.measuredVelocity.x)+
                    L" measured_vz="+std::to_wstring(enemy.measuredVelocity.z)+L"\r\n";
            }
        }
        current.hitAheadMs=current.contactKnown ? contact.aheadMs : current.startMs;
        current.travelMs=current.hitAheadMs;
        current.arrivalDelayMs=std::max(0.0f,current.hitAheadMs-std::max(0.0f,current.startMs));
        if (current.contactKnown && (std::wstring(current.motionSource)==L"observed_velocity" ||
            std::wstring(current.motionSource)==L"native_move_velocity"))
            current.motionDelta=velocity*(current.hitAheadMs/1000.0f);
        else if (current.contactKnown && rootKnown) dodgeRootDisplacement(path,current.hitAheadMs/msPerTick,current.motionDelta);
        candidate=current;
        return true;
    }
    return false;
}

int currentThreatStage(const CombatSample &enemy)
{
    const auto timeline=readClipAttackWindows(enemy.clip);
    const int tick=enemy.activeNow || enemy.predictionTicksAway<0 ? enemy.animationTick :
        enemy.animationTick+enemy.predictionTicksAway;
    for (size_t i=0;i<timeline.windows.size();++i)
        if (timeline.windows[i].startTick<=tick && tick<timeline.windows[i].closeTick)
            return static_cast<int>(i);
    return -1;
}

bool localDodgeCovers(void *localPlayer, float hitAheadMs)
{
    const auto &observation=dodgeWindowObservation;
    if (!observation.request) return false;
    const auto action=readDodgeAction(localPlayer);
    if (!action.dash || !action.active || action.action!=observation.action.action ||
        action.activationFrame!=observation.action.activationFrame) return false;
    const auto key=localDodgeWindowKey(localPlayer,observation.skill,observation.direction);
    const float atHit=static_cast<float>(DodgeClockMs()-observation.actionClockMs)+hitAheadMs;
    if (hitAheadMs<=0) return observation.protectionKnown && observation.protectionActive;
    if (!observation.protectionKnown) return false;
    for (const auto &profile : dodgeProtectionWindows)
        if (profile.key==key && profile.known && profile.protectionVerified)
            return esp_dodge_timing::protectionCovers(profile,atHit,0,observation.protectionClosed);
    return false;
}

const std::vector<CombatCollider> *autoDodgeColliders(const CombatSample &enemy, float leadLimit=80)
{
    if (enemy.activeNow && !enemy.active.empty()) return &enemy.active;
    if (enemy.predicted.empty()) return nullptr;
    if (enemy.activeNow && enemy.currentPrediction) return &enemy.predicted;
    if (enemy.fromTimeline && !enemy.timelinePaused &&
        (enemy.phase==AttackPhase::Windup || enemy.activeNow) &&
        (enemy.predictionLeadMs>=0 ? enemy.predictionLeadMs<=leadLimit :
            enemy.predictionTicksAway>=0 && enemy.predictionTicksAway<=1)) return &enemy.predicted;
    return nullptr;
}

void logThreatEvaluation(const CombatSample &enemy, const std::vector<CombatCollider> *colliders,
                         const wchar_t *status, float hitAheadMs, const wchar_t *motion, int budget,
                         float actorDistance, float scanEndMs=-1)
{
    auto &history=combatHistory[enemy.actor];
    const bool motionKnown=colliders && !colliders->empty() && colliders->front().motionKnown;
    if (history.threatLogWindow==enemy.dodgeWindow && history.threatLogStatus==status &&
        history.threatLogMotionKnown==motionKnown) return;
    history.threatLogWindow=enemy.dodgeWindow;
    history.threatLogStatus=status;
    history.threatLogMotionKnown=motionKnown;
    const wchar_t *role=!colliders ? L"reference_or_unavailable" : colliders==&enemy.active ?
        L"live_colliders" : enemy.currentPrediction ? L"current_attack_config" : L"future_animation_config";
    combatLogBuffer+=L"ESP threat evaluation actor_ptr="+std::to_wstring(reinterpret_cast<uintptr_t>(enemy.actor))+
        L" tick="+std::to_wstring(GetTickCount64())+
        L" source_ptr="+std::to_wstring(reinterpret_cast<uintptr_t>(enemy.sourceActor))+
        L" team_owner_ptr="+std::to_wstring(reinterpret_cast<uintptr_t>(enemy.teamActor))+
        L" skill="+std::to_wstring(enemy.attack.skillId)+L" attack_id="+std::to_wstring(enemy.attack.attackId)+
        L" window="+std::to_wstring(enemy.dodgeWindow)+L" subtype="+std::to_wstring(enemy.actorSubtype)+
        L" skill_object="+std::to_wstring(enemy.skillObject)+L" assist_origin="+std::to_wstring(isAssistAttack(enemy.attack))+
        L" status="+status+L" geometry_role="+role+
        L" actor_distance_m="+std::to_wstring(actorDistance)+
        L" forecast_end_ms="+std::to_wstring(scanEndMs)+
        L" running_dodge_request="+std::to_wstring(localDodgeForecast.active ? localDodgeForecast.request : 0)+
        L" local_curve_known="+std::to_wstring(localDodgeForecast.curveKnown)+
        L" local_curve_fallback="+std::to_wstring(localDodgeForecast.fallbackUsed)+
        L" local_velocity_known="+std::to_wstring(localRootMotion.known(localDodgeForecast.clockMs))+
        L" local_velocity_dt_ms="+std::to_wstring(localRootMotion.measuredIntervalMs)+
        L" animation_tick="+std::to_wstring(enemy.animationTick)+
        L" hit_ahead_ms="+std::to_wstring(hitAheadMs)+L" motion_source="+motion+
        L" native_live="+std::to_wstring(enemy.attack.nativeLive)+
        L" dodge_master="+std::to_wstring(menu::S.autoBackStep)+L" block_master="+std::to_wstring(menu::S.autoParry)+
        L" offense_master="+std::to_wstring(menu::S.autoOffense)+
        L" assist_dodge_enabled="+std::to_wstring(menu::S.autoDodgeAssist)+
        L" assist_guard_enabled="+std::to_wstring(menu::S.autoDefendAssist)+
        L" info_valid="+std::to_wstring(enemy.attack.infoValid)+L" owner_accepted="+std::to_wstring(enemy.attack.ownerAccepted)+
        L" metadata_matches="+std::to_wstring(enemy.attack.metadataMatches)+
        L" native_vx="+std::to_wstring(enemy.nativeVelocity.x)+L" native_vz="+std::to_wstring(enemy.nativeVelocity.z)+
        L" variable_move_active="+std::to_wstring(enemy.variableMoveActive)+
        L" variable_move_frame="+std::to_wstring(enemy.variableMoveFrame)+
        L" variable_path_known="+std::to_wstring(enemy.variableDirections!=nullptr)+
        L" variable_position_mode="+std::to_wstring(enemy.variableMotion.position)+
        L" variable_phase="+std::to_wstring(enemy.variableMotion.phase)+
        L" variable_frames_per_ms="+std::to_wstring(enemy.variableMotion.framesPerMs)+
        L" observed_vx="+std::to_wstring(enemy.measuredVelocity.x)+L" observed_vz="+std::to_wstring(enemy.measuredVelocity.z)+
        L" query_budget="+std::to_wstring(budget);
    if (colliders && !colliders->empty())
    {
        const auto &collider=colliders->front();
        combatLogBuffer+=L" collider_motion_known="+std::to_wstring(collider.motionKnown)+
            L" collider_motion_tick="+std::to_wstring(collider.motion.animationTick)+
            L" collider_motion_clock="+(enemy.motionUsesSimulationClock ? L"simulation" : L"animation")+
            L" collider_motion_dt_ms="+std::to_wstring(collider.motion.measuredIntervalMs)+
            L" collider_motion_age_ms="+std::to_wstring(collider.motion.sampleMs>=0 ?
                enemy.sampleClockMs-collider.motion.sampleMs : -1)+
            L" collider_vx="+std::to_wstring(collider.motion.velocity.x)+
            L" collider_vy="+std::to_wstring(collider.motion.velocity.y)+
            L" collider_vz="+std::to_wstring(collider.motion.velocity.z)+
            L" collider_root_vx="+std::to_wstring(collider.motion.rootVelocity.x)+
            L" collider_root_vz="+std::to_wstring(collider.motion.rootVelocity.z);
    }
    combatLogBuffer+=L"\r\n";
}

void logDodgeDecision(const CombatSample &enemy, const wchar_t *status, float hitAheadMs, float latestSendMs=-1)
{
    auto &history=combatHistory[enemy.actor];
    if (history.responseLogWindow==enemy.dodgeWindow && history.responseLogStatus==status) return;
    history.responseLogWindow=enemy.dodgeWindow;
    history.responseLogStatus=status;
    combatLogBuffer+=L"ESP dodge decision actor_ptr="+std::to_wstring(reinterpret_cast<uintptr_t>(enemy.actor))+
        L" tick="+std::to_wstring(GetTickCount64())+L" skill="+std::to_wstring(enemy.attack.skillId)+
        L" attack_id="+std::to_wstring(enemy.attack.attackId)+L" window="+std::to_wstring(enemy.dodgeWindow)+
        L" status="+status+L" hit_ahead_ms="+std::to_wstring(hitAheadMs)+
        L" latest_send_in_ms="+std::to_wstring(latestSendMs)+
        L" dodge_master="+std::to_wstring(menu::S.autoBackStep)+L" block_master="+std::to_wstring(menu::S.autoParry)+
        L" assist_dodge_enabled="+std::to_wstring(menu::S.autoDodgeAssist)+L"\r\n";
}

int localCatchVKey(void *localPlayer)
{
    const auto skills=getActorSkillInfos(localPlayer,7,32);
    for (const SkillInfo &skill : skills)
    {
        if (skill.skillType!=7 || skill.usingSkill) continue;
        if (skill.cdKnown && (!std::isfinite(skill.cd) || skill.cd>.05f)) continue;
        void *model=reinterpret_cast<void *>(skill.runtimeKey);
        const int vKey=getSkillActionId(model);
        if (vKey>0) return vKey;
    }
    return 0;
}

bool actorIsDefending(void *actor)
{
    void *model=getActorModel(actor);
    if (!model || !offModelUsingSkill)
        return false;
    void *skill=readAt<void *>(model,offModelUsingSkill);
    if (!skill || !offSkillConfig)
        return false;
    void *config=readAt<void *>(skill,offSkillConfig);
    if (!config)
        return false;
    if (offSkillType)
    {
        const int type=readAt<int>(config,offSkillType);
        if (type==6 || type==10)
            return true;
    }
    const int actionId=getSkillActionId(skill);
    return actionId==203 || actionId==204 || actionId==211;
}

bool isQerAttack(const AttackSnapshot &attack)
{
    return esp_attack_policy::classify(attack).qer;
}

bool isAssistAttack(const AttackSnapshot &attack)
{
    return esp_attack_policy::classify(attack).assist;
}

bool isSkillAttack(const AttackSnapshot &attack)
{
    return esp_attack_policy::classify(attack).skill;
}

bool isGrabAttack(const AttackSnapshot &attack)
{
    return esp_attack_policy::classify(attack).grab;
}

bool isNormalAttack(const AttackSnapshot &attack)
{
    return esp_attack_policy::classify(attack).normal;
}

bool isDodgeableAttack(const AttackSnapshot &attack)
{
    return esp_attack_policy::classify(attack).dodgeable;
}

bool autoGuardEnabledFor(const AttackSnapshot &attack)
{
    return esp_attack_policy::guardEnabled(menu::S,attack);
}

bool blueTopPreferred(const CombatSample &enemy,bool qeReady)
{
    const auto &phase=combatHistory[enemy.actor].blueTop;
    const int stage=currentThreatStage(enemy);
    const bool same=phase.matches(enemy.dodgeWindow,stage);
    const bool owned=same && phase.request && g_autoAttackInputOwner.load()==phase.request &&
        g_autoAttackInputKind.load()==esp_attack_policy::Action::BlueTop;
    return esp_attack_policy::blueTopPreferred(menu::S,enemy.attack,qeReady,owned,
        !phase.ready(enemy.dodgeWindow,stage,DodgeClockMs(),qeInputFrameMs));
}

bool autoDodgeEnabledFor(const CombatSample &enemy,bool guardReady,bool qeReady)
{
    return esp_attack_policy::dodgeEnabled(menu::S,enemy.attack,guardReady,blueTopPreferred(enemy,qeReady));
}

bool cancelDodgePunishGap(const wchar_t *reason)
{
    const ULONGLONG request=g_punishGapRequest.exchange(0);
    g_punishGapTarget.store(nullptr);
    g_punishGapStart.store(0);
    g_punishGapSeenDash.store(false);
    if (!request) return false;
    ULONGLONG expected=request;
    const bool active=g_autoDodgeActiveRequest.compare_exchange_strong(expected,0);
    expected=request;
    const bool queued=g_autoDodgeRequest.compare_exchange_strong(expected,0);
    if (active || queued) g_autoDodgeForceMask.store(false);
    combatLogBuffer+=L"ESP dodge punish gap cancelled request="+std::to_wstring(request)+
        L" reason="+reason+L"\r\n";
    return active || queued;
}

bool getLocalCounterVKey(void *localPlayer, int &vKey, bool *canPerfect = nullptr)
{
    if (canPerfect)
        *canPerfect=false;
    if (!localPlayer || !offActorCurrAction || !blockingActionClass)
        return false;
    void *action=readAt<void *>(localPlayer,offActorCurrAction);
    if (!action || !isAssignableTo(readAt<void *>(action,0),blockingActionClass))
        return false;
    if (!blockingGetSuccessTarget)
        return false;
    void *target=invokeObject(blockingGetSuccessTarget,action);
    if (!target)
        return false;
    if (blockingCanCounterByInput)
    {
        void *value=invokeObject(blockingCanCounterByInput,action);
        if (!value || readAt<uint8_t>(objectUnbox(value),0)==0)
            return false;
    }
    if (canPerfect && blockingGetCanPerfect)
    {
        void *value=invokeObject(blockingGetCanPerfect,action);
        if (value)
            *canPerfect=readAt<uint8_t>(objectUnbox(value),0)!=0;
    }
    vKey=204;
    if (blockingGetAttackVKey)
    {
        void *value=invokeObject(blockingGetAttackVKey,action);
        if (value)
        {
            const int gameVKey=readAt<int>(objectUnbox(value),0);
            if (gameVKey>0)
                vKey=gameVKey;
        }
    }
    return true;
}

bool localBlockingAction(void *localPlayer)
{
    if (!localPlayer || !offActorCurrAction || !blockingActionClass)
        return false;
    void *action=readAt<void *>(localPlayer,offActorCurrAction);
    return action && isAssignableTo(readAt<void *>(action,0),blockingActionClass);
}

int movementMaskForDirection(V3 direction, void *localPlayer)
{
    V3 forward{}, right{};
    if (!getCameraMovementBasis(forward,right))
    {
        V3 position{};
        Q4 rotation{};
        if (!combatRoot(localPlayer,position,rotation))
            return 4;
        forward=esp_geometry::rotate(rotation,{0,0,1});
        forward.y=0;
        if (esp_geometry::length(forward)<0.01f)
            return 4;
        forward=esp_geometry::unit(forward);
        right={forward.z,0,-forward.x};
    }
    direction.y=0;
    if (esp_geometry::length(direction)<0.01f)
        return 4;
    direction=esp_geometry::unit(direction);
    const float angle=std::atan2(esp_geometry::dot(direction,right),
                                 esp_geometry::dot(direction,forward));
    const int sector=(static_cast<int>(std::lround(angle/(esp_geometry::pi/4)))+8)%8;
    static const int masks[8]={1,1|8,8,4|8,4,4|2,2,1|2};
    return masks[sector];
}

void logAutoDodgeStatus(const wchar_t *status)
{
    const ULONGLONG now=GetTickCount64();
    if (dodgeStatus==status || now-dodgeStatusTick<1000) return;
    dodgeStatus=status;
    dodgeStatusTick=now;
    combatLogBuffer+=L"ESP auto step status="+dodgeStatus+L"\r\n";
    flushCombatLogs();
}

#include "esp_dodge_plan.inl"

void updateAutoDodge(void *localPlayer, const std::vector<CombatSample> &enemies)
{
    g_autoGuardSuccess.store(false);
    g_autoGuardPlanActive.store(false);
    attackMotionForecasts.clear();
    localDodgeForecast={};
    g_autoSkillDodgePriority.store(false);
    if (!AutoDodgeInputAllowed())
    {
        cancelAutoAttackInput(0,L"input_paused");
        finishDodgeAttempt(false);
        releaseAutoGuard(L"input_paused");
        releaseAllAutoKeys();
        dodgeWindowObservation={};
        g_autoDodgeAttackOwner.store(0);
        dodgeMotion={};
        g_autoDodgeSampleTick.store(0);
        logAutoDodgeStatus(L"paused_menu_focus_or_modifier");
        return;
    }
    if (!menu::S.autoBackStep && dodgeAttempt.request)
        finishDodgeAttempt(false,L"dodge_master_disabled");
    bool assistGuardDisabled=false;
    {
        std::lock_guard<std::mutex> lock(guardTimingMutex);
        assistGuardDisabled=guardTiming.plan.assist && !menu::S.autoDefendAssist;
    }
    if (!menu::S.autoParry || assistGuardDisabled) releaseAutoGuard(L"guard_controls_disabled");
    void *model=getActorModel(localPlayer);
    V3 localPosition;
    if (!model || !offActorModelDead || readAt<uint8_t>(model,offActorModelDead)!=0 ||
        !getActorWorldPosition(localPlayer,localPosition))
    {
        finishDodgeAttempt(false);
        releaseAutoGuard(L"local_actor_unavailable");
        cancelAutoAttackInput(0,L"local_actor_unavailable");
        releaseAllAutoKeys();
        dodgeMotion={};
        g_autoDodgeAttackOwner.store(0);
        g_autoDodgeSampleTick.store(0);
        logAutoDodgeStatus(L"local_actor_unavailable");
        return;
    }
    for (const auto &enemy : enemies)
        if (enemy.actor && enemy.actor!=localPlayer && !enemy.skillObject)
            rememberSkillCharacter(getActorConfigId(enemy.actor),getActorDisplayName(enemy.actor));
    rememberAllYirenCharacters();
    int currentEndurance=0, maxEndurance=0;
    const bool enduranceKnown=getActorEndurance(localPlayer,currentEndurance,maxEndurance);
    const int enduranceItemValue=getEnduranceItemValue();
    g_uiLocalEnduranceItemValue.store(enduranceItemValue);
    if (enduranceKnown && maxEndurance>0)
    {
        g_uiLocalEndurance.store(currentEndurance);
        g_uiLocalEnduranceMax.store(maxEndurance);
    }
    const ULONGLONG now=GetTickCount64();
    const uintptr_t localKey=reinterpret_cast<uintptr_t>(localPlayer);
    const int instance=offActorModelInstanceId ? readAt<int>(model,offActorModelInstanceId) : -1;
    if (dodgeInputLatencyLocal!=localKey || dodgeInputLatencyInstance!=instance)
    {
        g_autoDodgeAttackOwner.store(0);
        dodgeInputLatencyLocal=localKey;
        dodgeInputLatencyInstance=instance;
        qeStartLatency.clear();
        dodgeStartLatency={};
        int64_t inputFrame=0;
        if (nativeInputFrameField) fieldStaticGetValue(nativeInputFrameField,&inputFrame);
        dodgeInputLatencyMs=fixScalar(inputFrame)*1000.0f;
        dodgeInputLatencyKnown=false;
        dodgeInputLatencySource=dodgeInputLatencyMs>0 ? L"native_input_frame_estimate" : L"editor_release_estimate";
        dodgeEffectiveWindows.clear();
        dodgeProtectionWindows.clear();
        dodgeWindowObservation={};
        if (dodgeInputLatencyMs<=0) for (const auto &skill : getActorSkillInfos(localPlayer,4,16))
        {
            if (skill.binding!=L"空格" || !skill.reference.available)
                continue;
            const float release=skill.reference.releaseTime;
            if (std::isfinite(release) && release>0.0f && release<2.0f)
                dodgeInputLatencyMs=std::max(dodgeInputLatencyMs,release*1000.0f);
        }
    }
    if (offActorModelLastDashPerfectTarget)
    {
        const int perfectTarget=readAt<int>(model,offActorModelLastDashPerfectTarget);
        if (perfectTarget!=lastDashPerfectTarget)
        {
            if (perfectTarget>0)
            {
                combatLogBuffer+=L"ESP perfect dodge detected target="+
                    std::to_wstring(perfectTarget)+L"\r\n";
            }
            lastDashPerfectTarget=perfectTarget;
        }
    }
    if (dodgeMotion.local!=localKey || dodgeMotion.instanceId!=instance) dodgeMotion={};
    bool stepStarted=false;
    if (dodgeAttempt.request)
    {
        const auto action=readDodgeAction(localPlayer);
        const bool capturedStart=g_autoDodgeActionStartRequest.load()==dodgeAttempt.request;
        const bool inputAck=g_autoDodgeInputAck.load()==dodgeAttempt.request;
        stepStarted=dodgeAttempt.local==localKey && inputAck &&
            (capturedStart || esp_dodge_timing::actionStarted(dodgeAttempt.beforeAction,action,inputAck));
        const bool skillStartChanged=combatFields.skillStart &&
            readAt<int64_t>(reinterpret_cast<void *>(dodgeAttempt.skill),combatFields.skillStart)!=dodgeAttempt.skillStart;
        if (inputAck && skillStartChanged && !stepStarted && !dodgeAttempt.skillStartChangeLogged)
        {
            combatLogBuffer+=L"ESP dodge startup unconfirmed request="+std::to_wstring(dodgeAttempt.request)+
                L" tick="+std::to_wstring(now)+L" skill_start_changed=1 local_action_id="+
                std::to_wstring(action.id)+L" local_action="+getActorActionName(localPlayer)+
                L" dash_active="+std::to_wstring(action.dash && action.active ? 1 : 0)+L"\r\n";
            dodgeAttempt.skillStartChangeLogged=true;
        }
        if (stepStarted)
        {
            const ULONGLONG actionTick=capturedStart ? g_autoDodgeActionStartTick.load() : GetTickCount64();
            const double actionClock=capturedStart ? g_autoDodgeActionStartClockMs.load() : DodgeClockMs();
            const float observed=static_cast<float>(actionClock-dodgeAttempt.requestClockMs);
            if (observed>=0 && observed<500)
            {
                dodgeStartLatency.record(dodgeAttempt.beforeAction.dash && dodgeAttempt.beforeAction.active,observed);
                dodgeInputLatencyMs=observed;
                dodgeInputLatencyKnown=true;
                dodgeInputLatencySource=capturedStart ? L"dash_action_in_use_skill" : L"observed_dash_action";
            }
            const int64_t started=readAt<int64_t>(reinterpret_cast<void *>(dodgeAttempt.skill),combatFields.skillStart);
            if (action.dash && action.active)
            {
                dodgeWindowObservation={dodgeAttempt.request,actionTick,dodgeAttempt.skill,started,-1.0f,action};
                dodgeWindowObservation.actionClockMs=actionClock;
                dodgeWindowObservation.latencyMs=observed;
                dodgeWindowObservation.direction=dodgeAttempt.direction;
                dodgeWindowObservation.baselineProtection=dodgeAttempt.protectionBefore.known && dodgeAttempt.protectionBefore.active;
                dodgeWindowObservation.enemy=dodgeAttempt.enemy;
                dodgeWindowObservation.enemyClip=dodgeAttempt.clip;
                dodgeWindowObservation.enemyPlayback=dodgeAttempt.playback;
                dodgeWindowObservation.enemyWindow=dodgeAttempt.window;
                dodgeWindowObservation.enemyStage=dodgeAttempt.stage;
                dodgeWindowObservation.plannedHitClockMs=dodgeAttempt.plannedHitClockMs;
            }
            finishDodgeAttempt(true,L"dash_action_confirmed");
            lastDodgeRequest=now;
        }
        else
        {
            bool samePlayback=false;
            for (const auto &enemy : enemies)
                if (reinterpret_cast<uintptr_t>(enemy.actor)==dodgeAttempt.enemy &&
                    (dodgeAttempt.clip ? (reinterpret_cast<uintptr_t>(enemy.clip)==dodgeAttempt.clip &&
                        enemy.playback==dodgeAttempt.playback &&
                        currentThreatStage(enemy)<=dodgeAttempt.stage) : enemy.dodgeWindow==dodgeAttempt.window) &&
                    (enemy.phase==AttackPhase::Windup || enemy.phase==AttackPhase::Active))
                { samePlayback=true; break; }
            const bool expired=esp_dodge_timing::attemptExpired(DodgeClockMs(),dodgeAttempt.deadlineClockMs,
                dodgeAttempt.deadlineClockMs>0,samePlayback,false,inputAck);
            const bool startupTimeout=dodgeAttempt.deadlineClockMs<=0 && now-dodgeAttempt.request>180;
            if (expired || dodgeAttempt.local!=localKey || startupTimeout ||
                 g_autoDodgeActiveRequest.load()!=dodgeAttempt.request)
                finishDodgeAttempt(false,expired ? (samePlayback ? L"start_deadline_expired" : L"source_playback_expired") :
                    dodgeAttempt.local!=localKey ? L"local_actor_changed" :
                    startupTimeout ? L"action_start_timeout" : L"request_cancelled");
        }
    }
    observeLocalDodgeWindow(localPlayer,now);
    sampleLocalDodgeForecast(localPlayer,localPosition);
    sampleAutoAttackInput(localPlayer);
    std::vector<CombatCollider> hurt;
    int hurtCount=0;
    bool hurtKnown=readCombatColliders(localPlayer,true,hurt,hurtCount);
    const bool hurtFromConfig=!hurtKnown || hurt.empty();
    if (hurtFromConfig)
    {
        hurt.clear();
        void *component=offActorColliderCom ? readAt<void *>(localPlayer,offActorColliderCom) : nullptr;
        void *data=component ? invokeObject(getCurrentHurtCollidersMethod,component) : nullptr;
        hurtKnown=data && readConfigColliders(localPlayer,data,true,hurt);
    }
    const bool hurtUsable=hurtKnown && !hurt.empty() && colliderIntersectMethod && !intersectionFailed;
    g_autoDodgeSampleTick.store(now);
    const bool keysBusy=AutoDodgeKeysBusy();
    if (!keysBusy && (menu::S.autoParry || menu::S.autoBackStep) &&
        !localActionAcceptsVKey(localPlayer,203) && !localActionAcceptsVKey(localPlayer,201))
    {
        const auto currentLocalAction=readDodgeAction(localPlayer);
        for (const CombatSample &enemy : enemies)
        {
            if (!enemy.actor || enemy.actor==localPlayer ||
                enemy.sourceActor==localPlayer || enemy.teamActor==localPlayer) continue;
            const bool skill=isSkillAttack(enemy.attack);
            const bool normal=isNormalAttack(enemy.attack);
            const bool grab=isGrabAttack(enemy.attack);
            if (!skill && !normal && !grab) continue;
            if (skill && enemy.attack.skillId<=0) continue;
            if (enemy.phase!=AttackPhase::Windup && !enemy.activeNow) continue;
            const float distance=esp_geometry::length(enemy.position-localPosition);
            if (skill)
            {
                if (distance>8.0f) continue;
            }
            else
            {
                const float limit=enemy.attack.configRange>0.01f ?
                    enemy.attack.configRange+0.5f :
                    (enemy.attack.activeRange>0.01f ? enemy.attack.activeRange+0.5f : 4.5f);
                if (!enemy.attack.aimsLocal && !enemy.attack.hurtLocal && distance>limit) continue;
            }
            auto &history=combatHistory[enemy.actor];
            if (!localActionAcceptsVKey(localPlayer,206)) continue;
            if (history.selfCancelWindow==enemy.dodgeWindow &&
                history.selfCancelAction==enemy.attack.actionId &&
                history.selfCancelLocal==currentLocalAction.action)
                continue;
            history.selfCancelWindow=enemy.dodgeWindow;
            history.selfCancelAction=enemy.attack.actionId;
            history.selfCancelLocal=currentLocalAction.action;
            queueAutoVKey(206,0,esp_attack_policy::Action::SelfCancel);
            combatLogBuffer+=L"ESP self cancel request actor="+
                getActorDisplayName(enemy.actor)+L" actor_ptr="+
                std::to_wstring(reinterpret_cast<uintptr_t>(enemy.actor))+
                L" skill="+std::to_wstring(enemy.attack.skillId)+
                L" action="+std::to_wstring(enemy.attack.actionId)+
                L" vkey=206 source="+(currentLocalAction.id==204 ?
                    std::wstring(L"target_counterattack") : std::wstring(L"enemy_attack_busy"))+L"\r\n";
            break;
        }
    }
    float frameMs=0.0f;
    for (const CombatSample &enemy : enemies)
        if (enemy.animationTimingKnown)
            frameMs=std::max(frameMs,enemy.animationMsPerTick);
    int64_t inputFrameRaw=0;
    if (nativeInputFrameField) fieldStaticGetValue(nativeInputFrameField,&inputFrameRaw);
    if (inputFrameRaw<=0 && nativeAnimationTickField)
        fieldStaticGetValue(nativeAnimationTickField,&inputFrameRaw);
    const float guardInputFrameMs=fixScalar(inputFrameRaw)*1000.0f;
    qeInputFrameMs=guardInputFrameMs;
    float guardLeadMs=0, assistGuardLeadMs=0, guardLatencyMs=0, guardSampleGapMs=0;
    bool guardLatencyKnown=false, guardActorChanged=false;
    {
        std::lock_guard<std::mutex> lock(guardTimingMutex);
        guardActorChanged=guardTiming.sample(localKey,instance,DodgeClockMs(),guardInputFrameMs);
        guardLeadMs=guardTiming.leadMs(guardInputFrameMs);
        assistGuardLeadMs=guardTiming.leadMs(guardInputFrameMs,true);
        guardLatencyMs=guardTiming.samples ? guardTiming.latencyMs : guardInputFrameMs;
        guardLatencyKnown=guardTiming.samples>0;
        guardSampleGapMs=guardTiming.sampleGapMs;
        g_autoGuardPlanActive.store(guardTiming.plan.active);
    }
    if (guardActorChanged) releaseAutoGuard(L"local_actor_changed");
    const bool rDodgeOnly=std::any_of(enemies.begin(),enemies.end(),[&](const auto &enemy) {
        return esp_attack_policy::classify(enemy.attack).ultimate &&
            (enemy.phase==AttackPhase::Windup || enemy.activeNow);
    });
    if (rDodgeOnly)
    {
        releaseAutoGuard(L"enemy_r_dodge_only");
        counterBarActive=false;
        counterArmed=false;
    }
    const bool nativeGuardReady=menu::S.autoParry && !rDodgeOnly &&
        (localBlockingAction(localPlayer) || localActionAcceptsVKey(localPlayer,203));
    const auto latencyAction=readDodgeAction(localPlayer);
    const bool chainedDodge=latencyAction.dash && latencyAction.active;
    dodgeInputLatencyKnown=dodgeStartLatency.known(chainedDodge);
    dodgeInputLatencyMs=dodgeStartLatency.estimate(chainedDodge,
        guardInputFrameMs>0 ? guardInputFrameMs : dodgeInputLatencyMs);
    dodgeInputLatencySource=dodgeInputLatencyKnown ?
        (chainedDodge ? L"observed_chained_dodge_mean" : L"observed_free_action_mean") : L"native_input_frame_estimate";
    const float dodgeLeadMs=esp_dodge_timing::contactSearchLead(dodgeEffectiveWindows,dodgeInputLatencyMs,frameMs);
    float blueTopLeadMs=guardInputFrameMs+std::max(guardInputFrameMs,guardSampleGapMs);
    std::unordered_map<void *,std::vector<esp_attack_policy::QECandidate>> blueTopChoices;
    if (menu::S.autoBlueTop && !rDodgeOnly && guardInputFrameMs>0 && !keysBusy && !AutoDodgeOwnsAttackInput() &&
        !(g_autoAttackInputOwner.load() && g_autoAttackInputKind.load()==esp_attack_policy::Action::BlueTop))
        for (const auto &enemy : enemies)
        {
            const auto kind=esp_attack_policy::classify(enemy.attack);
            const auto &phase=combatHistory[enemy.actor].blueTop;
            if (enemy.skillObject || !(kind.normal || kind.qe) ||
                (enemy.phase!=AttackPhase::Windup && !enemy.activeNow) ||
                !phase.ready(enemy.dodgeWindow,currentThreatStage(enemy),DodgeClockMs(),guardInputFrameMs)) continue;
            auto skills=readyQESkills(localPlayer,true,&enemy);
            const int failedKey=phase.failedClockMs>=0 && phase.matches(enemy.dodgeWindow,currentThreatStage(enemy)) ? phase.key : 0;
            if (const auto *best=esp_attack_policy::selectQE(skills,-1,kind.qe,failedKey))
            {
                blueTopLeadMs=std::max(blueTopLeadMs,best->startupMs+std::max(guardInputFrameMs,guardSampleGapMs));
                blueTopChoices.emplace(enemy.actor,std::move(skills));
            }
        }
    const auto blueTopReadyFor=[&](const CombatSample &enemy,float latestStartupMs=-1.0f) {
        const auto it=blueTopChoices.find(enemy.actor);
        return it!=blueTopChoices.end() && esp_attack_policy::selectQE(it->second,latestStartupMs,
            esp_attack_policy::classify(enemy.attack).qe)!=nullptr;
    };
    const float contactLeadMs=std::max(dodgeLeadMs,
        std::max(std::max(guardLeadMs,menu::S.autoParry && menu::S.autoDefendAssist ? assistGuardLeadMs : 0.0f),
            menu::S.autoBlueTop ? blueTopLeadMs : 0.0f));
    const float calibrationBeginMs=guardInputFrameMs+frameMs;
    const CombatSample *threat=nullptr;
    const CombatSample *dodgeThreat=nullptr;
    const CombatSample *qerThreat=nullptr;
    const wchar_t *dodgeThreatMotion=L"current_shape";
    float impactMs=dodgeLeadMs+1.0f;
    float dodgeImpactMs=dodgeLeadMs+1.0f;
    float qerImpactMs=dodgeLeadMs+1.0f;
    int budget=192, candidateActors=0;
    bool queryFailed=false, pendingHit=false, pendingSourceAlive=false, pendingNativeClear=false, nearbyAttack=false;
    struct ForecastContact { void *actor; int stage; double hitClockMs, endClockMs; bool spawned=false; };
    std::vector<ForecastContact> nativeContacts;
    for (const auto &enemy : enemies)
    {
        const bool pendingSource=dodgeAttempt.request && dodgeAttempt.enemy==reinterpret_cast<uintptr_t>(enemy.actor) &&
            dodgeAttempt.window==enemy.dodgeWindow;
        if (pendingSource && (enemy.phase==AttackPhase::Windup || enemy.activeNow)) pendingSourceAlive=true;
        V3 delta=enemy.position-localPosition;
        delta.y=0;
        nearbyAttack=nearbyAttack || ((enemy.phase==AttackPhase::Windup || enemy.activeNow) &&
                                     esp_geometry::length(delta)<6);
        const float sourceLead=pendingSource ? std::max(contactLeadMs,
            static_cast<float>(dodgeAttempt.plannedHitClockMs-enemy.sampleClockMs)+guardInputFrameMs) : contactLeadMs;
        if (hurtUsable && !keysBusy && (autoGuardEnabledFor(enemy.attack) ||
            autoDodgeEnabledFor(enemy,nativeGuardReady,blueTopReadyFor(enemy)) ||
            blueTopPreferred(enemy,blueTopReadyFor(enemy))) &&
            (enemy.phase==AttackPhase::Windup || enemy.activeNow))
            for (const auto &spawn : futureSpawnContacts(enemy,localPlayer,hurt,sourceLead,budget))
            {
                const double hitClock=enemy.sampleClockMs+spawn.aheadMs;
                nativeContacts.push_back({enemy.actor,spawn.stage,hitClock,hitClock+guardInputFrameMs,true});
                if (pendingSource) pendingHit=true;
                if (spawn.aheadMs<impactMs) { threat=&enemy; impactMs=spawn.aheadMs; }
                if (isSkillAttack(enemy.attack) && spawn.aheadMs<qerImpactMs)
                { qerThreat=&enemy; qerImpactMs=spawn.aheadMs; }
            }
        const auto *colliders=autoDodgeColliders(enemy,sourceLead);
        if (!colliders)
        {
            if (enemy.activeNow || enemy.phase==AttackPhase::Windup)
                logThreatEvaluation(enemy,nullptr,enemy.predicted.empty() ? L"attack_geometry_unavailable" :
                    enemy.timelinePaused ? L"animation_paused" : L"waiting_for_live_attack_window",-1,L"none",budget,
                    esp_geometry::length(delta));
            continue;
        }
        ++candidateActors;
        if (!hurtUsable || keysBusy)
        {
            logThreatEvaluation(enemy,colliders,!hurtUsable ? L"local_hurt_geometry_unavailable" :
                L"manual_key_conflict",-1,L"none",budget,esp_geometry::length(delta));
            continue;
        }
        const float first=enemy.fromTimeline && !enemy.currentPrediction ? std::max(0.f,enemy.predictionLeadMs) : 0.f;
        float scanEnd=sourceLead+.001f;
        const auto windows=readClipAttackWindows(enemy.clip);
        const int stage=currentThreatStage(enemy);
        if (enemy.animationTimingKnown && stage>=0 && static_cast<size_t>(stage)<windows.windows.size())
        {
            const float closeMs=(windows.windows[stage].closeTick-enemy.animationTick)*
                enemy.animationMsPerTick-enemy.animationAgeMs;
            scanEnd=std::min(scanEnd,std::max(.001f,closeMs));
        }
        const wchar_t *motionSource=L"current_shape";
        bool coveredContact=false;
        const auto contact=esp_dodge_timing::firstContact(first,scanEnd,16.0f,[&](float ahead)
        {
            const auto result=dodgeOverlapAt(enemy,*colliders,hurt,localPosition,{},ahead,budget,&motionSource);
            const float localAhead=static_cast<float>(std::max(0.0,enemy.sampleClockMs+ahead-localDodgeForecast.clockMs));
            if (result==Overlap::Hit && localDodgeCovers(localPlayer,localAhead))
            {
                coveredContact=true;
                return Overlap::Clear;
            }
            return result;
        });
        logThreatEvaluation(enemy,colliders,contact.result==Overlap::Hit ? L"contact_confirmed" :
            contact.result==Overlap::Unknown ? L"collision_query_incomplete" : coveredContact ? L"covered_by_running_dodge" :
            localDodgeForecast.active && localDodgeForecast.curveKnown && !localDodgeForecast.fallbackUsed ?
                L"no_contact_on_running_dodge_path" : L"no_contact",contact.aheadMs,motionSource,budget,
            esp_geometry::length(delta),scanEnd);
        if (pendingSource && contact.result==Overlap::Clear) pendingNativeClear=true;
        if (contact.result==Overlap::Unknown) queryFailed=true;
        if (contact.result==Overlap::Hit)
        {
            const float ahead=contact.aheadMs;
            const double hitClock=enemy.sampleClockMs+ahead;
            nativeContacts.push_back({enemy.actor,currentThreatStage(enemy),hitClock,
                hitClock+guardInputFrameMs});
            if (dodgeAttempt.enemy==reinterpret_cast<uintptr_t>(enemy.actor) &&
                dodgeAttempt.window==enemy.dodgeWindow) pendingHit=true;
            if (ahead<impactMs) { threat=&enemy; impactMs=ahead; }
            if (!blueTopReadyFor(enemy,ahead)) blueTopChoices.erase(enemy.actor);
            const bool dodgeAllowed=autoDodgeEnabledFor(enemy,nativeGuardReady,blueTopReadyFor(enemy));
            const bool preferBlue=blueTopPreferred(enemy,blueTopReadyFor(enemy));
            const bool blueFallback=menu::S.autoBlueTop && isNormalAttack(enemy.attack) && !blueTopReadyFor(enemy) && !preferBlue;
            if (dodgeAllowed && ahead<dodgeImpactMs)
            {
                dodgeThreat=&enemy;
                dodgeImpactMs=ahead;
                dodgeThreatMotion=motionSource;
            }
            if (!dodgeAllowed || blueFallback)
                logDodgeDecision(enemy,preferBlue ? L"blue_top_priority" : blueFallback ?
                    (menu::S.autoBackStep ? L"blue_top_qe_unavailable_dodge_fallback" :
                        L"blue_top_qe_unavailable_dodge_disabled") : L"controls_or_guard_priority",ahead);
            if (isSkillAttack(enemy.attack) && ahead<qerImpactMs)
            {
                qerThreat=&enemy;
                qerImpactMs=ahead;
            }
        }
        if (budget<=0) break;
    }
    if (rDodgeOnly || (threat && impactMs<=contactLeadMs))
        cancelDodgePunishGap(L"predicted_contact");

    if (dodgeAttempt.request && g_autoDodgeInputAck.load()!=dodgeAttempt.request)
    {
        bool pendingValid=pendingHit || (pendingSourceAlive && !pendingNativeClear);
        bool contactCleared=false;
        bool contactDeferred=false;
        if (dodgeAttempt.clip)
        {
            pendingValid=false;
            for (const auto &enemy : enemies)
                if (reinterpret_cast<uintptr_t>(enemy.actor)==dodgeAttempt.enemy &&
                    reinterpret_cast<uintptr_t>(enemy.clip)==dodgeAttempt.clip &&
                    enemy.playback==dodgeAttempt.playback &&
                    (enemy.phase==AttackPhase::Windup || enemy.phase==AttackPhase::Active) &&
                    now<dodgeAttempt.windowEnd)
                {
                    pendingValid=true;
                    SkillDodgeCandidate refreshed;
                    size_t minimumStage=0;
                    while (minimumStage<32 && skillParamStageCandidate(enemy,localPosition,hurt,
                        refreshed,minimumStage,dodgeAttempt.skillParam))
                    {
                        minimumStage=refreshed.nextStage;
                        if (refreshed.key!=dodgeAttempt.stage) continue;
                        contactCleared=refreshed.contactClear;
                        pendingValid=!contactCleared;
                        if (refreshed.contactKnown)
                        {
                            dodgeAttempt.plannedHitClockMs=refreshed.clockMs+refreshed.hitAheadMs;
                            contactDeferred=esp_dodge_timing::contactMovedBeyondWindow(dodgeAttempt.plannedHitClockMs,
                                dodgeAttempt.requestClockMs,dodgeAttempt.plannedLatencyMs,
                                dodgeAttempt.plannedEffectiveEndMs,dodgeAttempt.effectiveEndKnown,dodgeAttempt.movementOnly);
                            pendingValid=!contactDeferred;
                        }
                        break;
                    }
                    break;
                }
        }
        if (!pendingValid || !hurtUsable || keysBusy)
            finishDodgeAttempt(false,contactCleared ? L"predicted_contact_cleared" :
                contactDeferred ? L"predicted_contact_moved_later" : !pendingValid ? L"candidate_expired" :
                !hurtUsable ? L"hurt_geometry_unavailable" : L"manual_key_conflict");
    }
    ULONGLONG inputRequest=g_autoDodgeActiveRequest.load();
    bool autoAction=dodgeAttempt.request!=0 || stepStarted ||
        inputRequest!=0;
    bool plannedDirection=false;
    std::vector<std::pair<void *,int>> waitingDodgePhases;
    std::vector<std::pair<void *,int>> clearDodgePhases;
    std::vector<ForecastContact> forecastContacts;
    SkillInfo readyDodgeSkill;
    const wchar_t *nativeDodgeReason=L"unknown";
    const bool nativeDodgeReady=menu::S.autoBackStep &&
        localBackStepReady(localPlayer,&readyDodgeSkill,&nativeDodgeReason);
    const auto queueBlueTopContact=[&](const CombatSample &enemy,int stage,double hitClock,double endClock,bool qeCast=false)
    {
        const double clock=DodgeClockMs();
        const float hitAhead=qeCast ? -1.0f : static_cast<float>(std::max(0.0,hitClock-clock));
        const auto found=blueTopChoices.find(enemy.actor);
        if (autoAction || keysBusy || found==blueTopChoices.end() || (!qeCast && endClock<=clock) ||
            (threat && threat->actor!=enemy.actor && threat->sampleClockMs+impactMs<
                (qeCast ? clock+blueTopLeadMs : hitClock)) ||
            !blueTopPreferred(enemy,true) || AutoDodgeOwnsAttackInput() ||
            (g_autoAttackInputOwner.load() && g_autoAttackInputKind.load()==esp_attack_policy::Action::BlueTop)) return false;
        auto &phase=combatHistory[enemy.actor].blueTop;
        const int failedKey=phase.matches(enemy.dodgeWindow,stage) && phase.failedClockMs>=0 ? phase.key : 0;
        const auto *selected=esp_attack_policy::selectQE(found->second,hitAhead,
            esp_attack_policy::classify(enemy.attack).qe,failedKey);
        if (!selected)
        {
            blueTopChoices.erase(found);
            logDodgeDecision(enemy,L"blue_top_no_timely_skill_defense_fallback",hitAhead);
            return false;
        }
        const auto choice=*selected;
        const float lead=choice.startupMs+std::max(guardInputFrameMs,guardSampleGapMs);
        if (!qeCast && hitAhead>lead) return false;
        if (!nativeQESkillReady(localPlayer,reinterpret_cast<void *>(choice.skill),choice.key,true))
        { blueTopChoices.erase(found); return false; }
        cancelAutoAttackInput(0,L"blue_top_priority");
        releaseAutoGuard(L"blue_top_priority");
        queueAutoVKey(choice.key,0,esp_attack_policy::Action::BlueTop,choice.skill,&enemy);
        phase.queued(enemy.dodgeWindow,stage,g_autoAttackInputOwner.load(),choice.key);
        autoAction=true;
        combatLogBuffer+=L"ESP blue top request actor_ptr="+std::to_wstring(reinterpret_cast<uintptr_t>(enemy.actor))+
            L" enemy_skill="+std::to_wstring(enemy.attack.skillId)+L" attack_id="+std::to_wstring(enemy.attack.attackId)+
            L" window="+std::to_wstring(enemy.dodgeWindow)+L" stage="+std::to_wstring(stage+1)+
            L" request="+std::to_wstring(phase.request)+L" slot="+(choice.slot==0 ? L"Q" : L"E")+
            L" vkey="+std::to_wstring(choice.key)+L" local_skill_ptr="+std::to_wstring(choice.skill)+
            L" hit_ahead_ms="+std::to_wstring(hitAhead)+L" input_lead_ms="+std::to_wstring(lead)+
            L" enemy_hit_known="+std::to_wstring(!qeCast)+
            L" startup_ms="+std::to_wstring(choice.startupMs)+
            L" startup_source="+(qeStartLatency.count(choice.skill) ? L"observed_action_start" : L"native_input_frame")+
            L" local_hit_ahead_ms="+std::to_wstring(choice.hitAheadMs)+
            L" attempt="+std::to_wstring(phase.attempts)+L" phase_consumed=0"+
            L" source="+(isNormalAttack(enemy.attack) ? std::wstring(L"confirmed_normal_attack_contact") :
                std::wstring(L"qe_trade_native_clip_contact"))+L"\r\n";
        return true;
    };
    if (!blueTopChoices.empty() && !autoAction)
        for (const auto &enemy : enemies)
        {
            if (esp_attack_policy::classify(enemy.attack).qe &&
                queueBlueTopContact(enemy,currentThreatStage(enemy),0,0,true)) break;
            for (const auto &contact : nativeContacts)
                if (contact.actor==enemy.actor && queueBlueTopContact(enemy,contact.stage,contact.hitClockMs,contact.endClockMs)) break;
            if (autoAction) break;
        }
    if (menu::S.autoInterruptGrab && !rDodgeOnly && !autoAction && !keysBusy &&
        !inputRequest && localBlockingAction(localPlayer))
    {
        const CombatSample *interruptEnemy=nullptr;
        for (const CombatSample &enemy : enemies)
        {
            if (!enemy.actor || enemy.actor==localPlayer) continue;
            const int action=enemy.attack.actionId;
            if (action!=101 && action!=102) continue;
            if (enemy.phase!=AttackPhase::Windup && !enemy.activeNow) continue;
            const float distance=esp_geometry::length(enemy.position-localPosition);
            const float range=enemy.attack.configRange>0.01f ? enemy.attack.configRange :
                (enemy.attack.activeRange>0.01f ? enemy.attack.activeRange : 2.6f);
            if (!enemy.attack.aimsLocal && distance>range+0.45f) continue;
            interruptEnemy=&enemy;
            break;
        }
        if (interruptEnemy)
        {
            const ULONGLONG nowTick=GetTickCount64();
            if (lastAntiInterruptEnemy!=reinterpret_cast<uintptr_t>(interruptEnemy->actor) ||
                lastAntiInterruptAction!=interruptEnemy->attack.actionId ||
                lastAntiInterruptAttackId!=interruptEnemy->attack.attackId)
            {
                lastAntiInterruptRequest=nowTick;
                lastAntiInterruptEnemy=reinterpret_cast<uintptr_t>(interruptEnemy->actor);
                lastAntiInterruptAction=interruptEnemy->attack.actionId;
                lastAntiInterruptAttackId=interruptEnemy->attack.attackId;
                releaseAutoGuard(L"anti_interrupt_normal_attack");



                scheduleAutoVKeyRelease(203,GetTickCount64(),false,
                    esp_attack_policy::Action::Guard);
                int skillVKey=0;
                const wchar_t *slotName=L"?";
                if (queueAntiInterruptQESkill(localPlayer,skillVKey,&slotName))
                {
                    autoAction=true;
                    combatLogBuffer+=L"ESP anti interrupt skill request actor="+
                        getActorDisplayName(interruptEnemy->actor)+L" actor_ptr="+
                        std::to_wstring(reinterpret_cast<uintptr_t>(interruptEnemy->actor))+
                        L" skill="+std::to_wstring(interruptEnemy->attack.skillId)+
                        L" action="+std::to_wstring(interruptEnemy->attack.actionId)+
                        L" slot="+slotName+L" vkey="+std::to_wstring(skillVKey)+
                        L" source=guard_interrupt_normal_attack\r\n";
                }
                else if (menu::S.autoBackStep && hurtUsable)
                {
                    const int mask=selectDodgeDirection(localPlayer,localPosition,hurt,enemies,0.0f);
                    if (mask)
                    {
                        const ULONGLONG request=GetTickCount64();
                        pendingDodgeKeys.store(mask);
                        pendingDodgeSkill.store(0);
                        lastDodgeRequest=request;
                        g_autoDodgeActiveRequest.store(request);
                        g_autoDodgeRequest.store(request);
                        autoAction=true;
                        combatLogBuffer+=L"ESP anti interrupt dodge request actor="+
                            getActorDisplayName(interruptEnemy->actor)+L" actor_ptr="+
                            std::to_wstring(reinterpret_cast<uintptr_t>(interruptEnemy->actor))+
                            L" skill="+std::to_wstring(interruptEnemy->attack.skillId)+
                            L" action="+std::to_wstring(interruptEnemy->attack.actionId)+
                            L" request="+std::to_wstring(request)+
                            L" mask="+std::to_wstring(mask)+
                            L" source=guard_interrupt_normal_attack\r\n";
                    }
                }
            }
        }
    }
    if (!keysBusy && (menu::S.autoBackStep || menu::S.autoParry || menu::S.autoBlueTop))
    {
        for (const CombatSample &enemy : enemies)
        {
            if (!enemy.actor || enemy.actor==localPlayer) continue;
            const bool selected=skillParamSelected(enemy,true);
            bool canPlanDodge=autoDodgeEnabledFor(enemy,nativeGuardReady,blueTopReadyFor(enemy));
            if (!canPlanDodge && !autoGuardEnabledFor(enemy.attack) && !blueTopPreferred(enemy,blueTopReadyFor(enemy))) continue;
            if (enemy.phase!=AttackPhase::Windup && enemy.phase!=AttackPhase::Active) continue;

            if (enemy.skillObject && enemy.activeNow &&
                (!enemy.active.empty() || enemy.currentPrediction)) continue;
            auto &history=combatHistory[enemy.actor];
            if (skillParamSelected(enemy,false) && enemy.clip && enemy.animationTimingKnown &&
                history.skillWindowLogClip!=reinterpret_cast<uintptr_t>(enemy.clip))
            {
                const ClipAttackWindowCache timeline=readClipAttackWindows(enemy.clip);
                if (!timeline.windows.empty())
                {
                    std::wstring line=L"ESP skill clip windows actor="+
                        getActorDisplayName(enemy.actor)+L" skill="+
                        std::to_wstring(enemy.attack.skillId)+L" clip="+
                        std::to_wstring(reinterpret_cast<uintptr_t>(enemy.clip))+
                        L" windows="+std::to_wstring(timeline.windows.size())+
                        L" ms_per_tick="+std::to_wstring(enemy.animationMsPerTick)+
                        L" move_speed="+std::to_wstring(enemy.clipMoveSpeed)+
                        L" state_ms="+std::to_wstring(enemy.clipStateDurationMs)+
                        L" current_tick="+std::to_wstring(enemy.animationTick);
                    for (size_t i=0;i<timeline.windows.size() && i<4;++i)
                    {
                        const ClipAttackWindow &window=timeline.windows[i];
                        line+=L" stage="+std::to_wstring(i+1)+L" start_tick="+
                            std::to_wstring(window.startTick)+L" end_tick="+
                            std::to_wstring(window.endTick)+L" close_tick="+
                            std::to_wstring(window.closeTick)+L" raw_duration_ms="+
                            std::to_wstring((window.endTick-window.startTick+1)*
                                            enemy.animationMsPerTick)+
                            L" sweeping="+std::to_wstring(window.sweeping ? 1 : 0)+
                            L" start_ms="+
                            std::to_wstring((window.startTick-enemy.animationTick)*
                                            enemy.animationMsPerTick-enemy.animationAgeMs);
                    }
                    combatLogBuffer+=line+L"\r\n";
                }
                history.skillWindowLogClip=reinterpret_cast<uintptr_t>(enemy.clip);
            }
            SkillDodgeCandidate candidate;
            size_t minimumStage=0;
            while (minimumStage<32 && skillParamStageCandidate(enemy,localPosition,hurt,candidate,minimumStage,selected))
            {
                minimumStage=candidate.nextStage;
                if (!candidate.contactKnown)
                {
                    if (candidate.contactClear)
                        clearDodgePhases.push_back({enemy.actor,static_cast<int>(candidate.nextStage-1)});
                    continue;
                }
                if (candidate.contactKnown) forecastContacts.push_back(
                    {enemy.actor,static_cast<int>(candidate.nextStage-1),
                     candidate.clockMs+candidate.hitAheadMs,candidate.clockMs+candidate.endMs});
                if (candidate.contactKnown && candidate.hitAheadMs<=contactLeadMs &&
                    cancelDodgePunishGap(L"timeline_contact"))
                {
                    inputRequest=g_autoDodgeActiveRequest.load();
                    autoAction=dodgeAttempt.request!=0 || stepStarted || inputRequest!=0;
                }
                queueBlueTopContact(enemy,static_cast<int>(candidate.nextStage-1),
                    candidate.clockMs+candidate.hitAheadMs,candidate.clockMs+candidate.endMs);
                canPlanDodge=autoDodgeEnabledFor(enemy,nativeGuardReady,blueTopReadyFor(enemy));
                if (!canPlanDodge || autoAction || inputRequest) continue;
                if (!esp_dodge_timing::dodgePhaseAvailable(true,false,
                    (history.skillDodgeHandledStages&(1u<<candidate.key))!=0,
                    (history.skillDodgeExpiredStages&(1u<<candidate.key))!=0) ||
                    (history.skillDodgeStage==candidate.key &&
                     (history.skillDodgeRequested || history.skillDodgeAttempts>=2))) continue;
                if (currentThreatStage(enemy)==static_cast<int>(candidate.nextStage-1) &&
                    !esp_dodge_timing::dodgePhaseAvailable(true,false,history.dodgeRequested,history.dodgeFailed)) continue;
                if (!nativeDodgeReady) { logDodgeUnavailable(enemy,localPlayer,nativeDodgeReason); continue; }
                const auto &skill=readyDodgeSkill;
                int mask=selectDodgeDirection(localPlayer,localPosition,hurt,enemies,candidate.hitAheadMs);
                if (!mask)
                {
                    V3 away=localPosition-enemy.position;
                    away.y=0;
                    mask=movementMaskForDirection(away,localPlayer);
                    const int manual=AutoDodgeManualMovement();
                    if (!esp_dodge_timing::validMovementInput(mask,manual)) mask=manual;
                }
                if (!mask || !combatFields.skillStart) continue;
                const int direction=dodgeDirectionKey(localPlayer,mask);
                const auto localKeyData=localDodgeWindowKey(localPlayer,skill.runtimeKey,direction);
                DodgeEffectiveWindow sharedWindow;
                const auto *profile=dodgeWindowForDirection(skill.runtimeKey,direction,localKeyData.speed,sharedWindow);
                const bool calibrating=!profile || !profile->hasTimingTarget();
                if (!candidate.contactKnown) continue;
                const float begin=profile ? profile->beginMs : 0.0f;
                const float end=profile && profile->known ? profile->endMs : begin;
                const float latency=dodgeInputLatencyMs;
                const float calibrationBegin=profile && profile->beginKnown ?
                    profile->beginMs+guardInputFrameMs : calibrationBeginMs;
                const float targetPhase=calibrating ? calibrationBegin : profile->targetPhaseMs();
                const float predictionAge=static_cast<float>(DodgeClockMs()-candidate.clockMs);
                candidate.hitAheadMs-=predictionAge;
                candidate.startMs-=predictionAge;
                candidate.endMs-=predictionAge;
                candidate.travelMs=candidate.hitAheadMs;
                candidate.arrivalDelayMs=std::max(0.0f,candidate.hitAheadMs-std::max(0.0f,candidate.startMs));
                candidate.leadMs=latency+targetPhase;
                const auto dispatch=esp_dodge_timing::dispatchWindow(candidate.hitAheadMs,latency,begin,end,
                    calibrating,isNormalAttack(enemy.attack) || isGrabAttack(enemy.attack),calibrationBegin,targetPhase);
                candidate.sendInMs=dispatch.preferredInMs;
                candidate.latestSendInMs=dispatch.latestInMs;
                candidate.timingSource=dispatch.movementOnly ? L"movement_start_only" : calibrating ? L"calibration_probe" :
                    profile->hasSuccessfulContact() ? L"observed_success_phase" : profile->known ?
                    L"observed_clip_window" : L"observed_clip_window_start";
                candidate.effectiveWindowKnown=profile && profile->known;
                if (dispatch.latestInMs<0 || candidate.hitAheadMs<=0)
                {
                    history.skillDodgeExpiredStages|=1u<<candidate.key;
                    combatLogBuffer+=L"ESP skill dodge skipped reason=send_deadline_expired stage="+
                        std::to_wstring(candidate.stage+1)+L" distance="+std::to_wstring(candidate.distance)+
                        L" first_sample_distance="+std::to_wstring(history.skillDodgeFirstDistance)+
                        L" enemy_playback="+std::to_wstring(enemy.playback)+
                        L" hit_ahead_ms="+std::to_wstring(candidate.hitAheadMs)+
                        L" latest_send_in_ms="+std::to_wstring(dispatch.latestInMs)+L"\r\n";
                    continue;
                }
                if (dispatch.preferredInMs>0)
                {
                    waitingDodgePhases.push_back({enemy.actor,static_cast<int>(candidate.nextStage-1)});
                    logAutoDodgeStatus(L"skill_waiting_for_contact_time");
                    continue;
                }
                const ULONGLONG request=GetTickCount64();
                const double requestClock=DodgeClockMs();
                const uintptr_t clipKey=reinterpret_cast<uintptr_t>(enemy.clip);
                const int64_t start=readAt<int64_t>(reinterpret_cast<void *>(skill.runtimeKey),combatFields.skillStart);
                dodgeAttempt={request,localKey,reinterpret_cast<uintptr_t>(enemy.actor),skill.runtimeKey,
                    enemy.dodgeWindow,start,mask,selected,clipKey,enemy.playback,candidate.key,
                    request+static_cast<ULONGLONG>(std::ceil(candidate.endMs))};
                dodgeAttempt.beforeAction=readDodgeAction(localPlayer);
                dodgeAttempt.protectionBefore=readLocalDodgeProtection(localPlayer);
                dodgeAttempt.plannedHitClockMs=requestClock+candidate.hitAheadMs;
                dodgeAttempt.requestClockMs=requestClock;
                dodgeAttempt.plannedLeadMs=candidate.hitAheadMs-dispatch.preferredInMs;
                dodgeAttempt.plannedLatencyMs=latency;
                dodgeAttempt.plannedEffectiveEndMs=end;
                dodgeAttempt.effectiveEndKnown=profile && profile->known;
                dodgeAttempt.movementOnly=dispatch.movementOnly;
                dodgeAttempt.deadlineClockMs=dodgeStartupDeadline(requestClock,latency);
                dodgeAttempt.direction=direction;
                dodgeAttempt.plannedLocalClip=profile ? profile->key.clip : 0;
                ++history.dodgeAttempts;
                if (history.skillDodgeStage!=candidate.key) history.skillDodgeAttempts=0;
                ++history.skillDodgeAttempts;
                history.skillDodgeStage=candidate.key;
                history.skillDodgeRequested=true;
                pendingDodgeKeys.store(mask);
                pendingDodgeSkill.store(skill.runtimeKey);
                lastDodgeRequest=request;
                g_autoDodgeActiveRequest.store(request);
                g_autoDodgeRequest.store(request);
                combatLogBuffer+=(selected ? L"ESP skill param dodge actor=" : L"ESP timeline dodge actor=")+getActorDisplayName(enemy.actor)+
                    L" actor_ptr="+std::to_wstring(reinterpret_cast<uintptr_t>(enemy.actor))+
                    L" attack_id="+std::to_wstring(enemy.attack.attackId)+L" window="+std::to_wstring(enemy.dodgeWindow)+
                    L" request="+std::to_wstring(request)+L" source="+(selected ? L"skill_param" : L"timeline_generic")+
                    L" tick="+std::to_wstring(request)+
                    L" skill="+std::to_wstring(enemy.attack.skillId)+L" stage="+std::to_wstring(candidate.stage+1)+
                    L" assist_guard_enabled="+std::to_wstring(menu::S.autoDefendAssist)+
                    L" assist_dodge_enabled="+std::to_wstring(menu::S.autoDodgeAssist)+
                    L" native_guard_ready="+std::to_wstring(nativeGuardReady)+
                    L" enemy_clip="+std::to_wstring(clipKey)+L" enemy_playback="+std::to_wstring(enemy.playback)+
                    L" first_sample_distance="+std::to_wstring(history.skillDodgeFirstDistance)+
                    L" distance="+std::to_wstring(candidate.distance)+L" angle="+std::to_wstring(candidate.angle)+
                    L" travel_ms="+std::to_wstring(candidate.travelMs)+
                    L" window_start_ms="+std::to_wstring(candidate.startMs)+L" window_end_ms="+std::to_wstring(candidate.endMs)+
                    L" window_ms="+std::to_wstring(candidate.durationMs)+L" input_lead_ms="+std::to_wstring(candidate.leadMs)+
                    L" input_latency_source="+std::wstring(dodgeInputLatencySource)+
                    L" effective_window_source="+(!profile ? std::wstring(L"unmeasured") :
                        profile==&sharedWindow ? std::wstring(L"shared_motion_profile") : std::wstring(L"clip_profile"))+
                    L" timing_window_source=perfect_dash_aoe"+
                    L" manual_mask="+std::to_wstring(AutoDodgeManualMovement())+
                    L" input_latency_ms="+std::to_wstring(latency)+
                    L" input_latency_mean_ms="+std::to_wstring(dodgeStartLatency.means[chainedDodge ? 1 : 0])+
                    L" input_latency_max_ms="+std::to_wstring(dodgeStartLatency.maxima[chainedDodge ? 1 : 0])+
                    L" input_latency_samples="+std::to_wstring(dodgeStartLatency.samples[chainedDodge ? 1 : 0])+
                    L" target_phase_ms="+std::to_wstring(targetPhase)+
                    L" perfect_lead_ms="+std::to_wstring(latency+targetPhase)+
                    L" perfect_lateness_ms="+std::to_wstring(std::max(0.0f,latency+targetPhase-candidate.hitAheadMs))+
                    L" predicted_contact_after_start_ms="+std::to_wstring(candidate.hitAheadMs-latency)+
                    L" success_contact_samples="+std::to_wstring(profile ? profile->successfulContacts : 0)+
                    L" effective_end_known="+std::to_wstring(profile && profile->known)+
                    L" effective_begin_known="+std::to_wstring(profile && profile->beginKnown ? 1 : 0)+
                    L" protection_verified="+std::to_wstring(profile && profile->protectionVerified ? 1 : 0)+
                    L" effective_begin_ms="+std::to_wstring(begin)+L" effective_end_ms="+std::to_wstring(end)+
                    L" local_clip="+std::to_wstring(profile ? profile->key.clip : 0)+
                    L" local_motion="+std::to_wstring(profile ? profile->key.motion : 0)+
                    L" direction="+std::to_wstring(direction)+L" speed_raw="+std::to_wstring(localKeyData.speed)+
                    L" hit_ahead_ms="+std::to_wstring(candidate.hitAheadMs)+L" send_in_ms="+std::to_wstring(candidate.sendInMs)+
                    L" contact_known="+std::to_wstring(candidate.contactKnown ? 1 : 0)+
                    L" latest_send_in_ms="+std::to_wstring(candidate.latestSendInMs)+L" start_deadline_in_ms="+
                    std::to_wstring(candidate.hitAheadMs-begin)+L" prediction_age_ms="+std::to_wstring(predictionAge)+
                    L" observation_deadline_in_ms="+std::to_wstring(dodgeAttempt.deadlineClockMs-requestClock)+
                    L" animation_timing_source="+(enemy.nativeAnimationTiming ? L"native_frame_rate" : L"observed_animation_ticks")+
                    L" timing_source="+candidate.timingSource+L" motion_source="+candidate.motionSource+
                    L" motion_time_offset_ms="+std::to_wstring(candidate.motionTimeOffsetMs)+
                    L" motion_dx="+std::to_wstring(candidate.motionDelta.x)+L" motion_dz="+std::to_wstring(candidate.motionDelta.z)+
                    L" arrival_delay_ms="+std::to_wstring(candidate.arrivalDelayMs)+L" raw_window_ms="+
                    std::to_wstring(candidate.rawDurationMs)+L" mask="+std::to_wstring(mask)+L"\r\n";
                logAutoDodgeStatus(L"waiting_for_step_start");
                autoAction=true;
                plannedDirection=true;
                break;
            }
            if (autoAction) break;
        }
    }


    if (!autoAction && !keysBusy && menu::S.autoBackStep && !dodgeThreat &&
        g_autoDodgeActiveRequest.load()==0)
    {
        for (const auto &enemy : enemies)
        {
            if (!enemy.actor || enemy.actor==localPlayer ||
                enemy.sourceActor==localPlayer || enemy.teamActor==localPlayer) continue;
            if (!isSkillAttack(enemy.attack)) continue;
            if (enemy.attack.skillId<=0) continue;
            if (enemy.phase!=AttackPhase::Windup && !enemy.activeNow) continue;
            if (!enemy.predicted.empty() || enemy.attack.configColliderCount>0) continue;
            if (!enemy.attack.aimsLocal && !enemy.attack.hurtLocal) continue;
            const float distance=esp_geometry::length(enemy.position-localPosition);
            const float fallbackRange=enemy.attack.configRange>0.01f ?
                enemy.attack.configRange+0.5f :
                (enemy.attack.activeRange>0.01f ? enemy.attack.activeRange+0.5f : 4.5f);
            if (distance>fallbackRange) continue;
            if (!autoDodgeEnabledFor(enemy,nativeGuardReady,blueTopReadyFor(enemy))) continue;
            dodgeThreat=&enemy;
            dodgeThreatMotion=L"skill_windup_fallback";
            dodgeImpactMs=std::max(0.0f,guardInputFrameMs);
            break;
        }
    }
    bool skillOwnsThreat=false;
    if (dodgeThreat)
    {
        const auto phase=std::make_pair(dodgeThreat->actor,currentThreatStage(*dodgeThreat));
        const bool waiting=std::find(waitingDodgePhases.begin(),waitingDodgePhases.end(),phase)!=waitingDodgePhases.end();
        const bool clear=std::find(clearDodgePhases.begin(),clearDodgePhases.end(),phase)!=clearDodgePhases.end();
        const bool currentAttack=dodgeThreat->activeNow &&
            (!dodgeThreat->active.empty() || dodgeThreat->currentPrediction);
        skillOwnsThreat=!esp_dodge_timing::geometryFallbackAllowed(waiting,clear,dodgeImpactMs,currentAttack);
        if (skillOwnsThreat) logDodgeDecision(*dodgeThreat,L"animation_prediction_owns_contact",dodgeImpactMs);
    }
    if (!autoAction && !keysBusy && dodgeThreat && !skillOwnsThreat &&
        autoDodgeEnabledFor(*dodgeThreat,nativeGuardReady,blueTopReadyFor(*dodgeThreat)))
    {
        const double nativeHitClockMs=dodgeThreat->sampleClockMs+dodgeImpactMs;
        dodgeImpactMs=static_cast<float>(std::max(0.0,nativeHitClockMs-DodgeClockMs()));
        auto &history=combatHistory[dodgeThreat->actor];
        if (!nativeDodgeReady && !history.dodgeRequested && !history.dodgeFailed)
            logDodgeUnavailable(*dodgeThreat,localPlayer,nativeDodgeReason);
        if (esp_dodge_timing::dodgePhaseAvailable(nativeDodgeReady,false,history.dodgeRequested,history.dodgeFailed))
        {
            const int mask=selectDodgeDirection(localPlayer,localPosition,hurt,enemies,dodgeImpactMs);
            const int direction=mask ? dodgeDirectionKey(localPlayer,mask) : 0;
            const auto key=localDodgeWindowKey(localPlayer,readyDodgeSkill.runtimeKey,direction);
            DodgeEffectiveWindow sharedWindow;
            const auto *profile=dodgeWindowForDirection(readyDodgeSkill.runtimeKey,direction,key.speed,sharedWindow);
            const bool calibrating=!profile || !profile->hasTimingTarget();
            dodgeImpactMs=static_cast<float>(std::max(0.0,nativeHitClockMs-DodgeClockMs()));
            if (mask)
            {
                const float begin=profile ? profile->beginMs : 0;
                const float latency=dodgeInputLatencyMs;
                const float calibrationBegin=profile && profile->beginKnown ?
                    profile->beginMs+guardInputFrameMs : calibrationBeginMs;
                const float targetPhase=calibrating ? calibrationBegin : profile->targetPhaseMs();
                const bool currentAttack=dodgeThreat->activeNow &&
                    (!dodgeThreat->active.empty() || dodgeThreat->currentPrediction);
                const bool guardFallback=autoGuardEnabledFor(dodgeThreat->attack) && nativeGuardReady;
                const auto dispatch=esp_dodge_timing::dispatchWindow(dodgeImpactMs,
                    latency,
                    begin,profile && profile->known ? profile->endMs : begin,calibrating,
                    isNormalAttack(dodgeThreat->attack) || isGrabAttack(dodgeThreat->attack),calibrationBegin,targetPhase,
                    currentAttack && !guardFallback);
                if (dispatch.latestInMs>=0 && dispatch.preferredInMs<=0)
                {
                    logDodgeDecision(*dodgeThreat,dispatch.movementOnly ? L"movement_escape_dispatch" : L"timed_dispatch",
                        dodgeImpactMs,dispatch.latestInMs);
                    const ULONGLONG request=GetTickCount64();
                    const auto &skill=readyDodgeSkill;
                    const int64_t start=readAt<int64_t>(reinterpret_cast<void *>(skill.runtimeKey),combatFields.skillStart);
                    dodgeAttempt={request,localKey,reinterpret_cast<uintptr_t>(dodgeThreat->actor),skill.runtimeKey,
                        dodgeThreat->dodgeWindow,start,mask};
                    dodgeAttempt.beforeAction=readDodgeAction(localPlayer);
                    dodgeAttempt.protectionBefore=readLocalDodgeProtection(localPlayer);
                    dodgeAttempt.requestClockMs=DodgeClockMs();
                    dodgeAttempt.plannedHitClockMs=dodgeAttempt.requestClockMs+dodgeImpactMs;
                    dodgeAttempt.plannedLeadMs=dodgeImpactMs-dispatch.preferredInMs;
                    dodgeAttempt.plannedLatencyMs=latency;
                    dodgeAttempt.plannedEffectiveEndMs=profile && profile->known ? profile->endMs : 0;
                    dodgeAttempt.effectiveEndKnown=profile && profile->known;
                    dodgeAttempt.movementOnly=dispatch.movementOnly;
                    dodgeAttempt.deadlineClockMs=dodgeStartupDeadline(dodgeAttempt.requestClockMs,latency);
                    dodgeAttempt.direction=direction;
                    dodgeAttempt.plannedLocalClip=profile ? profile->key.clip : 0;
                    ++history.dodgeAttempts;
                    pendingDodgeKeys.store(mask);
                    pendingDodgeSkill.store(skill.runtimeKey);
                    lastDodgeRequest=request;
                    g_autoDodgeActiveRequest.store(request);
                    g_autoDodgeRequest.store(request);
                    combatLogBuffer+=L"ESP auto step request="+std::to_wstring(request)+
                        L" actor="+getActorDisplayName(dodgeThreat->actor)+L" attack_id="+
                        std::to_wstring(dodgeThreat->attack.attackId)+L" window="+std::to_wstring(dodgeThreat->dodgeWindow)+
                        L" skill="+std::to_wstring(dodgeThreat->attack.skillId)+
                        L" skill_type="+std::to_wstring(dodgeThreat->attack.skillType)+
                        L" assist_guard_enabled="+std::to_wstring(menu::S.autoDefendAssist)+
                        L" assist_dodge_enabled="+std::to_wstring(menu::S.autoDodgeAssist)+
                        L" native_guard_ready="+std::to_wstring(nativeGuardReady)+
                        L" geometry_complete="+std::to_wstring(dodgeThreat->activeNow && !dodgeThreat->active.empty() ?
                            dodgeThreat->complete : dodgeThreat->predictionComplete)+
                        L" impact_ms="+std::to_wstring(dodgeImpactMs)+L" mask="+std::to_wstring(mask)+
                        L" timing_source="+(dispatch.movementOnly ? std::wstring(L"movement_start_only") :
                            calibrating ? std::wstring(L"calibration_probe") : profile->hasSuccessfulContact() ?
                            std::wstring(L"observed_success_phase") : std::wstring(L"observed_clip_window"))+
                        L" timing_window_source=perfect_dash_aoe"+
                        L" prediction_motion_source="+std::wstring(dodgeThreatMotion)+
                        L" input_latency_ms="+std::to_wstring(latency)+
                        L" input_latency_mean_ms="+std::to_wstring(dodgeStartLatency.means[chainedDodge ? 1 : 0])+
                        L" input_latency_max_ms="+std::to_wstring(dodgeStartLatency.maxima[chainedDodge ? 1 : 0])+
                        L" input_latency_samples="+std::to_wstring(dodgeStartLatency.samples[chainedDodge ? 1 : 0])+
                        L" target_phase_ms="+std::to_wstring(targetPhase)+
                        L" perfect_lead_ms="+std::to_wstring(latency+targetPhase)+
                        L" perfect_lateness_ms="+std::to_wstring(std::max(0.0f,latency+targetPhase-dodgeImpactMs))+
                        L" predicted_contact_after_start_ms="+std::to_wstring(dodgeImpactMs-latency)+
                        L" success_contact_samples="+std::to_wstring(profile ? profile->successfulContacts : 0)+
                        L" effective_end_known="+std::to_wstring(profile && profile->known)+
                        L" input_latency_source="+std::wstring(dodgeInputLatencySource)+
                        L" observation_deadline_in_ms="+std::to_wstring(dodgeAttempt.deadlineClockMs-dodgeAttempt.requestClockMs)+
                        L" protection_verified="+std::to_wstring(profile && profile->protectionVerified ? 1 : 0)+
                        L" skill_object="+std::to_wstring(dodgeThreat->skillObject ? 1 : 0)+
                        L" source_actor="+getActorDisplayName(dodgeThreat->sourceActor)+
                        L" source=timed_native_geometry\r\n";
                    autoAction=true;
                    plannedDirection=true;
                }
                else if (dispatch.latestInMs>=0)
                {
                    waitingDodgePhases.push_back({dodgeThreat->actor,currentThreatStage(*dodgeThreat)});
                    logDodgeDecision(*dodgeThreat,L"waiting_for_contact_time",dodgeImpactMs,dispatch.latestInMs);
                }
                else logDodgeDecision(*dodgeThreat,L"startup_deadline_guard_fallback",dodgeImpactMs,dispatch.latestInMs);
            }
            else logDodgeDecision(*dodgeThreat,L"direction_unavailable",dodgeImpactMs);
        }
    }
    const ULONGLONG activeDodgeInput=g_autoDodgeActiveRequest.load();
    const bool pendingDodge=dodgeAttempt.request ||
        activeDodgeInput!=0;
    g_autoSkillDodgePriority.store(pendingDodge);
    if (pendingDodge) yieldAutoInputsToDodge();
    bool guardNeeded=false;
    if (!autoAction && menu::S.autoParry && !rDodgeOnly)
    {
        for (const auto &enemy : enemies)
        {
            if (!enemy.actor || enemy.actor==localPlayer ||
                enemy.sourceActor==localPlayer || enemy.teamActor==localPlayer) continue;
            if (!isSkillAttack(enemy.attack)) continue;
            if (enemy.attack.skillId<=0) continue;
            if (enemy.phase!=AttackPhase::Windup && !enemy.activeNow) continue;
            if (!enemy.predicted.empty() || enemy.attack.configColliderCount>0) continue;
            if (!enemy.attack.aimsLocal && !enemy.attack.hurtLocal) continue;
            if (!autoGuardEnabledFor(enemy.attack)) continue;
            if (blueTopPreferred(enemy,blueTopReadyFor(enemy))) continue;
            if (localBlockingAction(localPlayer) || g_autoGuardPlanActive.load())
            {
                {
                    std::lock_guard<std::mutex> lock(guardTimingMutex);
                    guardTiming.plan.releaseClockMs=std::max(guardTiming.plan.releaseClockMs,
                        DodgeClockMs()+std::max(1.0f,guardInputFrameMs));
                }
                scheduleAutoVKeyRelease(203,GetTickCount64()+static_cast<ULONGLONG>(
                    std::ceil(std::max(1.0f,guardInputFrameMs))),true,
                    esp_attack_policy::Action::Guard);
                guardNeeded=true;
                break;
            }
            const float distance=esp_geometry::length(enemy.position-localPosition);
            const float fallbackRange=enemy.attack.configRange>0.01f ?
                enemy.attack.configRange+0.5f :
                (enemy.attack.activeRange>0.01f ? enemy.attack.activeRange+0.5f : 4.5f);
            if (distance>fallbackRange) continue;
            auto &history=combatHistory[enemy.actor];
            if (!localActionAcceptsVKey(localPlayer,203)) continue;
            const double guardClock=DodgeClockMs();
            const double hitClock=guardClock+std::max(1.0f,guardInputFrameMs);
            const double releaseClock=guardClock+std::max(1.0f,guardInputFrameMs);
            const uint64_t request=armAutoGuard(enemy,currentThreatStage(enemy),
                hitClock,releaseClock,false);
            if (!request) continue;
            history.defenseRequested=true;
            queueAutoVKey(203,request,esp_attack_policy::Action::Guard);
            guardNeeded=true;
            autoAction=true;
            combatLogBuffer+=L"ESP windup guard fallback actor="+
                getActorDisplayName(enemy.actor)+L" actor_ptr="+
                std::to_wstring(reinterpret_cast<uintptr_t>(enemy.actor))+
                L" skill="+std::to_wstring(enemy.attack.skillId)+
                L" action="+std::to_wstring(enemy.attack.actionId)+
                L" request="+std::to_wstring(request)+
                L" source=skill_windup_fallback\r\n";
            break;
        }
    }
    if (!autoAction && menu::S.autoParry && !rDodgeOnly)
    {
        for (const auto &enemy : enemies)
        {
            if (!enemy.actor || enemy.actor==localPlayer) continue;
            if (enemy.phase!=AttackPhase::Windup && enemy.phase!=AttackPhase::Active) continue;
            const bool blockable=autoGuardEnabledFor(enemy.attack);
            if (!blockable) continue;
            if (blueTopPreferred(enemy,blueTopReadyFor(enemy))) continue;
            const float defenseLeadMs=isAssistAttack(enemy.attack) ?
                assistGuardLeadMs : guardLeadMs;
            float hitAhead=0;
            int stage=currentThreatStage(enemy);
            bool predictedContact=false;
            bool spawnContact=false;
            const double guardClock=DodgeClockMs();
            double hitClock=0, contactEndClock=0;
            for (const auto &contact : forecastContacts)
                if (contact.actor==enemy.actor && guardClock<contact.endClockMs &&
                    (!predictedContact || contact.hitClockMs<hitClock))
                {
                    hitClock=contact.hitClockMs;
                    contactEndClock=contact.endClockMs;
                    stage=contact.stage;
                    predictedContact=true;
                    spawnContact=contact.spawned;
                }
            const bool timedClear=std::find(clearDodgePhases.begin(),clearDodgePhases.end(),
                std::make_pair(enemy.actor,currentThreatStage(enemy)))!=clearDodgePhases.end();
            for (const auto &contact : nativeContacts)
            {
                const float nativeAhead=static_cast<float>(contact.hitClockMs-guardClock);
                if (contact.actor!=enemy.actor || guardClock>=contact.endClockMs ||
                    !esp_dodge_timing::geometryFallbackAllowed(false,timedClear,nativeAhead,
                        contact.spawned || (enemy.activeNow && (!enemy.active.empty() || enemy.currentPrediction)))) continue;
                if (!predictedContact || contact.hitClockMs<hitClock)
                {
                    hitClock=contact.hitClockMs;
                    contactEndClock=contact.endClockMs;
                    stage=contact.stage;
                    predictedContact=true;
                    spawnContact=contact.spawned;
                }
            }
            if (predictedContact) hitAhead=static_cast<float>(std::max(0.0,hitClock-guardClock));
            const bool waiting=std::find(waitingDodgePhases.begin(),waitingDodgePhases.end(),
                std::make_pair(enemy.actor,stage))!=waitingDodgePhases.end();
            if (!esp_dodge_timing::shouldDefendPhase(blockable,predictedContact,hitAhead,defenseLeadMs,
                pendingDodge,localDodgeCovers(localPlayer,hitAhead),waiting)) continue;
            auto &history=combatHistory[enemy.actor];
            const double releaseClock=std::min(contactEndClock,std::max(guardClock,hitClock)+guardInputFrameMs);
            const ULONGLONG releaseTick=GetTickCount64()+static_cast<ULONGLONG>(
                std::ceil(std::max(0.0,releaseClock-DodgeClockMs())));
            const bool held=scheduleAutoVKeyRelease(203,releaseTick,true);
            if (!held && !localActionAcceptsVKey(localPlayer,203)) continue;
            const uint64_t guardRequest=armAutoGuard(enemy,stage,hitClock,releaseClock,held);
            if (!guardRequest) continue;
            guardNeeded=true;
            if (!held) queueAutoVKey(203,guardRequest,esp_attack_policy::Action::Guard);
            if (!history.defenseRequested || !held)
                combatLogBuffer+=L"ESP auto parry request actor="+getActorDisplayName(enemy.actor)+
                    L" actor_ptr="+std::to_wstring(reinterpret_cast<uintptr_t>(enemy.actor))+
                    L" attack_id="+std::to_wstring(enemy.attack.attackId)+L" window="+std::to_wstring(enemy.dodgeWindow)+
                    L" stage="+std::to_wstring(stage+1)+L" hit_ahead_ms="+std::to_wstring(hitAhead)+
                    L" contact_known=1 guard_lead_ms="+std::to_wstring(defenseLeadMs)+
                    L" contact_source="+(spawnContact ? std::wstring(L"scheduled_spawn_shape") : std::wstring(L"attack_shape"))+
                    L" guard_request="+std::to_wstring(guardRequest)+
                    L" guard_latency_ms="+std::to_wstring(guardLatencyMs)+
                    L" guard_latency_source="+(guardLatencyKnown ? L"action_change_hook" : L"native_input_frame")+
                    L" sample_gap_ms="+std::to_wstring(guardSampleGapMs)+
                    L" input_frame_ms="+std::to_wstring(guardInputFrameMs)+
                    L" frame_reserve_ms="+std::to_wstring(std::max(guardInputFrameMs,guardSampleGapMs))+
                    L" release_in_ms="+std::to_wstring(releaseClock-guardClock)+
                    L" skill="+std::to_wstring(enemy.attack.skillId)+
                    L" skill_type="+std::to_wstring(enemy.attack.skillType)+
                    L" response_policy="+(isAssistAttack(enemy.attack) ?
                        std::wstring(L"assist_guard_first") : std::wstring(L"body_guard_first"))+
                    L" geometry_complete="+std::to_wstring(enemy.activeNow && !enemy.active.empty() ?
                        enemy.complete : enemy.predictionComplete)+
                    L" skill_object="+std::to_wstring(enemy.skillObject ? 1 : 0)+
                    L" native_dodge_ready="+std::to_wstring(nativeDodgeReady ? 1 : 0)+
                    L" dodge_failed="+std::to_wstring(history.dodgeFailed ? 1 : 0)+
                    L" vkey=203 held="+std::to_wstring(held ? 1 : 0)+
                    L" source=imminent_blockable_contact\r\n";
            history.defenseRequested=true;
            counterActor=enemy.actor;
            counterAttackId=enemy.attack.attackId;
            counterArmed=true;
            autoAction=!held;
            break;
        }
    }
    const double defenseClock=DodgeClockMs();
    esp_dodge_timing::GuardPlan coveredGuard;
    if (g_autoGuardSuccess.load() && localBlockingAction(localPlayer))
    {
        std::lock_guard<std::mutex> lock(guardTimingMutex);
        if (guardTiming.holdingContact(defenseClock) && guardTiming.plan.started &&
            guardSourceMatches(guardTiming.plan)) coveredGuard=guardTiming.plan;
    }
    const bool guardCanCover=coveredGuard.active && std::any_of(enemies.begin(),enemies.end(),[&](const auto &enemy) {
        return reinterpret_cast<uintptr_t>(enemy.actor)==coveredGuard.actor && autoGuardEnabledFor(enemy.attack);
    });
    const auto contactNeedsDefense=[&](const ForecastContact &contact) {
        const bool guarded=guardCanCover && coveredGuard.actor==reinterpret_cast<uintptr_t>(contact.actor) &&
            coveredGuard.stage==contact.stage;
        return esp_attack_policy::contactRequiresDefense(contact.hitClockMs,contact.endClockMs,
            defenseClock,contactLeadMs,guarded);
    };
    const bool imminentContact=std::any_of(nativeContacts.begin(),nativeContacts.end(),contactNeedsDefense) ||
        std::any_of(forecastContacts.begin(),forecastContacts.end(),contactNeedsDefense);
    const ULONGLONG chaseRequest=g_punishGapRequest.load();
    const bool defensivePending=pendingDodge && (!chaseRequest ||
        g_autoDodgeActiveRequest.load()!=chaseRequest || dodgeAttempt.request);
    const bool mayOffend=esp_attack_policy::offenseAllowed(defensivePending,imminentContact,rDodgeOnly);
    if (!mayOffend)
    {
        AutoAttackInputObservation observation;
        {
            std::lock_guard<std::mutex> lock(attackInputMutex);
            observation=attackInput;
        }
        if (observation.request && !observation.started && (esp_attack_policy::ownsManualAttack(observation.kind) ||
            (rDodgeOnly && (observation.kind==esp_attack_policy::Action::BlueTop ||
                observation.kind==esp_attack_policy::Action::AntiInterrupt))))
            cancelAutoAttackInput(observation.request,L"imminent_threat_defense_priority");
    }
    if (menu::S.autoPunishDodge && mayOffend)
    {
        auto clearGap=[&]() { cancelDodgePunishGap(L"gap_context_ended"); };
        if (!menu::S.autoPunishDodgeGap) clearGap();
        void *gapTarget=g_punishGapTarget.load();
        if (gapTarget)
        {
            const CombatSample *targetSample=nullptr;
            for (const auto &enemy : enemies)
                if (enemy.actor==gapTarget) { targetSample=&enemy; break; }
            const ULONGLONG start=g_punishGapStart.load();
            bool clear=!targetSample || now-start>1000;
            if (!clear)
            {
                const auto action=readDodgeAction(localPlayer);
                if (action.dash && action.active &&
                    g_autoDodgeActionStartRequest.load()==g_punishGapRequest.load())
                {
                    if (!g_punishGapSeenDash.exchange(true))
                    {
                        const ULONGLONG request=g_punishGapRequest.load();
                        if (request && g_autoDodgeActiveRequest.load()==request)
                            g_autoDodgeActiveRequest.store(0);
                        combatLogBuffer+=L"ESP dodge punish gap dash_started actor="+
                            getActorDisplayName(gapTarget)+L"\r\n";
                    }
                }
                if (g_punishGapSeenDash.load() &&
                    readDodgeAction(localPlayer).id==101)
                {
                    combatLogBuffer+=L"ESP dodge punish gap attack_started actor="+
                        getActorDisplayName(gapTarget)+L"\r\n";
                    clear=true;
                }
                else if (g_punishGapSeenDash.load() &&
                    !localBlockingAction(localPlayer) && !g_autoGuardPlanActive.load() &&
                    !AutoCombatOwnsAttackInput() &&
                    localNormalAttackReady(localPlayer) &&
                    localActionAcceptsVKey(localPlayer,101))
                {
                    auto &history=combatHistory[gapTarget];
                    const float distance=esp_geometry::length(targetSample->position-localPosition);
                    const float range=history.lastDodgeRange>0.01f ? history.lastDodgeRange : 2.8f;
                    if (distance<=range+0.8f)
                    {
                        queueAutoVKey(101,0,esp_attack_policy::Action::DodgePunish);
                        autoAction=true;
                        combatLogBuffer+=L"ESP dodge punish gap attack request actor="+
                            getActorDisplayName(gapTarget)+L" actor_ptr="+
                            std::to_wstring(reinterpret_cast<uintptr_t>(gapTarget))+
                            L" vkey=101 source=dodge_gap_then_attack\r\n";
                    }
                }
            }
            if (clear) clearGap();
        }
        if (!g_punishGapTarget.load())
        {
        const CombatSample *punishTarget=nullptr;
        for (const auto &enemy : enemies)
        {
            if (!enemy.actor || enemy.actor==localPlayer || enemy.skillObject) continue;
            if (enemy.sourceActor==localPlayer || enemy.teamActor==localPlayer) continue;
            auto &history=combatHistory[enemy.actor];
            const auto enemyAction=readDodgeAction(enemy.actor);
            if (enemyAction.id==201)
            {
                history.sawDodge=true;
                history.lastDodgeWindow=enemy.dodgeWindow;
                history.lastDodgeRange=std::max(enemy.attack.activeRange,enemy.attack.configRange);
                if (history.lastDodgeRange<=0.01f) history.lastDodgeRange=2.8f;
                if (history.dodgePunishPendingWindow==history.lastDodgeWindow &&
                    readDodgeAction(localPlayer).id==101)
                {
                    history.dodgePunishWindow=history.lastDodgeWindow;
                    history.dodgePunishPendingWindow=0;
                    continue;
                }
                if (history.dodgePunishWindow!=history.lastDodgeWindow)
                {
                    const float distance=esp_geometry::length(enemy.position-localPosition);
                    const float range=history.lastDodgeRange;
                    if (distance<=range+3.6f && !punishTarget)
                        punishTarget=&enemy;
                }
                continue;
            }
            history.sawDodge=false;
        }
        if (punishTarget && !autoAction && !localBlockingAction(localPlayer) &&
            !g_autoGuardPlanActive.load() && !AutoCombatOwnsAttackInput() &&
            localNormalAttackReady(localPlayer) &&
            localActionAcceptsVKey(localPlayer,101))
        {
            auto &history=combatHistory[punishTarget->actor];
            const float distance=esp_geometry::length(punishTarget->position-localPosition);
            const float range=history.lastDodgeRange>0.01f ? history.lastDodgeRange : 2.8f;
            if (distance<=range+0.6f)
            {
                history.dodgePunishPendingWindow=history.lastDodgeWindow;
                queueAutoVKey(101,0,esp_attack_policy::Action::DodgePunish);
                autoAction=true;
                combatLogBuffer+=L"ESP dodge punish request actor="+
                    getActorDisplayName(punishTarget->actor)+L" actor_ptr="+
                    std::to_wstring(reinterpret_cast<uintptr_t>(punishTarget->actor))+
                    L" vkey=101 source=dodge_to_normal_punish\r\n";
            }
            else if (menu::S.autoPunishDodgeGap &&
                     localBackStepReady(localPlayer) &&
                     g_autoDodgeActiveRequest.load()==0)
            {
                const int mask=movementMaskForDirection(
                    esp_geometry::unit(punishTarget->position-localPosition),localPlayer);
                const ULONGLONG request=now;
                pendingDodgeKeys.store(mask);
                g_autoDodgeForceMask.store(true);
                g_autoDodgeRequest.store(request);
                g_autoDodgeActiveRequest.store(request);
                g_punishGapTarget.store(punishTarget->actor);
                g_punishGapStart.store(now);
                g_punishGapRequest.store(request);
                g_punishGapSeenDash.store(false);
                history.dodgePunishWindow=history.lastDodgeWindow;
                autoAction=true;
                combatLogBuffer+=L"ESP dodge punish gap request actor="+
                    getActorDisplayName(punishTarget->actor)+L" actor_ptr="+
                    std::to_wstring(reinterpret_cast<uintptr_t>(punishTarget->actor))+
                    L" mask="+std::to_wstring(mask)+L" vkey=201 source=dodge_to_normal_gap\r\n";
            }
        }
        }
    }
    else
    {
        cancelDodgePunishGap(mayOffend ? L"controls_disabled" : L"defense_priority");
    }
    if (!autoAction && mayOffend && menu::S.autoBreakOnEscape)
    {
        const int localSkillAction=latencyAction.skill ?
            getSkillActionId(reinterpret_cast<void *>(latencyAction.skill)) : 0;
        const bool localSkill=latencyAction.skill && localSkillAction>0 &&
            localSkillAction!=101 && localSkillAction!=102 &&
            localSkillAction!=201 && localSkillAction!=203 &&
            latencyAction.id!=6;
        void *hitVictim=g_localHitVictim.load();
        void *shiftActor=g_enemyShiftActor.load();
        const ULONGLONG hitTick=g_localHitTick.load();
        const ULONGLONG shiftTick=g_enemyShiftTick.load();
        if (localSkill && hitVictim && hitVictim==shiftActor &&
            hitTick && shiftTick && shiftTick>=hitTick &&
            now-hitTick<=1000 && now-shiftTick<=400 &&
            localActionAcceptsVKey(localPlayer,206))
        {
            queueAutoVKey(206,0,esp_attack_policy::Action::OwnSkillBreak);
            g_localHitTick.store(0);
            g_enemyShiftTick.store(0);
            autoAction=true;
            combatLogBuffer+=L"ESP own skill break actor="+
                getActorDisplayName(hitVictim)+L" actor_ptr="+
                std::to_wstring(reinterpret_cast<uintptr_t>(hitVictim))+
                L" local_action_id="+std::to_wstring(latencyAction.id)+
                L" vkey=206 source=target_shift_escape\r\n";
        }
    }
    if (!autoAction && !plannedDirection)
        logAutoDodgeStatus(!hurtUsable ? L"local_hurt_geometry_unavailable" : keysBusy ? L"manual_space_or_opposing_keys" :
            queryFailed ? L"collision_query_incomplete" : threat ? L"step_not_ready" :
            candidateActors ? L"no_overlap" : nearbyAttack ? L"waiting_for_attack_window" : L"no_new_attack_geometry");
    if (mayOffend && !autoAction && !AutoCombatOwnsAttackInput() && !threat && !nearbyAttack && !keysBusy && menu::S.autoOffense && menu::S.autoGrab)
    {
        for (const auto &enemy : enemies)
        {
            if (!enemy.actor || enemy.actor==localPlayer || enemy.skillObject) continue;
            if (esp_geometry::length(enemy.position-localPosition)>2.8f) continue;
            auto &history=combatHistory[enemy.actor];
            if (history.grabActionId==enemy.attack.actionId &&
                history.grabAttackId==enemy.attack.attackId) continue;
            if (actorIsDefending(enemy.actor))
            {
                queueAutoVKey(101);
                history.dodgeRequested=true;
                history.grabActionId=enemy.attack.actionId;
                history.grabAttackId=enemy.attack.attackId;
                lastDodgeRequest=now;
                combatLogBuffer+=L"ESP auto grab request actor="+getActorDisplayName(enemy.actor)+
                    L" vkey=101 source=defense_left_click\r\n";
                autoAction=true;
                break;
            }
            if (enemy.phase!=AttackPhase::Recovery) continue;
            const int catchVKey=localCatchVKey(localPlayer);
            if (catchVKey<=0) continue;
            queueAutoVKey(catchVKey);
            history.dodgeRequested=true;
            history.grabActionId=enemy.attack.actionId;
            history.grabAttackId=enemy.attack.attackId;
            lastDodgeRequest=now;
            combatLogBuffer+=L"ESP auto grab request actor="+getActorDisplayName(enemy.actor)+
                L" vkey="+std::to_wstring(catchVKey)+L" source=recovery_catch\r\n";
            autoAction=true;
            break;
        }
    }
    if (menu::S.autoParry)
    {
        void *action=offActorCurrAction ? readAt<void *>(localPlayer,offActorCurrAction) : nullptr;
        if (action && blockingActionClass &&
            isAssignableTo(readAt<void *>(action,0),blockingActionClass))
        {
            static void *lastAction=nullptr;
            static void *lastTarget=nullptr;
            static uint8_t lastFlag=2;
            static bool lastCanPerfect=false;
            static ULONGLONG lastTick=0;
            const uint8_t flag=offBlockingIsAttack ?
                readAt<uint8_t>(action,offBlockingIsAttack) : 0;
            void *target=blockingGetSuccessTarget ?
                invokeObject(blockingGetSuccessTarget,action) : nullptr;
            g_autoGuardSuccess.store(target != nullptr);
            bool canPerfect=false;
            if (blockingGetCanPerfect)
            {
                void *value=invokeObject(blockingGetCanPerfect,action);
                if (value)
                    canPerfect=readAt<uint8_t>(objectUnbox(value),0)!=0;
            }
            if (action!=lastAction || target!=lastTarget || flag!=lastFlag ||
                canPerfect!=lastCanPerfect ||
                now-lastTick>1000)
            {
                lastAction=action;
                lastTarget=target;
                lastFlag=flag;
                lastCanPerfect=canPerfect;
                lastTick=now;
                WriteAutoCombatLog(L"ESP block state action="+
                    std::to_wstring(reinterpret_cast<uintptr_t>(action))+
                    L" is_attack="+std::to_wstring(flag)+
                    L" can_perfect="+std::to_wstring(canPerfect)+
                    L" success_target="+std::to_wstring(reinterpret_cast<uintptr_t>(target)));
            }
        }
    }
    const bool lowEndurance=enduranceKnown &&
        currentEndurance < menu::S.autoCounterMinEndurance * enduranceItemValue;
    bool counterQueued=false;
    if (mayOffend && menu::S.autoOffense && menu::S.autoCounter && !counterBarActive && !autoAction &&
        !g_autoSkillDodgePriority.load() && !AutoCombatOwnsAttackInput())
    {
        int counterVKey=0;
        bool canPerfect=false;
        if (getLocalCounterVKey(localPlayer,counterVKey,&canPerfect))
        {
            counterBarActive=true;
            counterArmed=false;
            lastDodgeRequest=now;
            queueAutoVKey(counterVKey,0,esp_attack_policy::Action::Counter);
            counterQueued=true;
            combatLogBuffer+=L"ESP auto counter request vkey="+
                std::to_wstring(counterVKey)+
                L" source="+(lowEndurance ? L"blocking_action_low_endurance" :
                    L"blocking_action_counter_bar")+
                L" current_endurance="+std::to_wstring(currentEndurance)+
                L" item_value="+std::to_wstring(enduranceItemValue)+
                L" threshold_orbs="+std::to_wstring(menu::S.autoCounterMinEndurance)+
                L" can_perfect="+std::to_wstring(canPerfect)+L"\r\n";
        }
    }
    else if (!menu::S.autoOffense || !menu::S.autoCounter)
    {
        counterBarActive=false;
        counterArmed=false;
    }
    else if (counterBarActive)
    {
        int counterVKey=0;
        if (!getLocalCounterVKey(localPlayer,counterVKey))
            counterBarActive=false;
    }
    if (counterBarActive && localBlockingAction(localPlayer))
    {
        {
            std::lock_guard<std::mutex> lock(guardTimingMutex);
            guardTiming.plan.releaseClockMs=std::max(guardTiming.plan.releaseClockMs,
                DodgeClockMs()+std::max(1.0f,guardInputFrameMs));
        }
        scheduleAutoVKeyRelease(203,GetTickCount64()+static_cast<ULONGLONG>(
            std::ceil(std::max(1.0f,guardInputFrameMs))),true,
            esp_attack_policy::Action::Guard);
    }
    if (!guardNeeded && !counterQueued && !counterBarActive)
        releaseAutoGuard(L"no_imminent_blockable_contact",false);
    flushCombatLogs();
    if (!dodgeMotion.tick || now-dodgeMotion.tick>=16)
    {
        DodgeMotionHistory next;
        next.tick=now;
        next.local=localKey;
        next.instanceId=instance;
        next.localPosition=localPosition;
        dodgeMotion=std::move(next);
    }
}
