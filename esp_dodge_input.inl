
struct AutoDodgeInputState
{
    int phase=0;
    int heldMask=0, desiredMask=0;
    bool spaceHeld=false;
    bool forced=false;
    ULONGLONG phaseTick=0, request=0;
    esp_dodge_timing::ActionState beforeAction;
    double startDeadlineClockMs=0;
};
static AutoDodgeInputState g_autoDodgeInput;

static bool AutoDodgeInputAllowed()
{
    if (!(menu::S.autoBackStep || menu::S.autoParry || menu::S.autoBlueTop || menu::S.autoInterruptGrab ||
          menu::S.autoPunishDodge ||
          (menu::S.autoOffense && (menu::S.autoGrab || menu::S.autoCounter))) ||
        menu::S.captureMenuKey || menu::S.captureVisionKey || menu::S.captureEndGameKey)
        return false;
    const HWND game=g_gameHwnd;
    if (!game || GetForegroundWindow()!=game || !IsWindowVisible(game) || IsIconic(game)) return false;
    for (int key : {VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN})
        if (GetAsyncKeyState(key)&0x8000) return false;
    return true;
}

static bool AutoDodgeOwnsAttackInput()
{
    const ULONGLONG sample=g_autoDodgeSampleTick.load();
    return (menu::S.autoBackStep || menu::S.autoPunishDodge) && AutoDodgeInputAllowed() && sample && GetTickCount64()-sample<=100 &&
        (g_autoDodgeActiveRequest.load() || g_autoDodgeAttackOwner.load());
}

static bool AutoDodgeBlocksManualAttack()
{
    if (!AutoDodgeOwnsAttackInput()) return false;
    const ULONGLONG request=g_autoDodgeActiveRequest.load();
    if (request && g_autoDodgeFinishedRequest.load()!=request &&
        g_autoDodgeActionStartRequest.load()!=request) return true;
    void *localPlayer=g_api.ready ? g_api.resolveLocalPlayer() : nullptr;
    const auto action=localPlayer ? g_api.readDodgeAction(localPlayer) :
        esp_dodge_timing::ActionState{};
    return action.dash && action.active && (g_api.localDodgeMoving(localPlayer) ||
        !g_api.localActionAcceptsVKey(localPlayer,101));
}

static bool AutoGuardOwnsAttackInput()
{
    if (!g_api.ready || !menu::S.autoParry ||
        !g_autoGuardSuccess.load())
        return false;
    void *localPlayer=g_api.resolveLocalPlayer();
    return localPlayer && g_api.localBlockingAction(localPlayer);
}

static bool AutoCombatOwnsAttackInput()
{
    const ULONGLONG sample=g_autoDodgeSampleTick.load();
    return AutoDodgeOwnsAttackInput() || (esp_attack_policy::actionEnabled(menu::S,g_autoAttackInputKind.load()) && AutoDodgeInputAllowed() &&
        sample && GetTickCount64()-sample<=100 && g_autoAttackInputOwner.load());
}

