
struct DodgeRootTrajectory
{
    void *clip=nullptr, *curves=nullptr, *runtimeCurves=nullptr;
    float tickSeconds=0, currentTick=0;
    V3 forward{}, right{};
    V3 runtimeForward{}, runtimeRight{};
    std::vector<esp_dodge_timing::MotionScale> commands;
    const wchar_t *source=L"root_curve";
    bool runtime=false;
    int64_t runtimeTimeOffset=0, runtimeDuration=0;
};

bool readDodgeRootTrajectory(const CombatSample &enemy, V3 forward, DodgeRootTrajectory &path,
                             bool planned=false)
{
    const auto &f=combatFields;
    if (!timelineMotionTimeMethod || !clipAniTimeMethod || !moveCurvesPositionMethod) return false;
    void *motion=f.actorMotion ? readAt<void *>(enemy.actor,f.actorMotion) : nullptr;
    void *timeline=motion && f.motionTimeline ? readAt<void *>(motion,f.motionTimeline) : nullptr;
    const int frame=timeline ? readAt<int>(timeline,f.timelineFrame) : 0;
    void *time=!planned && timeline ? invokeObject(timelineMotionTimeMethod,timeline) : nullptr;
    if (time && frame>0)
        path.tickSeconds=fixScalar(readAt<int64_t>(objectUnbox(time),0))/(frame*2.0f);
    else if (nativeAnimationTickField)
    {
        int64_t tick=0;
        fieldStaticGetValue(nativeAnimationTickField,&tick);
        path.tickSeconds=fixScalar(tick);
    }
    if (!(path.tickSeconds>0.0f)) return false;
    path.clip=enemy.clip;
    path.currentTick=enemy.animationTick+enemy.animationAgeMs/enemy.animationMsPerTick;
    path.forward=forward;
    path.right={forward.z,0,-forward.x};
    path.curves=!planned && timelineCurvesMethod ? invokeObject(timelineCurvesMethod,timeline) : nullptr;
    if (!path.curves && f.clipRootCurves) path.curves=readAt<void *>(enemy.clip,f.clipRootCurves);
    void *warp=f.clipDistanceWarping ? readAt<void *>(enemy.clip,f.clipDistanceWarping) : nullptr;
    if (warp && f.clipWarpIsValid && readAt<uint8_t>(warp,f.clipWarpIsValid) && f.warpRootCurves)
    {
        void *curves=readAt<void *>(warp,f.warpRootCurves);
        if (curves) { path.curves=curves; path.source=L"warped_root_curve"; }
    }
    float bodyScale=1.0f;
    if (getBodyColliderScaleMethod)
        if (void *value=invokeObject(getBodyColliderScaleMethod,getActorModel(enemy.actor)))
            bodyScale=fixScalar(readAt<int64_t>(objectUnbox(value),0));
    void *move=offActorMoveCom ? readAt<void *>(enemy.actor,offActorMoveCom) : nullptr;
    void *implementation=move && f.moveImplementation ? readAt<void *>(move,f.moveImplementation) : nullptr;
    void *core=implementation && f.moveCore ? readAt<void *>(implementation,f.moveCore) : nullptr;
    const bool grounded=core && f.coreGrounded && readAt<uint8_t>(core,f.coreGrounded);
    const float moveRate=core && f.coreMoveRate ? fixScalar(readAt<int64_t>(core,f.coreMoveRate)) : 1.0f;
    void *global=move && f.moveGlobalConfig ? readAt<void *>(move,f.moveGlobalConfig) : nullptr;
    void *keys=f.clipKeys ? readAt<void *>(enemy.clip,f.clipKeys) : nullptr;
    void *entries=keys ? readAt<void *>(keys,0x18) : nullptr;
    const int count=keys ? readAt<int>(keys,0x20) : 0;
    if (entries && count>0 && count<=2048 && readAt<int>(entries,0x18)>=count && move360Class)
        for (int i=0;i<count;++i)
        {
            const size_t entry=0x20+static_cast<size_t>(i)*0x18;
            if (readAt<int>(entries,entry)<0) continue;
            const int key=readAt<int>(entries,entry+8);
            const int tick=(key<0 ? ~key : key)*2+(key<0 ? 1 : 0);
            void *animation=readAt<void *>(entries,entry+0x10);
            void *data=animation ? readAt<void *>(animation,f.animationFrameData) : nullptr;
            void *scripts=data ? readAt<void *>(data,f.frameScripts) : nullptr;
            const int scriptCount=scripts ? readAt<int>(scripts,0x18) : 0;
            void *items=scripts ? readAt<void *>(scripts,0x10) : nullptr;
            if (!items || scriptCount<0 || scriptCount>256) continue;
            for (int j=0;j<scriptCount;++j)
            {
                void *arg=readAt<void *>(items,0x20+static_cast<size_t>(j)*sizeof(void *));
                if (!arg || !isAssignableTo(readAt<void *>(arg,0),move360Class) ||
                    (f.scriptMute && readAt<uint8_t>(arg,f.scriptMute))) continue;
                const bool stop=readAt<uint8_t>(arg,f.moveStop)!=0;
                if (!stop && !readAt<uint8_t>(arg,f.moveUseCurve))
                {
                    void *directions=f.moveVariableDirs ? readAt<void *>(arg,f.moveVariableDirs) : nullptr;
                    void *speeds=f.moveVariableSpeeds ? readAt<void *>(arg,f.moveVariableSpeeds) : nullptr;
                    const bool noMoveChange=grounded && f.moveSpeed && f.moveVerticalSpeed && f.moveModifyType &&
                        f.moveVariableDirs && f.moveVariableSpeeds &&
                        readAt<int>(arg,f.moveModifyType)==0 && readAt<int64_t>(arg,f.moveSpeed)==0 &&
                        readAt<int64_t>(arg,f.moveVerticalSpeed)==0 &&
                        (!directions || readAt<uintptr_t>(directions,0x18)==0) &&
                        (!speeds || readAt<uintptr_t>(speeds,0x18)==0);
                    esp_dodge_timing::MotionScale command{static_cast<float>(tick),{},!noMoveChange,noMoveChange};
                    command.noMoveChange=noMoveChange;
                    command.argument=reinterpret_cast<uintptr_t>(arg);
                    command.modifyType=f.moveModifyType ? readAt<int>(arg,f.moveModifyType) : -1;
                    if (!noMoveChange && grounded && f.moveSpeed && f.moveVerticalSpeed &&
                        f.moveDirection && f.moveInputDirection && f.moveFrictionRate && f.coreMoveRate &&
                        global && f.globalFriction && readAt<int64_t>(arg,f.moveVerticalSpeed)==0 &&
                        (!directions || readAt<uintptr_t>(directions,0x18)==0) &&
                        (!speeds || readAt<uintptr_t>(speeds,0x18)==0) &&
                        (command.modifyType==1 || (command.modifyType==0 && !readAt<uint8_t>(arg,f.moveInputDirection))))
                    {
                        V3 localDirection{0,0,1};
                        int64_t angle=readAt<int64_t>(arg,f.moveDirection)/360;
                        bool directionKnown=command.modifyType==1 || angle==0;
                        if (!directionKnown && moveRotateXZMethod)
                        {
                            FVector3 nativeForward{0,0,4294967296LL}, fix{};
                            void *args[]={&nativeForward,&angle,&fix};
                            void *exception=nullptr;
                            void *value=runtimeInvoke(moveRotateXZMethod,nullptr,args,&exception);
                            if (value && !exception)
                            {
                                localDirection=combatVector(readAt<FVector3>(objectUnbox(value),0));
                                directionKnown=esp_geometry::finite(localDirection);
                            }
                        }
                        if (directionKnown)
                        {
                            command.enabled=command.known=command.linear=true;
                            command.keepVelocity=command.modifyType==1;
                            const float speed=fixScalar(readAt<int64_t>(arg,f.moveSpeed))*bodyScale;
                            command.velocity=(path.right*localDirection.x+path.forward*localDirection.z)*speed;
                            command.acceleration=-fixScalar(readAt<int64_t>(global,f.globalFriction))*
                                fixScalar(readAt<int64_t>(arg,f.moveFrictionRate));
                            command.secondsPerTick=enemy.animationMsPerTick/1000.0f;
                            command.speedRate=moveRate;
                        }
                    }
                    path.commands.push_back(command);
                    continue;
                }
                const bool separate=readAt<uint8_t>(arg,f.moveSeparateScale)!=0;
                const float horizontal=fixScalar(readAt<int64_t>(arg,f.moveScale));
                const V3 scale{(separate ? fixScalar(readAt<int64_t>(arg,f.moveScaleX)) : horizontal)*bodyScale,
                    fixScalar(readAt<int64_t>(arg,f.moveScaleY))*bodyScale,
                    (separate ? fixScalar(readAt<int64_t>(arg,f.moveScaleZ)) : horizontal)*bodyScale};
                path.commands.push_back({static_cast<float>(tick),scale,!stop});
            }
        }
    std::stable_sort(path.commands.begin(),path.commands.end(),[](const auto &a,const auto &b) { return a.tick<b.tick; });


    void *active=!planned && move && currentMoveCurveActiveMethod ? invokeObject(currentMoveCurveActiveMethod,move) : nullptr;
    void *curve=active && readAt<uint8_t>(objectUnbox(active),0) && currentMoveCurveMethod ?
        invokeObject(currentMoveCurveMethod,move) : nullptr;
    if (curve)
    {
        auto &fields=combatFields;
        if (!fields.curveCurves)
        {
            void *klass=readAt<void *>(curve,0);
            auto offset=[&](const char *name) { void *field=findFieldInChain(klass,name); return field ? fieldGetOffset(field) : 0; };
            fields.curveCurves=offset("curves");
            fields.curveScaleX=offset("moveScaleX");
            fields.curveScaleY=offset("moveScaleY");
            fields.curveScaleZ=offset("moveScaleZ");
            fields.curveTime=offset("time");
            fields.curveDuration=offset("duration");
        }
        if (fields.curveCurves && fields.curveScaleZ && readAt<void *>(curve,fields.curveCurves))
        {
            path.runtimeCurves=readAt<void *>(curve,fields.curveCurves);
            const V3 scale{fixScalar(readAt<int64_t>(curve,fields.curveScaleX)),
                fixScalar(readAt<int64_t>(curve,fields.curveScaleY)),
                fixScalar(readAt<int64_t>(curve,fields.curveScaleZ))};
            auto next=std::upper_bound(path.commands.begin(),path.commands.end(),path.currentTick,
                [](float tick,const auto &command) { return tick<command.tick; });
            path.commands.insert(next,{path.currentTick,scale,true,true,true});
            path.source=L"runtime_move_curve";
            path.runtime=true;
            if (fields.curveTime)
            {
                const int64_t logicalTime=static_cast<int64_t>(std::llround(path.currentTick*path.tickSeconds*4294967296.0));
                path.runtimeTimeOffset=readAt<int64_t>(curve,fields.curveTime)-logicalTime;
            }
            if (fields.curveDuration) path.runtimeDuration=readAt<int64_t>(curve,fields.curveDuration);
            V3 root;
            Q4 basis;
            if (combatRoot(enemy.actor,root,basis))
            {
                path.runtimeForward=esp_geometry::rotate(basis,{0,0,1});
                path.runtimeRight=esp_geometry::rotate(basis,{1,0,0});
            }
            else { path.runtimeForward=path.forward; path.runtimeRight=path.right; }
        }
    }
    if (!planned && !path.runtime && !enemy.variableMoveActive && enemy.nativeVelocityKnown &&
        enemy.nativeVelocity.y==0 && grounded && f.coreAcceleration && f.coreForwardSpeed &&
        f.coreMoveRate && f.coreLerpSpeed && !readAt<void *>(core,f.coreLerpSpeed))
    {
        esp_dodge_timing::MotionScale command{path.currentTick,{},true,true,true};
        command.linear=true;
        command.velocity=enemy.nativeVelocity;
        const float speed=fixScalar(readAt<int64_t>(core,f.coreForwardSpeed));
        command.acceleration=fixScalar(readAt<int64_t>(core,f.coreAcceleration))*(speed<0 ? -1.0f : 1.0f);
        command.secondsPerTick=enemy.animationMsPerTick/1000.0f;
        command.speedRate=moveRate;
        auto next=std::upper_bound(path.commands.begin(),path.commands.end(),path.currentTick,
            [](float tick,const auto &item) { return tick<item.tick; });
        path.commands.insert(next,command);
        path.source=L"runtime_linear_then_script";
    }
    else if (!path.runtime && enemy.stationaryRootKnown)
    {
        auto next=std::upper_bound(path.commands.begin(),path.commands.end(),path.currentTick,
            [](float tick,const auto &command) { return tick<command.tick; });
        path.commands.insert(next,{path.currentTick,{},false,true});
        path.source=L"stationary_then_clip_curve";
    }
    auto validate=[&](void *&curves) {
        bool valid=curves && readAt<uintptr_t>(curves,0x18)>=3;
        for (size_t i=0;i<3 && valid;++i) valid=readAt<void *>(curves,0x20+i*sizeof(void *))!=nullptr;
        if (!valid) curves=nullptr;
    };
    validate(path.curves);
    validate(path.runtimeCurves);
    if (planned && !path.curves && path.commands.empty())
        path.commands.push_back({0,{},false});
    const bool linearKnown=std::any_of(path.commands.begin(),path.commands.end(),
        [](const auto &command) { return command.known && command.linear; });
    return path.curves || path.runtimeCurves || enemy.stationaryRootKnown || linearKnown ||
        (planned && !path.commands.empty());
}

