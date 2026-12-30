
void bindCombatApi()
{
    auto offset = [&](void *klass, const char *name) -> size_t {
        void *field = findFieldInChain(klass, name);
        return field ? fieldGetOffset(field) : 0;
    };
    CombatFields &f = combatFields;
    f.actorClock=offset(actorClass,"<Clock>k__BackingField");
    f.clockTime=offset(findClass("KF","ActorClock"),"<UnFreezeCurTime>k__BackingField");
    checkSkillCanUseMethod = findMethodInChain(skillModelClass, "CheckCanUse", 1);
    canUseSkillVKeyMethod=findMethodInChain(vKeyComponentClass,"CanUseSkillVKey",2);
    getActionInfoMethod=findMethodInChain(findClass("UC.Runtime.Config","DataConfigManager"),"GetActionInfo",1);
    getStateMotionMethod=findMethodInChain(findClass("KF","ActionInfo"),"GetStateMotionID",1);
    getSkillDefaultIndexMethod=findMethodInChain(skillModelClass,"get_defaultIndex",0);
    getActorMotionClipMethod=findMethodInChain(actorClass,"TryGetActorDataWithExtra",2);
    canCancelLocalKeyMethod=findMethodInChain(actorClass,"CanCancelByKey",1);
    freeRunActionClass=findClass("KF","RunAction");
    freeIdleActionClass=findClass("KF","IdleAction");
    getLocalInvincibleMethod=findMethodInChain(actorModelClass,"get_IsInvincible",0);
    getLocalHurtEnabledMethod=findMethodInChain(actorClass,"get_EnableHurtRect",0);
    getPendingLocalVKeyMethod=findMethodInChain(actorClass,"GetNextFrameActKey",0);
    getCurrentAttackCollidersMethod = findMethodInChain(colliderComponentClass, "get_AttackColliderData", 0);
    getCurrentHurtCollidersMethod = findMethodInChain(colliderComponentClass, "get_HurtColliderData", 0);
    getAttackColliderScaleMethod = findMethodInChain(actorModelClass, "get_TotalAttackScale", 0);
    getBodyColliderScaleMethod = findMethodInChain(actorModelClass, "get_BodyScale", 0);
    f.rotation = offset(lColliderClass, "m_rotation");
    f.rootRotation = offset(transform3dClass, "m_rotation");
    void *data = findClass("KF", "KFColliderData");
    f.dataPosition = offset(data, "position");
    f.dataRotation = offset(data, "rotation");
    f.dataShape = offset(data, "shape");
    f.frameColliders = offset(findClass("KF", "AnimationColliderFrameData"), "colliderData");
    f.shapeType = offset(findClass("Morefun.LockStep", "LShape"), "shapeType");
    const char *names[9] = {"LBoxShape", "LSphereShape", "LCapsuleShape", nullptr,
        "LCylinderShape", "LCylindricalSectorShape", "LHollowBoxShape", nullptr, "LCapsuleShapeTowPoint"};
    for (int i=0; i<9; ++i)
    {
        if (!names[i]) continue;
        void *klass = findClass("Morefun.LockStep", names[i]);
        ShapeFields &s = f.shapes[i];
        if (i==0) { s.half=offset(klass,"halfExtend"); s.margin=offset(klass,"margin"); }
        if (i==1 || i==2 || i==4 || i==8) s.radius=offset(klass,"radius");
        if (i==2 || i==4 || i==5) s.height=offset(klass,"height");
        if (i==5)
        {
            s.radius=offset(klass,"outRadius"); s.innerRadius=offset(klass,"inRadius");
            s.angle=offset(klass,"angle");
        }
        if (i==6) { s.half=offset(klass,"outHalfExtend"); s.innerHalf=offset(klass,"inHalfExtend"); }
        if (i==8) { s.start=offset(klass,"startPos"); s.end=offset(klass,"endPos"); }
    }
    f.actorMotion = offset(actorClass, "_motionCom");
    f.actorOwnership=offset(actorClass,"<OwnershipCom>k__BackingField");
    f.actorActive=offset(actorClass,"<IsActive>k__BackingField");
    void *ownership=findClass("KF","OwnershipComponent");
    f.ownershipRoot=offset(ownership,"_root");
    f.ownershipParent=offset(ownership,"_parent");
    f.attackCollision=offset(findClass("KF","AttackComponent"),"m_isCollisionAttack");
    f.modelBornInfo=offset(actorModelClass,"m_bornActorInfo");
    f.bornSourceModel=offset(findClass("KF","BornActorInfo"),"<sourceActorModel>k__BackingField");
    combatItemModelClass=findClass("KF","ItemModel");
    f.itemBornSkill=offset(combatItemModelClass,"<BornParentSkill>k__BackingField");
    f.groupDefaultSkill=offset(skillGroupConfigClass,"<defaultSkillLocal>k__BackingField");
    f.motionTimeline = offset(findClass("KF", "KFMotionComponent"), "<AniTimeline>k__BackingField");
    void *timeline = findClass("KF", "AnimatorTimeline");
    f.timelineClip = offset(timeline,"m_aniClipData");
    f.timelineFrame = offset(timeline,"<CurrentFrame>k__BackingField");
    f.timelineHalf = offset(timeline,"<CurrentHalfFrame>k__BackingField");
    f.timelineSequence = offset(timeline,"<PlaybackSequence>k__BackingField");
    f.timelinePaused = offset(timeline,"_renderingPaused");
    f.timelineSpeed = offset(timeline,"_animationSpeed");
    f.timelineMotionId = offset(timeline,"<CurrentMotionId>k__BackingField");
    timelineMotionTimeMethod=findMethodInChain(timeline,"get_CurrentMotionTime",0);
    timelineCurvesMethod=findMethodInChain(timeline,"GetCurClipCurves",0);
    void *frameDefine=findClass("KF.Define","DEFINE");
    nativeAnimationTickField=findFieldInChain(frameDefine,"TPF_S_60fps");
    nativeInputFrameField=findFieldInChain(frameDefine,"TPF_S");
    nativeLogicFpsField=findFieldInChain(frameDefine,"FPS");
    f.moveCollider = offset(colliderComponentClass,"_moveCollider");
    f.colliderPhysics = offset(lColliderClass,"physicsSytem");
    f.colliderBind = offset(lColliderClass,"bindID");
    f.scenePhysics = offset(findClass("KF","KFScene"),"<PhysicsSystem>k__BackingField");
    dodgeTerrainGroupsField = findFieldInChain(lColliderClass,"bvhCollisionFilterGroups");
    dodgeIntClass = findClass("System","Int32");
    dodgeCapsuleCastMethod = findMethodInChain(findClass("Morefun.LockStep","LPhysicsSystem"),"GetCapsuleCastResult",11);
    f.clipAttacks = offset(findClass("KF", "MotionClipData"),"attackColliderDataDic");
    void *clipDataClass=findClass("KF","MotionClipData");
    f.clipLoop=offset(clipDataClass,"loop");
    f.clipKeys=offset(clipDataClass,"keyframes");
    f.clipRootCurves=offset(clipDataClass,"rootMotionCurves");
    clipAniTimeMethod=findMethodInChain(clipDataClass,"GetFScalarAniTime",1);
    moveCurvesPositionMethod=findMethodInChain(findClass("KF","KFLocomotionUtils"),"GetRootMotionPosition",2);
    currentMoveCurveMethod=findMethodInChain(findClass("KF","KFMoveComponent"),"GetCurrentMoveCurveData",0);
    currentMoveCurveActiveMethod=findMethodInChain(findClass("KF","KFMoveComponent"),"IsInCurvesMoving",0);
    currentMoveSpeedMethod=findMethodInChain(findClass("KF","KFMoveComponent"),"GetCurSpeedV3",0);
    variableMoveActiveMethod=findMethodInChain(moveComponentClass,"IsVariableSpeedMove",0);
    variableMoveFrameMethod=findMethodInChain(moveComponentClass,"GetVariableFrameIndex",0);
    variableMoveSpeedMethod=findMethodInChain(moveComponentClass,"GetVariableMoveSpeedByIndex",1);
    f.movePositionTick=offset(moveComponentClass,"m_postick");
    f.runtimeVariableDirs=offset(moveComponentClass,"m_variableDirs");
    f.runtimeVariableSpeeds=offset(moveComponentClass,"m_variableSpeeds");
    f.runtimeVariableFps=offset(moveComponentClass,"m_variableFPS");
    f.runtimeVariableStart=offset(moveComponentClass,"m_variableMoveStartTime");
    f.runtimeVariableIndex=offset(moveComponentClass,"m_lastIndex");
    f.motionPlayedTime=offset(findClass("KF","KFMotionComponent"),"m_curPlayedTime");
    f.motionDeltaTime=offset(findClass("KF","KFMotionComponent"),"m_motionDeltaTime");
    createInteractClass=findClass("KF","CreateInteractArg");
    f.bornScript=offset(findClass("KF","BornActorInfo"),"<sourceBornScript>k__BackingField");
    f.bornPosition=offset(findClass("KF","BornActorInfo"),"bornPos");
    f.bornInitialFrame=offset(findClass("KF","BornItemActorInfo"),"initMotionFrame");
    f.createOffsetType=offset(createInteractClass,"offsetType");
    f.createSearch=offset(createInteractClass,"searchArg");
    f.createOffset=offset(createInteractClass,"offset");
    f.createPositionType=offset(createInteractClass,"PosOffsetType");
    f.createPositionValid=offset(createInteractClass,"bornPosValidType");
    f.createDirectionType=offset(createInteractClass,"dirType");
    f.createDirection=offset(createInteractClass,"dir");
    f.createDirectionY=offset(createInteractClass,"dirY");
    void *searchArgClass=findClass("KF","ActorSearchArg");
    f.searchMethod=offset(searchArgClass,"searchMethod");
    f.searchNested=offset(searchArgClass,"nestedSearchArg");
    f.searchContext=offset(searchArgClass,"searchUseContextArgInfo");
    f.engineSearch=offset(engineClass,"m_search");
    f.moveTerrain=offset(findClass("KF","KFMoveBase"),"terrain");
    spawnFindMethod=findMethodInChain(findClass("KF","SearchFunction"),"FindForView",4);
    spawnTerrainYMethod=findMethodInChain(findClass("KF","Terrain"),"GetTerrainY",2);
    f.animationFrameData=offset(findClass("KF","AnimationFrame"),"frameData");
    f.frameScripts=offset(findClass("KF","KFFrameData"),"scriptDatas");
    f.scriptMute=offset(findClass("KF","KFScriptData"),"mute");
    move360Class=findClass("KF","Move360ScriptArg");
    moveRotateXZMethod=findMethodInChain(findClass("Morefun.LockStep","FVector3"),"RotateXZAngle",3);
    f.moveStop=offset(move360Class,"stop");
    f.moveUseCurve=offset(move360Class,"useCurveMove");
    f.moveScale=offset(move360Class,"curveScaleX");
    f.moveSeparateScale=offset(move360Class,"separateHorizontalScale");
    f.moveScaleX=offset(move360Class,"curveScaleRealX");
    f.moveScaleY=offset(move360Class,"curveScaleY");
    f.moveScaleZ=offset(move360Class,"curveScaleZ");
    f.moveSpeed=offset(move360Class,"vXZ");
    f.moveVerticalSpeed=offset(move360Class,"vY");
    f.moveModifyType=offset(move360Class,"moveModifyType");
    f.moveUsePosition=offset(move360Class,"usePos");
    f.moveVariableDirs=offset(move360Class,"variableDirs");
    f.moveVariableSpeeds=offset(move360Class,"variableSpeeds");
    f.moveDirection=offset(move360Class,"dir360");
    f.moveInputDirection=offset(move360Class,"useLastInputDir");
    f.moveFrictionRate=offset(move360Class,"fRate");
    f.moveImplementation=offset(moveComponentClass,"m_moveImp");
    f.moveCore=offset(findClass("KF","KFTerrainMove"),"_terrainMoveCore");
    f.moveGlobalConfig=offset(moveComponentClass,"m_globalCfg");
    f.globalFriction=offset(findClass("KF","GlobalConfigData"),"friction");
    void *moveCoreClass=findClass("Move.Core","KFTerrainMoveCore");
    f.coreGrounded=offset(moveCoreClass,"_isGround");
    f.coreAcceleration=offset(moveCoreClass,"_forwardAccelerate");
    f.coreForwardSpeed=offset(moveCoreClass,"_forwardSpeed");
    f.coreMoveRate=offset(moveCoreClass,"_moveRate");
    f.coreLerpSpeed=offset(moveCoreClass,"m_lerpSpeedInfo");
    f.clipMoveSpeed = offset(clipDataClass,"t_moveLengthPerSeconds");
    f.clipStateDuration = offset(clipDataClass,"t_stateDuration");
    f.clipFrameCount = offset(clipDataClass,"totalframes");
    f.aoeSearchType = offset(findClass("KF","AOEScriptArg"),"targetSearchType");
    getActorScriptMethod = findMethodInChain(actorClass,"get_ScriptCom",0);
    getRunningAoeArgsMethod = findMethodInChain(findClass("KF","KFScriptComponent"),"GetRunningAoeArgs",0);
    dashActionClass = findClass("KF","DashAction");
    gameInputFrameField = findFieldInChain(vkeySendCenterClass,"frameIndex");
    f.clipPlayableData = offset(clipDataClass,"playableData");
    void *playableDataClass=findClass("KF","MotionClipData.KFActorPlayableData");
    f.clipRuntimeMoveSpeed=playableDataClass ?
        offset(playableDataClass,"moveLengthPerSeconds") : 0x28;
    f.clipRuntimeStateDuration=playableDataClass ?
        offset(playableDataClass,"stateDuration") : 0x18;
    f.clipDistanceWarping=offset(clipDataClass,"distanceWarpingData");
    void *warpClass=findClass("KF","DistanceWarpingData");
    f.warpRootCurves=offset(warpClass,"rootCurves");
    f.clipWarpIsValid=warpClass ? offset(warpClass,"isVaild") : 0x10;
    f.clipWarpTimeLength=warpClass ? offset(warpClass,"timeLength") : 0x18;
    f.clipWarpRootDistance=warpClass ? offset(warpClass,"rootDistance") : 0x20;
    f.clipWarpMoveDir=warpClass ? offset(warpClass,"moveDir") : 0x28;
    f.clipWarpAccLinearDist=warpClass ? offset(warpClass,"accLinearDist") : 0x58;
    f.attackSweeping = offset(findClass("KF","AnimationAttackColliderData"),"isSweepingAttack");
    f.actionSkill = offset(dynamicActionClass,"<CurrentSkillModel>k__BackingField");
    f.actionId = offset(dynamicActionClass,"<actionID>k__BackingField");
    f.actionActive = offset(dynamicActionClass,"m_activeFlag");
    f.actionActiveFrame = offset(dynamicActionClass,"m_activeFrame");
    f.skillStart = offset(skillModelClass,"<lastStartTime>k__BackingField");
    colliderIntersectMethod = findMethodInChain(findClass("Morefun.LockStep", "LPhysicsSystem"),
                                               "ColliderIntersectCollider",9);
    introSkipLog((L"ESP combat API: attack_component=" + std::to_wstring(offActorAttackCom && offAttackIsHitTesting) +
        L" attack_info=" + std::to_wstring(offAttackInfo && offAttackSkillConfig && offAttackColliderData) +
        L" active_colliders=" + std::to_wstring(offColliderAttackList && offLColliderActive && offLColliderPosition && f.rotation && offLColliderShape && offLColliderScale) +
        L" hurt_colliders=" + std::to_wstring(offColliderHurtList != 0) +
        L" aims=" + std::to_wstring(offAttackAims != 0) +
        L" config_pose=" + std::to_wstring(f.dataPosition && f.dataRotation && f.rootRotation && f.frameColliders) +
        L" timeline=" + std::to_wstring(f.motionTimeline && f.timelineClip && f.timelineFrame && f.clipAttacks) +
        L" shape_intersect=" + std::to_wstring(colliderIntersectMethod != nullptr) +
        L" current_collider_config=" + std::to_wstring(getCurrentAttackCollidersMethod && getCurrentHurtCollidersMethod) +
        L" skill_objects=" + std::to_wstring(f.actorOwnership && f.ownershipRoot && f.attackCollision &&
            f.modelBornInfo && f.bornSourceModel && f.itemBornSkill && f.groupDefaultSkill) +
        L" action_cancel_gate="+std::to_wstring(canCancelLocalKeyMethod && freeRunActionClass)+
        L" protection_state="+std::to_wstring(getLocalInvincibleMethod && getLocalHurtEnabledMethod)+
        L" collider_scale=" + std::to_wstring(getAttackColliderScaleMethod && getBodyColliderScaleMethod) +
        L" sector_angle=degrees remaining_time=unconfirmed").c_str());
    for (int i : {0,1,2,4,5,6,8})
    {
        const ShapeFields &s=f.shapes[i];
        const bool ready = i==0 ? s.half && s.margin : i==6 ? s.half && s.innerHalf :
            i==8 ? s.radius && s.start && s.end : i==5 ? s.radius && s.innerRadius && s.height && s.angle :
            i==1 ? s.radius!=0 : s.radius && s.height;
        if (!ready) introSkipLog((L"ESP combat: shape fields missing type="+std::to_wstring(i)).c_str());
    }
}

