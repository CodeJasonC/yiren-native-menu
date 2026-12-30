Overlap dodgeOverlapAt(const CombatSample &enemy, const std::vector<CombatCollider> &colliders,
                      const std::vector<CombatCollider> &hurt, V3 localPosition, V3 offset,
                      float aheadMs, int &budget, const wchar_t **motionSource=nullptr)
{
    esp_dodge_timing::ContactEvidence evidence(&colliders==&enemy.active ? enemy.complete : enemy.predictionComplete);
    for (const auto &attack : colliders)
    {
        CombatCollider predicted=attack;
        if (motionSource) *motionSource=L"current_shape";
        V3 projectileDelta;
        bool motionUnavailable=false;
        if (attackRootOffset(enemy,aheadMs,projectileDelta,motionSource,&motionUnavailable))
        {
            predicted=attack.motionKnown ? predictDodgeCollider(attack,aheadMs,&projectileDelta) :
                translatedDodgeCollider(attack,projectileDelta);
        }
        else if (motionUnavailable)
        {
            evidence.observe(Overlap::Unknown,false);
            continue;
        }
        else if (aheadMs>0)
        {
            const float nativeSpeed=esp_geometry::length(enemy.nativeVelocity);
            const float measuredSpeed=enemy.measuredVelocityKnown ?
                esp_geometry::length(enemy.measuredVelocity) : 0.0f;
            const bool nativeMoving=enemy.nativeVelocityKnown &&
                !enemy.stationaryRootKnown && nativeSpeed>0.01f;
            const bool measuredMoving=!enemy.variableMoveActive && enemy.measuredVelocityKnown && measuredSpeed>0.01f;
            if (nativeMoving)
            {
                const V3 rootDelta=enemy.nativeVelocity*(aheadMs/1000.0f);
                predicted=attack.motionKnown ? predictDodgeCollider(attack,aheadMs,&rootDelta) :
                    translatedDodgeCollider(attack,rootDelta);
                if (motionSource) *motionSource=enemy.variableMoveActive ?
                    L"native_variable_velocity" : L"native_move_velocity";
            }
            else if (measuredMoving)
            {


                const V3 rootDelta=enemy.measuredVelocity*(aheadMs/1000.0f);
                predicted=attack.motionKnown ? predictDodgeCollider(attack,aheadMs,&rootDelta) :
                    translatedDodgeCollider(attack,rootDelta);
                if (motionSource) *motionSource=L"observed_root_velocity";
            }
            else if (attack.motionKnown)
            {
                predicted=predictDodgeCollider(attack,aheadMs);
                if (motionSource) *motionSource=L"live_collider_motion";
            }
            else if (enemy.nativeVelocityKnown)
            {
                const V3 rootDelta=enemy.nativeVelocity*(aheadMs/1000.0f);
                predicted=translatedDodgeCollider(attack,rootDelta);
                if (motionSource) *motionSource=enemy.stationaryRootKnown ?
                    L"native_stationary" : L"native_move_velocity";
            }
        }
        if (aheadMs>0)
            predicted=translatedDodgeCollider(predicted,localMovementOffset(enemy.sampleClockMs+aheadMs)*-1.0f);
        for (const auto &body : hurt)
        {
            bool approximate=false;
            const Overlap result=combatOverlap(predicted,body,offset,budget,approximate);
            if (evidence.observe(result,approximate)) return Overlap::Hit;
        }
    }
    return evidence.result;
}