bool dodgeRootDisplacement(const DodgeRootTrajectory &path, float ticksAhead, V3 &world)
{
    world={};
    return esp_dodge_timing::motionIntervals(path.commands,path.currentTick,
        path.currentTick+ticksAhead,[&](const esp_dodge_timing::MotionScale &command,float begin,float end) {
        if (command.linear)
        {
            world=world+esp_dodge_timing::linearMotionDisplacement(command,begin,end);
            return true;
        }
        void *curves=command.runtime ? path.runtimeCurves : path.curves;
        if (!curves) return false;
        auto sample=[&](float tick,V3 &position) {
            int64_t logicalTime=static_cast<int64_t>(std::llround(tick*path.tickSeconds*4294967296.0));
            if (command.runtime) logicalTime+=path.runtimeTimeOffset;
            void *timeArgs[]={&logicalTime};
            void *exception=nullptr;
            void *time=runtimeInvoke(clipAniTimeMethod,path.clip,timeArgs,&exception);
            if (exception || !time) return false;
            int64_t animationTime=readAt<int64_t>(objectUnbox(time),0);
            if (command.runtime)
            {
                if (path.runtimeDuration>0) animationTime=std::min(animationTime,path.runtimeDuration);
            }
            void *args[]={curves,&animationTime};
            void *value=runtimeInvoke(moveCurvesPositionMethod,nullptr,args,&exception);
            if (exception || !value) return false;
            const FVector3 raw=readAt<FVector3>(objectUnbox(value),0);
            position={fixScalar(raw.x),fixScalar(raw.y),fixScalar(raw.z)};
            return esp_geometry::finite(position);
        };
        V3 a,b;
        if (!sample(begin,a) || !sample(end,b)) return false;
        const V3 delta=b-a;
        const V3 forward=command.runtime ? path.runtimeForward : path.forward;
        const V3 right=command.runtime ? path.runtimeRight : path.right;
        world=world+right*(delta.x*command.scale.x)+forward*(delta.z*command.scale.z)+
            V3{0,delta.y*command.scale.y,0};
        return true;
    });
}