V3 combatVector(FVector3 p)
{ return {fixScalar(p.x),fixScalar(p.y),fixScalar(p.z)}; }

bool combatRotation(FQuaternion raw, Q4 &q)
{
    q={fixScalar(raw.x),fixScalar(raw.y),fixScalar(raw.z),fixScalar(raw.w)};
    const float norm=q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w;
    if (!std::isfinite(norm) || norm<.5f || norm>1.5f) return false;
    const float n=1.f/std::sqrt(norm);
    q={q.x*n,q.y*n,q.z*n,q.w*n};
    return true;
}

bool combatRoot(void *actor, V3 &position, Q4 &rotation)
{
    if (!actor || !offActorTransform || !offTransformPosition || !combatFields.rootRotation) return false;
    void *transform=readAt<void *>(actor,offActorTransform);
    if (!transform) return false;
    position=combatVector(readAt<FVector3>(transform,offTransformPosition));
    return esp_geometry::finite(position) &&
        combatRotation(readAt<FQuaternion>(transform,combatFields.rootRotation),rotation);
}

bool readCombatShape(void *native, esp_geometry::Shape &out)
{
    if (!native || !combatFields.shapeType) return false;
    out.type=readAt<int>(native,combatFields.shapeType);
    if (out.type<0 || out.type>=9) return false;
    const ShapeFields &s=combatFields.shapes[out.type];
    auto scalar=[&](size_t field) { return fixScalar(readAt<int64_t>(native,field)); };
    auto vector=[&](size_t field) { return combatVector(readAt<FVector3>(native,field)); };
    bool ready=true;
    switch (out.type)
    {
    case 0:
        ready=s.half && s.margin;
        if (ready) { const float margin=scalar(s.margin); out.half=vector(s.half)+V3{margin,margin,margin}; }
        break;
    case 1: ready=s.radius!=0; if (ready) out.radius=scalar(s.radius); break;
    case 2: case 4:
        ready=s.radius && s.height;
        if (ready) { out.radius=scalar(s.radius); out.height=scalar(s.height); }
        break;
    case 5:
        ready=s.radius && s.innerRadius && s.height && s.angle;
        if (ready)
        {
            out.radius=scalar(s.radius); out.innerRadius=scalar(s.innerRadius);
            out.height=scalar(s.height); out.angleDegrees=scalar(s.angle);
            ready=out.angleDegrees>0 && out.angleDegrees<=360 && out.innerRadius<=out.radius;
        }
        break;
    case 6:
        ready=s.half && s.innerHalf;
        if (ready) { out.half=vector(s.half); out.innerHalf=vector(s.innerHalf); }
        break;
    case 8:
        ready=s.radius && s.start && s.end;
        if (ready) { out.radius=scalar(s.radius); out.start=vector(s.start); out.end=vector(s.end); }
        break;
    default: ready=false; break;
    }
    const float bound=esp_geometry::boundRadius(out);
    ready=ready && esp_geometry::finite(out.position) && esp_geometry::finite(out.half) &&
        esp_geometry::finite(out.innerHalf) && esp_geometry::finite(out.start) && esp_geometry::finite(out.end) &&
        out.half.x>=0 && out.half.y>=0 && out.half.z>=0 && out.radius>=0 && out.height>=0 &&
        out.innerRadius>=0 && out.scale>0 && std::isfinite(bound) && bound>0 && bound<1000;
    if (!ready && !(invalidShapeLogged & (1u<<out.type)))
    {
        invalidShapeLogged|=1u<<out.type;
        introSkipLog((L"ESP combat: incomplete/unsupported shape type="+std::to_wstring(out.type)+
                      L"; drawing and escape query skipped").c_str());
    }
    return ready;
}