static bool AutoDodgeAttackInputBlocked(int vKey)
{
    if (vKey!=101 && vKey!=10101) return false;
    const ULONGLONG sample=g_autoDodgeSampleTick.load();
    const bool enabled=(menu::S.autoBackStep || menu::S.autoBlueTop || menu::S.autoInterruptGrab || menu::S.autoPunishDodge ||
        (menu::S.autoOffense && (menu::S.autoGrab || menu::S.autoCounter))) &&
        AutoDodgeInputAllowed() && sample && GetTickCount64()-sample<=100;
    const ULONGLONG pending=g_autoDodgeActiveRequest.load();
    const ULONGLONG dodgeOwner=enabled && (menu::S.autoBackStep || menu::S.autoPunishDodge) ?
        (pending ? pending : g_autoDodgeAttackOwner.load()) : 0;
    const auto attackKind=g_autoAttackInputKind.load();
    const ULONGLONG attackRequest=g_autoAttackInputOwner.load();
    const bool awaitingSkill=attackRequest && (attackKind==esp_attack_policy::Action::BlueTop ||
        attackKind==esp_attack_policy::Action::AntiInterrupt) && g_api.autoAttackAwaitingStart(attackRequest);
    const ULONGLONG attackOwner=enabled && (esp_attack_policy::ownsManualAttack(attackKind) || awaitingSkill) &&
        esp_attack_policy::actionEnabled(menu::S,attackKind) ? attackRequest : 0;
    const bool guardOwner=vKey==101 && AutoGuardOwnsAttackInput();
    const bool dodgeBlocks=dodgeOwner && AutoDodgeBlocksManualAttack();
    if (vKey==101 && attackOwner && g_automaticAttackSendOwner==attackOwner && !dodgeBlocks)
        return false;
    if (!dodgeBlocks && !attackOwner && !guardOwner)
    {



        g_autoDodgeAttackGate.needsRelease.store(false);
        return false;
    }
    if (guardOwner)
    {
        const bool leftHeld=(GetAsyncKeyState(VK_LBUTTON)&0x8000)!=0;
        g_autoDodgeAttackGate.needsRelease.store(leftHeld);
        static std::atomic<ULONGLONG> loggedGuard{0};
        const ULONGLONG now=GetTickCount64();
        const ULONGLONG previous=loggedGuard.exchange(now);
        if (previous==0 || now-previous>500)
            WriteAutoCombatLog(L"ESP guard blocks manual attack tick="+
                std::to_wstring(now)+
                L" source=auto_guard_success\r\n");
        return true;
    }
    const ULONGLONG owner=dodgeBlocks ? dodgeOwner : attackOwner;
    const bool leftHeld=(GetAsyncKeyState(VK_LBUTTON)&0x8000)!=0;
    const bool blocked=g_autoDodgeAttackGate.block(vKey,enabled,
        dodgeBlocks || attackOwner!=0,leftHeld);
    if (blocked && leftHeld)
        g_dodgeBlockedLeftHeld.store(true);
    static std::atomic<ULONGLONG> loggedOwner{0};
    if (blocked && owner && loggedOwner.exchange(owner)!=owner)
        WriteAutoCombatLog(L"ESP dodge attack input blocked request="+std::to_wstring(owner)+
            L" tick="+std::to_wstring(GetTickCount64())+L" vkey=101 left_held="+std::to_wstring(leftHeld)+
            L" owner_kind="+(dodgeBlocks ? L"dodge" :
                g_autoAttackInputKind.load()==esp_attack_policy::Action::BlueTop ? L"blue_top" :
                g_autoAttackInputKind.load()==esp_attack_policy::Action::AntiInterrupt ? L"anti_interrupt" :
                g_autoAttackInputKind.load()==esp_attack_policy::Action::Counter ? L"counter" : L"grab")+
            L" source=local_send_entry\r\n");
    return blocked;
}

static int AutoDodgeManualMovement()
{
    const int owned=g_autoDodgeOwnedKeys.load();
    static const int keys[4]={'W','A','S','D'};
    int mask=0;
    for (int i=0;i<4;++i)
        if (!(owned&(1<<i)) && (GetAsyncKeyState(keys[i])&0x8000)) mask|=1<<i;
    return mask;
}

static bool AutoDodgeKeysBusy(bool includeSpace)
{
    const int manual=AutoDodgeManualMovement();
    return (manual&5)==5 || (manual&10)==10 ||
        (includeSpace && !g_autoDodgeSpaceOwned.load() &&
         (GetAsyncKeyState(VK_SPACE)&0x8000)!=0);
}

static void EnsureGameKeyboardFocus()
{
    if (!g_gameHwnd)
        return;
    HWND menu=FindWindowExW(g_gameHwnd,nullptr,L"NebulaMenu",nullptr);
    if (!menu || !IsWindowVisible(menu))
        return;
    const DWORD menuThread=GetWindowThreadProcessId(menu,nullptr);
    GUITHREADINFO menuInfo{};
    menuInfo.cbSize=sizeof(menuInfo);
    if (!menuThread || !GetGUIThreadInfo(menuThread,&menuInfo) || menuInfo.hwndFocus!=menu)
        return;
    const DWORD gameThread=GetWindowThreadProcessId(g_gameHwnd,nullptr);
    const DWORD currentThread=GetCurrentThreadId();
    const bool attachedMenu=currentThread!=menuThread &&
        AttachThreadInput(currentThread,menuThread,TRUE)!=FALSE;
    const bool attachedGame=currentThread!=gameThread &&
        AttachThreadInput(currentThread,gameThread,TRUE)!=FALSE;
    ::SetFocus(g_gameHwnd);
    if (attachedGame)
        AttachThreadInput(currentThread,gameThread,FALSE);
    if (attachedMenu)
        AttachThreadInput(currentThread,menuThread,FALSE);
    WriteAutoCombatLog(L"ESP auto dodge focus menu -> game sent=1\r\n");
}