struct AttackMotionForecast
{
    double sampleClockMs=-1;
    bool known=false;
    DodgeRootTrajectory path;
    const wchar_t *source=L"unknown";
    std::vector<std::pair<float,V3>> offsets;
};
std::unordered_map<void *,AttackMotionForecast> attackMotionForecasts;

AttackMotionForecast &forecastAttackMotion(const CombatSample &enemy)
{
    auto &forecast=attackMotionForecasts[enemy.actor];
    if (forecast.sampleClockMs!=enemy.sampleClockMs)
    {
        forecast={};
        forecast.sampleClockMs=enemy.sampleClockMs;
        V3 forward;
        forecast.known=skillParamInitialForward(enemy,forward) &&
            readDodgeRootTrajectory(enemy,forward,forecast.path);
        forecast.source=forecast.path.source;
    }
    return forecast;
}

bool variableMovementOffset(const CombatSample &enemy,float aheadMs,V3 &delta)
{
    if (!enemy.variableDirections || aheadMs<=0) return false;
    const auto direction=[&](int i) { return combatVector(readAt<FVector3>(enemy.variableDirections,0x20+i*sizeof(FVector3))); };
    const auto speed=[&](int i) { return fixScalar(readAt<int64_t>(enemy.variableSpeeds,0x20+i*sizeof(int64_t))); };
    delta=esp_geometry::rotate(enemy.variableBasis,enemy.variableMotion.displacement(aheadMs,direction,speed));
    return true;
}