bool readCombatColliders(void *actor, bool hurt, std::vector<CombatCollider> &out, int &activeCount)
{
    activeCount=0;
    const size_t listField=hurt ? offColliderHurtList : offColliderAttackList;
    if (!actor || !offActorColliderCom || !listField || !offLColliderPosition || !combatFields.rotation ||
        !offLColliderShape || !offLColliderScale || !offLColliderActive) return false;
    void *component=readAt<void *>(actor,offActorColliderCom);
    if (!component) return false;
    void *list=readAt<void *>(component,listField);
    if (!list) return true;
    const int count=readAt<int>(list,0x18);
    void *items=readAt<void *>(list,0x10);
    if (count<0 || count>64 || (count>0 && !items)) return false;
    bool complete=true;
    for (int i=0;i<count;++i)
    {
        void *collider=readAt<void *>(items,0x20+static_cast<size_t>(i)*sizeof(void *));
        if (!collider || !readAt<uint8_t>(collider,offLColliderActive)) continue;
        ++activeCount;
        if (out.size()>=8) { complete=false; continue; }
        CombatCollider c;
        c.runtimeKey=reinterpret_cast<uintptr_t>(collider);
        c.position=readAt<FVector3>(collider,offLColliderPosition);
        c.rotation=readAt<FQuaternion>(collider,combatFields.rotation);
        c.scale=readAt<int64_t>(collider,offLColliderScale);
        c.nativeShape=readAt<void *>(collider,offLColliderShape);
        c.shape.position=combatVector(c.position);
        c.shape.scale=fixScalar(c.scale);
        if (!combatRotation(c.rotation,c.shape.rotation) || !readCombatShape(c.nativeShape,c.shape))
        { complete=false; continue; }
        out.push_back(c);
    }
    return complete;
}

bool readConfigColliders(void *actor, void *frameData, bool hurt, std::vector<CombatCollider> &out)
{
    const CombatFields &f=combatFields;
    if (!frameData || !f.frameColliders || !f.dataPosition || !f.dataRotation || !f.dataShape) return false;
    V3 root;
    Q4 rotation;
    void *model=getActorModel(actor);
    if (!model || !combatRoot(actor,root,rotation)) return false;
    void *scaleValue=invokeObject(hurt ? getBodyColliderScaleMethod : getAttackColliderScaleMethod,model);
    void *scaleData=scaleValue ? objectUnbox(scaleValue) : nullptr;
    if (!scaleData) return false;
    const int64_t scale=readAt<int64_t>(scaleData,0);
    const float worldScale=fixScalar(scale);
    if (!std::isfinite(worldScale) || worldScale<=0) return false;
    void *list=readAt<void *>(frameData,f.frameColliders);
    if (!list) return true;
    const int count=readAt<int>(list,0x18);
    void *items=readAt<void *>(list,0x10);
    if (count<0 || count>64 || (count>0 && !items)) return false;
    const size_t limit=hurt ? 64 : 8;
    bool complete=static_cast<size_t>(count)<=limit;
    auto fixed=[](float value) { return static_cast<int64_t>(std::llround(static_cast<double>(value)*4294967296.0)); };
    for (int i=0;i<count && out.size()<limit;++i)
    {
        void *data=readAt<void *>(items,0x20+static_cast<size_t>(i)*sizeof(void *));
        if (!data) { complete=false; continue; }
        CombatCollider c;
        c.runtimeKey=reinterpret_cast<uintptr_t>(data);
        Q4 localRotation;
        const V3 localPosition=combatVector(readAt<FVector3>(data,f.dataPosition));
        if (!esp_geometry::finite(localPosition) ||
            !combatRotation(readAt<FQuaternion>(data,f.dataRotation),localRotation))
        { complete=false; continue; }

        c.shape.position=root+esp_geometry::rotate(rotation,localPosition)*worldScale;
        c.shape.rotation=esp_geometry::multiply(rotation,localRotation);
        c.shape.scale=worldScale;
        c.scale=scale;
        c.position={fixed(c.shape.position.x),fixed(c.shape.position.y),fixed(c.shape.position.z)};
        const Q4 q=c.shape.rotation;
        c.rotation={fixed(q.x),fixed(q.y),fixed(q.z),fixed(q.w)};
        c.nativeShape=readAt<void *>(data,f.dataShape);
        if (!readCombatShape(c.nativeShape,c.shape)) { complete=false; continue; }
        out.push_back(c);
    }
    return complete;
}

void *nextAttackFrame(void *clip, int currentFrame, bool halfFrame, int &nextTick)
{
    nextTick=-1;
    if (!clip || !combatFields.clipAttacks || !combatFields.frameColliders || currentFrame<0 || currentFrame>100000) return nullptr;
    void *dictionary=readAt<void *>(clip,combatFields.clipAttacks);
    if (!dictionary) return nullptr;
    const int count=readAt<int>(dictionary,0x20);
    void *entries=readAt<void *>(dictionary,0x18);
    if (count<=0 || count>2048 || !entries || readAt<int>(entries,0x18)<count) return nullptr;
    int nearest=0x7fffffff;
    void *result=nullptr;
    for (int i=0;i<count;++i)
    {
        const size_t offset=0x20+static_cast<size_t>(i)*0x18;
        if (readAt<int>(entries,offset)<0) continue;
        const int key=readAt<int>(entries,offset+8);

        const int frame=key<0 ? ~key : key;
        if (frame<0 || frame>100000) continue;
        const int tick=frame*2+(key<0 ? 1 : 0);
        if (tick<currentFrame*2+(halfFrame ? 1 : 0) || tick>=nearest) continue;
        void *data=readAt<void *>(entries,offset+0x10);
        void *list=data ? readAt<void *>(data,combatFields.frameColliders) : nullptr;
        const int colliders=list ? readAt<int>(list,0x18) : 0;
        if (colliders<=0 || colliders>64) continue;
        nearest=tick;
        nextTick=tick;
        result=data;
    }
    return result;
}