static void ReleaseAutoDodgeInput(bool cancelRequest=true)
{
    auto &state=g_autoDodgeInput;
    const ULONGLONG request=state.request;
    bool released=!state.heldMask && !state.spaceHeld;
    if (!released)
    {
        int directionReleased=0;
        bool dashReleased=false;
        g_api.injectDodgeChord(state.heldMask,false,request,&directionReleased,&dashReleased);
        if (directionReleased) state.heldMask=0;
        if (dashReleased) state.spaceHeld=false;
        released=!state.heldMask && !state.spaceHeld;
    }

    g_autoDodgeSpaceOwned.store(false);
    g_autoDodgeOwnedKeys.store(0);
    state.phase=(state.heldMask || state.spaceHeld) ? 3 : 0;
    if (!state.heldMask && !state.spaceHeld)
    {
        if (request) g_autoDodgeReleasedRequest.store(request);
        if (cancelRequest || g_autoDodgeFinishedRequest.load()==request)
        {
            ULONGLONG expected=request;
            g_autoDodgeActiveRequest.compare_exchange_strong(expected,0);
        }
        if (request)
            WriteAutoCombatLog(L"ESP auto dodge released request="+std::to_wstring(request)+
                L" held_ms="+std::to_wstring(GetTickCount64()-state.phaseTick)+
                L" before_action_frame="+std::to_wstring(state.beforeAction.activationFrame)+
                L" reason="+(cancelRequest ? L"cancelled" : L"new_dodge_action_started")+L"\r\n");
        state.request=0;
        state.desiredMask=0;
        state.forced=false;
    }
}

