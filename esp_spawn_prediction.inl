
struct SpawnPrototype
{
    int sourceConfig=0;
    bool validated=false, sourceBeforeMove=false;
    std::vector<CombatCollider> colliders;
    std::vector<uint32_t> handles;
};
struct SpawnContact
{
    int stage=0;
    float aheadMs=0;
    uintptr_t script=0;
};
std::unordered_map<uintptr_t,SpawnPrototype> spawnPrototypes;
std::unordered_map<uintptr_t,uint64_t> spawnMissingLog;

void clearSpawnPrototypes()
{
    for (const auto &entry : spawnPrototypes)
        for (uint32_t handle : entry.second.handles) gcHandleFree(handle);
    spawnPrototypes.clear();
    spawnMissingLog.clear();
}

CombatCollider placeSpawnCollider(const CombatCollider &local,V3 root,Q4 rotation)
{
    auto collider=local;
    collider.shape.position=root+esp_geometry::rotate(rotation,local.shape.position);
    collider.shape.rotation=esp_geometry::multiply(rotation,local.shape.rotation);
    const auto fixed=[](float value) { return static_cast<int64_t>(std::llround(static_cast<double>(value)*4294967296.0)); };
    const auto p=collider.shape.position;
    const auto q=collider.shape.rotation;
    collider.position={fixed(p.x),fixed(p.y),fixed(p.z)};
    collider.rotation={fixed(q.x),fixed(q.y),fixed(q.z),fixed(q.w)};
    collider.motionKnown=false;
    return collider;
}