ClipAttackWindowCache readClipAttackWindows(void *clip)
{
    ClipAttackWindowCache result;
    if (!clip || !combatFields.clipAttacks || !combatFields.frameColliders)
        return result;
    const uintptr_t key=reinterpret_cast<uintptr_t>(clip);
    auto cached=clipAttackWindows.find(key);
    if (cached!=clipAttackWindows.end())
        return cached->second;

    void *dictionary=readAt<void *>(clip,combatFields.clipAttacks);
    if (!dictionary)
    {
        clipAttackWindows[key]=result;
        return result;
    }
    const int count=readAt<int>(dictionary,0x20);
    void *entries=readAt<void *>(dictionary,0x18);
    if (count<=0 || count>2048 || !entries || readAt<int>(entries,0x18)<count)
    {
        clipAttackWindows[key]=result;
        return result;
    }

    result.frames.reserve(static_cast<size_t>(count));
    for (int i=0;i<count;++i)
    {
        const size_t offset=0x20+static_cast<size_t>(i)*0x18;
        if (readAt<int>(entries,offset)<0)
            continue;
        const int entryKey=readAt<int>(entries,offset+8);
        const int frame=entryKey<0 ? ~entryKey : entryKey;
        if (frame<0 || frame>100000)
            continue;
        const int tick=frame*2+(entryKey<0 ? 1 : 0);
        void *data=readAt<void *>(entries,offset+0x10);
        if (!data) continue;
        void *list=data ? readAt<void *>(data,combatFields.frameColliders) : nullptr;
        const int colliders=list ? readAt<int>(list,0x18) : 0;
        if (colliders<0 || colliders>64)
            continue;
        const bool sweeping=combatFields.attackSweeping &&
            readAt<uint8_t>(data,combatFields.attackSweeping)!=0;
        result.frames.push_back({tick,reinterpret_cast<uintptr_t>(data),colliders>0,sweeping});
    }
    std::sort(result.frames.begin(),result.frames.end(),
              [](const auto &a,const auto &b) { return a.tick<b.tick; });
    const int frameCount=combatFields.clipFrameCount ? readAt<int>(clip,combatFields.clipFrameCount) : 0;
    result.windows=esp_dodge_timing::attackWindows(result.frames,
        frameCount>0 && frameCount<=100000 ? frameCount*2 : -1);
    clipAttackWindows[key]=result;
    return result;
}

static const wchar_t *combatPhaseName(AttackPhase phase)
{
    switch (phase)
    {
    case AttackPhase::Idle: return L"空闲";
    case AttackPhase::Windup: return L"前摇";
    case AttackPhase::Active: return L"判定中";
    case AttackPhase::Recovery: return L"收招";
    default: return L"未知";
    }
}

void flushCombatLogs(bool force=false)
{
    const ULONGLONG now=GetTickCount64();
    if (combatLogBuffer.empty() || (!force && now-combatLogTick<250 && combatLogBuffer.size()<32768)) return;
    WriteAutoCombatLog(combatLogBuffer);
    combatLogBuffer.clear();
    combatLogTick=now;
}

CombatSource readCombatSource(void *actor)
{
    const auto &f=combatFields;
    void *model=getActorModel(actor);
    void *born=model && f.modelBornInfo ? readAt<void *>(model,f.modelBornInfo) : nullptr;
    void *sourceModel=born && f.bornSourceModel ? readAt<void *>(born,f.bornSourceModel) : nullptr;
    void *caster=sourceModel && offActorModelActor ? readAt<void *>(sourceModel,offActorModelActor) : nullptr;
    void *ownership=f.actorOwnership ? readAt<void *>(actor,f.actorOwnership) : nullptr;
    void *parent=ownership && f.ownershipParent ? readAt<void *>(ownership,f.ownershipParent) : nullptr;
    void *root=ownership && f.ownershipRoot ? readAt<void *>(ownership,f.ownershipRoot) : nullptr;
    if (!caster || caster==actor) caster=parent && parent!=actor ? parent : root;
    if (!caster) caster=actor;
    return {caster,root ? root : caster};
}

void sampleAttackColliderMotion(CombatSample &sample)
{
    auto &history=combatHistory[sample.actor];
    const auto clip=reinterpret_cast<uintptr_t>(sample.clip);
    const bool looping=sample.clip && combatFields.clipLoop && readAt<uint8_t>(sample.clip,combatFields.clipLoop)!=0;
    if (history.colliderMotionClip!=clip || (!looping && history.colliderMotionPlayback!=sample.playback))
    {
        history.colliderMotions.clear();
        history.colliderMotionClip=clip;
        history.colliderMotionPlayback=sample.playback;
    }
    history.colliderMotionPlayback=sample.playback;
    int64_t frame=0;
    if (nativeInputFrameField) fieldStaticGetValue(nativeInputFrameField,&frame);
    const float sampleInterval=std::max(fixScalar(frame)*1000.0f,sample.animationMsPerTick);
    if (!(sampleInterval>0)) return;

    const bool upcoming=sample.fromTimeline && sample.predictionComplete &&
        sample.predictionLeadMs>=0 && sample.predictionLeadMs<=sampleInterval+.001f;
    auto *colliders=sample.activeNow && !sample.active.empty() ? &sample.active :
        ((sample.activeNow && sample.currentPrediction) || upcoming) ? &sample.predicted : nullptr;
    if (!colliders) return;
    void *clock=combatFields.actorClock ? readAt<void *>(sample.actor,combatFields.actorClock) : nullptr;
    sample.motionUsesSimulationClock=clock && combatFields.clockTime;
    const int64_t logicalTime=sample.motionUsesSimulationClock ? readAt<int64_t>(clock,combatFields.clockTime) : sample.animationTick;
    std::vector<TrackedColliderMotion> next;
    for (size_t i=0;i<colliders->size();++i)
    {
        auto &collider=(*colliders)[i];
        TrackedColliderMotion tracked;
        tracked.runtimeKey=collider.runtimeKey;
        tracked.shapeKey=reinterpret_cast<uintptr_t>(collider.nativeShape);
        tracked.geometry=collider.shape;
        if (i<history.colliderMotions.size())
        {
            const auto &previous=history.colliderMotions[i];
            if (esp_geometry::sameGeometry(previous.geometry,tracked.geometry))
                tracked.motion=previous.motion;
        }
        tracked.motion.sample(collider.shape.position,collider.shape.rotation,sample.position,
            sample.sampleClockMs,sampleInterval,logicalTime);
        collider.motion=tracked.motion;
        collider.motionKnown=tracked.motion.known(sample.sampleClockMs);
        next.push_back(tracked);
    }
    history.colliderMotions=std::move(next);
}

void sampleVariableMotion(CombatSample &sample,void *motion,void *move)
{
    const auto &f=combatFields;
    void *active=move && variableMoveActiveMethod ? invokeObject(variableMoveActiveMethod,move) : nullptr;
    sample.variableMoveActive=active && readAt<uint8_t>(objectUnbox(active),0)!=0;
    if (!sample.variableMoveActive) return;
    void *frame=variableMoveFrameMethod ? invokeObject(variableMoveFrameMethod,move) : nullptr;
    sample.variableMoveFrame=frame ? readAt<int>(objectUnbox(frame),0) : -1;
    if (motion && f.runtimeVariableDirs && f.runtimeVariableSpeeds && f.runtimeVariableFps &&
        f.runtimeVariableStart && f.runtimeVariableIndex && f.motionPlayedTime && f.motionDeltaTime && f.movePositionTick)
    {
        void *directions=readAt<void *>(move,f.runtimeVariableDirs);
        void *speeds=readAt<void *>(move,f.runtimeVariableSpeeds);
        const uintptr_t count=directions && speeds ? std::min(readAt<uintptr_t>(directions,0x18),readAt<uintptr_t>(speeds,0x18)) : 0;
        const int fps=readAt<int>(move,f.runtimeVariableFps);
        int logicFps=0;
        int64_t inputFrame=0;
        if (nativeLogicFpsField) fieldStaticGetValue(nativeLogicFpsField,&logicFps);
        if (nativeInputFrameField) fieldStaticGetValue(nativeInputFrameField,&inputFrame);
        const int64_t delta=readAt<int64_t>(motion,f.motionDeltaTime);
        const int applied=readAt<int>(move,f.runtimeVariableIndex);
        const bool position=readAt<uint8_t>(move,f.movePositionTick)!=0;
        V3 root;
        if (count>0 && count<=100000 && fps>0 && fps<=1000 && logicFps>0 && inputFrame>0 && delta>0 &&
            (!position || (applied>=-1 && applied<static_cast<int>(count))) &&
            combatRoot(sample.actor,root,sample.variableBasis))
        {
            auto &plan=sample.variableMotion;
            plan.count=static_cast<int>(count); plan.appliedIndex=applied; plan.position=position;
            plan.blend=fps/logicFps;
            plan.phase=static_cast<double>(readAt<int64_t>(motion,f.motionPlayedTime)-
                readAt<int64_t>(move,f.runtimeVariableStart))/4294967296.0*fps;
            plan.framesPerMs=static_cast<double>(delta)/inputFrame*fps/1000.0;
            if (plan.phase>=0 && plan.phase<=100000 && plan.frameAt(0)==sample.variableMoveFrame)
            { sample.variableDirections=directions; sample.variableSpeeds=speeds; }
        }
    }
    if (sample.variableDirections && !sample.variableMotion.position)
    {
        const auto direction=[&](int i) { return combatVector(readAt<FVector3>(sample.variableDirections,0x20+i*sizeof(FVector3))); };
        const auto speed=[&](int i) { return fixScalar(readAt<int64_t>(sample.variableSpeeds,0x20+i*sizeof(int64_t))); };
        sample.nativeVelocity=esp_geometry::rotate(sample.variableBasis,
            sample.variableMotion.velocityAt(sample.variableMoveFrame,direction,speed));
        sample.nativeVelocityKnown=true;
    }
    else if (f.movePositionTick && !readAt<uint8_t>(move,f.movePositionTick) && sample.variableMoveFrame>=0 && variableMoveSpeedMethod)
    {
        void *args[]={&sample.variableMoveFrame};
        void *exception=nullptr;
        void *speed=runtimeInvoke(variableMoveSpeedMethod,move,args,&exception);
        if (speed && !exception)
        {
            sample.nativeVelocity=combatVector(readAt<FVector3>(objectUnbox(speed),0));
            sample.nativeVelocityKnown=esp_geometry::finite(sample.nativeVelocity);
        }
    }
}