int selectDodgeDirection(void *localPlayer, V3 localPosition, const std::vector<CombatCollider> &hurt,
                         const std::vector<CombatSample> &enemies, float impactMs)
{
    V3 forward,right;
    if (!getCameraMovementBasis(forward,right)) { logAutoDodgeStatus(L"camera_direction_unavailable"); return 0; }
    const auto &f=combatFields;
    void *component=offActorColliderCom ? readAt<void *>(localPlayer,offActorColliderCom) : nullptr;
    void *move=component && f.moveCollider ? readAt<void *>(component,f.moveCollider) : nullptr;
    bool wallKnown=move && f.colliderPhysics && f.colliderBind && dodgeCapsuleCastMethod &&
        dodgeTerrainGroupsField && dodgeIntClass && arrayNew;
    void *physics=nullptr, *ignore=nullptr;
    FQuaternion rotation{};
    FVector3 start{};
    short terrainMask=0;
    int64_t radius=0, height=0;
    auto fixed=[](float v) { return static_cast<int64_t>(std::llround(static_cast<double>(v)*4294967296.0)); };
    if (wallKnown)
    {
        physics=readAt<void *>(move,f.colliderPhysics);
        if (!physics && attackHistoryScene && f.scenePhysics) physics=readAt<void *>(attackHistoryScene,f.scenePhysics);
        esp_geometry::Shape bodyShape;
        bodyShape.scale=fixScalar(readAt<int64_t>(move,offLColliderScale));
        bodyShape.position=combatVector(readAt<FVector3>(move,offLColliderPosition));
        rotation=readAt<FQuaternion>(move,f.rotation);
        fieldStaticGetValue(dodgeTerrainGroupsField,&terrainMask);
        wallKnown=physics && terrainMask && combatRotation(rotation,bodyShape.rotation) &&
            readCombatShape(readAt<void *>(move,offLColliderShape),bodyShape) && bodyShape.type==2;
        if (wallKnown)
        {
            ignore=arrayNew(dodgeIntClass,1);
            wallKnown=ignore!=nullptr;
            if (ignore) writeAt<int>(ignore,0x20,readAt<int>(move,f.colliderBind));
            radius=fixed(bodyShape.radius*bodyShape.scale);
            height=fixed(bodyShape.height*bodyShape.scale);
            start=readAt<FVector3>(move,offLColliderPosition);
            start.y+=fixed(.03f);
        }
    }
    if (!wallKnown) logAutoDodgeStatus(L"wall_data_unavailable_attack_paths_only");
    struct Hazard { const CombatSample *enemy; const std::vector<CombatCollider> *shapes; bool initialHit; float time; };
    std::vector<Hazard> hazards;
    V3 away{};
    int budget=384;
    for (const auto &enemy : enemies)
    {
        const auto *shapes=autoDodgeColliders(enemy,200);
        if (!shapes) continue;
        const float time=std::max(impactMs,enemy.fromTimeline && !enemy.currentPrediction ?
            std::max(0.f,enemy.predictionLeadMs) : 0.f);
        const Overlap initial=dodgeOverlapAt(enemy,*shapes,hurt,localPosition,{},time,budget);
        hazards.push_back({&enemy,shapes,initial==Overlap::Hit,time});
        V3 delta=localPosition-enemy.position;
        delta.y=0;
        const float distance=esp_geometry::length(delta);
        if (distance>.01f) away=away+delta*(1.f/(distance*distance));
    }
    if (hazards.empty()) return 0;
    if (esp_geometry::length(away)<.01f) away=forward*-1.f;
    away=esp_geometry::unit(away);
    static const int masks[8]={1,9,8,12,4,6,2,3};
    struct Candidate { V3 direction; int mask; float alignment; };
    std::vector<Candidate> candidates;
    const int manual=AutoDodgeManualMovement();
    for (int i=0;i<8;++i)
    {
        if ((masks[i]&manual)!=manual) continue;
        const float angle=i*esp_geometry::pi/4;
        const V3 direction=esp_geometry::unit(forward*std::cos(angle)+right*std::sin(angle));
        candidates.push_back({direction,masks[i],esp_geometry::dot(direction,away)});
    }
    std::stable_sort(candidates.begin(),candidates.end(),[](const auto &a,const auto &b){return a.alignment>b.alignment;});
    int bestMask=0;
    int fallbackMask=0;
    float bestScore=1e9f;
    float fallbackScore=1e9f;
    for (const auto &candidate : candidates)
    {
        if (wallKnown)
        {
            const V3 offset=candidate.direction*2.4f;
            FVector3 end{start.x+fixed(offset.x),start.y,start.z+fixed(offset.z)};
            int other=-1;
            FVector3 point{},normal{};
            void *args[]={&radius,&height,&start,&rotation,&end,&rotation,&terrainMask,ignore,&other,&point,&normal};
            void *exception=nullptr;
            void *result=runtimeInvoke(dodgeCapsuleCastMethod,physics,args,&exception);
            void *hit=!exception && result ? objectUnbox(result) : nullptr;
            if (!hit) { logAutoDodgeStatus(L"wall_query_failed_attack_paths_only"); wallKnown=false; }
            else if (readAt<uint8_t>(hit,0)) continue;
        }
        std::vector<bool> exited;
        for (const auto &hazard : hazards) exited.push_back(!hazard.initialHit);
        float score=-candidate.alignment;
        bool valid=true;
        for (int step=1;step<=4 && valid;++step)
            for (size_t i=0;i<hazards.size();++i)
            {
                const auto &hazard=hazards[i];
                const Overlap overlap=dodgeOverlapAt(*hazard.enemy,*hazard.shapes,hurt,localPosition,
                    candidate.direction*(.6f*step),hazard.time,budget);
                if (overlap==Overlap::Unknown) { valid=false; break; }
                if (overlap==Overlap::Hit)
                {
                    if (exited[i]) { valid=false; break; }
                    score+=step==4 ? 100.f : 10.f;
                }
                else exited[i]=true;
            }
        if (valid && score<bestScore) { bestScore=score; bestMask=candidate.mask; }
        if (score<fallbackScore) { fallbackScore=score; fallbackMask=candidate.mask; }
        if (budget<=0) break;
    }
    if (!bestMask)
    {
        bestMask=fallbackMask ? fallbackMask : (candidates.empty() ? 0 : candidates.front().mask);
        if (bestMask)
            logAutoDodgeStatus(L"fastest_exit_fallback");
    }
    if (!bestMask) logAutoDodgeStatus(L"no_clear_direction_or_manual_conflict");
    return bestMask;
}