void rememberSpawnPrototype(const CombatSample &sample,const std::vector<CombatSample> &enemies,void *localPlayer)
{
    const auto &f=combatFields;
    if (!sample.skillObject || !sample.activeNow || !sample.sourceActor || !gcHandleNew || !gcHandleFree ||
        !f.modelBornInfo || !f.bornScript || !f.bornPosition || !f.bornInitialFrame || !createInteractClass) return;
    void *model=getActorModel(sample.actor);
    void *born=model ? readAt<void *>(model,f.modelBornInfo) : nullptr;
    void *script=born ? readAt<void *>(born,f.bornScript) : nullptr;
    if (!script || !isAssignableTo(readAt<void *>(script,0),createInteractClass) ||
        sample.animationTick!=readAt<int>(born,f.bornInitialFrame)*2) return;
    const auto *shapes=!sample.active.empty() && sample.complete ? &sample.active :
        sample.currentPrediction && sample.predictionComplete ? &sample.predicted : nullptr;
    const V3 bornPosition=combatVector(readAt<FVector3>(born,f.bornPosition));
    V3 root;
    Q4 basis;
    if (!shapes || shapes->empty() || !combatRoot(sample.actor,root,basis)) return;
    const auto key=reinterpret_cast<uintptr_t>(script);
    const int sourceConfig=getActorConfigId(sample.sourceActor);
    auto found=spawnPrototypes.find(key);
    if (found!=spawnPrototypes.end() && found->second.sourceConfig==sourceConfig && found->second.validated &&
        found->second.colliders.size()==shapes->size())
    {
        bool same=true;
        for (size_t i=0;i<shapes->size();++i)
            same=same && esp_geometry::sameGeometry(found->second.colliders[i].shape,(*shapes)[i].shape);
        if (same) return;
    }
    const auto source=std::find_if(enemies.begin(),enemies.end(),[&](const auto &entry) { return entry.actor==sample.sourceActor; });
    if (source==enemies.end()) return;
    SpawnPrototype prototype;
    prototype.sourceConfig=sourceConfig;
    const Q4 inverse{-basis.x,-basis.y,-basis.z,basis.w};
    for (const auto &shape : *shapes)
    {
        void *clone=invokeObject(findMethodInChain(readAt<void *>(shape.nativeShape,0),"Clone",0),shape.nativeShape);
        const uint32_t handle=clone ? gcHandleNew(clone,true) : 0;
        if (!handle)
        {
            for (uint32_t previous : prototype.handles) gcHandleFree(previous);
            return;
        }
        auto local=shape;
        local.nativeShape=clone;
        local.shape.position=esp_geometry::rotate(inverse,shape.shape.position-root);
        local.shape.rotation=esp_geometry::multiply(inverse,shape.shape.rotation);
        prototype.colliders.push_back(local);
        prototype.handles.push_back(handle);
    }
    V3 expected;
    Q4 expectedRotation;
    void *anchor=nullptr;
    float originError=-1;
    if (futureSpawnPose(*source,script,0,localPlayer,prototype,expected,expectedRotation,anchor))
    {

        originError=esp_geometry::length(expected-bornPosition);
        prototype.validated=originError<.05f;
        if (!prototype.validated && anchor==source->actor)
        {
            int64_t frame=0;
            if (nativeInputFrameField) fieldStaticGetValue(nativeInputFrameField,&frame);
            const float frameMs=fixScalar(frame)*1000.0f;
            V3 previousDelta{};
            bool previousKnown=false;
            if (source->variableDirections && source->variableMotion.phase>=source->variableMotion.framesPerMs*frameMs)
            {
                auto previous=source->variableMotion;
                const auto direction=[&](int i) { return combatVector(readAt<FVector3>(source->variableDirections,0x20+i*sizeof(FVector3))); };
                const auto speed=[&](int i) { return fixScalar(readAt<int64_t>(source->variableSpeeds,0x20+i*sizeof(int64_t))); };
                if (previous.position)
                    previousDelta=esp_geometry::rotate(source->variableBasis,previous.displacement(-frameMs,direction,speed));
                else
                {
                    previous.phase-=previous.framesPerMs*frameMs;
                    previousDelta=esp_geometry::rotate(source->variableBasis,previous.displacement(frameMs,direction,speed))*-1.f;
                }
                previousKnown=true;
            }
            else if (source->nativeVelocityKnown)
            { previousDelta=source->nativeVelocity*(-frameMs/1000.f); previousKnown=true; }
            if (previousKnown && esp_geometry::length(expected+previousDelta-bornPosition)<.05f)
                prototype.validated=prototype.sourceBeforeMove=true;
        }
    }
    if (found!=spawnPrototypes.end())
        for (uint32_t handle : found->second.handles) gcHandleFree(handle);
    spawnPrototypes[key]=std::move(prototype);
    combatLogBuffer+=L"ESP spawn prototype script="+std::to_wstring(key)+L" source_skill="+
        std::to_wstring(sample.attack.skillId)+L" source_config="+std::to_wstring(sourceConfig)+
        L" shapes="+std::to_wstring(shapes->size())+L" origin_validated="+std::to_wstring(spawnPrototypes[key].validated)+
        L" source_before_move="+std::to_wstring(spawnPrototypes[key].sourceBeforeMove)+
        L" origin_error_m="+std::to_wstring(originError)+
        L" offset_type="+std::to_wstring(f.createOffsetType ? readAt<int>(script,f.createOffsetType) : -1)+
        L" position_type="+std::to_wstring(f.createPositionType ? readAt<int>(script,f.createPositionType) : -1)+
        L" position_valid="+std::to_wstring(f.createPositionValid ? readAt<int>(script,f.createPositionValid) : -1)+
        L" direction_type="+std::to_wstring(f.createDirectionType ? readAt<int>(script,f.createDirectionType) : -1)+
        L" source=observed_birth_frame\r\n";
}