CombatSample sampleCombat(void *actor, void *localPlayer, V3 position, void *sourceActor=nullptr,
                          void *teamActor=nullptr)
{
    CombatSample sample;
    sample.actor=actor;
    sample.sourceActor=sourceActor ? sourceActor : actor;
    sample.teamActor=teamActor ? teamActor : sample.sourceActor;
    sample.skillObject=sourceActor!=nullptr;
    sample.position=position;
    sample.attack=getActorAttackSnapshot(actor,localPlayer,sourceActor,teamActor);
    int activeCount=0;
    sample.complete=readCombatColliders(actor,false,sample.active,activeCount);
    sample.listKnown=sample.complete;
    void *attackComponent=offActorAttackCom ? readAt<void *>(actor,offActorAttackCom) : nullptr;
    const bool hitKnown=attackComponent && offAttackIsHitTesting;
    const bool hitTesting=hitKnown && readAt<uint8_t>(attackComponent,offAttackIsHitTesting)!=0;
    sample.activeNow=hitTesting || activeCount>0 || (sample.skillObject && attackComponent &&
        combatFields.attackCollision && readAt<uint8_t>(attackComponent,combatFields.attackCollision)!=0);

    const CombatFields &f=combatFields;
    void *model=getActorModel(actor);
    sample.actorSubtype=model && offActorModelSubType ? readAt<int>(model,offActorModelSubType) : 0;
    void *casterModel=sample.skillObject ? getActorModel(sample.sourceActor) : nullptr;
    sample.attack.assistOrigin=sample.actorSubtype==103 || (casterModel && offActorModelSubType &&
        readAt<int>(casterModel,offActorModelSubType)==103);
    sample.attack.nativeLive=sample.activeNow;
    if (sample.skillObject && model && combatItemModelClass && f.itemBornSkill &&
        isAssignableTo(readAt<void *>(model,0),combatItemModelClass))
    {
        void *group=readAt<void *>(model,f.itemBornSkill);
        void *origin=group && f.groupDefaultSkill ? readAt<void *>(group,f.groupDefaultSkill) : nullptr;
        if (origin)
        {
            if (offSkillGroupId) sample.attack.skillId=readAt<int>(origin,offSkillGroupId);
            if (offSkillGroupConfigSkillType) sample.attack.skillType=readAt<int>(group,offSkillGroupConfigSkillType);
            if (offSkillGroupConfigActionId) sample.attack.actionId=readAt<int>(group,offSkillGroupConfigActionId);
        }
    }
    void *action=offActorCurrAction ? readAt<void *>(actor,offActorCurrAction) : nullptr;
    void *skill=action && f.actionSkill ? readAt<void *>(action,f.actionSkill) : nullptr;
    if (!skill && model && offModelUsingSkill) skill=readAt<void *>(model,offModelUsingSkill);
    void *config=skill && offSkillConfig ? readAt<void *>(skill,offSkillConfig) : nullptr;
    const bool usingKnown=skill && offSkillIsUsing;
    const bool usingSkill=usingKnown && readAt<uint8_t>(skill,offSkillIsUsing)!=0;
    const int type=config && offSkillType ? readAt<int>(config,offSkillType) : -1;
    const bool offensiveType=type==1 || type==2 || type==3 || type==7 || type==8 ||
        type==10 || type==15 || type==17 || type==20 || type==21 || type==22 || type==23;
    const std::wstring actionName=getActorActionName(actor);
    const bool actionAttack=actionName.find(L"攻击")!=std::wstring::npos ||
        actionName.find(L"普攻")!=std::wstring::npos || actionName.find(L"技能")!=std::wstring::npos ||
        actionName.find(L"反击")!=std::wstring::npos;
    bool attacking=(usingSkill && offensiveType) || actionAttack ||
        (sample.skillObject && isSkillAttack(sample.attack));
    if (!sample.skillObject && attacking && action && f.actionId)
    {
        const int actionId=readAt<int>(action,f.actionId);
        if (actionId>0)
        {
            const int skillId=config && offSkillGroupId ? readAt<int>(config,offSkillGroupId) : 0;
            if (skillId>0 && getSkillActionId(skill)==actionId)
            {
                if (sample.attack.skillId!=skillId) sample.attack.skillName.clear();
                sample.attack.skillId=skillId;
                sample.attack.skillType=type;
            }
            else if (sample.attack.actionId!=actionId)
            {
                sample.attack.skillId=0;
                sample.attack.skillType=type;
                sample.attack.skillName.clear();
            }
            sample.attack.actionId=actionId;
        }
    }
    void *motion=f.actorMotion ? readAt<void *>(actor,f.actorMotion) : nullptr;
    void *timeline=motion && f.motionTimeline ? readAt<void *>(motion,f.motionTimeline) : nullptr;
    void *clip=timeline && f.timelineClip ? readAt<void *>(timeline,f.timelineClip) : nullptr;
    const int currentFrame=timeline && f.timelineFrame ? readAt<int>(timeline,f.timelineFrame) : -1;
    const bool halfFrame=timeline && f.timelineHalf && readAt<uint8_t>(timeline,f.timelineHalf)!=0;
    const uint64_t playback=timeline && f.timelineSequence ? readAt<uint64_t>(timeline,f.timelineSequence) : 0;
    int futureTick=-1;
    const int animationTick=currentFrame>=0 ? currentFrame*2+(halfFrame ? 1 : 0) : -1;
    void *futureData=nextAttackFrame(clip,currentFrame,halfFrame,futureTick);
    attacking=attacking || futureData!=nullptr;
    sample.timelinePaused=timeline && f.timelinePaused && readAt<uint8_t>(timeline,f.timelinePaused)!=0;
    const int64_t skillStart=skill && f.skillStart ? readAt<int64_t>(skill,f.skillStart) : 0;
    auto &state=combatHistory[actor];
    const int instance=model && offActorModelInstanceId ? readAt<int>(model,offActorModelInstanceId) : -1;
    if (state.instanceId!=instance) { state={}; state.instanceId=instance; }
    const bool newCycle=state.action!=reinterpret_cast<uintptr_t>(action) ||
        state.clip!=reinterpret_cast<uintptr_t>(clip) || state.playback!=playback ||
        state.skillStart!=skillStart || state.actionName!=actionName ||
        (skill && state.skill && state.skill!=reinterpret_cast<uintptr_t>(skill));
    if (newCycle) state.hadActive=false;
    AttackPhase next=AttackPhase::Unknown;
    if (sample.activeNow) { next=AttackPhase::Active; state.hadActive=true; }
    else if (attacking)
        next=futureData || !state.hadActive ? AttackPhase::Windup : AttackPhase::Recovery;
    else if (hitKnown && sample.listKnown && (usingKnown || action))
        next=usingSkill && type<0 ? AttackPhase::Unknown : AttackPhase::Idle;
    const bool changed=!state.since || state.phase!=next || newCycle ||
        (next==AttackPhase::Active && state.attackId!=sample.attack.attackId);
    const ULONGLONG now=GetTickCount64();
    sample.sampleClockMs=DodgeClockMs();
    int64_t nativeTickRaw=0;
    if (nativeAnimationTickField) fieldStaticGetValue(nativeAnimationTickField,&nativeTickRaw);
    const float animationSpeed=timeline && f.timelineSpeed ?
        fixScalar(readAt<int64_t>(timeline,f.timelineSpeed)) : 0;
    const float nativeTickMs=animationSpeed>0 ? fixScalar(nativeTickRaw)*1000.0f/animationSpeed : 0;
    const bool nativeTimingKnown=std::isfinite(nativeTickMs) && nativeTickMs>0;
    const bool playbackChanged=state.clip!=reinterpret_cast<uintptr_t>(clip) || state.playback!=playback ||
        state.skillStart!=skillStart;
    if (playbackChanged) { state.lastAttackAnimationTick=-1; state.anticipatedAttackTick=-1; }
    if (playbackChanged || state.sampledAnimationTick<0 || animationTick<state.sampledAnimationTick)
    {
        state.sampledAnimationTick=animationTick;
        state.animationTickTime=sample.sampleClockMs;
        state.msPerAnimationTick=nativeTimingKnown ? nativeTickMs : 0;
        state.animationAdvances=0;
    }
    else if (animationTick>state.sampledAnimationTick)
    {
        const float elapsed=static_cast<float>(sample.sampleClockMs-state.animationTickTime);
        if (elapsed>=1 && elapsed<=1000)
        {
            const float measured=elapsed/(animationTick-state.sampledAnimationTick);
            state.msPerAnimationTick=state.animationAdvances ? state.msPerAnimationTick*.5f+measured*.5f : measured;
            ++state.animationAdvances;
        }
        else state.animationAdvances=0;
        state.sampledAnimationTick=animationTick;
        state.animationTickTime=sample.sampleClockMs;
    }
    const float animationAge=static_cast<float>(sample.sampleClockMs-state.animationTickTime);
    const bool timingKnown=nativeTimingKnown || state.animationAdvances>=2;
    state.msPerAnimationTick=esp_dodge_timing::animationTickDuration(
        nativeTimingKnown ? nativeTickMs : 0,state.msPerAnimationTick);
    if (animationAge>std::max(80.f,state.msPerAnimationTick*3)) sample.timelinePaused=true;
    if (futureTick>=animationTick && animationTick>=0 && !sample.timelinePaused)
    {
        sample.predictionTicksAway=futureTick-animationTick;
        if (timingKnown)
            sample.predictionLeadMs=std::max(0.f,sample.predictionTicksAway*state.msPerAnimationTick-animationAge);
    }
    const bool nextComboWindow=next==AttackPhase::Windup && state.lastAttackAnimationTick>=0 &&
        futureTick>state.lastAttackAnimationTick+2 && futureTick!=state.anticipatedAttackTick;
    if (!state.dodgeWindow || playbackChanged ||
        nextComboWindow ||
        (next==AttackPhase::Windup && state.phase!=AttackPhase::Windup && state.phase!=AttackPhase::Active) ||
        (next==AttackPhase::Active && state.phase!=AttackPhase::Windup && state.attackId!=sample.attack.attackId))
    {
        ++state.dodgeWindow;
        state.dodgeRequested=false;
        state.dodgeFailed=false;
        state.defenseRequested=false;
        state.dodgeAttempts=0;
        state.dodgeRetryAfter=0;
        state.anticipatedAttackTick=futureTick;
    }
    if (sample.activeNow || (futureData && futureTick==animationTick)) state.lastAttackAnimationTick=animationTick;
    sample.dodgeWindow=state.dodgeWindow;
    sample.clip=clip;
    sample.playback=playback;
    sample.animationTick=animationTick;
    sample.animationAgeMs=animationAge;
    sample.animationMsPerTick=state.msPerAnimationTick;
    sample.animationTimingKnown=!sample.timelinePaused && animationTick>=0 &&
        timingKnown && state.msPerAnimationTick>0.0f;
    sample.nativeAnimationTiming=nativeTimingKnown;
    void *move=offActorMoveCom ? readAt<void *>(actor,offActorMoveCom) : nullptr;
    sampleVariableMotion(sample,motion,move);
    void *curveActive=move && currentMoveCurveActiveMethod ? invokeObject(currentMoveCurveActiveMethod,move) : nullptr;
    if (!sample.variableMoveActive && curveActive && !readAt<uint8_t>(objectUnbox(curveActive),0) && currentMoveSpeedMethod)
    {
        void *speed=invokeObject(currentMoveSpeedMethod,move);
        if (speed)
        {
            const FVector3 value=readAt<FVector3>(objectUnbox(speed),0);
            sample.nativeVelocity=combatVector(value);
            sample.nativeVelocityKnown=esp_geometry::finite(sample.nativeVelocity);
            sample.stationaryRootKnown=value.x==0 && value.y==0 && value.z==0;
        }
    }
    if (clip && f.clipMoveSpeed)
    {
        const float moveSpeed=fixScalar(readAt<int64_t>(clip,f.clipMoveSpeed));
        if (std::isfinite(moveSpeed) && moveSpeed>0.1f && moveSpeed<5000.0f)
        {
            sample.clipMoveSpeed=moveSpeed;
            sample.clipMoveSpeedKnown=true;
        }
    }
    if (clip && f.clipStateDuration)
    {
        float duration=fixScalar(readAt<int64_t>(clip,f.clipStateDuration));
        if (std::isfinite(duration) && duration>0.0f)
        {
            if (duration<20.0f)
                duration*=1000.0f;
            if (duration<10000.0f)
            {
                sample.clipStateDurationMs=duration;
                sample.clipStateDurationKnown=true;
            }
        }
    }
    if (clip && f.clipPlayableData &&
        (f.clipRuntimeMoveSpeed || f.clipRuntimeStateDuration))
    {
        void *playable=readAt<void *>(clip,f.clipPlayableData);
        if (playable)
        {
            if (f.clipRuntimeMoveSpeed)
            {
                const float runtimeSpeed=fixScalar(
                    readAt<int64_t>(playable,f.clipRuntimeMoveSpeed));
                if (std::isfinite(runtimeSpeed) && runtimeSpeed>0.01f &&
                    runtimeSpeed<5000.0f)
                {
                    sample.clipMoveSpeed=runtimeSpeed;
                    sample.clipMoveSpeedKnown=true;
                }
            }
            if (f.clipRuntimeStateDuration)
            {
                float duration=fixScalar(
                    readAt<int64_t>(playable,f.clipRuntimeStateDuration));
                if (std::isfinite(duration) && duration>0.0f)
                {
                    if (duration<20.0f)
                        duration*=1000.0f;
                    if (duration<10000.0f)
                    {
                        sample.clipStateDurationMs=duration;
                        sample.clipStateDurationKnown=true;
                    }
                }
            }
        }
    }
    if (clip && f.clipDistanceWarping && f.clipWarpTimeLength &&
        f.clipWarpRootDistance)
    {
        void *warp=readAt<void *>(clip,f.clipDistanceWarping);
        if (warp)
        {
            const bool warpValid=!f.clipWarpIsValid ||
                readAt<uint8_t>(warp,f.clipWarpIsValid)!=0;
            const float timeLength=fixScalar(
                readAt<int64_t>(warp,f.clipWarpTimeLength));
            const float rootDistance=fixScalar(
                readAt<int64_t>(warp,f.clipWarpRootDistance));
            if (warpValid && std::isfinite(timeLength) && timeLength>0.0001f &&
                std::isfinite(rootDistance) && rootDistance>0.001f)
            {
                const float warpedSpeed=rootDistance/timeLength;
                if (std::isfinite(warpedSpeed) && warpedSpeed>0.01f &&
                    warpedSpeed<5000.0f)
                {
                    sample.clipMoveSpeed=warpedSpeed;
                    sample.clipMoveSpeedKnown=true;
                }
            }
        }
    }
    const bool skillAttackingNow=sample.attack.skillId>0 &&
        (next==AttackPhase::Windup || next==AttackPhase::Active || next==AttackPhase::Recovery);
    const bool newSkillUse=skill && (state.skillStart!=skillStart ||
        state.skill!=reinterpret_cast<uintptr_t>(skill));
    if (sample.attack.skillId!=state.skillStateId || newSkillUse)
    {
        state.skillStateId=sample.attack.skillId;
        state.skillStateLastAttacking=0;
        state.skillForwardValid=false;
        state.skillForward={};
        state.skillVelocity={};
        state.skillVelocityValid=false;
    }
    const bool velocityUpdated=state.rootVelocity.sample(position,now,state.msPerAnimationTick);
    sample.measuredVelocity=state.rootVelocity.velocity;
    sample.measuredVelocityKnown=state.rootVelocity.known(now);
    if (sample.measuredVelocityKnown && esp_geometry::length(sample.measuredVelocity)>.01f)
        sample.stationaryRootKnown=false;
    if (velocityUpdated)
    {
        state.skillVelocity=state.skillVelocity*0.6f+sample.measuredVelocity*0.4f;
        state.skillVelocityValid=esp_geometry::length(state.skillVelocity)>0.5f;
    }
    if (skillAttackingNow)
    {
        if (!state.skillForwardValid)
        {
            V3 root;
            Q4 rotation;
            if (combatRoot(actor,root,rotation))
            {
                V3 forward=esp_geometry::rotate(rotation,{0,0,1});
                forward.y=0;
                if (esp_geometry::length(forward)>0.01f)
                {
                    state.skillForward=esp_geometry::unit(forward);
                    state.skillForwardValid=true;
                }
            }
        }
        state.skillStateLastAttacking=now;
    }
    else if (state.skillStateId && state.skillStateLastAttacking &&
             now-state.skillStateLastAttacking>1200)
    {
        state.skillStateId=0;
        state.skillForwardValid=false;
        state.skillStateLastAttacking=0;
    }
    if (state.skillForwardValid && state.skillStateId==sample.attack.skillId)
    {
        sample.skillForward=state.skillForward;
        sample.skillForwardValid=true;
        sample.skillVelocity=state.skillVelocity;
        sample.skillVelocityValid=state.skillVelocityValid;
    }
    if (changed) state.since=now;
    state.phase=next;
    state.action=reinterpret_cast<uintptr_t>(action);
    state.skill=reinterpret_cast<uintptr_t>(skill);
    state.clip=reinterpret_cast<uintptr_t>(clip);
    state.playback=playback;
    state.skillStart=skillStart;
    state.attackId=sample.attack.attackId;
    state.actionName=actionName;
    sample.phase=next;
    sample.phaseSince=state.since;
    sample.inferred=next==AttackPhase::Windup || next==AttackPhase::Recovery;

    if ((menu::S.espHitboxes || menu::S.autoBackStep || menu::S.autoParry || menu::S.autoBlueTop) &&
        (next==AttackPhase::Windup || (sample.activeNow && sample.active.empty())))
    {
        void *prediction=nullptr;
        if (sample.activeNow)
        {
            void *component=offActorColliderCom ? readAt<void *>(actor,offActorColliderCom) : nullptr;
            prediction=component ? invokeObject(getCurrentAttackCollidersMethod,component) : nullptr;
            if (prediction)
            {
                sample.predictionComplete=readConfigColliders(actor,prediction,false,sample.predicted);
                sample.currentPrediction=!sample.predicted.empty();
            }
            if (!sample.currentPrediction) { sample.predicted.clear(); prediction=nullptr; }
        }
        if (!prediction && !sample.activeNow && futureData)
        {
            prediction=futureData;
            sample.fromTimeline=true;
        }
        if (!prediction && attackComponent && offAttackInfo && offAttackColliderData &&
            ((sample.activeNow && sample.attack.infoValid) ||
             (skill && sample.attack.runtimeSkillKey==reinterpret_cast<uintptr_t>(skill)) ||
             (config && sample.attack.skillConfigKey==reinterpret_cast<uintptr_t>(config))))
        {
            void *info=readAt<void *>(attackComponent,offAttackInfo);
            if (info) prediction=readAt<void *>(info,offAttackColliderData);
            sample.currentPrediction=prediction && sample.activeNow;
        }
        if (!prediction && futureData)
        {
            prediction=futureData;
            sample.fromTimeline=true;
        }
        if (prediction && sample.predicted.empty())
            sample.predictionComplete=readConfigColliders(actor,prediction,false,sample.predicted) &&
                !sample.predicted.empty();
    }
    sampleAttackColliderMotion(sample);
    if (changed)
    {

        const int phaseSkill=!sample.skillObject && config && offSkillGroupId ?
            readAt<int>(config,offSkillGroupId) : sample.attack.skillId;
        combatLogBuffer+=L"ESP attack phase actor="+getActorDisplayName(actor)+
            L" actor_ptr="+std::to_wstring(reinterpret_cast<uintptr_t>(actor))+
            L" skill_object="+std::to_wstring(sample.skillObject ? 1 : 0)+
            L" actor_subtype="+std::to_wstring(sample.actorSubtype)+
            L" source_actor="+getActorDisplayName(sample.sourceActor)+
            L" source_ptr="+std::to_wstring(reinterpret_cast<uintptr_t>(sample.sourceActor))+
            L" team_owner_ptr="+std::to_wstring(reinterpret_cast<uintptr_t>(sample.teamActor))+
            L" assist_origin="+std::to_wstring(isAssistAttack(sample.attack))+
            L" skill="+std::to_wstring(phaseSkill)+
            L" skill_type="+std::to_wstring(sample.attack.skillType)+
            L" skill_defense_eligible="+std::to_wstring(isSkillAttack(sample.attack) ? 1 : 0)+
            L" action_id="+std::to_wstring(sample.attack.actionId)+
            L" attack_id="+std::to_wstring(sample.attack.attackId)+
            L" attack_type="+std::to_wstring(sample.attack.attackType)+L" tick="+std::to_wstring(now)+
            L" phase="+combatPhaseName(next)+L" hit_testing="+std::to_wstring(hitTesting)+
            L" aims_local="+std::to_wstring(sample.attack.aimsLocal)+
            L" active_colliders="+std::to_wstring(activeCount)+L" range="+
            std::to_wstring(sample.attack.activeRange>=0 ? sample.attack.activeRange : sample.attack.configRange)+
            L" source="+(sample.activeNow ? L"live" : futureData ? L"timeline_config/inferred" : L"state/inferred")+
            L" prediction_colliders="+std::to_wstring(sample.predicted.size())+
            L" prediction_complete="+std::to_wstring(sample.predictionComplete)+
            L" active_complete="+std::to_wstring(sample.complete)+
            L" current_prediction="+std::to_wstring(sample.currentPrediction)+
            L" prediction_lead_ms="+std::to_wstring(sample.predictionLeadMs)+
            L" animation_tick="+std::to_wstring(sample.animationTick)+
            L" ms_per_tick="+std::to_wstring(sample.animationMsPerTick)+
            L" animation_timing_source="+(sample.nativeAnimationTiming ? L"native_frame_rate" : L"observed_animation_ticks")+
            L" dodge_window="+std::to_wstring(sample.dodgeWindow)+
            L" geometry_complete="+std::to_wstring(sample.complete);
        const auto &shapes=sample.active.empty() ? sample.predicted : sample.active;
        if (!shapes.empty())
        {
            const auto &shape=shapes.front().shape;
            const V3 center=esp_geometry::boundCenter(shape);
            combatLogBuffer+=L" shape_type="+std::to_wstring(shape.type)+
                L" shape_x="+std::to_wstring(center.x)+L" shape_y="+std::to_wstring(center.y)+
                L" shape_z="+std::to_wstring(center.z)+L" shape_bound="+std::to_wstring(esp_geometry::boundRadius(shape))+
                L" shape_half_x="+std::to_wstring(shape.half.x)+L" shape_half_z="+std::to_wstring(shape.half.z);
        }
        combatLogBuffer+=L"\r\n";
        flushCombatLogs();
    }
    return sample;
}