bool attackRootOffset(const CombatSample &enemy, float aheadMs, V3 &delta,
                      const wchar_t **source=nullptr, bool *unavailable=nullptr)
{
    if (unavailable) *unavailable=false;
    if (!enemy.animationTimingKnown || aheadMs<=0) return false;
    auto &forecast=forecastAttackMotion(enemy);
    const bool unchanged=esp_dodge_timing::motionCommandsUnchanged(forecast.path.commands,
        forecast.path.currentTick,forecast.path.currentTick+aheadMs/enemy.animationMsPerTick);
    if (unchanged && variableMovementOffset(enemy,aheadMs,delta))
    {
        if (source) *source=enemy.variableMotion.position ?
            L"runtime_variable_positions" : L"runtime_variable_velocity_table";
        return true;
    }
    for (const auto &offset : forecast.offsets)
        if (offset.first==aheadMs)
        {
            delta=offset.second;
            if (source) *source=forecast.source;
            return true;
        }
    if (!forecast.known || !dodgeRootDisplacement(forecast.path,aheadMs/enemy.animationMsPerTick,delta))
    {

        if (unavailable) *unavailable=!unchanged;
        if (source && !unchanged) *source=L"future_motion_unavailable";
        return false;
    }
    forecast.offsets.push_back({aheadMs,delta});
    if (source) *source=forecast.source;
    return true;
}