bool futureSpawnPose(const CombatSample &enemy,void *script,float ahead,void *localPlayer,
                     const SpawnPrototype &prototype,V3 &root,Q4 &rotation,void *&selectedAnchor)
{
    const auto &f=combatFields;
    if (!f.createOffsetType || !f.createSearch || !f.createOffset || !f.createPositionType ||
        !f.createPositionValid || !f.createDirectionType || !f.createDirection || !f.createDirectionY) return false;
    void *anchor=enemy.actor;
    if (readAt<int>(script,f.createOffsetType)==1)
    {
        void *searchArg=readAt<void *>(script,f.createSearch);
        void *engine=readStaticPointer(engineCurrentField);
        void *search=engine && f.engineSearch ? readAt<void *>(engine,f.engineSearch) : nullptr;
        if (!searchArg || !search || !spawnFindMethod || !f.searchMethod || !f.searchNested) return false;
        const int method=readAt<int>(searchArg,f.searchMethod);
        if (method==1 || method==12 || readAt<void *>(searchArg,f.searchNested)) return false;
        bool disableRandom=true;
        void *args[]={searchArg,enemy.actor,nullptr,&disableRandom};
        void *exception=nullptr;
        anchor=runtimeInvoke(spawnFindMethod,search,args,&exception);
        if (exception || !anchor) return false;
    }
    else if (readAt<int>(script,f.createOffsetType)!=0) return false;
    selectedAnchor=anchor;
    if (!combatRoot(anchor,root,rotation)) return false;
    if (anchor==localPlayer && ahead>0)
        root=root+localMovementOffset(enemy.sampleClockMs+ahead);
    else if (anchor==enemy.actor && ahead>0)
    {
        float rootAhead=ahead;
        if (prototype.sourceBeforeMove)
        {
            int64_t frame=0;
            if (nativeInputFrameField) fieldStaticGetValue(nativeInputFrameField,&frame);
            rootAhead=std::max(0.f,ahead-fixScalar(frame)*1000.f);
        }
        if (rootAhead>0)
        {
            V3 delta;
            if (variableMovementOffset(enemy,rootAhead,delta)) root=root+delta;
            else if (enemy.nativeVelocityKnown && !enemy.variableMoveActive) root=root+enemy.nativeVelocity*(rootAhead/1000.0f);
            else return false;
        }
    }
    else if (anchor!=enemy.actor && anchor!=localPlayer) return false;
    void *scaleValue=invokeObject(getBodyColliderScaleMethod,getActorModel(enemy.actor));
    if (!scaleValue) return false;
    const float scale=fixScalar(readAt<int64_t>(objectUnbox(scaleValue),0));
    const V3 offset=combatVector(readAt<FVector3>(script,f.createOffset));
    if (readAt<int>(script,f.createPositionValid)!=0) return false;
    root=root+esp_geometry::rotate(rotation,offset)*scale;
    const int heightMode=readAt<int>(script,f.createPositionType);
    if (heightMode==1)
    {
        void *move=offActorMoveCom ? readAt<void *>(enemy.actor,offActorMoveCom) : nullptr;
        void *terrain=move && f.moveTerrain ? readAt<void *>(move,f.moveTerrain) : nullptr;
        if (!terrain || !spawnTerrainYMethod) return false;
        const auto fixed=[](float value) { return static_cast<int64_t>(std::llround(static_cast<double>(value)*4294967296.0)); };
        FVector3 position{fixed(root.x),fixed(root.y),fixed(root.z)};
        int64_t y=0;
        void *args[]={&position,&y};
        void *exception=nullptr;
        void *result=runtimeInvoke(spawnTerrainYMethod,terrain,args,&exception);
        if (exception || !result || !readAt<uint8_t>(objectUnbox(result),0)) return false;
        root.y=fixScalar(y)+offset.y*scale;
    }
    else if (heightMode!=0) return false;
    if (readAt<int64_t>(script,f.createDirectionY)!=0) return false;
    const bool symmetric=std::all_of(prototype.colliders.begin(),prototype.colliders.end(),[](const auto &collider) {
        const auto &s=collider.shape;
        const auto up=esp_geometry::rotate(s.rotation,{0,1,0});
        return (s.type==1 || s.type==4) && std::abs(s.position.x)<.0001f && std::abs(s.position.z)<.0001f &&
            std::abs(up.x)<.0001f && std::abs(up.z)<.0001f;
    });
    if (!symmetric)
    {
        if (readAt<int64_t>(script,f.createDirection)!=0) return false;
        const int directionType=readAt<int>(script,f.createDirectionType);
        if (directionType==2) rotation={};
        else if (directionType!=0) return false;
    }
    return true;
}