void appendCombatShapes(EspFrame &frame, void *camera, const CombatSample &sample)
{
    if (!menu::S.espHitboxes) return;
    float sx=0,sy=0;
    if (!project(camera,sample.position.x,sample.position.y,sample.position.z,sx,sy) ||
        sx<-.25f || sx>1.25f || sy<-.25f || sy>1.25f) return;
    const bool predicted=sample.active.empty();
    const auto &colliders=predicted ? sample.predicted : sample.active;
    if (colliders.empty()) return;
    const bool currentPrediction=sample.fromTimeline || sample.currentPrediction;
    const ImU32 color=predicted ? (currentPrediction ? IM_COL32(105,165,220,125) : IM_COL32(155,160,175,100)) :
        IM_COL32(255,92,48,225);
    constexpr size_t maxFrameLines=512;
    for (const CombatCollider &collider : colliders)
    {
        const auto lines=esp_geometry::wireframe(collider.shape);
        if (frame.shapeLineWork+lines.size()>maxFrameLines) break;
        frame.shapeLineWork+=lines.size();

        struct Point { V3 world; float x,y; bool valid; };
        std::vector<Point> points;
        points.reserve(lines.size());
        auto screen=[&](V3 p) -> Point {
            for (const Point &point : points)
                if (point.world.x==p.x && point.world.y==p.y && point.world.z==p.z) return point;
            Point result{p,0,0,false};
            result.valid=project(camera,p.x,p.y,p.z,result.x,result.y);
            points.push_back(result);
            return result;
        };
        for (const auto &line : lines)
        {
            const Point a=screen(line.a), b=screen(line.b);
            if (!a.valid || !b.valid) continue;
            if (std::max(a.x,b.x)<0 || std::min(a.x,b.x)>1 || std::max(a.y,b.y)<0 || std::min(a.y,b.y)>1) continue;
            frame.shapeSegments.push_back({a.x,a.y,b.x,b.y,color});
        }
    }
    if (predicted)
        frame.texts.push_back({sx,sy+.015f,sample.fromTimeline ? L"预测 / 动画配置" :
                               sample.currentPrediction ? L"预测 / 当前攻击配置" : L"历史参考 / 最近攻击配置",
                               RGB(125,175,220),2,.72f});
}