struct LocalDodgeForecast
{
    double clockMs=0;
    ULONGLONG request=0;
    bool active=false, curveKnown=false, fallbackUsed=false;
    float msPerTick=0;
    V3 velocity{};
    DodgeRootTrajectory path;
    std::vector<std::pair<float,V3>> offsets;
} localDodgeForecast;
esp_dodge_timing::ColliderMotion localRootMotion;
uintptr_t localRootMotionActor=0, localRootMotionClock=0;

void sampleLocalDodgeForecast(void *localPlayer,V3 localPosition)
{
    auto &forecast=localDodgeForecast;
    forecast={};
    forecast.clockMs=DodgeClockMs();
    const ULONGLONG now=GetTickCount64();
    const auto &f=combatFields;
    void *clock=f.actorClock ? readAt<void *>(localPlayer,f.actorClock) : nullptr;
    if (localRootMotionActor!=reinterpret_cast<uintptr_t>(localPlayer) || localRootMotionClock!=reinterpret_cast<uintptr_t>(clock))
    {
        localRootMotion={};
        localRootMotionActor=reinterpret_cast<uintptr_t>(localPlayer);
        localRootMotionClock=reinterpret_cast<uintptr_t>(clock);
    }
    if (clock && f.clockTime)
        localRootMotion.sample(localPosition,{},localPosition,forecast.clockMs,0,readAt<int64_t>(clock,f.clockTime));
    else
    {
        int64_t inputFrame=0;
        if (nativeInputFrameField) fieldStaticGetValue(nativeInputFrameField,&inputFrame);
        localRootMotion.sample(localPosition,{},localPosition,forecast.clockMs,fixScalar(inputFrame)*1000.0f);
    }
    if (localRootMotion.known(forecast.clockMs)) forecast.velocity=localRootMotion.velocity;
    const auto action=readDodgeAction(localPlayer);
    auto &observation=dodgeWindowObservation;
    const bool observedAction=observation.request && action.dash && action.active &&
        action.action==observation.action.action && action.activationFrame==observation.action.activationFrame;
    forecast.request=observedAction ? observation.request : g_autoDodgeAttackOwner.load();
    forecast.active=(menu::S.autoBackStep || menu::S.autoPunishDodge) && forecast.request && action.dash && action.active;
    g_autoDodgeAttackOwner.store(forecast.active ? forecast.request : 0);
    if (!forecast.active) return;
    void *motion=f.actorMotion ? readAt<void *>(localPlayer,f.actorMotion) : nullptr;
    void *timeline=motion && f.motionTimeline ? readAt<void *>(motion,f.motionTimeline) : nullptr;
    const auto key=localDodgeWindowKey(localPlayer,observation.request ? observation.skill : action.skill,observation.direction);
    int64_t nativeTick=0;
    if (nativeAnimationTickField) fieldStaticGetValue(nativeAnimationTickField,&nativeTick);
    const float speed=fixScalar(key.speed);
    forecast.msPerTick=speed>0 ? fixScalar(nativeTick)*1000.0f/speed : 0;
    V3 root;
    Q4 basis;
    if (timeline && key.clip && forecast.msPerTick>0 && combatRoot(localPlayer,root,basis))
    {
        CombatSample local;
        local.actor=localPlayer;
        local.position=localPosition;
        local.clip=reinterpret_cast<void *>(key.clip);
        local.animationTick=readAt<int>(timeline,f.timelineFrame)*2+
            (f.timelineHalf && readAt<uint8_t>(timeline,f.timelineHalf) ? 1 : 0);
        local.animationMsPerTick=forecast.msPerTick;
        local.animationTimingKnown=true;
        forecast.curveKnown=readDodgeRootTrajectory(local,esp_geometry::rotate(basis,{0,0,1}),forecast.path) &&
            forecast.path.runtime;
    }
    if (observation.request && observation.trajectoryLogState!=static_cast<int>(forecast.curveKnown))
    {
        observation.trajectoryLogState=forecast.curveKnown;
        combatLogBuffer+=L"ESP running dodge forecast request="+std::to_wstring(observation.request)+
            L" tick="+std::to_wstring(now)+L" runtime_curve_known="+std::to_wstring(forecast.curveKnown)+
            L" local_clip="+std::to_wstring(key.clip)+L" local_motion="+std::to_wstring(key.motion)+
            L" animation_tick="+std::to_wstring(forecast.path.currentTick)+L"\r\n";
    }
}

V3 localMovementOffset(double hitClockMs)
{
    auto &forecast=localDodgeForecast;
    const float aheadMs=static_cast<float>(std::max(0.0,hitClockMs-forecast.clockMs));
    if (forecast.active && forecast.curveKnown)
    {
        for (const auto &cached : forecast.offsets)
            if (cached.first==aheadMs) return cached.second;
        V3 delta;
        if (dodgeRootDisplacement(forecast.path,aheadMs/forecast.msPerTick,delta))
        {
            forecast.offsets.push_back({aheadMs,delta});
            return delta;
        }
        forecast.fallbackUsed=true;
    }
    return forecast.velocity*(aheadMs/1000.0f);
}