std::vector<SpawnContact> futureSpawnContacts(const CombatSample &enemy,void *localPlayer,
                                             const std::vector<CombatCollider> &hurt,float lead,int &budget)
{
    std::vector<SpawnContact> contacts;
    const auto &f=combatFields;
    if (!enemy.clip || !enemy.animationTimingKnown || !createInteractClass || !f.clipKeys || !f.frameScripts) return contacts;
    void *keys=readAt<void *>(enemy.clip,f.clipKeys);
    void *entries=keys ? readAt<void *>(keys,0x18) : nullptr;
    const int count=keys ? readAt<int>(keys,0x20) : 0;
    if (!entries || count<0 || count>2048 || readAt<int>(entries,0x18)<count) return contacts;
    for (int i=0;i<count && budget>0;++i)
    {
        const size_t entry=0x20+i*0x18;
        if (readAt<int>(entries,entry)<0) continue;
        const int key=readAt<int>(entries,entry+8);
        const int tick=(key<0 ? ~key : key)*2+(key<0 ? 1 : 0);
        const float ahead=(tick-enemy.animationTick)*enemy.animationMsPerTick-enemy.animationAgeMs;
        if (ahead<=0 || ahead>lead) continue;
        const float localAhead=static_cast<float>(std::max(0.0,enemy.sampleClockMs+ahead-localDodgeForecast.clockMs));
        if (localDodgeCovers(localPlayer,localAhead)) continue;
        void *animation=readAt<void *>(entries,entry+0x10);
        void *data=animation ? readAt<void *>(animation,f.animationFrameData) : nullptr;
        void *scripts=data ? readAt<void *>(data,f.frameScripts) : nullptr;
        const int scriptCount=scripts ? readAt<int>(scripts,0x18) : 0;
        void *items=scripts ? readAt<void *>(scripts,0x10) : nullptr;
        if (!items || scriptCount<0 || scriptCount>256) continue;
        for (int j=0;j<scriptCount;++j)
        {
            void *script=readAt<void *>(items,0x20+j*sizeof(void *));
            if (!script || !isAssignableTo(readAt<void *>(script,0),createInteractClass) ||
                (f.scriptMute && readAt<uint8_t>(script,f.scriptMute))) continue;
            const auto scriptKey=reinterpret_cast<uintptr_t>(script);
            const auto prototype=spawnPrototypes.find(scriptKey);
            if (prototype==spawnPrototypes.end() || !prototype->second.validated || prototype->second.sourceConfig!=getActorConfigId(enemy.actor))
            {
                if (spawnMissingLog[scriptKey]!=enemy.dodgeWindow)
                {
                    spawnMissingLog[scriptKey]=enemy.dodgeWindow;
                    combatLogBuffer+=L"ESP spawn prediction skill="+std::to_wstring(enemy.attack.skillId)+
                        L" script="+std::to_wstring(scriptKey)+L" status="+
                        (prototype==spawnPrototypes.end() ? std::wstring(L"prototype_unavailable") : std::wstring(L"spawn_origin_unvalidated"))+
                        L" spawn_in_ms="+std::to_wstring(ahead)+L"\r\n";
                }
                continue;
            }
            V3 root;
            Q4 rotation;
            void *anchor=nullptr;
            if (!futureSpawnPose(enemy,script,ahead,localPlayer,prototype->second,root,rotation,anchor)) continue;
            esp_dodge_timing::ContactEvidence evidence(true);
            for (const auto &local : prototype->second.colliders)
            {
                auto collider=placeSpawnCollider(local,root,rotation);
                collider=translatedDodgeCollider(collider,localMovementOffset(enemy.sampleClockMs+ahead)*-1.f);
                for (const auto &body : hurt)
                {
                    bool approximate=false;
                    if (evidence.observe(combatOverlap(collider,body,{},budget,approximate),approximate)) break;
                }
                if (evidence.result==Overlap::Hit) break;
            }
            if (evidence.result==Overlap::Hit)
            {
                contacts.push_back({-2-i*256-j,ahead,scriptKey});
                combatLogBuffer+=L"ESP spawn prediction actor_ptr="+std::to_wstring(reinterpret_cast<uintptr_t>(enemy.actor))+
                    L" skill="+std::to_wstring(enemy.attack.skillId)+L" script="+std::to_wstring(scriptKey)+
                    L" status=contact_confirmed spawn_in_ms="+std::to_wstring(ahead)+L" geometry=native_shape_clone\r\n";
            }
        }
    }
    return contacts;
}