Overlap combatOverlap(const CombatCollider &attack, const CombatCollider &hurt, V3 offset,
                      int &budget, bool &approximate)
{
    const float radius=esp_geometry::boundRadius(attack.shape)+esp_geometry::boundRadius(hurt.shape);
    const V3 delta=esp_geometry::boundCenter(attack.shape)-(esp_geometry::boundCenter(hurt.shape)+offset);
    if (esp_geometry::dot(delta,delta)>(radius+.002f)*(radius+.002f)) return Overlap::Clear;
    if (!colliderIntersectMethod || intersectionFailed)
    {
        approximate=true;
        return Overlap::Hit;
    }
    if (budget--<=0) return Overlap::Unknown;
    FVector3 shifted=hurt.position;
    shifted.x+=static_cast<int64_t>(std::llround(static_cast<double>(offset.x)*4294967296.0));
    shifted.y+=static_cast<int64_t>(std::llround(static_cast<double>(offset.y)*4294967296.0));
    shifted.z+=static_cast<int64_t>(std::llround(static_cast<double>(offset.z)*4294967296.0));
    FVector3 hitPoint{};
    void *args[]={const_cast<FVector3 *>(&attack.position),const_cast<FQuaternion *>(&attack.rotation),
        attack.nativeShape,const_cast<int64_t *>(&attack.scale),&shifted,
        const_cast<FQuaternion *>(&hurt.rotation),hurt.nativeShape,const_cast<int64_t *>(&hurt.scale),&hitPoint};
    void *exception=nullptr;
    void *result=runtimeInvoke(colliderIntersectMethod,nullptr,args,&exception);
    if (exception || !result)
    {
        intersectionFailed=true;
        approximate=true;
        introSkipLog(L"ESP combat: ColliderIntersectCollider unavailable; using conservative bounds (approximate)");
        return Overlap::Hit;
    }
    void *value=objectUnbox(result);
    return value ? (readAt<uint8_t>(value,0) ? Overlap::Hit : Overlap::Clear) : Overlap::Unknown;
}