static void TickAutoDodgeInput()
{
    if (g_dodgeBlockedLeftHeld.load())
    {
        void *localPlayer=g_api.ready ? g_api.resolveLocalPlayer() : nullptr;
        const auto action=localPlayer ? g_api.readDodgeAction(localPlayer) :
            esp_dodge_timing::ActionState{};
        if (!(GetAsyncKeyState(VK_LBUTTON)&0x8000))
            g_dodgeBlockedLeftHeld.store(false);
        else if (localPlayer && !AutoDodgeAttackInputBlocked(101) && !g_autoDodgeRequest.load() &&
            g_api.localActionAcceptsVKey(localPlayer,101))
        {
            if (AutoDodgeInputAllowed() &&
                !(g_autoGuardSuccess.load() && g_api.localBlockingAction(localPlayer)))
            {
                const bool sent=g_api.injectLocalVKeyWithMessage(101,nullptr,nullptr,true);
                if (sent) g_dodgeBlockedLeftHeld.store(false);
                WriteAutoCombatLog(L"ESP dodge left replay tick="+
                    std::to_wstring(GetTickCount64())+L" sent="+std::to_wstring(sent)+
                    L" action_id="+std::to_wstring(action.id)+
                    L" source=native_attack_cancel_window\r\n");
            }
        }
    }
    if (!(GetAsyncKeyState(VK_LBUTTON)&0x8000)) g_autoDodgeAttackGate.needsRelease.store(false);
    auto &state=g_autoDodgeInput;
    const ULONGLONG sample=g_autoDodgeSampleTick.load();
    const ULONGLONG now=GetTickCount64();
    if (state.request && g_autoDodgeActiveRequest.load()!=state.request)
    {
        ReleaseAutoDodgeInput();
        if (state.phase) return;
    }
    const bool contextReady=(menu::S.autoBackStep || menu::S.autoPunishDodge) &&
        AutoDodgeInputAllowed() && sample && now-sample<=100;
    const bool forced=state.phase ? state.forced : g_autoDodgeForceMask.exchange(false);
    const int manual=AutoDodgeManualMovement();
    if (!contextReady || state.phase==3 || (!forced && AutoDodgeKeysBusy(true)) ||
        (state.phase && ((!state.forced && (manual&~state.desiredMask)!=0) ||
            g_autoDodgeActiveRequest.load()!=state.request)))
    {
        if (!state.request || g_autoDodgeActiveRequest.load()==state.request) g_autoDodgeActiveRequest.store(0);
        g_autoDodgeRequest.store(0);
        ReleaseAutoDodgeInput();
        return;
    }
    if (state.phase==2)
    {
        if (g_autoDodgeInputAck.load()==state.request)
        {
            void *localPlayer=g_api.ready ? g_api.resolveLocalPlayer() : nullptr;
            const auto action=localPlayer ? g_api.readDodgeAction(localPlayer) :
                esp_dodge_timing::ActionState{};
            if (g_autoDodgeActionStartRequest.load()==state.request ||
                esp_dodge_timing::actionStarted(state.beforeAction,action,true))
            {
                g_autoDodgeAttackOwner.store(state.request);
                if (g_autoDodgeActionStartRequest.load()!=state.request)
                {
                    g_autoDodgeActionStartClockMs.store(DodgeClockMs());
                    g_autoDodgeActionStartTick.store(GetTickCount64());
                    g_autoDodgeActionStartRequest.store(state.request);
                }
                ReleaseAutoDodgeInput(false);
            }
            else if (state.forced && state.startDeadlineClockMs>0 && DodgeClockMs()>=state.startDeadlineClockMs)
            {
                WriteAutoCombatLog(L"ESP dodge gap input timeout request="+std::to_wstring(state.request)+
                    L" phase_consumed=0 source=native_start_deadline\r\n");
                g_api.cancelDodgePunishGap(L"start_deadline_expired");
                g_autoDodgeFinishedRequest.store(state.request);
                ReleaseAutoDodgeInput();
            }
        }
        else if (now-state.phaseTick>100)
        {
            g_autoDodgeActiveRequest.store(0);
            ReleaseAutoDodgeInput();
        }
        return;
    }
    const ULONGLONG request=g_autoDodgeRequest.exchange(0);
    if (!request || GetTickCount64()-request>80 || g_autoDodgeActiveRequest.load()!=request) return;
    int mask=g_api.pendingDodgeKeys.exchange(0);
    if (!esp_dodge_timing::validMovementInput(mask,manual))
    {
        if (!forced)
        {
            const int merged=mask|manual;
            if (manual && esp_dodge_timing::validMovementInput(merged,manual))
                mask=merged;
            else if (manual && esp_dodge_timing::validMovementInput(manual,manual))
                mask=manual;
        }
        const bool ok=forced ? mask>0 :
            esp_dodge_timing::validMovementInput(mask,manual);
        if (!ok)
        {
            WriteAutoCombatLog(L"ESP auto dodge input rejected request="+std::to_wstring(request)+
                L" reason=direction_or_manual_conflict mask="+std::to_wstring(mask)+
                L" manual_mask="+std::to_wstring(manual));
            g_autoDodgeActiveRequest.store(0);
            return;
        }
    }
    state.request=request;
    state.desiredMask=mask;
    state.forced=forced;
    state.heldMask=0;
    state.spaceHeld=false;
    state.phaseTick=GetTickCount64();
    void *localPlayer=g_api.ready ? g_api.resolveLocalPlayer() : nullptr;
    state.beforeAction=localPlayer ? g_api.readDodgeAction(localPlayer) :
        esp_dodge_timing::ActionState{};
    state.startDeadlineClockMs=state.forced ?
        g_api.dodgeStartupDeadline(DodgeClockMs(),g_api.dodgeInputLatencyMs) : 0;
    EnsureGameKeyboardFocus();
    g_autoDodgeAttackGate.begin((GetAsyncKeyState(VK_LBUTTON)&0x8000)!=0);
    if (!g_api.injectDodgeChord(state.desiredMask,true,request,&state.heldMask,&state.spaceHeld))
    {
        WriteAutoCombatLog(L"ESP auto dodge game chord sent=0 request="+
            std::to_wstring(state.request)+L"\r\n");
        g_autoDodgeActiveRequest.store(0);
        ReleaseAutoDodgeInput();
        return;
    }
    g_autoDodgeSpaceOwned.store(false);
    g_autoDodgeOwnedKeys.store(0);
    g_autoDodgeInputAck.store(state.request);
    WriteAutoCombatLog(L"ESP auto dodge game chord sent=1 request="+
        std::to_wstring(state.request)+L" mask="+
        std::to_wstring(state.desiredMask)+L" owned_mask="+std::to_wstring(state.heldMask)+
        L" before_action_id="+std::to_wstring(state.beforeAction.id)+
        L" before_action_frame="+std::to_wstring(state.beforeAction.activationFrame)+
        L" queued_to_send_ms="+std::to_wstring(GetTickCount64()>=request ? GetTickCount64()-request : 0)+L"\r\n");
    state.phase=2;
    state.phaseTick=GetTickCount64();
}