void finishDodgeAttempt(bool started, const wchar_t *reason=L"action_start_timeout_or_cancelled")
{
    if (!dodgeAttempt.request) return;
    const bool delivered=g_autoDodgeInputAck.load()==dodgeAttempt.request;
    auto it=combatHistory.find(reinterpret_cast<void *>(dodgeAttempt.enemy));
    if (it!=combatHistory.end() && dodgeAttempt.clip && it->second.skillDodgeEpoch==
        esp_dodge_timing::AttackEpoch{dodgeAttempt.clip,dodgeAttempt.playback,dodgeAttempt.window})
    {
        if (started) it->second.skillDodgeHandledStages|=1u<<dodgeAttempt.stage;
        else if (it->second.skillDodgeStage==dodgeAttempt.stage)
        {
            it->second.skillDodgeRequested=false;
            if (!delivered && it->second.skillDodgeAttempts) --it->second.skillDodgeAttempts;
        }
    }
    if (it!=combatHistory.end() && it->second.dodgeWindow==dodgeAttempt.window)
    {
        if (started) it->second.dodgeRequested=true;
        else
        {
            it->second.dodgeRequested=false;
            it->second.skillDodgeRequested=false;
            if (!delivered && it->second.dodgeAttempts) --it->second.dodgeAttempts;
            it->second.dodgeFailed=it->second.dodgeAttempts>=2;
        }
    }
    if (started)
        lastDodgeSuccess=GetTickCount64();
    const auto action=readDodgeAction(reinterpret_cast<void *>(dodgeAttempt.local));
    const auto motion=localDodgeWindowKey(reinterpret_cast<void *>(dodgeAttempt.local),dodgeAttempt.skill,dodgeAttempt.direction);
    combatLogBuffer+=std::wstring(L"ESP auto step result=")+(started ? L"action_started" : L"not_started_or_cancelled")+
        L" request="+std::to_wstring(dodgeAttempt.request)+
        L" tick="+std::to_wstring(GetTickCount64())+
        L" observed_start_latency_ms="+std::to_wstring(started ? dodgeInputLatencyMs : -1.0f)+
        L" planned_contact_after_start_ms="+std::to_wstring(started && dodgeAttempt.plannedHitClockMs>0 ?
            dodgeAttempt.plannedHitClockMs-dodgeAttempt.requestClockMs-dodgeInputLatencyMs : -1.0)+
        L" input_latency_known="+std::to_wstring(dodgeInputLatencyKnown ? 1 : 0)+
        L" input_ack="+std::to_wstring(delivered ? 1 : 0)+
        L" phase_consumed="+std::to_wstring(started ? 1 : 0)+
        L" retries_left="+std::to_wstring(!started && it!=combatHistory.end() &&
            it->second.dodgeWindow==dodgeAttempt.window ? std::max(0,2-static_cast<int>(it->second.dodgeAttempts)) : 0)+
        L" source="+(dodgeAttempt.skillParam ? L"skill_param" : dodgeAttempt.clip ? L"timeline_generic" : L"native_geometry")+
        L" enemy_ptr="+std::to_wstring(dodgeAttempt.enemy)+L" window="+std::to_wstring(dodgeAttempt.window)+
        L" stage="+std::to_wstring(dodgeAttempt.stage+1)+
        L" reason="+reason+
        L" local_action_id="+std::to_wstring(action.id)+
        L" local_before_action_id="+std::to_wstring(dodgeAttempt.beforeAction.id)+
        L" before_action_frame="+std::to_wstring(dodgeAttempt.beforeAction.activationFrame)+
        L" latency_context="+(dodgeAttempt.beforeAction.dash && dodgeAttempt.beforeAction.active ? L"chained_dodge" : L"free_action")+
        L" local_action="+getActorActionName(reinterpret_cast<void *>(dodgeAttempt.local))+
        L" dash_active="+std::to_wstring(action.dash && action.active ? 1 : 0)+
        L" action_frame="+std::to_wstring(action.activationFrame)+
        L" local_clip="+std::to_wstring(motion.clip)+L" planned_local_clip="+std::to_wstring(dodgeAttempt.plannedLocalClip)+
        L" local_motion="+std::to_wstring(motion.motion)+L" speed_raw="+std::to_wstring(motion.speed)+
        L" direction="+std::to_wstring(dodgeAttempt.direction)+L"\r\n";
    g_autoDodgeFinishedRequest.store(dodgeAttempt.request);
    if (!started || g_autoDodgeReleasedRequest.load()==dodgeAttempt.request)
    {
        ULONGLONG expected=dodgeAttempt.request;
        g_autoDodgeActiveRequest.compare_exchange_strong(expected,0);
    }
    g_autoDodgeRequest.store(0);
    dodgeAttempt={};
    flushCombatLogs();
}