Overlap overlapsAttacks(const std::vector<CombatSample> &enemies, const std::vector<CombatCollider> &hurt,
                       V3 offset, int &budget, bool &approximate)
{
    for (const CombatSample &enemy : enemies)
    {
        if (!enemy.activeNow) continue;
        const auto &colliders = !enemy.active.empty() ? enemy.active :
            ((enemy.currentPrediction || enemy.predictionComplete) ? enemy.predicted : enemy.active);
        for (const CombatCollider &attack : colliders)
            for (const CombatCollider &body : hurt)
            {
                const Overlap overlap=combatOverlap(attack,body,offset,budget,approximate);
                if (overlap!=Overlap::Clear) return overlap;
            }
    }
    return Overlap::Clear;
}

void appendEscape(EspFrame &frame, void *camera, void *localPlayer,
                  const std::vector<CombatSample> &enemies, bool complete)
{
    if (!menu::S.espEscape) { escapeResult={}; return; }
    bool active=false, recordedThreat=false;
    V3 away{};
    V3 position;
    Q4 rotation;
    const bool orientationKnown=combatRoot(localPlayer,position,rotation);
    if (!orientationKnown && !getActorWorldPosition(localPlayer,position)) { escapeResult={}; return; }
    complete=complete && orientationKnown;
    for (const CombatSample &enemy : enemies)
    {
        if (!enemy.activeNow) continue;
        active=true;
        recordedThreat=recordedThreat || enemy.attack.aimsLocal || enemy.attack.hurtLocal;
        const bool hasGeometry=!enemy.active.empty() ||
            ((enemy.currentPrediction || enemy.predictionComplete) && !enemy.predicted.empty());
        complete=complete && enemy.complete && hasGeometry;
        V3 delta=position-enemy.position;
        delta.y=0;
        const float distance=esp_geometry::length(delta);
        if (distance>.01f) away=away+delta*(1.f/(distance*distance));
    }
    if (!active) { escapeResult={}; return; }
    std::vector<CombatCollider> hurt;
    int hurtCount=0;
    complete=readCombatColliders(localPlayer,true,hurt,hurtCount) && complete && !hurt.empty();
    int budget=256;
    bool approximate=!colliderIntersectMethod || intersectionFailed;
    const Overlap overlap=hurt.empty() ? Overlap::Unknown : overlapsAttacks(enemies,hurt,{},budget,approximate);
    const bool threatened=recordedThreat || overlap==Overlap::Hit;
    if (!threatened) { escapeResult={}; return; }
    float x=0,y=0;
    if (!project(camera,position.x,position.y+.1f,position.z,x,y)) { escapeResult={}; return; }
    x=std::clamp(x,.08f,.92f);
    y=std::clamp(y-.045f,.08f,.90f);
    frame.texts.push_back({x,y,approximate ? L"危险（近似）" : L"危险",RGB(255,80,55),2,.9f});
    if (!complete || overlap==Overlap::Unknown)
    {
        escapeResult={};
        frame.texts.push_back({x,y+.022f,L"碰撞数据不完整，无法确定脱离点",RGB(245,185,100),2,.78f});
        return;
    }
    V3 forward=esp_geometry::rotate(rotation,{0,0,1});
    forward.y=0;
    if (esp_geometry::length(forward)<.01f) { escapeResult={}; return; }
    forward=esp_geometry::unit(forward);
    const V3 right{forward.z,0,-forward.x};
    if (esp_geometry::length(away)<.01f) away=forward*-1.f;
    away=esp_geometry::unit(away);
    const ULONGLONG now=GetTickCount64();
    bool recalculate=escapeResult.local!=reinterpret_cast<uintptr_t>(localPlayer) || now-escapeResult.tick>=100;
    if (!recalculate && escapeResult.found)
        recalculate=overlapsAttacks(enemies,hurt,escapeResult.offset,budget,approximate)!=Overlap::Clear;
    if (recalculate)
    {
        escapeResult={};
        escapeResult.tick=now;
        escapeResult.local=reinterpret_cast<uintptr_t>(localPlayer);
        escapeResult.complete=true;
        std::vector<std::pair<float,V3>> directions;
        for (int i=0;i<16;++i)
        {
            const float angle=2*esp_geometry::pi*i/16;
            const V3 direction=forward*std::cos(angle)+right*std::sin(angle);
            directions.push_back({esp_geometry::dot(direction,away),direction});
        }
        std::stable_sort(directions.begin(),directions.end(),[](const auto &a,const auto &b){ return a.first>b.first; });
        for (float distance : {1.f,2.f,3.f,4.5f,6.f})
        {
            for (const auto &direction : directions)
            {
                const V3 offset=direction.second*distance;
                const Overlap candidate=overlapsAttacks(enemies,hurt,offset,budget,approximate);
                if (candidate==Overlap::Unknown) { escapeResult.complete=false; break; }
                if (candidate==Overlap::Clear) { escapeResult.found=true; escapeResult.offset=offset; break; }
            }
            if (escapeResult.found || !escapeResult.complete) break;
        }
        escapeResult.approximate=approximate;
    }
    if (!escapeResult.found)
    {
        frame.texts.push_back({x,y+.022f,escapeResult.complete ? L"无可用脱离点（候选范围内）" :
            L"数据不足，无法确定脱离点",RGB(245,185,100),2,.78f});
        return;
    }
    const V3 destination=position+escapeResult.offset;
    float ax=0,ay=0,bx=0,by=0;
    if (!project(camera,position.x,position.y+.1f,position.z,ax,ay) ||
        !project(camera,destination.x,destination.y+.1f,destination.z,bx,by) || bx<0 || bx>1 || by<0 || by>1)
    {
        frame.texts.push_back({x,y+.022f,L"候选脱离点在画面外",RGB(245,185,100),2,.78f});
        return;
    }
    frame.escapeArrows.push_back({ax,ay,bx,by,IM_COL32(105,235,160,240)});
    const float angle=std::atan2(esp_geometry::dot(escapeResult.offset,right),esp_geometry::dot(escapeResult.offset,forward));
    const int direction=(static_cast<int>(std::lround(angle/(esp_geometry::pi/4)))+8)%8;
    const wchar_t *names[8]={L"前",L"右前",L"右",L"右后",L"后",L"左后",L"左",L"左前"};
    wchar_t label[128];
    swprintf(label,128,L"%ls %.1fm · 脱离参考%ls",names[direction],esp_geometry::length(escapeResult.offset),
             (approximate || escapeResult.approximate) ? L"（近似）" : L"");
    frame.texts.push_back({bx,by-.025f,label,RGB(105,235,160),2,.82f});
}
