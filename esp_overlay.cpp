#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <vector>
#include <string>
#include <atomic>
#include <memory>
#include <mutex>
#include <utility>
#include <algorithm>
#include <limits>
#include <unordered_map>

#include "menu/internal.h"
#include "intro_skip.h"
#include "imgui.h"
#include "MinHook.h"
#include "imgui_shared.h"
#include "esp_icon_cache.h"
#include "esp_geometry.h"
#include "esp_dodge_timing.h"
#include "esp_attack_policy.h"
#include "esp_send_input.h"

static std::atomic<bool> g_manualSkipRequest{ false };
static std::atomic<bool> g_tutorialSkipRequest{ false };
std::atomic<int> g_uiLocalEndurance{ 0 };
std::atomic<int> g_uiLocalEnduranceMax{ 100 };
std::atomic<int> g_uiLocalEnduranceItemValue{ 100 };

namespace
{
std::mutex g_aiActorLabelMutex;
std::unordered_map<void *, ULONGLONG> g_aiActorLabelSeen;
std::mutex g_actorLabelProbeMutex;
std::unordered_map<void *, ULONGLONG> g_actorLabelProbeSeen;
void markAiControlledActor(void *actor)
{
    if (!actor)
        return;
    std::lock_guard<std::mutex> lock(g_aiActorLabelMutex);
    g_aiActorLabelSeen[actor] = GetTickCount64();
}
bool wasActorAiControlled(void *actor)
{
    if (!actor)
        return false;
    std::lock_guard<std::mutex> lock(g_aiActorLabelMutex);
    const auto it = g_aiActorLabelSeen.find(actor);
    return it != g_aiActorLabelSeen.end() &&
        GetTickCount64() - it->second <= 10ULL * 60ULL * 1000ULL;
}
std::mutex g_skillCharacterMutex;
std::vector<menu::SkillCharacterChoice> g_skillCharacterChoices;

std::string wideToUtf8(const std::wstring &value)
{
    if (value.empty())
        return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                                         nullptr, 0, nullptr, nullptr);
    if (size <= 0)
        return {};
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                        out.data(), size, nullptr, nullptr);
    return out;
}

void rememberSkillCharacter(int id, const std::wstring &name)
{
    if (id <= 0)
        return;
    std::string utf8 = wideToUtf8(name);
    if (utf8.empty())
        utf8 = "角色 " + std::to_string(id);
    std::lock_guard<std::mutex> lock(g_skillCharacterMutex);
    for (const auto &choice : g_skillCharacterChoices)
        if (choice.id == id)
            return;
    g_skillCharacterChoices.push_back({ id, utf8 });
}
}

namespace menu
{
std::vector<SkillCharacterChoice> SkillCharacterChoices()
{
    std::lock_guard<std::mutex> lock(g_skillCharacterMutex);
    std::vector<SkillCharacterChoice> result = g_skillCharacterChoices;
    bool hasFengBaobao = false;
    for (const auto &choice : result)
        if (choice.id == 9008)
            hasFengBaobao = true;
    if (!hasFengBaobao)
        result.insert(result.begin(), { 9008, "冯宝宝" });
    return result;
}
}

namespace intro_skip
{
void Request()
{
    g_manualSkipRequest.store(true);
}

bool IsRequested()
{
    return g_manualSkipRequest.load();
}

bool ConsumeRequest()
{
    return g_manualSkipRequest.exchange(false);
}

void RequestTutorialSkip()
{
    g_tutorialSkipRequest.store(true);
}

bool IsTutorialSkipRequested()
{
    return g_tutorialSkipRequest.load();
}

bool ConsumeTutorialSkipRequest()
{
    return g_tutorialSkipRequest.exchange(false);
}
}

namespace
{

static void introSkipLog(const wchar_t *text)
{
    if (!text)
        return;
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&introSkipLog), &module) ||
        !module)
        return;
    wchar_t path[MAX_PATH] = {};
    if (!GetModuleFileNameW(module, path, MAX_PATH))
        return;
    std::wstring logPath = path;
    size_t slash = logPath.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return;
    logPath.resize(slash + 1);
    logPath += L"intro_skip.log";
    HANDLE file = CreateFileW(logPath.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    std::wstring line = std::wstring(text) + L"\r\n";
    DWORD written = 0;
    WriteFile(file, line.data(), static_cast<DWORD>(line.size() * sizeof(wchar_t)),
              &written, nullptr);
    CloseHandle(file);
}

static void WriteAutoCombatLog(const std::wstring &text)
{
    static std::mutex mutex;
    static std::once_flag once;
    static std::wstring path;
    std::call_once(once, [] {
        HMODULE module = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                    GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(&WriteAutoCombatLog), &module) ||
            !module)
            return;
        wchar_t modulePath[MAX_PATH] = {};
        if (!GetModuleFileNameW(module, modulePath, MAX_PATH))
            return;
        std::wstring dir(modulePath);
        const size_t slash = dir.find_last_of(L"\\/");
        if (slash == std::wstring::npos)
            return;
        dir.resize(slash);
        const size_t parentSlash = dir.find_last_of(L"\\/");
        if (parentSlash != std::wstring::npos &&
            _wcsicmp(dir.c_str() + parentSlash + 1, L"startup") == 0)
            dir.resize(parentSlash);
        dir += L"\\log";
        CreateDirectoryW(dir.c_str(), nullptr);
        path = dir + L"\\auto.log";
    });
    if (path.empty())
        return;
    std::wstring line = text + L"\r\n";
    std::lock_guard<std::mutex> lock(mutex);
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    WriteFile(file, line.data(), static_cast<DWORD>(line.size() * sizeof(wchar_t)),
              &written, nullptr);
    CloseHandle(file);
}

struct FVector3
{
    int64_t x, y, z;
};

using V3 = esp_geometry::Vec3;
using Q4 = esp_geometry::Quat;
struct FQuaternion { int64_t x, y, z, w; };

struct Segment
{
    float x1, y1, x2, y2;
};

struct ShapeSegment
{
    float x1, y1, x2, y2;
    ImU32 color;
};

struct EscapeArrow
{
    float x1, y1, x2, y2;
    ImU32 color;
};

enum class AttackPhase { Idle, Windup, Active, Recovery, Unknown };
struct CombatCollider
{
    esp_geometry::Shape shape;
    uintptr_t runtimeKey = 0;
    void *nativeShape = nullptr;
    FVector3 position{};
    FQuaternion rotation{};
    int64_t scale = 4294967296LL;
    esp_dodge_timing::ColliderMotion motion;
    bool motionKnown=false;
};

struct TrackedColliderMotion
{
    uintptr_t runtimeKey=0, shapeKey=0;
    esp_dodge_timing::ColliderMotion motion;
    esp_geometry::Shape geometry;
};

using ClipAttackWindow = esp_dodge_timing::AttackWindow;

struct ClipAttackWindowCache
{
    std::vector<ClipAttackWindow> windows;
    std::vector<esp_dodge_timing::AttackFrame> frames;
};

struct AttackPhaseTracker
{
    int instanceId = -1;
    AttackPhase phase = AttackPhase::Unknown;
    ULONGLONG since = 0;
    uintptr_t action = 0, skill = 0, clip = 0;
    uint64_t playback = 0;
    int64_t skillStart = 0;
    int attackId = 0;
    bool hadActive = false;
    bool dodgeRequested = false;
    bool dodgeFailed = false;
    bool defenseRequested = false;
    uint64_t dodgeWindow = 0;
    esp_attack_policy::BlueTopPhase blueTop;
    uint64_t predictionFailureWindow = 0;
    uint64_t dodgeUnavailableWindow = 0;
    unsigned dodgeAttempts = 0;
    ULONGLONG dodgeRetryAfter = 0;
    ULONGLONG windupGuardTick = 0;
    ULONGLONG selfCancelTick = 0;
    uint64_t selfCancelWindow = 0;
    int selfCancelAction = 0;
    uintptr_t selfCancelLocal = 0;
    int grabActionId = 0;
    int grabAttackId = 0;
    bool sawDodge = false;
    uint64_t lastDodgeWindow = 0;
    uint64_t dodgePunishWindow = 0;
    uint64_t dodgePunishPendingWindow = 0;
    float lastDodgeRange = 0.0f;
    int sampledAnimationTick = -1;
    double animationTickTime = 0;
    float msPerAnimationTick = 0;
    unsigned animationAdvances = 0;
    int lastAttackAnimationTick = -1, anticipatedAttackTick = -1;
    esp_dodge_timing::AttackEpoch skillDodgeEpoch;
    int skillDodgeStage = -1;
    bool skillDodgeRequested = false;
    unsigned skillDodgeAttempts = 0;
    unsigned skillDodgeExpiredStages = 0;
    unsigned skillDodgeHandledStages = 0;
    uint64_t threatLogWindow = 0;
    std::wstring threatLogStatus;
    bool threatLogMotionKnown=false;
    uint64_t responseLogWindow=0;
    std::wstring responseLogStatus;
    float skillDodgeFirstDistance=0;
    uintptr_t skillWindowLogClip = 0;
    int skillStateId = 0;
    V3 skillForward{};
    bool skillForwardValid = false;
    ULONGLONG skillStateLastAttacking = 0;
    esp_dodge_timing::RootVelocity rootVelocity;
    uintptr_t colliderMotionClip=0;
    uint64_t colliderMotionPlayback=0;
    std::vector<TrackedColliderMotion> colliderMotions;
    V3 skillVelocity{};
    bool skillVelocityValid = false;
    std::wstring actionName;
};

enum class SkillReferenceStatus { NotFound, ApiUnavailable, TableUnavailable, Ambiguous };

struct EditorSkillData
{
    bool available = false;
    SkillReferenceStatus status = SkillReferenceStatus::NotFound;
    std::wstring matchedName;
    float attackRange = 0.0f;
    float attackDistance = 0.0f;
    int colliderCount = 0;
    int startTime = 0;
    int stateTime = 0;
    float releaseTime = 0.0f;
    float closeTime = 0.0f;
    int moveTime = 0;
    float moveDistance = 0.0f;
};

enum EditorSkillField
{
    EditorId, EditorName, EditorRange, EditorDistance, EditorColliderCount,
    EditorStartTime, EditorStateTime, EditorReleaseTime, EditorCloseTime,
    EditorMoveTime, EditorMoveDistance, EditorFieldCount
};

struct EditorSkillCacheEntry
{
    EditorSkillData data;
    DWORD lastAttempt = 0;
};

struct SkillNameCacheEntry
{
    std::wstring name;
    DWORD lastAttempt = 0;
};

struct AttackSnapshot
{
    bool valid = false;
    bool infoValid = false;
    bool hitTesting = false;
    bool aimsLocal = false;
    bool hurtLocal = false;
    bool currentAimLocal = false;
    bool assistOrigin = false, nativeLive = false;
    bool ownerAccepted = true, metadataMatches = true;
    uintptr_t runtimeSkillKey = 0;
    uintptr_t skillConfigKey = 0;
    int attackId = 0;
    int attackType = 0;
    int skillType = -1;
    int actionId = 0;
    int skillId = 0;
    int skillIndex = 0;
    int activeColliderCount = 0;
    int configColliderCount = 0;
    float activeRange = -1.0f;
    float configRange = -1.0f;
    std::wstring skillName;
    std::wstring actionName;
};

struct CombatSample
{
    void *actor = nullptr;
    void *sourceActor = nullptr;
    void *teamActor = nullptr;
    bool skillObject = false;
    int actorSubtype = 0;
    V3 position;
    AttackSnapshot attack;
    std::vector<CombatCollider> active, predicted;
    bool listKnown = false, complete = true, activeNow = false;
    bool inferred = false, fromTimeline = false;
    bool currentPrediction = false, predictionComplete = false;
    int predictionTicksAway = -1;
    float predictionLeadMs = -1;
    bool timelinePaused = false;
    void *clip = nullptr;
    uint64_t playback = 0;
    int animationTick = -1;
    float animationAgeMs = 0;
    float animationMsPerTick = 0;
    bool animationTimingKnown = false;
    bool nativeAnimationTiming = false;
    double sampleClockMs=0;
    bool motionUsesSimulationClock=false;
    float clipMoveSpeed = 0.0f;
    bool clipMoveSpeedKnown = false;
    float clipStateDurationMs = 0.0f;
    bool clipStateDurationKnown = false;
    V3 skillForward{};
    bool skillForwardValid = false;
    V3 skillVelocity{};
    bool skillVelocityValid = false;
    uint64_t dodgeWindow = 0;
    V3 measuredVelocity{};
    bool measuredVelocityKnown = false;
    bool stationaryRootKnown = false;
    V3 nativeVelocity{};
    bool nativeVelocityKnown=false;
    bool variableMoveActive=false;
    int variableMoveFrame=-1;
    void *variableDirections=nullptr, *variableSpeeds=nullptr;
    esp_dodge_timing::VariableMotion variableMotion;
    Q4 variableBasis;
    AttackPhase phase = AttackPhase::Unknown;
    ULONGLONG phaseSince = 0;
};

struct CombatSource
{
    void *caster=nullptr, *teamActor=nullptr;
};

using Overlap=esp_dodge_timing::ContactResult;
struct EscapeResult
{
    ULONGLONG tick = 0;
    uintptr_t local = 0;
    bool found = false, complete = false, approximate = false;
    V3 offset;
};

struct DodgeMotionHistory
{
    ULONGLONG tick = 0;
    uintptr_t local = 0;
    int instanceId = -1;
    V3 localPosition;
};

struct DodgeProtection
{
    bool known=false, active=false, invincible=false, hurtEnabled=true;
};

struct DodgeAttempt
{
    ULONGLONG request = 0;
    uintptr_t local = 0, enemy = 0, skill = 0;
    uint64_t window = 0;
    int64_t skillStart = 0;
    int mask = 0;
    bool skillParam = false;
    uintptr_t clip = 0;
    uint64_t playback = 0;
    int stage = -1;
    ULONGLONG windowEnd = 0;
    esp_dodge_timing::ActionState beforeAction;
    bool skillStartChangeLogged = false;
    double requestClockMs=0, deadlineClockMs=0;
    float plannedLeadMs=0;
    int direction=0;
    uintptr_t plannedLocalClip=0;
    DodgeProtection protectionBefore;
    double plannedHitClockMs=0;
    float plannedLatencyMs=0, plannedEffectiveEndMs=0;
    bool effectiveEndKnown=false, movementOnly=false;
};

using DodgeEffectiveWindow=esp_dodge_timing::EffectiveWindow;

struct DodgeWindowObservation
{
    ULONGLONG request = 0, actionTick = 0;
    uintptr_t skill = 0;
    int64_t skillStart = 0;
    float beginMs = -1;
    esp_dodge_timing::ActionState action;
    double actionClockMs=0;
    float latencyMs=0;
    int direction=0;
    esp_dodge_timing::WindowKey key;
    float protectionBeginMs=-1;
    bool baselineProtection=false, protectionClosed=false, protectionKnown=false, protectionActive=false;
    bool aoeClosed=false;
    uintptr_t enemy=0, enemyClip=0;
    uint64_t enemyWindow=0, enemyPlayback=0;
    int enemyStage=-1;
    double plannedHitClockMs=0;
    bool rearmed=false;
    int trajectoryLogState=-1;
};

struct AutoVKeyCommand
{
    int key = -1;
    ULONGLONG tick = 0;
    uint64_t guardRequest=0;
    esp_attack_policy::Action kind=esp_attack_policy::Action::Grab;
    uintptr_t skillKey=0;
};

struct AutoAttackInputObservation
{
    ULONGLONG request=0;
    uintptr_t model=0, skill=0;
    int key=0;
    double deadlineClockMs=0;
    bool dispatched=false, started=false, finishing=false;
    esp_dodge_timing::ActionState action;
    esp_attack_policy::Action kind=esp_attack_policy::Action::Grab;
    bool blockingAttack=false;
    uintptr_t enemy=0;
    double requestClockMs=0;
    esp_dodge_timing::ActionState beforeAction;
};

struct HeldAutoVKey
{
    int key = 0;
    ULONGLONG releaseTick = 0;
    bool forced = false;
    esp_attack_policy::Action kind=esp_attack_policy::Action::Grab;
};

struct ShapeFields
{
    size_t radius=0, height=0, half=0, margin=0, innerHalf=0;
    size_t innerRadius=0, angle=0, start=0, end=0;
};

struct CombatFields
{
    size_t actorClock=0, clockTime=0;
    size_t clipLoop=0;
    size_t rotation=0, rootRotation=0, dataPosition=0, dataRotation=0, dataShape=0;
    size_t frameColliders=0, shapeType=0, actorMotion=0, motionTimeline=0;
    size_t timelineClip=0, timelineFrame=0, timelineHalf=0, timelineSequence=0, clipAttacks=0;
    size_t clipMoveSpeed=0, clipStateDuration=0, attackSweeping=0, clipFrameCount=0;
    size_t aoeSearchType=0;
    size_t actorOwnership=0, ownershipRoot=0, ownershipParent=0, actorActive=0;
    size_t attackCollision=0;
    size_t modelBornInfo=0, bornSourceModel=0, itemBornSkill=0, groupDefaultSkill=0;
    size_t clipPlayableData=0, clipRuntimeMoveSpeed=0, clipRuntimeStateDuration=0;
    size_t clipDistanceWarping=0, clipWarpIsValid=0, clipWarpTimeLength=0;
    size_t clipWarpRootDistance=0, clipWarpMoveDir=0, clipWarpAccLinearDist=0;
    size_t actionSkill=0, skillStart=0, actionId=0, actionActive=0, actionActiveFrame=0;
    size_t timelineSpeed=0, timelineMotionId=0, clipKeys=0, clipRootCurves=0;
    size_t warpRootCurves=0, animationFrameData=0, frameScripts=0;
    size_t scriptMute=0;
    size_t moveStop=0, moveUseCurve=0, moveScale=0, moveSeparateScale=0;
    size_t moveScaleX=0, moveScaleY=0, moveScaleZ=0;
    size_t moveSpeed=0, moveVerticalSpeed=0, moveModifyType=0, moveUsePosition=0, moveVariableDirs=0;
    size_t moveVariableSpeeds=0;
    size_t moveDirection=0, moveInputDirection=0, moveFrictionRate=0;
    size_t moveImplementation=0, moveCore=0, moveGlobalConfig=0, globalFriction=0;
    size_t coreGrounded=0, coreAcceleration=0, coreForwardSpeed=0, coreMoveRate=0, coreLerpSpeed=0;
    size_t movePositionTick=0;
    size_t runtimeVariableDirs=0, runtimeVariableSpeeds=0, runtimeVariableFps=0;
    size_t runtimeVariableStart=0, runtimeVariableIndex=0, motionPlayedTime=0, motionDeltaTime=0;
    size_t bornScript=0, bornPosition=0, bornInitialFrame=0;
    size_t createOffsetType=0, createSearch=0, createOffset=0, createPositionType=0, createPositionValid=0;
    size_t createDirectionType=0, createDirection=0, createDirectionY=0;
    size_t searchMethod=0, searchNested=0, searchContext=0, engineSearch=0, moveTerrain=0;
    size_t curveCurves=0, curveScaleX=0, curveScaleY=0, curveScaleZ=0;
    size_t curveTime=0, curveDuration=0, curvePlaneSpeed=0;
    size_t timelinePaused=0, moveCollider=0, colliderPhysics=0, colliderBind=0, scenePhysics=0;
    ShapeFields shapes[9];
};

struct SkillAttackData
{
    AttackSnapshot sample;
    ULONGLONG observedTick = 0;
    bool current = false;
    float lastActiveRange = -1.0f;
    int lastActiveColliderCount = 0;
};

struct ActorAttackHistory
{
    int instanceId = 0;
    std::unordered_map<uintptr_t, SkillAttackData> skills;
};

struct SkillInfo
{
    std::wstring name;
    std::wstring binding;
    bool usingSkill = false;
    float cd = 0.0f;
    float totalCd = 0.0f;
    bool cdKnown = false;
    bool totalCdKnown = false;
    int skillId = 0;
    int skillLocalId = 0;
    int skillKey = 0;
    int skillType = 0;
    uintptr_t runtimeKey = 0;
    uintptr_t configKey = 0;
    EditorSkillData reference;
    SkillAttackData attack;
    int assistSlot=-1;
};

struct ActorSkillDetails
{
    uintptr_t actorKey = 0;
    std::wstring title;
    std::vector<SkillInfo> skills;
};

struct RectF
{
    float x = 0.0f, y = 0.0f, width = 0.0f, height = 0.0f;
};

struct SkillIconEntry
{
    ImTextureID texture = 0;
    std::shared_ptr<void> snapshotOwner;
    float u0 = 0.0f, v0 = 0.0f, u1 = 0.0f, v1 = 0.0f;
    DWORD lastAttempt = 0;
    DWORD dynamicLastAttempt = 0;
    DWORD firstSeen = 0;
    bool attempted = false;
    bool dynamicStarted = false;
    int dynamicTries = 0;
};

struct AvatarTextureCacheEntry
{
    ImTextureID texture = 0;
    float u0 = 0.0f, v0 = 0.0f, u1 = 0.0f, v1 = 0.0f;
    void *nativeTexture = nullptr;
    std::wstring resourceId;
    RectF rect;
    DWORD lastCheckTick = 0;
};

struct BoxItem
{
    float x0, y0, x1, y1;
    COLORREF color;
};

struct BarItem
{
    float x, y, w, h;
    float frac;
    COLORREF color;
    int segments = 1;
};

struct TextItem
{
    float x, y;
    std::wstring text;
    COLORREF color;
    int align = 0;
    float scale = 1.0f;
};

struct PanelItem
{
    float x0, y0, x1, y1;
};

struct AvatarItem
{
    float x, y, size;
    ImTextureID texture = 0;
    float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
    std::wstring label;
    bool shiftKnown = false;
    float shiftCd = 0.0f;
    float shiftTotal = 0.0f;
};

struct SkillTile
{
    std::wstring key;
    std::wstring name;
    float cdFrac = 0.0f;
    int cdSec = 0;
    bool usingSkill = false;
    bool present = false;
    int skillId = 0;
    ImTextureID icon = 0;
    float iconU0 = 0.0f, iconV0 = 0.0f, iconU1 = 0.0f, iconV1 = 0.0f;
};

struct SkillRow
{
    float centerX = 0.0f;
    float topY = 0.0f;
    float tileSize = 0.036f;
    SkillTile tiles[6];
};

struct EspFrame
{
    std::vector<Segment> segments;
    std::vector<ShapeSegment> shapeSegments;
    std::vector<EscapeArrow> escapeArrows;
    size_t shapeLineWork = 0;
    std::vector<BoxItem> boxes;
    std::vector<BarItem> bars;
    std::vector<TextItem> texts;
    std::vector<SkillRow> skillRows;
    std::vector<PanelItem> panels;
    std::vector<AvatarItem> avatars;
    std::vector<ActorSkillDetails> actorSkills;
    ULONGLONG sampleTick = 0;
};


static std::shared_ptr<const EspFrame> g_espFrame;
static std::mutex g_pendingEspFramesMutex;
static std::unordered_map<int, std::shared_ptr<EspFrame>> g_pendingEspFrames;
static uint32_t g_nextEspFrameId = 0;
static void *g_issueEspRenderEvent = nullptr;
static std::atomic<ULONGLONG> g_lastEspPrimaryFrameTick{ 0 };
static HWND findGameWindow();
static std::atomic<ULONGLONG> g_autoDodgeRequest{0};
static std::atomic<bool> g_autoDodgeForceMask{false};
static std::atomic<bool> g_dodgeBlockedLeftHeld{false};
static std::atomic<ULONGLONG> g_autoDodgeSampleTick{0};
static std::atomic<ULONGLONG> g_autoDodgeActiveRequest{0};
static std::atomic<ULONGLONG> g_autoDodgeInputAck{0};
static std::atomic<ULONGLONG> g_autoDodgeReleasedRequest{0};
static std::atomic<ULONGLONG> g_autoDodgeFinishedRequest{0};
static std::atomic<ULONGLONG> g_autoDodgeActionStartRequest{0};
static std::atomic<ULONGLONG> g_autoDodgeActionStartTick{0};
static std::atomic<double> g_autoDodgeActionStartClockMs{0};
static std::atomic<ULONGLONG> g_autoDodgeAttackOwner{0};
static std::atomic<bool> g_autoGuardSuccess{false};
static std::atomic<bool> g_autoGuardPlanActive{false};
static std::atomic<void *> g_localHitVictim{nullptr};
static std::atomic<ULONGLONG> g_localHitTick{0};
static std::atomic<void *> g_enemyShiftActor{nullptr};
static std::atomic<ULONGLONG> g_enemyShiftTick{0};
static std::atomic<void *> g_punishGapTarget{nullptr};
static std::atomic<ULONGLONG> g_punishGapStart{0};
static std::atomic<ULONGLONG> g_punishGapRequest{0};
static std::atomic<bool> g_punishGapSeenDash{false};
static std::atomic<ULONGLONG> g_autoAttackInputOwner{0};
static std::atomic<esp_attack_policy::Action> g_autoAttackInputKind{esp_attack_policy::Action::Grab};
static thread_local ULONGLONG g_automaticAttackSendOwner=0;
static thread_local esp_dodge_timing::VKeySendReceipt g_vkeySendReceipt;
static std::atomic<bool> g_vkeyReceiptReady{false};
static std::atomic<DWORD> g_autoInputThread{0};
static esp_dodge_timing::AttackInputGate g_autoDodgeAttackGate;

static double DodgeClockMs()
{
    static const double ticksPerMs=[] { LARGE_INTEGER f{}; QueryPerformanceFrequency(&f); return f.QuadPart/1000.0; }();
    LARGE_INTEGER tick{};
    QueryPerformanceCounter(&tick);
    return tick.QuadPart/ticksPerMs;
}
static std::atomic<int> g_autoDodgeOwnedKeys{0};
static std::atomic<bool> g_autoDodgeSpaceOwned{false};
static std::atomic<bool> g_autoSkillDodgePriority{false};
static bool AutoDodgeInputAllowed();
static void EnsureGameKeyboardFocus();
static bool AutoDodgeKeysBusy(bool includeSpace=true);
static int AutoDodgeManualMovement();
static void TickAutoDodgeInput();
static void DispatchAutoInput(const wchar_t *source);
static bool AutoDodgeOwnsAttackInput();
static bool AutoCombatOwnsAttackInput();
static bool AutoDodgeAttackInputBlocked(int vKey);

static float fixScalar(int64_t raw);

struct GameApi
{
    HMODULE module = nullptr;
    bool ready = false;
    bool attempted = false;
    DWORD lastAttempt = 0;

    void *(*domainGet)() = nullptr;
    void *(*domainGetAssemblies)(void *, size_t *) = nullptr;
    void *(*assemblyGetImage)(void *) = nullptr;
    void *(*classFromName)(void *, const char *, const char *) = nullptr;
    void *(*classGetFieldFromName)(void *, const char *) = nullptr;
    void (*fieldStaticGetValue)(void *, void *) = nullptr;
    size_t (*fieldGetOffset)(void *) = nullptr;
    void *(*classGetMethodFromName)(void *, const char *, int) = nullptr;
    void *(*classGetMethods)(void *,void **) = nullptr;
    const char *(*methodGetName)(void *) = nullptr;
    uint32_t (*methodGetParamCount)(void *) = nullptr;
    void *(*runtimeInvoke)(void *, void *, void **, void **) = nullptr;
    void *(*threadAttach)(void *) = nullptr;
    void *(*objectUnbox)(void *) = nullptr;
    void *(*classGetParent)(void *) = nullptr;
    void *(*classGetType)(void *) = nullptr;
    void *(*typeGetObject)(const void *) = nullptr;
    void *(*arrayNew)(void *, uintptr_t) = nullptr;
    void *(*methodGetParam)(void *, uint32_t) = nullptr;
    void *(*classFromType)(void *) = nullptr;
    void *(*objectNew)(void *) = nullptr;
    uint32_t (*gcHandleNew)(void *,bool) = nullptr;
    void (*gcHandleFree)(uint32_t) = nullptr;

    void *domain = nullptr;
    void *engineClass = nullptr;
    void *playerManagerClass = nullptr;
    void *actorClass = nullptr;
    void *playerActorClass = nullptr;
    void *cameraManagerClass = nullptr;
    void *cameraClass = nullptr;
    void *vEngineClass = nullptr;
    void *kfSceneClass = nullptr;
    void *uiManagerClass = nullptr;
    void *uiCommonBgClass = nullptr;
    void *windowCollectionClass = nullptr;
    void *timelineClass = nullptr;
    void *cgUtilClass = nullptr;
    void *storySkipCtrlClass = nullptr;
    void *windowCtrlClass = nullptr;
    void *bggHardMaskClass = nullptr;
    void *popupConfirmClass = nullptr;
    void *battleManagerClass = nullptr;
    void *aiServerLocalHostClass = nullptr;
    void *aiPvpRoomClass = nullptr;
    void *vkeySendCenterClass = nullptr;
    void *vkeySendCenterSend3 = nullptr;
    void *vkeySendCenterSend4 = nullptr;
    void *vkeySendCenterFrameField = nullptr;
    void *vkeySendCenterDelegateField = nullptr;
    void *gameInputFrameField = nullptr;
    void *runBehaviourClass = nullptr;
    void *moveDirToInputArgMethod = nullptr;
    void *setupVKeyArgMethod = nullptr;
    void *uintArr1Class = nullptr;
    void *blockingActionClass = nullptr;
    void *blockingGetCanPerfect = nullptr;
    void *blockingGetAttackVKey = nullptr;
    void *blockingGetSuccessTarget = nullptr;
    void *blockingCanCounterByInput = nullptr;
    void *battleUiDefineClass = nullptr;
    void *enduranceItemValueField = nullptr;
    bool counterBarActive = false;
    size_t offBlockingIsAttack = 0;
    void *displayBridgeClass = nullptr;
    void *vActorClass = nullptr;
    void *vAnimatorComponentClass = nullptr;
    void *vModelRigComponentClass = nullptr;
    void *vModelRigItemClass = nullptr;
    void *gameObjectClass = nullptr;
    void *transformClass = nullptr;
    void *actorModelClass = nullptr;
    void *skillModelClass = nullptr;
    void *skillGroupLocalClass = nullptr;
    void *actionInfoClass = nullptr;
    void *dynamicActionClass = nullptr;
    void *transform3dClass = nullptr;
    void *actorModelSkillSetClass = nullptr;
    void *atlasManagerClass = nullptr;
    void *uiAtlasClass = nullptr;
    void *spriteInfoClass = nullptr;
    void *spriteClass = nullptr;
    void *texture2dClass = nullptr;
    void *actionButtonIconClass = nullptr;
    void *dynamicRawSetterClass = nullptr;
    void *uiRawImageClass = nullptr;
    void *unityComponentClass = nullptr;
    void *unityGameObjectClass = nullptr;
    void *resourcesClass = nullptr;
    void *actorConfigClass = nullptr;
    void *actorInfoLocalClass = nullptr;
    void *actorInfoIconNameClass = nullptr;
    void *attackComponentClass = nullptr;
    void *collision3DClass = nullptr;
    void *battleSyncClass = nullptr;
    void *lockStepEntryClass = nullptr;
    void *attackInfoClass = nullptr;
    void *colliderComponentClass = nullptr;
    void *lColliderClass = nullptr;
    void *skillGroupConfigClass = nullptr;
    void *keyboardControlClass = nullptr;
    void *vKeyComponentClass = nullptr;
    void *moveBaseClass = nullptr;
    void *moveComponentClass = nullptr;

    void *engineCurrentField = nullptr;
    void *enginePlayerManagerField = nullptr;
    void *engineMainPlayerField = nullptr;
    void *playerRealListField = nullptr;
    void *playerListField = nullptr;
    void *actorBonesField = nullptr;
    void *actorHasBonesField = nullptr;
    void *sceneField = nullptr;
    void *sceneActorListField = nullptr;
    void *cameraInstanceField = nullptr;
    void *vEngineCurrentField = nullptr;
    void *uiManagerInstanceField = nullptr;
    void *uiManagerWindowCollectionField = nullptr;
    void *windowCollectionListField = nullptr;
    void *uiCommonBgBindField = nullptr;
    void *uiCommonBgCurrentVideoField = nullptr;
    void *timelineIsPlayingField = nullptr;
    void *windowOpenedField = nullptr;
    void *windowPureHiddenField = nullptr;
    void *windowHiddenField = nullptr;
    void *bggInstanceField = nullptr;
    void *battleManagerInstanceField = nullptr;
    void *battleGetLocalGroupIdx = nullptr;
    void *battleLocalTrainAIHostGetter = nullptr;
    void *aiSetTargetTrainStyleID = nullptr;
    void *aiGetTargetTrainStyleID = nullptr;
    void *aiStartTrainAIByPlayerList = nullptr;
    void *aiStartAIRunTimeFromPlayers = nullptr;
    void *aiReStartLocalTrainAI = nullptr;
    void *aiStopLocalTrainAI = nullptr;
    bool aiPilotStarted = false;
    bool aiPilotUnavailable = false;
    ULONGLONG aiPilotRetryTick = 0;
    void *actorDisplayBridgeField = nullptr;
    void *displayBridgeDisplayField = nullptr;
    void *vActorModelRigField = nullptr;
    void *vActorAnimatorCompField = nullptr;
    void *vActorHeightField = nullptr;
    void *vAnimatorModelRigField = nullptr;
    void *vModelRigCurrentItemField = nullptr;
    void *rigBoneFields[17] = {};
    void *actorModelField = nullptr;
    void *actorTransformField = nullptr;
    void *actorCurrActionField = nullptr;
    void *modelUsingSkillField = nullptr;
    void *skillConfigField = nullptr;
    void *skillGroupNameField = nullptr;
    void *actionInfoField = nullptr;
    void *actionNameField = nullptr;
    void *actorModelDeadField = nullptr;
    void *actorModelLastDashPerfectTargetField = nullptr;
    void *actorModelSubTypeField = nullptr;
    void *transformPositionField = nullptr;
    void *actorModelNameField = nullptr;
    void *actorModelIdNameField = nullptr;
    void *actorModelInstanceIdField = nullptr;
    void *actorModelNickNameField = nullptr;
    void *actorModelActorConfigField = nullptr;
    void *actorConfigInfoLocalField = nullptr;
    void *actorInfoLocalNameField = nullptr;
    void *actorInfoLocalIdField = nullptr;
    void *actorInfoIconNameActorField = nullptr;
    void *actorInfoIconNameIconIdField = nullptr;
    void *actorAttackComField = nullptr;
    void *actorColliderComField = nullptr;
    void *attackInfoField = nullptr;
    void *attackIsHitTestingField = nullptr;
    void *attackAimsField = nullptr;
    void *attackCurrentAimField = nullptr;
    void *attackSkillConfigField = nullptr;
    void *attackIdField = nullptr;
    void *attackTypeField = nullptr;
    void *attackColliderDataField = nullptr;
    void *attackHurtActorField = nullptr;
    void *attackActorModelField = nullptr;
    void *colliderAttackListField = nullptr;
    void *colliderHurtListField = nullptr;
    void *lColliderPositionField = nullptr;
    void *lColliderShapeField = nullptr;
    void *lColliderScaleField = nullptr;
    void *lColliderActiveField = nullptr;
    void *actorModelActorField = nullptr;
    void *playerActorIsRobotField = nullptr;
    void *actorHasAIField = nullptr;
    void *skillGroupActionIdField = nullptr;
    void *skillGroupCdTimeField = nullptr;
    void *skillModelGroupConfigField = nullptr;
    void *skillGroupConfigNameField = nullptr;
    void *skillGroupConfigActionIdField = nullptr;
    void *skillGroupConfigCdTimeField = nullptr;
    void *skillGroupConfigSkillTypeField = nullptr;
    void *keyboardControlLogicActorField = nullptr;
    void *keyboardControlSkillModelsField = nullptr;
    void *keyboardGetVKeyFromSlotMethod = nullptr;
    void *keyboardInputVKeyMethod = nullptr;
    void *actorModelActMethod = nullptr;
    void *skillTryUseSkillMethod = nullptr;
    void *vKeyComponentInputVKeyMethod = nullptr;
    void *actorVKeyComField = nullptr;
    void *moveSetPositionYMethod = nullptr;
    void *actorMoveComField = nullptr;
    void *moveOnTickMethod = nullptr;
    void *attackAcceptDmgMethod = nullptr;
    void *attackInfoSetDmgValueMethod = nullptr;
    void *attackAddColliderMethod = nullptr;
    void *playerGetAIEnableMethod = nullptr;
    void *playerSetAIEnableMethod = nullptr;
    void *playerGetAITreeIdMethod = nullptr;
    void *playerCreateOrDeleteAutoAI = nullptr;
    void *hitTest3DMethod = nullptr;
    void *colliderAttackDataField = nullptr;
    void *syncBattleHashMethod = nullptr;
    void *pvpSyncErrorMethod = nullptr;
    void *curSkillSetField = nullptr;
    void *normalSkillSetField = nullptr;
    void *skillModelsField = nullptr;
    void *commonSkillModelsField = nullptr;
    void *skillIsUsingField = nullptr;
    void *skillTypeField = nullptr;
    void *skillIndexField = nullptr;
    void *skillGroupIdField = nullptr;
    void *skillGroupKeyField = nullptr;
    void *spriteInfoSpriteField = nullptr;
    void *actionButtonIconIconField = nullptr;
    void *setterRawImageField = nullptr;
    void *setterPathKeyField = nullptr;
    void *setterIdFormatField = nullptr;
    void *setterCurIdField = nullptr;
    void *setterAppliedPathField = nullptr;
    void *setterIsLoadingField = nullptr;
    void *setterPackToAtlasField = nullptr;
    void *setterInitField = nullptr;
    void *setterOnDestroyCalledField = nullptr;

    void *cameraManagerGetMainCamera = nullptr;
    void *vEngineGetMainCamera = nullptr;
    void *cameraWorldToViewport = nullptr;
    void *actorGetGroupId = nullptr;
    void *battleGetLocalPlayerIndex = nullptr;
    void *engineGetPlayerByRealId = nullptr;
    void *vActorIsLocalControl = nullptr;
    void *skipLoginMethod = nullptr;
    void *skipCgMethod = nullptr;
    void *trySkipCgMethod = nullptr;
    void *storySkipMethod = nullptr;
    void *requestSkipGuideMethod = nullptr;
    void *abandonAiTutorialMethod = nullptr;
    void *fightTypeMethod = nullptr;
    void *giveUpBattleMethod = nullptr;
    void *gameObjectGetTransform = nullptr;
    void *transformGetPosition = nullptr;
    void *cameraGetTransformMethod = nullptr;
    void *transformGetForwardMethod = nullptr;
    void *transformGetRightMethod = nullptr;
    void *getCurHpMethod = nullptr;
    void *getCurHpMaxMethod = nullptr;
    void *getCurMpMethod = nullptr;
    void *getCurMpMaxMethod = nullptr;
    void *getCurEnduranceMethod = nullptr;
    void *getEnduranceMaxMethod = nullptr;
    void *getSkillShowCdMethod = nullptr;
    void *getSkillTotalCdMethod = nullptr;
    void *getSkillRestCdMethod = nullptr;
    void *getSkillLastTimeMethod = nullptr;
    void *getSkillClockCurTimeMethod = nullptr;
    void *getSkillIdMethod = nullptr;
    void *uiAtlasGetSprite = nullptr;
    void *atlasManagerGetAtlas = nullptr;
    void *spriteGetTexture = nullptr;
    void *spriteGetTextureRect = nullptr;
    void *textureGetWidth = nullptr;
    void *textureGetHeight = nullptr;
    void *textureGetNativeTexturePtr = nullptr;
    void *textureGetPixels32 = nullptr;
    void *iconTextureConstructor = nullptr;
    void *iconTextureFormat = nullptr;
    void *iconTextureMipLimit = nullptr;
    void *iconTextureCopy = nullptr;
    void *iconTextureDestroy = nullptr;
    void *iconBuildResPath = nullptr;
    void *setDynamicImageLongMethod = nullptr;
    void *setDynamicImageStringMethod = nullptr;
    void *setDefaultImageMethod = nullptr;
    void *uiRawImageGetTextureMethod = nullptr;
    void *uiRawImageGetUvRectMethod = nullptr;
    void *componentGetGameObjectMethod = nullptr;
    void *gameObjectGetActiveInHierarchyMethod = nullptr;
    void *findObjectsOfTypeAllMethod = nullptr;
    void *vActorGetResourceId = nullptr;
    void *dataConfigManagerGetInstance = nullptr;
    void *getEditorSkillInfoMethod = nullptr;
    void *getEditorSkillInfoDicMethod = nullptr;
    void *editorSkillInfoClass = nullptr;
    void *resolveBattleSkillNameMethod = nullptr;
    void *battleIsPveMethod = nullptr;
    size_t offSkillRuntimeLevel = 0;
    size_t editorSkillOffsets[EditorFieldCount] = {};
    bool editorSkillFieldsReady = false;
    void *(*stringNew)(const char *) = nullptr;

    size_t offEnginePlayerManager = 0;
    size_t offEngineMainPlayer = 0;
    size_t offPlayerRealList = 0;
    size_t offPlayerList = 0;
    size_t offActorBones = 0;
    size_t offActorHasBones = 0;
    size_t offEngineScene = 0;
    size_t offSceneActorList = 0;
    size_t offUiManagerWindowCollection = 0;
    size_t offWindowCollectionList = 0;
    size_t offUiCommonBgBind = 0;
    size_t offUiCommonBgCurrentVideo = 0;
    size_t offTimelineIsPlaying = 0;
    size_t offWindowOpened = 0;
    size_t offWindowPureHidden = 0;
    size_t offWindowHidden = 0;
    size_t offActorDisplayBridge = 0;
    size_t offDisplayBridgeDisplay = 0;
    size_t offVActorModelRig = 0;
    size_t offVActorAnimatorComp = 0;
    size_t offVActorHeight = 0;
    size_t offVAnimatorModelRig = 0;
    size_t offVModelRigCurrentItem = 0;
    size_t rigBoneOffsets[17] = {};
    size_t offActorModel = 0;
    size_t offActorTransform = 0;
    size_t offActorCurrAction = 0;
    size_t offModelUsingSkill = 0;
    size_t offSkillConfig = 0;
    size_t offSkillGroupName = 0;
    size_t offActionInfo = 0;
    size_t offActionName = 0;
    size_t offActorModelDead = 0;
    size_t offActorModelLastDashPerfectTarget = 0;
    size_t offActorModelSubType = 0;
    size_t offTransformPosition = 0;
    size_t offActorModelName = 0;
    size_t offActorModelIdName = 0;
    size_t offActorModelInstanceId = 0;
    size_t offActorModelNickName = 0;
    size_t offActorModelActorConfig = 0;
    size_t offActorConfigInfoLocal = 0;
    size_t offActorInfoLocalName = 0;
    size_t offActorInfoLocalId = 0;
    size_t offActorInfoIconNameActor = 0;
    size_t offActorInfoIconNameIconId = 0;
    size_t offActorAttackCom = 0;
    size_t offActorColliderCom = 0;
    size_t offAttackInfo = 0;
    size_t offAttackIsHitTesting = 0;
    size_t offAttackAims = 0;
    size_t offAttackCurrentAim = 0;
    size_t offAttackSkillConfig = 0;
    size_t offAttackRuntimeSkill = 0;
    size_t offAttackOwner = 0;
    size_t offAttackComponentSkill = 0;
    size_t offAttackComponentConfig = 0;
    size_t offAttackId = 0;
    size_t offAttackType = 0;
    size_t offAttackColliderData = 0;
    size_t offAttackHurtActor = 0;
    size_t offAttackActorModel = 0;
    size_t offColliderAttackList = 0;
    size_t offColliderAttackData = 0;
    size_t offColliderHurtList = 0;
    size_t offLColliderPosition = 0;
    size_t offLColliderShape = 0;
    size_t offLColliderScale = 0;
    size_t offLColliderActive = 0;
    size_t offActorModelActor = 0;
    size_t offPlayerIsRobot = 0;
    size_t offActorHasAI = 0;
    size_t offSkillGroupActionId = 0;
    size_t offSkillGroupCdTime = 0;
    size_t offSkillModelGroupConfig = 0;
    size_t offSkillGroupConfigName = 0;
    size_t offSkillGroupConfigActionId = 0;
    size_t offSkillGroupConfigCdTime = 0;
    size_t offSkillGroupConfigSkillType = 0;
    size_t offKeyboardControlLogicActor = 0;
    size_t offKeyboardControlSkillModels = 0;
    size_t offActorVKeyCom = 0;
    size_t offActorMoveCom = 0;
    size_t offCurSkillSet = 0;
    size_t offNormalSkillSet = 0;
    size_t offSkillModels = 0;
    size_t offCommonSkillModels = 0;
    void *getAssistSkillModelsMethod=nullptr;
    size_t offSkillIsUsing = 0;
    size_t offSkillType = 0;
    size_t offSkillIndex = 0;
    size_t offSkillGroupId = 0;
    size_t offSkillGroupKey = 0;
    size_t offSpriteInfoSprite = 0;
    size_t offActionButtonIconIcon = 0;
    size_t offSetterRawImage = 0;
    size_t offSetterPathKey = 0;
    size_t offSetterIdFormat = 0;
    size_t offSetterCurId = 0;
    size_t offSetterAppliedPath = 0;
    size_t offSetterIsLoading = 0;
    size_t offSetterPackToAtlas = 0;
    size_t offSetterInit = 0;
    size_t offSetterOnDestroyCalled = 0;

    std::vector<void *> uiAtlasObjects;
    bool uiAtlasesScanned = false;
    bool uiAtlasDiagLogged = false;
    DWORD lastUiAtlasScanTick = 0;
    std::unordered_map<int, SkillIconEntry> skillIconCache;
    std::unordered_map<int, std::unordered_map<std::wstring, EditorSkillCacheEntry>> editorSkillCache;
    std::unordered_map<std::wstring, SkillNameCacheEntry> skillNameCache;
    std::unordered_map<void *, ActorAttackHistory> actorAttackHistory;
    void *attackHistoryScene = nullptr;
    CombatFields combatFields;
    void *colliderIntersectMethod = nullptr;
    bool intersectionFailed = false;
    unsigned int invalidShapeLogged = 0;
    std::unordered_map<void *, AttackPhaseTracker> combatHistory;
    std::unordered_map<uintptr_t,esp_dodge_timing::InputLatency> qeStartLatency;
    float qeInputFrameMs=0;
    std::unordered_map<uintptr_t, ClipAttackWindowCache> clipAttackWindows;
    EscapeResult escapeResult;
    DodgeMotionHistory dodgeMotion;
    DodgeAttempt dodgeAttempt;
    void *checkSkillCanUseMethod = nullptr;
    void *canUseSkillVKeyMethod = nullptr;
    void *getActionInfoMethod=nullptr, *getStateMotionMethod=nullptr;
    void *getSkillDefaultIndexMethod=nullptr, *getActorMotionClipMethod=nullptr;
    void *getCurrentAttackCollidersMethod = nullptr;
    void *getCurrentHurtCollidersMethod = nullptr;
    void *getAttackColliderScaleMethod = nullptr;
    void *getBodyColliderScaleMethod = nullptr;
    void *dodgeCapsuleCastMethod = nullptr;
    void *dodgeTerrainGroupsField = nullptr;
    void *dodgeIntClass = nullptr;
    ULONGLONG lastDodgeRequest = 0;
    ULONGLONG lastAntiInterruptRequest = 0;
    uintptr_t lastAntiInterruptEnemy = 0;
    int lastAntiInterruptAction = 0;
    int lastAntiInterruptAttackId = 0;
    ULONGLONG lastDodgeSuccess = 0;
    float dodgeInputLatencyMs = 0.0f;
    esp_dodge_timing::InputLatency dodgeStartLatency;
    bool dodgeInputLatencyKnown = false;
    const wchar_t *dodgeInputLatencySource = L"editor_release_estimate";
    uintptr_t dodgeInputLatencyLocal = 0;
    int dodgeInputLatencyInstance = -1;
    std::vector<DodgeEffectiveWindow> dodgeEffectiveWindows;
    std::vector<DodgeEffectiveWindow> dodgeProtectionWindows;
    DodgeWindowObservation dodgeWindowObservation;
    void *getActorScriptMethod = nullptr;
    void *getRunningAoeArgsMethod = nullptr;
    void *dashActionClass = nullptr;
    void *combatItemModelClass = nullptr;
    void *move360Class=nullptr;
    void *moveRotateXZMethod=nullptr;
    void *timelineMotionTimeMethod=nullptr, *timelineCurvesMethod=nullptr;
    void *nativeAnimationTickField=nullptr, *nativeInputFrameField=nullptr;
    void *nativeLogicFpsField=nullptr;
    void *clipAniTimeMethod=nullptr, *moveCurvesPositionMethod=nullptr;
    void *currentMoveCurveMethod=nullptr;
    void *currentMoveCurveActiveMethod=nullptr;
    void *currentMoveSpeedMethod=nullptr;
    void *variableMoveActiveMethod=nullptr, *variableMoveFrameMethod=nullptr, *variableMoveSpeedMethod=nullptr;
    void *createInteractClass=nullptr, *spawnFindMethod=nullptr, *spawnTerrainYMethod=nullptr;
    void *canCancelLocalKeyMethod=nullptr, *freeRunActionClass=nullptr, *freeIdleActionClass=nullptr;
    void *getLocalInvincibleMethod=nullptr, *getLocalHurtEnabledMethod=nullptr;
    void *getPendingLocalVKeyMethod=nullptr;
    int lastDashPerfectTarget = -1;
    void *counterActor = nullptr;
    int counterAttackId = -1;
    ULONGLONG counterUntil = 0;
    bool counterArmed = false;
    ULONGLONG dodgeStatusTick = 0;
    std::wstring dodgeStatus;
    std::wstring combatLogBuffer;
    ULONGLONG combatLogTick = 0;
    std::mutex pendingAutoVKeyMutex;
    AutoVKeyCommand pendingAutoVKey;
    std::mutex attackInputMutex;
    AutoAttackInputObservation attackInput;
    std::mutex heldAutoVKeyMutex;
    std::vector<HeldAutoVKey> heldAutoVKeys;
    esp_dodge_timing::InputRecovery inputRecovery;
    std::mutex guardTimingMutex;
    esp_dodge_timing::GuardTiming guardTiming;
    std::atomic<int> pendingDodgeKeys{ 4 };
    std::atomic<uintptr_t> pendingDodgeSkill{0};
    std::unordered_map<void *, AvatarTextureCacheEntry> actorAvatarTextureCache;
    std::unordered_map<void *, std::wstring> actorPortraitIds;
    std::unordered_map<std::wstring, std::pair<void *, int>> rolePortraitImages;
    DWORD lastActorAvatarScanTick = 0;
    std::vector<void *> actionButtonIcons;
    bool actionButtonIconsScanned = false;
    DWORD lastActionButtonScanTick = 0;
    void *iconLoaderSetter = nullptr;
    void *iconLoaderRawImage = nullptr;
    bool iconLoaderInactive = false;
    bool iconLoaderBusy = false;
    bool iconLoaderRestoring = false;
    int iconLoaderSkillId = 0;
    int iconLoaderRequestId = 0;
    DWORD iconLoaderStart = 0;
    bool iconLoaderPackToAtlasSaved = false;
    uint8_t iconLoaderSavedPackToAtlas = 0;
    std::wstring iconLoaderTarget;
    std::wstring iconLoaderTargetPath;
    std::wstring iconLoaderOriginalId;
    DWORD lastStorySkipTick = 0;
    bool tutorialSkipPending = false;
    int tutorialSkipTicks = 0;
    bool espVisualLogged = false;

    bool loginSkipInvoked = false;
    bool loginBgLogged = false;
    bool loginBindLogged = false;
    bool loginVideoLogged = false;
    bool loginExceptionLogged = false;
    bool skipApiLogged = false;

    template <typename T>
    static T readAt(const void *base, size_t offset)
    {
        T value{};
        if (!base)
            return value;
        memcpy(&value, static_cast<const char *>(base) + offset, sizeof(T));
        return value;
    }

    template <typename T>
    static void writeAt(void *base, size_t offset, const T &value)
    {
        if (!base)
            return;
        memcpy(static_cast<char *>(base) + offset, &value, sizeof(T));
    }

    void *findClass(const char *ns, const char *name)
    {
        if (!domainGetAssemblies || !assemblyGetImage || !classFromName)
            return nullptr;
        size_t count = 0;
        void *const *assemblies = static_cast<void *const *>(domainGetAssemblies(domain, &count));
        if (!assemblies)
            return nullptr;
        for (size_t i = 0; i < count; ++i)
        {
            void *image = assemblyGetImage(assemblies[i]);
            if (!image)
                continue;
            void *klass = classFromName(image, ns, name);
            if (klass)
                return klass;
        }
        return nullptr;
    }

    void *findFieldInChain(void *klass, const char *name)
    {
        for (void *k = klass; k;)
        {
            void *field = classGetFieldFromName(k, name);
            if (field)
                return field;
            k = classGetParent ? classGetParent(k) : nullptr;
        }
        return nullptr;
    }

    void *findMethodInChain(void *klass, const char *name, int argc)
    {
        for (void *k = klass; k;)
        {
            void *method = classGetMethodFromName(k, name, argc);
            if (method)
                return method;
            k = classGetParent ? classGetParent(k) : nullptr;
        }
        return nullptr;
    }

    template <typename Fn>
    bool resolve(const char *name, Fn &fn)
    {
        fn = reinterpret_cast<Fn>(GetProcAddress(module, name));
        return fn != nullptr;
    }

    bool init()
    {
        if (ready)
            return true;
        DWORD now = GetTickCount();
        if (attempted && now - lastAttempt < 1000)
            return false;
        attempted = true;
        lastAttempt = now;

        if (!module)
            module = GetModuleHandleW(L"GameAssembly.dll");
        if (!module)
            return false;

        if (!domainGet) {
            if (!resolve("il2cpp_domain_get", domainGet)) return false;
            if (!resolve("il2cpp_domain_get_assemblies", domainGetAssemblies)) return false;
            if (!resolve("il2cpp_assembly_get_image", assemblyGetImage)) return false;
            if (!resolve("il2cpp_class_from_name", classFromName)) return false;
            if (!resolve("il2cpp_class_get_field_from_name", classGetFieldFromName)) return false;
            if (!resolve("il2cpp_field_static_get_value", fieldStaticGetValue)) return false;
            if (!resolve("il2cpp_field_get_offset", fieldGetOffset)) return false;
            if (!resolve("il2cpp_class_get_method_from_name", classGetMethodFromName)) return false;
            if (!resolve("il2cpp_runtime_invoke", runtimeInvoke)) return false;
            if (!resolve("il2cpp_thread_attach", threadAttach)) return false;
            if (!resolve("il2cpp_object_unbox", objectUnbox)) return false;
            if (!resolve("il2cpp_class_get_parent", classGetParent)) return false;
            if (!resolve("il2cpp_class_get_type", classGetType)) return false;
            if (!resolve("il2cpp_type_get_object", typeGetObject)) return false;
            if (!resolve("il2cpp_string_new", stringNew)) return false;
            resolve("il2cpp_array_new", arrayNew);
            resolve("il2cpp_method_get_param", methodGetParam);
            resolve("il2cpp_class_from_il2cpp_type", classFromType);
            resolve("il2cpp_object_new", objectNew);
            resolve("il2cpp_gchandle_new", gcHandleNew);
            resolve("il2cpp_gchandle_free", gcHandleFree);
            resolve("il2cpp_class_get_methods",classGetMethods);
            resolve("il2cpp_method_get_name",methodGetName);
            resolve("il2cpp_method_get_param_count",methodGetParamCount);
        }

        domain = domainGet();
        if (!domain)
            return false;
        threadAttach(domain);

        engineClass = findClass("KF", "KFEngine");
        playerManagerClass = findClass("KF", "KFPlayerManager");
        actorClass = findClass("KF", "KFActor");
        playerActorClass = findClass("KF", "PlayerActor");
        cameraManagerClass = findClass("UC.Runtime.CameraModule", "CameraManager");
        cameraClass = findClass("UnityEngine", "Camera");
        vEngineClass = findClass("UC.Runtime.BattleCore", "VEngine");
        kfSceneClass = findClass("KF", "KFScene");
        uiManagerClass = findClass("UC.Runtime.UI.Core", "UIManager");
        uiCommonBgClass = findClass("UC.Runtime.UI", "UICommonBg");
        windowCollectionClass = findClass("UC.Runtime.UI.Core", "WindowCollection");
        timelineClass = findClass("UC.Runtime.TimelinePlay", "UCRuntimeTimeline");
        cgUtilClass = findClass("UC.Runtime.TimelinePlay", "CGDirectorUtil");
        storySkipCtrlClass = findClass("UC.Runtime.UI.Window", "UIStorySkipCtrl");
        windowCtrlClass = findClass("UC.Runtime.UI.Core", "UIWindowCtrl");
        bggHardMaskClass = findClass("UC.UI", "BGGHardMaskCtrl");
        popupConfirmClass = findClass("UC.Runtime.UI", "UIPopupConfirmCtrl");
        battleManagerClass = findClass("UC", "UCBattleManager");
        aiServerLocalHostClass = findClass("UC", "UCAIServerLocalHost");
        aiPvpRoomClass = findClass("UC", "AIPVPRoom");
        vkeySendCenterClass = findClass("UC.Runtime.BattleCore", "VKeySendCenter");
        runBehaviourClass = findClass("Move.Core", "RunBehaviour");
        moveDirToInputArgMethod = runBehaviourClass ?
            findMethodInChain(runBehaviourClass, "MoveDirToInputArg", 1) : nullptr;
        void *logicLocomotionClass = findClass("KF", "LogicLocomotionBehaviour");
        setupVKeyArgMethod = logicLocomotionClass ?
            findMethodInChain(logicLocomotionClass, "SetupVKeyArg", 5) : nullptr;
        uintArr1Class = findClass("pvppb", "UIntArr1");
        if (setupVKeyArgMethod && uintArr1Class && methodGetParam &&
            methodGetParam(setupVKeyArgMethod,0)!=uintArr1Class)
            setupVKeyArgMethod=nullptr;
        blockingActionClass = findClass("KF", "BlockingAction");
        displayBridgeClass = findClass("KF", "DisplayBridge");
        vActorClass = findClass("UC.Runtime.Units", "VActor");
        vAnimatorComponentClass = findClass("UC.Runtime.Animation", "VAnimatorComponent");
        vModelRigComponentClass = findClass("UC.Runtime.Units", "VModelRigComponent");
        vModelRigItemClass = findClass("UC.Runtime.Units", "VModelRigItem");
        gameObjectClass = findClass("UnityEngine", "GameObject");
        transformClass = findClass("UnityEngine", "Transform");
        actorModelClass = findClass("KF", "ActorModel");
        skillModelClass = findClass("KF", "SkillModel");
        skillGroupLocalClass = findClass("protocol.config.Skill", "SkillGroupLocal");
        actionInfoClass = findClass("KF", "ActionInfo");
        dynamicActionClass = findClass("KF", "DynamicAction");
        transform3dClass = findClass("KF", "Transform3D");
        actorModelSkillSetClass = findClass("KF", "ActorModelSkillSet");
        atlasManagerClass = findClass("UC.Runtime.UI.Core", "AtlasManager");
        uiAtlasClass = findClass("UC.Runtime.UI.Core", "UIAtlas");
        spriteInfoClass = findClass("UC.Runtime.UI.Core", "SpriteInfo");
        spriteClass = findClass("UnityEngine", "Sprite");
        texture2dClass = findClass("UnityEngine", "Texture2D");
        actionButtonIconClass = findClass("UC.UI", "ActionButtonIcon");
        dynamicRawSetterClass = findClass("UC.Runtime.UI.Component.Basic", "UIDynamicRawImageSetter");
        uiRawImageClass = findClass("UC.Runtime.UI.Component", "UIRawImage");
        unityComponentClass = findClass("UnityEngine", "Component");
        unityGameObjectClass = findClass("UnityEngine", "GameObject");
        resourcesClass = findClass("UnityEngine", "Resources");
        actorConfigClass = findClass("KF", "ActorConfig");
        actorInfoLocalClass = findClass("protocol.config.Actor", "ActorInfoLocal");
        actorInfoIconNameClass = findClass("UC", "ActorInfoIconAndName");
        attackComponentClass = findClass("KF", "AttackComponent");
        collision3DClass = findClass("KF", "KFCollision3D");
        battleSyncClass = findClass("KF", "BattleSyncComponent");
        lockStepEntryClass = findClass("KF", "LockStepEntry");
        attackInfoClass = findClass("KF", "AttackInfo");
        colliderComponentClass = findClass("KF", "KFColliderComponent");
        lColliderClass = findClass("Morefun.LockStep", "LCollider");
        skillGroupConfigClass = findClass("KF", "SkillGroupConfig");
        keyboardControlClass = findClass("UC.Runtime.Units", "VKeyBoardControlComponent");
        vKeyComponentClass = findClass("KF", "KFVKeyComponent");
        moveBaseClass = findClass("KF", "KFMoveBase");
        moveComponentClass = findClass("KF", "KFMoveComponent");

        if (!engineClass || !playerManagerClass || !actorClass || !cameraClass)
            return false;

        engineCurrentField = findFieldInChain(engineClass, "<Current>k__BackingField");
        enginePlayerManagerField = findFieldInChain(engineClass, "m_playerManager");
        engineMainPlayerField = findFieldInChain(engineClass, "_mainPlayer");
        playerRealListField = findFieldInChain(playerManagerClass, "_realPlayerList");
        playerListField = findFieldInChain(playerManagerClass, "_playerList");
        actorBonesField = findFieldInChain(actorClass, "m_currentBones");
        actorHasBonesField = findFieldInChain(actorClass, "m_hasBones");
        sceneField = findFieldInChain(engineClass, "m_scene");
        sceneActorListField = findFieldInChain(kfSceneClass, "_actorList");
        cameraInstanceField = findFieldInChain(cameraManagerClass, "s_instance");
        vEngineCurrentField = findFieldInChain(vEngineClass, "<Current>k__BackingField");
        uiManagerInstanceField = findFieldInChain(uiManagerClass, "s_instance");
        uiManagerWindowCollectionField = findFieldInChain(uiManagerClass, "m_windowCollection");
        windowCollectionListField = findFieldInChain(windowCollectionClass, "m_list");
        uiCommonBgBindField = findFieldInChain(uiCommonBgClass, "m_bind");
        uiCommonBgCurrentVideoField = findFieldInChain(uiCommonBgClass, "m_currentPlayingVideo");
        timelineIsPlayingField = findFieldInChain(timelineClass, "m_isPlaying");
        windowOpenedField = findFieldInChain(windowCtrlClass, "m_opened");
        windowPureHiddenField = findFieldInChain(windowCtrlClass, "m_pureHidden");
        windowHiddenField = findFieldInChain(windowCtrlClass, "m_hidden");
        bggInstanceField = findFieldInChain(bggHardMaskClass, "<Instance>k__BackingField");
        battleManagerInstanceField = findFieldInChain(battleManagerClass, "s_instance");
        actorDisplayBridgeField = findFieldInChain(actorClass, "_displayBridge");
        displayBridgeDisplayField = findFieldInChain(displayBridgeClass, "_display");
        vActorModelRigField = findFieldInChain(vActorClass, "ModelRigComponent");
        vActorAnimatorCompField = findFieldInChain(vActorClass, "AnimatorComponent");
        vActorHeightField = findFieldInChain(vActorClass, "height");
        vAnimatorModelRigField = findFieldInChain(vAnimatorComponentClass, "m_modelRig");
        vModelRigCurrentItemField = findFieldInChain(vModelRigComponentClass, "m_currentRigItem");
        actorModelField = findFieldInChain(actorClass, "_actorModel");
        actorTransformField = findFieldInChain(actorClass, "_transform");
        actorCurrActionField = findFieldInChain(actorClass, "_currAction");
        modelUsingSkillField = findFieldInChain(actorModelClass, "_usingsm");
        skillConfigField = findFieldInChain(skillModelClass, "<skillConfig>k__BackingField");
        skillGroupNameField = findFieldInChain(skillGroupLocalClass, "name");
        actionInfoField = findFieldInChain(dynamicActionClass, "m_actionInfo");
        actionNameField = findFieldInChain(actionInfoClass, "name");
        actorModelDeadField = findFieldInChain(actorModelClass, "m_isDead");
        actorModelLastDashPerfectTargetField = findFieldInChain(actorModelClass,
            "<LastDashPerfectTargetInstanceId>k__BackingField");
        actorModelSubTypeField = findFieldInChain(actorModelClass, "<subType>k__BackingField");
        transformPositionField = findFieldInChain(transform3dClass, "m_position");
        actorModelNameField = findFieldInChain(actorModelClass, "<name>k__BackingField");
        actorModelIdNameField = findFieldInChain(actorModelClass, "<idName>k__BackingField");
        actorModelInstanceIdField = findFieldInChain(actorModelClass, "<instanceID>k__BackingField");
        actorModelNickNameField = findFieldInChain(actorModelClass, "nickName");
        actorModelActorConfigField = findFieldInChain(actorModelClass, "<actorConfig>k__BackingField");
        actorConfigInfoLocalField = findFieldInChain(actorConfigClass, "_actorInfoLocal");
        actorInfoLocalNameField = findFieldInChain(actorInfoLocalClass, "name");
        actorInfoLocalIdField = findFieldInChain(actorInfoLocalClass, "id");
        actorInfoIconNameActorField = findFieldInChain(actorInfoIconNameClass, "m_actor");
        actorInfoIconNameIconIdField = findFieldInChain(actorInfoIconNameClass, "m_iconId");
        actorAttackComField = findFieldInChain(actorClass, "_attackCom");
        actorColliderComField = findFieldInChain(actorClass, "_colliderCom");
        attackInfoField = findFieldInChain(attackComponentClass, "m_attackInfo");
        attackIsHitTestingField = findFieldInChain(attackComponentClass, "m_isHitTesting");
        attackAimsField = findFieldInChain(attackComponentClass, "<AttackAims>k__BackingField");
        attackCurrentAimField = findFieldInChain(attackComponentClass, "<CurrentAim>k__BackingField");
        attackSkillConfigField = findFieldInChain(attackInfoClass, "skillConfig");
        attackIdField = findFieldInChain(attackInfoClass, "attackID");
        attackTypeField = findFieldInChain(attackInfoClass, "attackType");
        attackColliderDataField = findFieldInChain(attackInfoClass, "attackColliderData");
        attackHurtActorField = findFieldInChain(attackInfoClass, "hurtActor");
        attackActorModelField = findFieldInChain(attackInfoClass, "attackActorModel");
        colliderAttackListField = findFieldInChain(colliderComponentClass, "_attackColliders");
        colliderAttackDataField = findFieldInChain(colliderComponentClass, "_attackColliderData");
        colliderHurtListField = findFieldInChain(colliderComponentClass, "_hurtColliders");
        lColliderPositionField = findFieldInChain(lColliderClass, "m_position");
        lColliderShapeField = findFieldInChain(lColliderClass, "shape");
        lColliderScaleField = findFieldInChain(lColliderClass, "shapescale");
        lColliderActiveField = findFieldInChain(lColliderClass, "<IsActive>k__BackingField");
        actorModelActorField = findFieldInChain(actorModelClass, "_actor");
        playerActorIsRobotField = findFieldInChain(playerActorClass, "<IsRobot>k__BackingField");
        actorHasAIField = findFieldInChain(actorClass, "<HasAI>k__BackingField");
        skillGroupActionIdField = findFieldInChain(skillGroupLocalClass, "action_id");
        skillGroupCdTimeField = findFieldInChain(skillGroupLocalClass, "cd_time");
        skillModelGroupConfigField = findFieldInChain(skillModelClass, "<groupConfig>k__BackingField");
        skillGroupConfigNameField = findFieldInChain(skillGroupConfigClass, "<name>k__BackingField");
        skillGroupConfigActionIdField = findFieldInChain(skillGroupConfigClass, "<action_id>k__BackingField");
        skillGroupConfigCdTimeField = findFieldInChain(skillGroupConfigClass, "<cd_time>k__BackingField");
        skillGroupConfigSkillTypeField = findFieldInChain(skillGroupConfigClass, "<skill_type>k__BackingField");
        keyboardControlLogicActorField = findFieldInChain(keyboardControlClass, "_logicActor");
        keyboardControlSkillModelsField = findFieldInChain(keyboardControlClass, "_skillModels");
        keyboardGetVKeyFromSlotMethod = findMethodInChain(keyboardControlClass, "GetVKeyFromSlot", 1);
        keyboardInputVKeyMethod = findMethodInChain(keyboardControlClass, "InputVKey", 2);
        actorModelActMethod = findMethodInChain(actorModelClass, "Act", 4);
        skillTryUseSkillMethod = findMethodInChain(skillModelClass, "TryUseSkill", 2);
        vKeyComponentInputVKeyMethod = findMethodInChain(vKeyComponentClass, "InputVKey", 2);
        actorVKeyComField = findFieldInChain(actorClass, "<VKeyCom>k__BackingField");
        moveSetPositionYMethod = findMethodInChain(moveBaseClass, "SetPositionY", 1);
        actorMoveComField = findFieldInChain(actorClass, "_moveCom");
        moveOnTickMethod = findMethodInChain(moveComponentClass, "OnTick", 1);
        void *acceptDmgMethod = findMethodInChain(attackComponentClass, "AcceptDmg", 2);
        void *setDmgMethod = findMethodInChain(attackInfoClass, "set_DmgValue", 1);
        attackAcceptDmgMethod = acceptDmgMethod ? GameApi::readAt<void *>(acceptDmgMethod, 0) : nullptr;
        attackInfoSetDmgValueMethod = setDmgMethod ? GameApi::readAt<void *>(setDmgMethod, 0) : nullptr;
        void *addColliderMethod = findMethodInChain(
            colliderComponentClass, "AddAttackColliderFromData", 2);
        attackAddColliderMethod = addColliderMethod ? GameApi::readAt<void *>(addColliderMethod, 0) : nullptr;
        playerGetAIEnableMethod = findMethodInChain(playerActorClass, "get_AIEnable", 0);
        playerSetAIEnableMethod = findMethodInChain(playerActorClass, "set_AIEnable", 1);
        playerGetAITreeIdMethod = findMethodInChain(playerActorClass, "get_AITreeId", 0);
        playerCreateOrDeleteAutoAI = findMethodInChain(playerActorClass, "CreateOrDeleteAutoAI", 3);
        void *hitTest3DMethodInfo = collision3DClass
            ? findMethodInChain(collision3DClass, "HitTest3D", 3) : nullptr;
        hitTest3DMethod = hitTest3DMethodInfo ? GameApi::readAt<void *>(hitTest3DMethodInfo, 0) : nullptr;
        void *syncBattleHashMethodInfo = battleSyncClass
            ? findMethodInChain(battleSyncClass, "SyncBattleHash", 0) : nullptr;
        void *pvpSyncErrorMethodInfo = lockStepEntryClass
            ? findMethodInChain(lockStepEntryClass, "OnVKeyPVPSyncError", 2) : nullptr;
        syncBattleHashMethod = syncBattleHashMethodInfo
            ? GameApi::readAt<void *>(syncBattleHashMethodInfo, 0) : nullptr;
        pvpSyncErrorMethod = pvpSyncErrorMethodInfo
            ? GameApi::readAt<void *>(pvpSyncErrorMethodInfo, 0) : nullptr;
        curSkillSetField = findFieldInChain(actorModelClass, "curSkillSet");
        normalSkillSetField = findFieldInChain(actorModelClass, "normalSkillSet");
        skillModelsField = findFieldInChain(actorModelSkillSetClass, "<skillModels>k__BackingField");
        commonSkillModelsField = findFieldInChain(actorModelSkillSetClass, "<commonSkillModels>k__BackingField");
        getAssistSkillModelsMethod=findMethodInChain(actorModelClass,"GetAssistSkillModels",1);
        skillIsUsingField = findFieldInChain(skillModelClass, "<isUsing>k__BackingField");
        skillTypeField = findFieldInChain(skillGroupLocalClass, "skill_type");
        skillIndexField = findFieldInChain(skillGroupLocalClass, "index");
        skillGroupIdField = findFieldInChain(skillGroupLocalClass, "id");
        skillGroupKeyField = findFieldInChain(skillGroupLocalClass, "key");
        spriteInfoSpriteField = findFieldInChain(spriteInfoClass, "sprite");
        actionButtonIconIconField = findFieldInChain(actionButtonIconClass, "icon");
        setterRawImageField = findFieldInChain(dynamicRawSetterClass, "rawImage");
        setterPathKeyField = findFieldInChain(dynamicRawSetterClass, "pathKey");
        setterIdFormatField = findFieldInChain(dynamicRawSetterClass, "idFormat");
        setterCurIdField = findFieldInChain(dynamicRawSetterClass, "m_curId");
        setterAppliedPathField = findFieldInChain(dynamicRawSetterClass, "m_activatedPath");
        setterIsLoadingField = findFieldInChain(dynamicRawSetterClass, "m_isLoading");
        setterPackToAtlasField = findFieldInChain(dynamicRawSetterClass, "packToAtlas");
        setterInitField = findFieldInChain(dynamicRawSetterClass, "m_init");
        setterOnDestroyCalledField = findFieldInChain(dynamicRawSetterClass, "m_onDestroyCalled");

        static const char *rigBoneNames[17] = {
            "HipsNode", "SpineNode", "ChestNode", "NeckNode", "HeadNode",
            "LeftUpArm", "LeftLowArm", "LeftHandNode",
            "RightUpArm", "RightLowArm", "RightHandNode",
            "LeftUpLeg", "LeftLowLeg", "LeftFoot",
            "RightUpLeg", "RightLowLeg", "RightFoot"
        };
        for (int i = 0; i < 17; ++i)
        {
            rigBoneFields[i] = findFieldInChain(vModelRigItemClass, rigBoneNames[i]);
            if (i == 2 && !rigBoneFields[i])
                rigBoneFields[i] = findFieldInChain(vModelRigItemClass, "Spine1Node");
        }

        if (!engineCurrentField || !enginePlayerManagerField || !engineMainPlayerField ||
            !playerRealListField || !playerListField || !actorBonesField)
            return false;

        offEnginePlayerManager = fieldGetOffset(enginePlayerManagerField);
        offEngineMainPlayer = fieldGetOffset(engineMainPlayerField);
        offPlayerRealList = fieldGetOffset(playerRealListField);
        offPlayerList = fieldGetOffset(playerListField);
        offActorBones = fieldGetOffset(actorBonesField);
        offActorHasBones = actorHasBonesField ? fieldGetOffset(actorHasBonesField) : 0;
        offEngineScene = sceneField ? fieldGetOffset(sceneField) : 0;
        offSceneActorList = sceneActorListField ? fieldGetOffset(sceneActorListField) : 0;
        offUiManagerWindowCollection = uiManagerWindowCollectionField ? fieldGetOffset(uiManagerWindowCollectionField) : 0;
        offWindowCollectionList = windowCollectionListField ? fieldGetOffset(windowCollectionListField) : 0;
        offUiCommonBgBind = uiCommonBgBindField ? fieldGetOffset(uiCommonBgBindField) : 0;
        offUiCommonBgCurrentVideo = uiCommonBgCurrentVideoField ? fieldGetOffset(uiCommonBgCurrentVideoField) : 0;
        offTimelineIsPlaying = timelineIsPlayingField ? fieldGetOffset(timelineIsPlayingField) : 0;
        offWindowOpened = windowOpenedField ? fieldGetOffset(windowOpenedField) : 0;
        offWindowPureHidden = windowPureHiddenField ? fieldGetOffset(windowPureHiddenField) : 0;
        offWindowHidden = windowHiddenField ? fieldGetOffset(windowHiddenField) : 0;
        offActorDisplayBridge = actorDisplayBridgeField ? fieldGetOffset(actorDisplayBridgeField) : 0;
        offDisplayBridgeDisplay = displayBridgeDisplayField ? fieldGetOffset(displayBridgeDisplayField) : 0;
        offVActorModelRig = vActorModelRigField ? fieldGetOffset(vActorModelRigField) : 0;
        offVActorAnimatorComp = vActorAnimatorCompField ? fieldGetOffset(vActorAnimatorCompField) : 0;
        offVActorHeight = vActorHeightField ? fieldGetOffset(vActorHeightField) : 0;
        offVAnimatorModelRig = vAnimatorModelRigField ? fieldGetOffset(vAnimatorModelRigField) : 0;
        offVModelRigCurrentItem = vModelRigCurrentItemField ? fieldGetOffset(vModelRigCurrentItemField) : 0;
        for (int i = 0; i < 17; ++i)
            rigBoneOffsets[i] = rigBoneFields[i] ? fieldGetOffset(rigBoneFields[i]) : 0;
        offActorModel = actorModelField ? fieldGetOffset(actorModelField) : 0;
        offActorTransform = actorTransformField ? fieldGetOffset(actorTransformField) : 0;
        offActorCurrAction = actorCurrActionField ? fieldGetOffset(actorCurrActionField) : 0;
        offModelUsingSkill = modelUsingSkillField ? fieldGetOffset(modelUsingSkillField) : 0;
        offSkillConfig = skillConfigField ? fieldGetOffset(skillConfigField) : 0;
        offSkillGroupName = skillGroupNameField ? fieldGetOffset(skillGroupNameField) : 0;
        offActionInfo = actionInfoField ? fieldGetOffset(actionInfoField) : 0;
        offActionName = actionNameField ? fieldGetOffset(actionNameField) : 0;
        offActorModelDead = actorModelDeadField ? fieldGetOffset(actorModelDeadField) : 0;
        offActorModelLastDashPerfectTarget = actorModelLastDashPerfectTargetField ?
            fieldGetOffset(actorModelLastDashPerfectTargetField) : 0;
        offActorModelSubType = actorModelSubTypeField ? fieldGetOffset(actorModelSubTypeField) : 0;
        offTransformPosition = transformPositionField ? fieldGetOffset(transformPositionField) : 0;
        offActorModelName = actorModelNameField ? fieldGetOffset(actorModelNameField) : 0;
        offActorModelIdName = actorModelIdNameField ? fieldGetOffset(actorModelIdNameField) : 0;
        offActorModelInstanceId = actorModelInstanceIdField ? fieldGetOffset(actorModelInstanceIdField) : 0;
        offActorModelNickName = actorModelNickNameField ? fieldGetOffset(actorModelNickNameField) : 0;
        offActorModelActorConfig = actorModelActorConfigField ? fieldGetOffset(actorModelActorConfigField) : 0;
        offActorConfigInfoLocal = actorConfigInfoLocalField ? fieldGetOffset(actorConfigInfoLocalField) : 0;
        offActorInfoLocalName = actorInfoLocalNameField ? fieldGetOffset(actorInfoLocalNameField) : 0;
        offActorInfoLocalId = actorInfoLocalIdField ? fieldGetOffset(actorInfoLocalIdField) : 0;
        offActorInfoIconNameActor = actorInfoIconNameActorField ? fieldGetOffset(actorInfoIconNameActorField) : 0;
        offActorInfoIconNameIconId = actorInfoIconNameIconIdField ? fieldGetOffset(actorInfoIconNameIconIdField) : 0;
        offCurSkillSet = curSkillSetField ? fieldGetOffset(curSkillSetField) : 0;
        offNormalSkillSet = normalSkillSetField ? fieldGetOffset(normalSkillSetField) : 0;
        offSkillModels = skillModelsField ? fieldGetOffset(skillModelsField) : 0;
        offCommonSkillModels = commonSkillModelsField ? fieldGetOffset(commonSkillModelsField) : 0;
        offSkillIsUsing = skillIsUsingField ? fieldGetOffset(skillIsUsingField) : 0;
        offSkillType = skillTypeField ? fieldGetOffset(skillTypeField) : 0;
        offSkillIndex = skillIndexField ? fieldGetOffset(skillIndexField) : 0;
        offSkillGroupId = skillGroupIdField ? fieldGetOffset(skillGroupIdField) : 0;
        offSkillGroupKey = skillGroupKeyField ? fieldGetOffset(skillGroupKeyField) : 0;
        offSpriteInfoSprite = spriteInfoSpriteField ? fieldGetOffset(spriteInfoSpriteField) : 0;
        offActionButtonIconIcon = actionButtonIconIconField ? fieldGetOffset(actionButtonIconIconField) : 0;
        offSetterRawImage = setterRawImageField ? fieldGetOffset(setterRawImageField) : 0;
        offSetterPathKey = setterPathKeyField ? fieldGetOffset(setterPathKeyField) : 0;
        offSetterIdFormat = setterIdFormatField ? fieldGetOffset(setterIdFormatField) : 0;
        offSetterCurId = setterCurIdField ? fieldGetOffset(setterCurIdField) : 0;
        offSetterAppliedPath = setterAppliedPathField ? fieldGetOffset(setterAppliedPathField) : 0;
        offSetterIsLoading = setterIsLoadingField ? fieldGetOffset(setterIsLoadingField) : 0;
        offSetterPackToAtlas = setterPackToAtlasField ? fieldGetOffset(setterPackToAtlasField) : 0;
        offSetterInit = setterInitField ? fieldGetOffset(setterInitField) : 0;
        offSetterOnDestroyCalled = setterOnDestroyCalledField ? fieldGetOffset(setterOnDestroyCalledField) : 0;
        offActorAttackCom = actorAttackComField ? fieldGetOffset(actorAttackComField) : 0;
        offActorColliderCom = actorColliderComField ? fieldGetOffset(actorColliderComField) : 0;
        offAttackInfo = attackInfoField ? fieldGetOffset(attackInfoField) : 0;
        offAttackIsHitTesting = attackIsHitTestingField ? fieldGetOffset(attackIsHitTestingField) : 0;
        offAttackAims = attackAimsField ? fieldGetOffset(attackAimsField) : 0;
        offAttackCurrentAim = attackCurrentAimField ? fieldGetOffset(attackCurrentAimField) : 0;
        offAttackSkillConfig = attackSkillConfigField ? fieldGetOffset(attackSkillConfigField) : 0;
        offAttackId = attackIdField ? fieldGetOffset(attackIdField) : 0;
        offAttackType = attackTypeField ? fieldGetOffset(attackTypeField) : 0;
        offAttackColliderData = attackColliderDataField ? fieldGetOffset(attackColliderDataField) : 0;
        offAttackHurtActor = attackHurtActorField ? fieldGetOffset(attackHurtActorField) : 0;
        offAttackActorModel = attackActorModelField ? fieldGetOffset(attackActorModelField) : 0;
        void *attackRuntimeSkillField = findFieldInChain(attackInfoClass, "runtimeSkillModel");
        void *attackOwnerField = findFieldInChain(attackInfoClass, "attackActor");
        void *componentSkillField = findFieldInChain(attackComponentClass, "m_runtimeSkillModel");
        void *componentConfigField = findFieldInChain(attackComponentClass, "<SkillConfig>k__BackingField");
        offAttackRuntimeSkill = attackRuntimeSkillField ? fieldGetOffset(attackRuntimeSkillField) : 0;
        offAttackOwner = attackOwnerField ? fieldGetOffset(attackOwnerField) : 0;
        offAttackComponentSkill = componentSkillField ? fieldGetOffset(componentSkillField) : 0;
        offAttackComponentConfig = componentConfigField ? fieldGetOffset(componentConfigField) : 0;
        offColliderAttackList = colliderAttackListField ? fieldGetOffset(colliderAttackListField) : 0;
        offColliderAttackData = colliderAttackDataField ? fieldGetOffset(colliderAttackDataField) : 0;
        offColliderHurtList = colliderHurtListField ? fieldGetOffset(colliderHurtListField) : 0;
        offLColliderPosition = lColliderPositionField ? fieldGetOffset(lColliderPositionField) : 0;
        offLColliderShape = lColliderShapeField ? fieldGetOffset(lColliderShapeField) : 0;
        offLColliderScale = lColliderScaleField ? fieldGetOffset(lColliderScaleField) : 0;
        offLColliderActive = lColliderActiveField ? fieldGetOffset(lColliderActiveField) : 0;
        offActorModelActor = actorModelActorField ? fieldGetOffset(actorModelActorField) : 0;
        offPlayerIsRobot = playerActorIsRobotField ? fieldGetOffset(playerActorIsRobotField) : 0;
        offActorHasAI = actorHasAIField ? fieldGetOffset(actorHasAIField) : 0;
        offSkillGroupActionId = skillGroupActionIdField ? fieldGetOffset(skillGroupActionIdField) : 0;
        offSkillGroupCdTime = skillGroupCdTimeField ? fieldGetOffset(skillGroupCdTimeField) : 0;
        offSkillModelGroupConfig = skillModelGroupConfigField ? fieldGetOffset(skillModelGroupConfigField) : 0;
        offSkillGroupConfigName = skillGroupConfigNameField ? fieldGetOffset(skillGroupConfigNameField) : 0;
        offSkillGroupConfigActionId = skillGroupConfigActionIdField ? fieldGetOffset(skillGroupConfigActionIdField) : 0;
        offSkillGroupConfigCdTime = skillGroupConfigCdTimeField ? fieldGetOffset(skillGroupConfigCdTimeField) : 0;
        offSkillGroupConfigSkillType = skillGroupConfigSkillTypeField ? fieldGetOffset(skillGroupConfigSkillTypeField) : 0;
        offKeyboardControlLogicActor = keyboardControlLogicActorField ? fieldGetOffset(keyboardControlLogicActorField) : 0;
        offKeyboardControlSkillModels = keyboardControlSkillModelsField ? fieldGetOffset(keyboardControlSkillModelsField) : 0;
        offActorVKeyCom = actorVKeyComField ? fieldGetOffset(actorVKeyComField) : 0;
        offActorMoveCom = actorMoveComField ? fieldGetOffset(actorMoveComField) : 0;

        cameraManagerGetMainCamera = cameraManagerClass ? findMethodInChain(cameraManagerClass, "get_MainCamera", 0) : nullptr;
        vEngineGetMainCamera = vEngineClass ? findMethodInChain(vEngineClass, "get_MainCamera", 0) : nullptr;
        cameraWorldToViewport = findMethodInChain(cameraClass, "WorldToViewportPoint", 1);
        actorGetGroupId = findMethodInChain(actorClass, "get_GroupID", 0);
        if (!actorGetGroupId)
            actorGetGroupId = findMethodInChain(actorClass, "get_SelfGroupID", 0);
        battleGetLocalPlayerIndex = findMethodInChain(battleManagerClass, "get_LocalPlayerIdx", 0);
        battleGetLocalGroupIdx = findMethodInChain(battleManagerClass, "get_LocalGroupIdx", 0);
        battleLocalTrainAIHostGetter = findMethodInChain(battleManagerClass, "get_LocalTrainAIHost", 0);
        aiSetTargetTrainStyleID = aiServerLocalHostClass ?
            findMethodInChain(aiServerLocalHostClass, "SetTargetTrainStyleID", 2) : nullptr;
        aiGetTargetTrainStyleID = aiServerLocalHostClass ?
            findMethodInChain(aiServerLocalHostClass, "GetTargetTrainStyleID", 1) : nullptr;
        aiStartTrainAIByPlayerList = aiServerLocalHostClass ?
            findMethodInChain(aiServerLocalHostClass, "StartTrainAIByPlayerList", 1) : nullptr;
        aiStartAIRunTimeFromPlayers = aiServerLocalHostClass ?
            findMethodInChain(aiServerLocalHostClass, "StartAIRunTimeFromPlayers", 3) : nullptr;
        vkeySendCenterSend3 = vkeySendCenterClass ?
            findMethodInChain(vkeySendCenterClass, "SendVKey", 3) : nullptr;
        vkeySendCenterSend4 = vkeySendCenterClass ?
            findMethodInChain(vkeySendCenterClass, "SendVKey", 4) : nullptr;
        vkeySendCenterFrameField = vkeySendCenterClass ?
            findFieldInChain(vkeySendCenterClass, "frameIndex") : nullptr;
        vkeySendCenterDelegateField = vkeySendCenterClass ?
            findFieldInChain(vkeySendCenterClass, "_sendVKeyDelegate") : nullptr;
        blockingGetCanPerfect = blockingActionClass ?
            findMethodInChain(blockingActionClass, "GetCanBlockingAttackPerfect", 0) : nullptr;
        blockingGetAttackVKey = blockingActionClass ?
            findMethodInChain(blockingActionClass, "GetBlockingAttackVKey", 0) : nullptr;
        blockingGetSuccessTarget = blockingActionClass ?
            findMethodInChain(blockingActionClass, "GetCurrentBlockingSuccessTarget", 0) : nullptr;
        blockingCanCounterByInput = blockingActionClass ?
            findMethodInChain(blockingActionClass, "CheckCanCounterByInput", 0) : nullptr;
        battleUiDefineClass = findClass("UC.Runtime.Module", "BattleUiDefine");
        enduranceItemValueField = battleUiDefineClass ?
            findFieldInChain(battleUiDefineClass, "EnduranceItemValue") : nullptr;
        void *blockingIsAttackField = blockingActionClass ?
            findFieldInChain(blockingActionClass, "m_isBlockingAttack") : nullptr;
        offBlockingIsAttack = blockingIsAttackField ? fieldGetOffset(blockingIsAttackField) : 0;
        aiReStartLocalTrainAI = aiServerLocalHostClass ?
            findMethodInChain(aiServerLocalHostClass, "ReStartLocalTrainAI", 0) : nullptr;
        aiStopLocalTrainAI = aiServerLocalHostClass ?
            findMethodInChain(aiServerLocalHostClass, "StopLocalTrainAi", 0) : nullptr;
        engineGetPlayerByRealId = findMethodInChain(engineClass, "GetPlayerByRealPlayerID", 1);
        vActorIsLocalControl = findMethodInChain(vActorClass, "get_IsLocalControl", 0);
        skipLoginMethod = findMethodInChain(uiCommonBgClass, "OnSkipClicked", 0);
        skipCgMethod = findMethodInChain(cgUtilClass, "SkipCG", 1);
        trySkipCgMethod = findMethodInChain(cgUtilClass, "TrySkip", 1);
        storySkipMethod = findMethodInChain(storySkipCtrlClass, "OnManualSkipClicked", 0);
        requestSkipGuideMethod = findMethodInChain(bggHardMaskClass, "RequestSkipCurrentGuide", 0);
        abandonAiTutorialMethod = findMethodInChain(battleManagerClass, "AbandonAiTutorialAndExit", 0);
        fightTypeMethod = findMethodInChain(battleManagerClass, "get_FightType", 0);
        giveUpBattleMethod = findMethodInChain(battleManagerClass, "OnGiveUpBattle", 0);
        gameObjectGetTransform = gameObjectClass ? findMethodInChain(gameObjectClass, "get_transform", 0) : nullptr;
        transformGetPosition = transformClass ? findMethodInChain(transformClass, "get_position", 0) : nullptr;
        cameraGetTransformMethod = cameraClass ? findMethodInChain(cameraClass, "get_transform", 0) : nullptr;
        transformGetForwardMethod = transformClass ? findMethodInChain(transformClass, "get_forward", 0) : nullptr;
        transformGetRightMethod = transformClass ? findMethodInChain(transformClass, "get_right", 0) : nullptr;
        getCurHpMethod = actorModelClass ? findMethodInChain(actorModelClass, "get_CurHP", 0) : nullptr;
        getCurHpMaxMethod = actorModelClass ? findMethodInChain(actorModelClass, "get_CurHPMax", 0) : nullptr;
        getCurMpMethod = actorModelClass ? findMethodInChain(actorModelClass, "get_CurMP", 0) : nullptr;
        getCurMpMaxMethod = actorModelClass ? findMethodInChain(actorModelClass, "get_CurMPMax", 0) : nullptr;
        getCurEnduranceMethod = actorModelClass ? findMethodInChain(actorModelClass, "get_CurEndurance", 0) : nullptr;
        getEnduranceMaxMethod = actorModelClass ? findMethodInChain(actorModelClass, "get_EnduranceMax", 0) : nullptr;
        getSkillShowCdMethod = skillModelClass ? findMethodInChain(skillModelClass, "get_ShowCDTime", 0) : nullptr;
        getSkillTotalCdMethod = skillModelClass ? findMethodInChain(skillModelClass, "get_TotalCDTime", 0) : nullptr;
        void *aiServerUtilsClass = findClass("UCAIServer", "AIServerUtils");
        getSkillRestCdMethod = aiServerUtilsClass ?
            findMethodInChain(aiServerUtilsClass, "GetRestCDTime", 1) : nullptr;
        getSkillLastTimeMethod = skillModelClass ?
            findMethodInChain(skillModelClass, "get_lastTime", 0) : nullptr;
        getSkillClockCurTimeMethod = skillModelClass ?
            findMethodInChain(skillModelClass, "get_ClockCurTime", 0) : nullptr;
        getSkillIdMethod = skillModelClass ? findMethodInChain(skillModelClass, "get_skillID", 0) : nullptr;
        atlasManagerGetAtlas = atlasManagerClass ? findMethodInChain(atlasManagerClass, "GetAtlas", 1) : nullptr;
        uiAtlasGetSprite = uiAtlasClass ? findMethodInChain(uiAtlasClass, "GetSprite", 1) : nullptr;
        spriteGetTexture = spriteClass ? findMethodInChain(spriteClass, "get_texture", 0) : nullptr;
        spriteGetTextureRect = spriteClass ? findMethodInChain(spriteClass, "get_textureRect", 0) : nullptr;
        textureGetWidth = texture2dClass ? findMethodInChain(texture2dClass, "get_width", 0) : nullptr;
        textureGetHeight = texture2dClass ? findMethodInChain(texture2dClass, "get_height", 0) : nullptr;
        textureGetNativeTexturePtr = texture2dClass ? findMethodInChain(texture2dClass, "GetNativeTexturePtr", 0) : nullptr;
        textureGetPixels32 = texture2dClass ? findMethodInChain(texture2dClass, "GetPixels32", 0) : nullptr;
        iconTextureConstructor = findIconTextureConstructor();
        iconTextureFormat = findMethodInChain(texture2dClass,"get_graphicsFormat",0);
        iconTextureMipLimit = findMethodInChain(texture2dClass,"get_activeMipmapLimit",0);
        iconTextureCopy = findMethodInChain(findClass("UnityEngine", "Graphics"), "CopyTexture", 12);
        iconTextureDestroy = findMethodInChain(findClass("UnityEngine", "Object"), "Destroy", 1);
        iconBuildResPath = findMethodInChain(dynamicRawSetterClass, "BuildResPath", 1);
        setDynamicImageLongMethod = dynamicRawSetterClass ? findMethodInChain(dynamicRawSetterClass, "SetDynamicImage", 4) : nullptr;
        setDynamicImageStringMethod = dynamicRawSetterClass ? findMethodInChain(dynamicRawSetterClass, "SetDynamicImage", 5) : nullptr;
        setDefaultImageMethod = dynamicRawSetterClass ? findMethodInChain(dynamicRawSetterClass, "SetDefaultImage", 0) : nullptr;
        uiRawImageGetTextureMethod = uiRawImageClass ? findMethodInChain(uiRawImageClass, "get_texture", 0) : nullptr;
        uiRawImageGetUvRectMethod = uiRawImageClass ? findMethodInChain(uiRawImageClass, "get_uvRect", 0) : nullptr;
        componentGetGameObjectMethod = unityComponentClass ? findMethodInChain(unityComponentClass, "get_gameObject", 0) : nullptr;
        gameObjectGetActiveInHierarchyMethod = unityGameObjectClass ? findMethodInChain(unityGameObjectClass, "get_activeInHierarchy", 0) : nullptr;
        findObjectsOfTypeAllMethod = resourcesClass ? findMethodInChain(resourcesClass, "FindObjectsOfTypeAll", 1) : nullptr;
        vActorGetResourceId = findMethodInChain(vActorClass, "get_uResID", 0);

        void *dataConfigManagerClass = findClass("UC.Runtime.Config", "DataConfigManager");
        editorSkillInfoClass = findClass("protocol.config.EditorSkillInfo", "EditorSkillInfo");
        dataConfigManagerGetInstance = dataConfigManagerClass
            ? findMethodInChain(dataConfigManagerClass, "get_Instance", 0) : nullptr;
        getEditorSkillInfoMethod = dataConfigManagerClass
            ? findMethodInChain(dataConfigManagerClass, "GetEditorSkillInfo", 2) : nullptr;
        getEditorSkillInfoDicMethod = dataConfigManagerClass
            ? findMethodInChain(dataConfigManagerClass, "GetEditorSkillInfoDic", 0) : nullptr;
        void *skillNameResolverClass = findClass("UC.Runtime.Skill", "SkillDisplayNameResolver");
        resolveBattleSkillNameMethod = skillNameResolverClass
            ? findMethodInChain(skillNameResolverClass, "ResolveBattleSkillName", 5) : nullptr;
        void *battleUtilsClass = findClass("UC.Runtime.Utils", "BattleUtils");
        battleIsPveMethod = battleUtilsClass ? findMethodInChain(battleUtilsClass, "get_IsPVE", 0) : nullptr;
        void *runtimeLevelField = skillModelClass ? findFieldInChain(skillModelClass, "<runtimeLevel>k__BackingField") : nullptr;
        offSkillRuntimeLevel = runtimeLevelField ? fieldGetOffset(runtimeLevelField) : 0;
        const char *editorFieldNames[EditorFieldCount] = {
            "ID", "skill_name", "attack_range", "attack_distance", "attack_collider_num",
            "start_time", "state_time", "release_time", "close_time", "move_time", "move_distance"
        };
        editorSkillFieldsReady = editorSkillInfoClass != nullptr;
        for (int i = 0; i < EditorFieldCount; ++i)
        {
            void *field = editorSkillInfoClass ? findFieldInChain(editorSkillInfoClass, editorFieldNames[i]) : nullptr;
            editorSkillOffsets[i] = field ? fieldGetOffset(field) : 0;
            editorSkillFieldsReady = editorSkillFieldsReady && field != nullptr;
        }
        bindCombatApi();

        if (!cameraWorldToViewport || (!cameraManagerGetMainCamera && !vEngineGetMainCamera))
            return false;

        if (!espVisualLogged)
        {
            espVisualLogged = true;
            int boneFields = 0;
            for (int i = 0; i < 17; ++i)
                if (rigBoneOffsets[i])
                    ++boneFields;
            std::wstring apiLog = L"ESP visual API: bridge=" +
                std::to_wstring(offActorDisplayBridge != 0) +
                L" display=" + std::to_wstring(offDisplayBridgeDisplay != 0) +
                L" vactor=" + std::to_wstring(vActorClass != nullptr) +
                L" rig=" + std::to_wstring(offVActorModelRig != 0 || offVAnimatorModelRig != 0) +
                L" rigitem=" + std::to_wstring(offVModelRigCurrentItem != 0) +
                L" go_transform=" + std::to_wstring(gameObjectGetTransform != nullptr) +
                L" transform_pos=" + std::to_wstring(transformGetPosition != nullptr) +
                L" bone_fields=" + std::to_wstring(boneFields) +
                L" hp=" + std::to_wstring(getCurHpMethod && getCurHpMaxMethod) +
                L" mp=" + std::to_wstring(getCurMpMethod && getCurMpMaxMethod) +
                L" endurance=" + std::to_wstring(getCurEnduranceMethod && getEnduranceMaxMethod) +
                L" model=" + std::to_wstring(offActorModel != 0) +
                L" action=" + std::to_wstring(offActorCurrAction && offActionInfo && offActionName) +
                L" skill=" + std::to_wstring(offModelUsingSkill && offSkillConfig && offSkillGroupName) +
                L" skill_list=" + std::to_wstring(offCurSkillSet && offSkillModels && getSkillShowCdMethod) +
                L" skill_rest_cd=" + std::to_wstring(getSkillRestCdMethod != nullptr) +
                L" skill_cd_direct=" + std::to_wstring(
                    getSkillTotalCdMethod != nullptr && getSkillLastTimeMethod != nullptr &&
                    getSkillClockCurTimeMethod != nullptr) +
                L" skill_reference=" + std::to_wstring(editorSkillFieldsReady && getEditorSkillInfoMethod && dataConfigManagerGetInstance) +
                L" skill_names=" + std::to_wstring(resolveBattleSkillNameMethod && battleIsPveMethod) +
                L" attack=" + std::to_wstring(offActorAttackCom && offAttackInfo) +
                L" attack_skill=" + std::to_wstring(offAttackRuntimeSkill && offAttackSkillConfig) +
                L" local_player=" + std::to_wstring(battleGetLocalPlayerIndex && engineGetPlayerByRealId) +
                L" local_control=" + std::to_wstring(vActorIsLocalControl != nullptr) +
                L" attack_colliders=" + std::to_wstring(offActorColliderCom && offColliderAttackList) +
                L" attack_aims=" + std::to_wstring(offAttackAims != 0) +
                L" pos=" + std::to_wstring(offActorTransform && offTransformPosition);
            introSkipLog(apiLog.c_str());
            WriteAutoCombatLog(L"ESP icon API constructor="+std::to_wstring(iconTextureConstructor!=nullptr)+
                L" copy_region="+std::to_wstring(iconTextureCopy!=nullptr)+
                L" graphics_format="+std::to_wstring(iconTextureFormat!=nullptr)+
                L" mip_limit="+std::to_wstring(iconTextureMipLimit!=nullptr));
        }

        if (!skipApiLogged)
        {
            skipApiLogged = true;
            if (!uiCommonBgClass)
                introSkipLog(L"skip API: UICommonBg class missing");
            else if (!uiManagerClass)
                introSkipLog(L"skip API: UIManager class missing");
            else if (!uiManagerInstanceField)
                introSkipLog(L"skip API: UIManager s_instance missing");
            else if (!uiManagerWindowCollectionField)
                introSkipLog(L"skip API: UIManager m_windowCollection missing");
            else if (!windowCollectionListField)
                introSkipLog(L"skip API: WindowCollection m_list missing");
            else if (!skipLoginMethod)
                introSkipLog(L"skip API: UICommonBg.OnSkipClicked missing");
            else
                introSkipLog(L"skip API: ready");
            if (!storySkipCtrlClass)
                introSkipLog(L"skip API: UIStorySkipCtrl class missing");
            else if (!storySkipMethod)
                introSkipLog(L"skip API: UIStorySkipCtrl.OnManualSkipClicked missing");
        }
        ready = true;
        return true;
    }

    void *readStaticPointer(void *field)
    {
        void *value = nullptr;
        if (field)
            fieldStaticGetValue(field, &value);
        return value;
    }

    void attachCurrentThread()
    {
        if (domain && threadAttach)
            threadAttach(domain);
    }

    void *invokeObject(void *method, void *object)
    {
        if (!method)
            return nullptr;
        void *exc = nullptr;
        void *result = runtimeInvoke(method, object, nullptr, &exc);
        if (exc || !result)
            return nullptr;
        return result;
    }

    bool collectObjectsOfType(void *klass, std::vector<void *> &out, size_t maxCount)
    {




        if (!klass || !classGetType || !typeGetObject || !findObjectsOfTypeAllMethod)
            return false;
        const void *metadataType = classGetType(klass);
        if (!metadataType)
            return false;
        void *type = typeGetObject(metadataType);
        if (!type)
            return false;
        void *args[1] = { type };
        void *exc = nullptr;
        void *array = runtimeInvoke(findObjectsOfTypeAllMethod, nullptr, args, &exc);
        if (exc || !array)
            return false;
        const size_t count = std::min<size_t>(readAt<size_t>(array, 0x18), maxCount);
        for (size_t i = 0; i < count; ++i)
        {
            void *object = readAt<void *>(array, 0x20 + i * sizeof(void *));
            if (object)
                out.push_back(object);
        }
        return true;
    }

    void *getCamera()
    {
        if (cameraManagerClass && cameraInstanceField && cameraManagerGetMainCamera)
        {
            void *manager = readStaticPointer(cameraInstanceField);
            if (manager)
            {
                void *camera = invokeObject(cameraManagerGetMainCamera, manager);
                if (camera)
                    return camera;
            }
        }
        if (vEngineClass && vEngineCurrentField && vEngineGetMainCamera)
        {
            void *engine = readStaticPointer(vEngineCurrentField);
            if (engine)
                return invokeObject(vEngineGetMainCamera, engine);
        }
        return nullptr;
    }

    void *getLocalPlayer(void *engine, const void *actorData, int actorCount)
    {
        void *manager = readStaticPointer(battleManagerInstanceField);
        void *indexValue = manager ? invokeObject(battleGetLocalPlayerIndex, manager) : nullptr;
        const int localIndex = indexValue ? readAt<int>(objectUnbox(indexValue), 0) : -1;
        if (localIndex > 0 && localIndex <= 255)
        {

            if (engineGetPlayerByRealId)
            {
                uint8_t playerId = static_cast<uint8_t>(localIndex);
                void *args[] = { &playerId };
                void *exception = nullptr;
                void *player = runtimeInvoke(engineGetPlayerByRealId, engine, args, &exception);
                if (!exception && player)
                    return player;
            }
            for (int i = 0; i < actorCount; ++i)
            {
                void *actor = readAt<void *>(actorData, static_cast<size_t>(i) * sizeof(void *));
                void *display = getDisplayActor(actor);
                void *value = display ? invokeObject(vActorIsLocalControl, display) : nullptr;
                if (value && readAt<uint8_t>(objectUnbox(value), 0) != 0)
                    return actor;
            }
        }
        return readAt<void *>(engine, offEngineMainPlayer);
    }

    void *resolveLocalPlayer()
    {
        void *engine = readStaticPointer(engineCurrentField);
        if (!engine)
            return nullptr;
        void *list = nullptr;
        if (offEngineScene && offSceneActorList)
        {
            void *scene = readAt<void *>(engine, offEngineScene);
            if (scene)
                list = readAt<void *>(scene, offSceneActorList);
        }
        if (!list)
        {
            void *manager = offEnginePlayerManager
                ? readAt<void *>(engine, offEnginePlayerManager) : nullptr;
            if (manager)
            {
                list = offPlayerList ? readAt<void *>(manager, offPlayerList) : nullptr;
                if (!list && offPlayerRealList)
                    list = readAt<void *>(manager, offPlayerRealList);
            }
        }
        const int count = list ? readAt<int>(list, 0x18) : 0;
        if (list && count > 0 && count <= 512)
        {
            void *items = readAt<void *>(list, 0x10);
            if (items)
            {
                void *local = getLocalPlayer(
                    engine, static_cast<const char *>(items) + 0x20, count);
                if (local)
                    return local;
            }
        }
        return readAt<void *>(engine, offEngineMainPlayer);
    }

    int getGroup(void *actor)
    {
        if (!actorGetGroupId || !actor)
            return -1;
        void *exc = nullptr;
        void *result = runtimeInvoke(actorGetGroupId, actor, nullptr, &exc);
        if (exc || !result)
            return -1;
        int *value = static_cast<int *>(objectUnbox(result));
        return value ? *value : -1;
    }

    void *getUiWindowByClass(void *windowClass)
    {
        if (!windowClass || !uiManagerInstanceField || !uiManagerWindowCollectionField || !windowCollectionListField)
            return nullptr;
        void *manager = readStaticPointer(uiManagerInstanceField);
        if (!manager)
            return nullptr;
        void *collection = readAt<void *>(manager, offUiManagerWindowCollection);
        if (!collection)
            return nullptr;
        void *list = readAt<void *>(collection, offWindowCollectionList);
        if (!list)
            return nullptr;
        int count = readAt<int>(list, 0x18);
        void *items = readAt<void *>(list, 0x10);
        if (!items || count <= 0 || count > 512)
            return nullptr;
        void *data = static_cast<char *>(items) + 0x20;
        for (int i = 0; i < count; ++i)
        {
            void *ctrl = readAt<void *>(data, static_cast<size_t>(i) * sizeof(void *));
            if (!ctrl || readAt<void *>(ctrl, 0) != windowClass)
                continue;
            if (offWindowOpened && readAt<uint8_t>(ctrl, offWindowOpened) == 0)
                continue;
            if (offWindowPureHidden && readAt<uint8_t>(ctrl, offWindowPureHidden) != 0)
                continue;
            if (offWindowHidden && readAt<uint8_t>(ctrl, offWindowHidden) != 0)
                continue;
            return ctrl;
        }
        return nullptr;
    }

    void *getUiCommonBg()
    {
        return getUiWindowByClass(uiCommonBgClass);
    }

    bool isAssignableTo(void *klass, void *baseClass)
    {
        for (void *k = klass; k; k = classGetParent ? classGetParent(k) : nullptr)
            if (k == baseClass)
                return true;
        return false;
    }

    void *getDisplayActor(void *actor)
    {
        if (!actor || !offActorDisplayBridge || !offDisplayBridgeDisplay)
            return nullptr;
        void *bridge = readAt<void *>(actor, offActorDisplayBridge);
        if (!bridge)
            return nullptr;
        void *display = readAt<void *>(bridge, offDisplayBridgeDisplay);
        if (!display)
            return nullptr;
        if (vActorClass && !isAssignableTo(readAt<void *>(display, 0), vActorClass))
            return nullptr;
        return display;
    }

    void *getDisplayRigItem(void *actor, int *stage = nullptr)
    {
        if (!actor || !offActorDisplayBridge || !offDisplayBridgeDisplay)
        {
            if (stage) *stage = 0;
            return nullptr;
        }
        void *bridge = readAt<void *>(actor, offActorDisplayBridge);
        if (!bridge)
        {
            if (stage) *stage = 1;
            return nullptr;
        }
        void *display = readAt<void *>(bridge, offDisplayBridgeDisplay);
        if (!display)
        {
            if (stage) *stage = 2;
            return nullptr;
        }
        if (vActorClass && !isAssignableTo(readAt<void *>(display, 0), vActorClass))
        {
            if (stage) *stage = 3;
            return nullptr;
        }
        void *rigComp = offVActorModelRig ? readAt<void *>(display, offVActorModelRig) : nullptr;
        if (!rigComp && offVActorAnimatorComp && offVAnimatorModelRig)
        {
            void *animator = readAt<void *>(display, offVActorAnimatorComp);
            if (animator)
                rigComp = readAt<void *>(animator, offVAnimatorModelRig);
        }
        if (!rigComp || !offVModelRigCurrentItem)
        {
            if (stage) *stage = 4;
            return nullptr;
        }
        void *item = readAt<void *>(rigComp, offVModelRigCurrentItem);
        if (stage) *stage = item ? 5 : 6;
        return item;
    }

    float getVActorHeight(void *actor)
    {
        if (!actor || !offActorDisplayBridge || !offDisplayBridgeDisplay || !offVActorHeight)
            return 0.0f;
        void *bridge = readAt<void *>(actor, offActorDisplayBridge);
        if (!bridge)
            return 0.0f;
        void *display = readAt<void *>(bridge, offDisplayBridgeDisplay);
        if (!display)
            return 0.0f;
        if (vActorClass && !isAssignableTo(readAt<void *>(display, 0), vActorClass))
            return 0.0f;
        return readAt<float>(display, offVActorHeight);
    }

    bool getNodeWorldPosition(void *node, V3 &position)
    {
        if (!node || !gameObjectGetTransform || !transformGetPosition)
            return false;
        void *exc = nullptr;
        void *transform = runtimeInvoke(gameObjectGetTransform, node, nullptr, &exc);
        if (exc || !transform)
            return false;
        void *result = runtimeInvoke(transformGetPosition, transform, nullptr, &exc);
        if (exc || !result)
            return false;
        V3 *value = static_cast<V3 *>(objectUnbox(result));
        if (!value)
            return false;
        position = *value;
        return std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z);
    }

    std::wstring readManagedString(void *str,int maximum=96)
    {
        if (!str)
            return {};
        int length = readAt<int>(str, 0x10);
        if (length <= 0)
            return {};
        if (length > maximum)
            length = maximum;
        std::wstring out;
        out.reserve(static_cast<size_t>(length));
        for (int i = 0; i < length; ++i)
        {
            wchar_t ch = readAt<wchar_t>(str, 0x14 + static_cast<size_t>(i) * sizeof(wchar_t));
            if (ch == 0)
                break;
            out.push_back(ch);
        }
        return out;
    }

    bool getActorWorldPosition(void *actor, V3 &position)
    {
        if (!actor || !offActorTransform || !offTransformPosition)
            return false;
        void *transform = readAt<void *>(actor, offActorTransform);
        if (!transform)
            return false;
        FVector3 raw = readAt<FVector3>(transform, offTransformPosition);
        position = { fixScalar(raw.x), fixScalar(raw.y), fixScalar(raw.z) };
        return std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z);
    }

    void *getActorModel(void *actor)
    {
        if (!actor || !offActorModel)
            return nullptr;
        return readAt<void *>(actor, offActorModel);
    }

    std::wstring getActorDisplayName(void *actor)
    {
        void *model = getActorModel(actor);
        if (!model)
            return {};
        std::wstring name;
        if (offActorModelName)
            name = readManagedString(readAt<void *>(model, offActorModelName));
        if (name.empty() && offActorModelActorConfig && offActorConfigInfoLocal && offActorInfoLocalName)
        {
            void *config = readAt<void *>(model, offActorModelActorConfig);
            if (config)
            {
                void *info = readAt<void *>(config, offActorConfigInfoLocal);
                if (info)
                    name = readManagedString(readAt<void *>(info, offActorInfoLocalName));
            }
        }
        if (name.empty() && offActorModelNickName)
            name = readManagedString(readAt<void *>(model, offActorModelNickName));
        return name;
    }

    std::wstring getActorIdText(void *actor)
    {
        void *model = getActorModel(actor);
        if (!model)
            return {};
        if (offActorModelIdName)
        {
            std::wstring idName = readManagedString(readAt<void *>(model, offActorModelIdName));
            if (!idName.empty())
                return idName;
        }
        if (offActorModelActorConfig && offActorConfigInfoLocal && offActorInfoLocalId)
        {
            void *config = readAt<void *>(model, offActorModelActorConfig);
            if (config)
            {
                void *info = readAt<void *>(config, offActorConfigInfoLocal);
                if (info)
                    return std::to_wstring(readAt<int>(info, offActorInfoLocalId));
            }
        }
        if (offActorModelInstanceId)
            return std::to_wstring(readAt<int>(model, offActorModelInstanceId));
        return {};
    }

    std::wstring getActorControlLabel(void *actor)
    {
        if (!actor)
            return L"未知";
        void *model = getActorModel(actor);
        const int subtype = (model && offActorModelSubType)
            ? readAt<int>(model, offActorModelSubType) : 0;
        if (subtype == 102 || subtype == 201 || subtype == 202)
            return L"人机";
        const bool hasAI = offActorHasAI && readAt<uint8_t>(actor, offActorHasAI) != 0;
        const bool trackedAI = wasActorAiControlled(actor);
        bool isRobot = trackedAI;
        if (subtype == 101)
        {
            bool robotField = false;
            bool aiEnabled = false;
            int treeId = 0;
            if (offPlayerIsRobot)
            {
                robotField = readAt<uint8_t>(actor, offPlayerIsRobot) != 0;
                isRobot = isRobot || robotField;
            }
            if (playerGetAIEnableMethod)
            {
                void *exception = nullptr;
                void *value = runtimeInvoke(playerGetAIEnableMethod, actor, nullptr, &exception);
                if (!exception && value)
                {
                    uint8_t *enabled = static_cast<uint8_t *>(objectUnbox(value));
                    if (enabled && *enabled != 0)
                    {
                        aiEnabled = true;
                        isRobot = true;
                    }
                }
            }
            if (playerGetAITreeIdMethod)
            {
                void *exception = nullptr;
                void *value = runtimeInvoke(playerGetAITreeIdMethod, actor, nullptr, &exception);
                if (!exception && value)
                {
                    int *valuePtr = static_cast<int *>(objectUnbox(value));
                    if (valuePtr)
                        treeId = *valuePtr;
                    if (treeId > 0)
                        isRobot = true;
                }
            }
            bool probe = false;
            {
                std::lock_guard<std::mutex> lock(g_actorLabelProbeMutex);
                auto it = g_actorLabelProbeSeen.find(actor);
                if (it == g_actorLabelProbeSeen.end())
                {
                    g_actorLabelProbeSeen[actor] = GetTickCount64();
                    probe = true;
                }
            }
            if (probe)
                WriteAutoCombatLog(L"ESP actor label probe actor_ptr="+
                    std::to_wstring(reinterpret_cast<uintptr_t>(actor))+
                    L" subtype="+std::to_wstring(subtype)+
                    L" has_ai="+std::to_wstring(hasAI ? 1 : 0)+
                    L" tracked_ai="+std::to_wstring(trackedAI ? 1 : 0)+
                    L" is_robot="+std::to_wstring(robotField ? 1 : 0)+
                    L" ai_enable="+std::to_wstring(aiEnabled ? 1 : 0)+
                    L" ai_tree="+std::to_wstring(treeId)+
                    L" label="+(isRobot ? std::wstring(L"人机") : std::wstring(L"真人"))+L"\r\n");
            return isRobot ? L"人机" : L"真人";
        }
        if (isRobot || hasAI)
            return L"人机";
        return L"未知";
    }

    std::wstring getActorActionName(void *actor)
    {
        void *model = getActorModel(actor);
        if (model && offActorModelDead && readAt<uint8_t>(model, offActorModelDead) != 0)
            return L"倒地";
        if (!offActorCurrAction || !offActionInfo || !offActionName)
            return {};
        void *action = readAt<void *>(actor, offActorCurrAction);
        if (!action)
            return {};
        void *info = readAt<void *>(action, offActionInfo);
        if (!info)
            return {};
        return readManagedString(readAt<void *>(info, offActionName));
    }

    std::wstring getActorSkillName(void *actor)
    {
        void *model = getActorModel(actor);
        if (!model || !offModelUsingSkill)
            return {};
        void *skill = readAt<void *>(model, offModelUsingSkill);
        if (!skill)
            return {};
        if (!offSkillConfig || !offSkillGroupName)
            return L"使用中";
        void *config = readAt<void *>(skill, offSkillConfig);
        if (!config)
            return L"使用中";
        std::wstring name = readManagedString(readAt<void *>(config, offSkillGroupName));
        return name.empty() ? std::wstring(L"使用中") : name;
    }

    float shapeBoundRadius(void *shape, float scale)
    {
        if (!shape)
            return -1.0f;
        if (!(scale > 0.0f) || !std::isfinite(scale))
            scale = 1.0f;
        const int type = readAt<int>(shape, 0x10);
        float radius = 0.0f;
        switch (type)
        {
        case 0:
        {
            const FVector3 half = readAt<FVector3>(shape, 0x18);
            const float x = fixScalar(half.x);
            const float y = fixScalar(half.y);
            const float z = fixScalar(half.z);
            radius = std::sqrt(x * x + y * y + z * z) +
                     fixScalar(readAt<int64_t>(shape, 0x30));
            break;
        }
        case 1:
            radius = fixScalar(readAt<int64_t>(shape, 0x18));
            break;
        case 2:
            radius = fixScalar(readAt<int64_t>(shape, 0x18)) +
                     fixScalar(readAt<int64_t>(shape, 0x20)) * 0.5f;
            break;
        case 4:
        {
            const float r = fixScalar(readAt<int64_t>(shape, 0x18));
            const float h = fixScalar(readAt<int64_t>(shape, 0x20));
            radius = std::sqrt(r * r + (h * 0.5f) * (h * 0.5f));
            break;
        }
        case 5:
        {
            const float outRadius = fixScalar(readAt<int64_t>(shape, 0x20));
            const float height = fixScalar(readAt<int64_t>(shape, 0x28));
            radius = std::sqrt(outRadius * outRadius + (height * 0.5f) * (height * 0.5f));
            break;
        }
        case 6:
        {
            const FVector3 half = readAt<FVector3>(shape, 0x30);
            const float x = fixScalar(half.x);
            const float y = fixScalar(half.y);
            const float z = fixScalar(half.z);
            radius = std::sqrt(x * x + y * y + z * z);
            break;
        }
        case 8:
        {
            const float r = fixScalar(readAt<int64_t>(shape, 0x18));
            const FVector3 a = readAt<FVector3>(shape, 0x20);
            const FVector3 b = readAt<FVector3>(shape, 0x38);
            const float ax = fixScalar(a.x), ay = fixScalar(a.y), az = fixScalar(a.z);
            const float bx = fixScalar(b.x), by = fixScalar(b.y), bz = fixScalar(b.z);
            radius = r + std::max(std::sqrt(ax * ax + ay * ay + az * az),
                                  std::sqrt(bx * bx + by * by + bz * bz));
            break;
        }
        default:
            return -1.0f;
        }
        return std::isfinite(radius) && radius >= 0.0f ? radius * scale : -1.0f;
    }

    bool dictionaryContainsKey(void *dictionary, void *key)
    {
        if (!dictionary || !key)
            return false;
        const int count = readAt<int>(dictionary, 0x20);
        if (count <= 0 || count > 256)
            return false;
        void *entries = readAt<void *>(dictionary, 0x18);
        if (!entries)
            return false;
        const int entryLength = readAt<int>(entries, 0x18);
        if (entryLength < count || entryLength > 4096)
            return false;
        for (int i = 0; i < count; ++i)
        {

            const size_t offset = 0x20 + static_cast<size_t>(i) * 0x18;
            if (readAt<int>(entries, offset) < 0)
                continue;
            void *entryKey = readAt<void *>(entries, offset + 0x8);
            if (entryKey == key)
                return true;
        }
        return false;
    }

    float readActiveAttackRange(void *actor, int &colliderCount)
    {
        colliderCount = 0;
        if (!actor || !offActorColliderCom || !offColliderAttackList)
            return -1.0f;
        void *component = readAt<void *>(actor, offActorColliderCom);
        if (!component)
            return -1.0f;
        void *list = readAt<void *>(component, offColliderAttackList);
        if (!list)
            return -1.0f;
        const int count = readAt<int>(list, 0x18);
        if (count <= 0 || count > 64)
            return -1.0f;
        void *items = readAt<void *>(list, 0x10);
        if (!items)
            return -1.0f;
        V3 actorPos{};
        const bool haveActorPos = getActorWorldPosition(actor, actorPos);
        float maxRange = 0.0f;
        bool complete = haveActorPos && offLColliderPosition && offLColliderActive;
        const char *data = static_cast<const char *>(items) + 0x20;
        for (int i = 0; i < count; ++i)
        {
            void *collider = readAt<void *>(data, static_cast<size_t>(i) * sizeof(void *));
            if (!collider)
                continue;
            if (offLColliderActive && readAt<uint8_t>(collider, offLColliderActive) == 0)
                continue;
            ++colliderCount;
            if (!haveActorPos || !offLColliderPosition)
                continue;
            const FVector3 rawPos = readAt<FVector3>(collider, offLColliderPosition);
            const float dx = fixScalar(rawPos.x) - actorPos.x;
            const float dy = fixScalar(rawPos.y) - actorPos.y;
            const float dz = fixScalar(rawPos.z) - actorPos.z;
            void *shape = offLColliderShape ? readAt<void *>(collider, offLColliderShape) : nullptr;
            const float scale = offLColliderScale
                ? fixScalar(readAt<int64_t>(collider, offLColliderScale)) : 1.0f;
            const float radius = shapeBoundRadius(shape, scale);
            if (radius < 0.0f)
            {
                complete = false;
                continue;
            }
            const float reach = std::sqrt(dx * dx + dy * dy + dz * dz) +
                                radius;
            if (reach > maxRange)
                maxRange = reach;
        }
        return complete && colliderCount > 0 ? maxRange : -1.0f;
    }

    float readAttackInfoRange(void *attackInfo, int &colliderCount)
    {
        colliderCount = 0;
        if (!attackInfo || !offAttackColliderData)
            return -1.0f;
        void *colliderData = readAt<void *>(attackInfo, offAttackColliderData);
        if (!colliderData)
            return -1.0f;
        void *list = readAt<void *>(colliderData, 0x10);
        if (!list)
            return -1.0f;
        const int count = readAt<int>(list, 0x18);
        if (count <= 0 || count > 64)
            return -1.0f;
        void *items = readAt<void *>(list, 0x10);
        if (!items)
            return -1.0f;
        float maxRange = 0.0f;
        bool complete = true;
        const char *data = static_cast<const char *>(items) + 0x20;
        for (int i = 0; i < count; ++i)
        {
            void *collider = readAt<void *>(data, static_cast<size_t>(i) * sizeof(void *));
            if (!collider)
                continue;
            ++colliderCount;
            const FVector3 rawPos = readAt<FVector3>(collider, 0x10);
            const float x = fixScalar(rawPos.x);
            const float y = fixScalar(rawPos.y);
            const float z = fixScalar(rawPos.z);
            void *shape = readAt<void *>(collider, 0x48);
            const float radius = shapeBoundRadius(shape, 1.0f);
            if (radius < 0.0f)
            {
                complete = false;
                continue;
            }
            const float reach = std::sqrt(x * x + y * y + z * z) +
                                radius;
            if (reach > maxRange)
                maxRange = reach;
        }
        return complete && colliderCount > 0 ? maxRange : -1.0f;
    }

    AttackSnapshot getActorAttackSnapshot(void *actor, void *localPlayer, void *sourceActor=nullptr,
                                          void *teamActor=nullptr)
    {
        AttackSnapshot result;
        if (!actor)
            return result;

        void *attackComponent = offActorAttackCom
            ? readAt<void *>(actor, offActorAttackCom) : nullptr;
        void *attackInfo = attackComponent && offAttackInfo
            ? readAt<void *>(attackComponent, offAttackInfo) : nullptr;
        void *owner = attackInfo && offAttackOwner ? readAt<void *>(attackInfo, offAttackOwner) : nullptr;
        if (owner && owner != actor && owner != sourceActor && owner != teamActor)
        {
            const auto source=readCombatSource(actor);
            result.ownerAccepted=owner==source.caster || owner==source.teamActor;
            if (!result.ownerAccepted) attackInfo = nullptr;
        }
        void *componentSkill = attackComponent && offAttackComponentSkill
            ? readAt<void *>(attackComponent, offAttackComponentSkill) : nullptr;
        void *componentConfig = attackComponent && offAttackComponentConfig
            ? readAt<void *>(attackComponent, offAttackComponentConfig) : nullptr;
        void *runtimeSkill = attackInfo && offAttackRuntimeSkill
            ? readAt<void *>(attackInfo, offAttackRuntimeSkill) : nullptr;
        void *skillConfig = attackInfo && offAttackSkillConfig
            ? readAt<void *>(attackInfo, offAttackSkillConfig) : nullptr;
        result.metadataMatches=!attackInfo ||
            ((!runtimeSkill || !componentSkill || runtimeSkill==componentSkill) &&
             (!skillConfig || !componentConfig || skillConfig==componentConfig));
        if (!attackInfo || !result.metadataMatches)
        {
            runtimeSkill = componentSkill;
            skillConfig = componentConfig;
        }
        if (!skillConfig && runtimeSkill && offSkillConfig)
            skillConfig = readAt<void *>(runtimeSkill, offSkillConfig);
        result.runtimeSkillKey = reinterpret_cast<uintptr_t>(runtimeSkill);
        result.skillConfigKey = reinterpret_cast<uintptr_t>(skillConfig);
        if (attackComponent)
        {
            result.hitTesting = offAttackIsHitTesting &&
                                readAt<uint8_t>(attackComponent, offAttackIsHitTesting) != 0;
            if (offAttackAims && localPlayer)
            {
                void *aims = readAt<void *>(attackComponent, offAttackAims);
                result.aimsLocal = dictionaryContainsKey(aims, localPlayer);
            }
            if (offAttackCurrentAim && localPlayer)
            {
                void *currentAim = readAt<void *>(attackComponent, offAttackCurrentAim);
                result.currentAimLocal = currentAim == localPlayer;
            }
        }

        if (attackInfo)
        {
            result.infoValid = true;
            if (offAttackId)
                result.attackId = readAt<int>(attackInfo, offAttackId);
            if (offAttackType)
                result.attackType = readAt<int>(attackInfo, offAttackType);
            if (offAttackHurtActor && localPlayer &&
                readAt<void *>(attackInfo, offAttackHurtActor) == localPlayer)
                result.hurtLocal = true;
            result.configRange = readAttackInfoRange(attackInfo, result.configColliderCount);
        }
        if (skillConfig)
        {
            if (offSkillGroupName)
                result.skillName = readManagedString(readAt<void *>(skillConfig, offSkillGroupName));
            if (offSkillGroupId)
                result.skillId = readAt<int>(skillConfig, offSkillGroupId);
            if (offSkillIndex)
                result.skillIndex = readAt<int>(skillConfig, offSkillIndex);
            if (offSkillType)
                result.skillType = readAt<int>(skillConfig, offSkillType);
        }
        if (runtimeSkill)
            result.actionId = getSkillActionId(runtimeSkill);

        result.activeRange = readActiveAttackRange(actor, result.activeColliderCount);
        result.nativeLive=result.hitTesting || result.activeColliderCount>0;
        result.valid = result.infoValid || result.hitTesting ||
                       result.activeColliderCount > 0 || result.aimsLocal || result.hurtLocal;
        if (!result.valid)
            return result;

        result.actionName = getActorActionName(actor);
        return result;
    }

    bool getCameraMovementBasis(V3 &forward, V3 &right)
    {
        void *camera = getCamera();
        if (!camera || !cameraGetTransformMethod ||
            !transformGetForwardMethod || !transformGetRightMethod)
            return false;
        void *transform = invokeObject(cameraGetTransformMethod, camera);
        if (!transform)
            return false;
        void *forwardValue = invokeObject(transformGetForwardMethod, transform);
        void *rightValue = invokeObject(transformGetRightMethod, transform);
        if (!forwardValue || !rightValue)
            return false;
        const V3 *fv = static_cast<const V3 *>(objectUnbox(forwardValue));
        const V3 *rv = static_cast<const V3 *>(objectUnbox(rightValue));
        if (!fv || !rv)
            return false;
        forward = { fv->x, 0.0f, fv->z };
        right = { rv->x, 0.0f, rv->z };
        if (esp_geometry::length(forward) < 0.01f)
            return false;
        forward = esp_geometry::unit(forward);
        if (esp_geometry::length(right) < 0.01f)
            right = { forward.z, 0.0f, -forward.x };
        else
            right = esp_geometry::unit(right);
        return true;
    }

    bool injectLocalVKey(int vKey)
    {
        return injectLocalVKeyWithMessage(vKey,nullptr);
    }

    int localVKeyPlayerIndex()
    {
        void *manager=readStaticPointer(battleManagerInstanceField);
        void *index=manager && battleGetLocalPlayerIndex ? invokeObject(battleGetLocalPlayerIndex,manager) : nullptr;
        return index ? readAt<int>(objectUnbox(index),0) : -1;
    }

    bool canUseLocalVKey(void *local, int vKey, void *message, const wchar_t **reason=nullptr)
    {
        if (reason) *reason=L"input_api_unavailable";
        void *component=local && offActorVKeyCom ? readAt<void *>(local,offActorVKeyCom) : nullptr;
        if (!component || !canUseSkillVKeyMethod) return false;
        void *args[]={&vKey,message};
        void *exception=nullptr;
        void *result=runtimeInvoke(canUseSkillVKeyMethod,component,args,&exception);
        if (exception || !result || readAt<uint8_t>(objectUnbox(result),0)==0)
        { if (reason) *reason=L"native_skill_gate"; return false; }
        if (!localActionAcceptsVKey(local,vKey))
        { if (reason) *reason=L"action_cancel_window_closed"; return false; }
        if (reason) *reason=L"ready";
        return true;
    }

    bool localActionAcceptsVKey(void *local, int vKey)
    {
        void *action=local && offActorCurrAction ? readAt<void *>(local,offActorCurrAction) : nullptr;
        if (!action || !canCancelLocalKeyMethod) return false;
        if (freeRunActionClass && isAssignableTo(readAt<void *>(action,0),freeRunActionClass)) return true;
        void *args[]={&vKey};
        void *exception=nullptr;
        void *result=runtimeInvoke(canCancelLocalKeyMethod,local,args,&exception);
        return !exception && result && readAt<uint8_t>(objectUnbox(result),0)!=0;
    }

    bool isPveBattle()
    {
        if (!battleIsPveMethod)
            return false;
        void *value=invokeObject(battleIsPveMethod,nullptr);
        return value && readAt<uint8_t>(objectUnbox(value),0)!=0;
    }

    bool injectLocalVKeyWithMessage(int vKey, void *message, const wchar_t **route=nullptr,
                                    bool allowComponentFallback=true)
    {
        if (route) *route=L"none";
        if (!ready || vKey <= 0)
            return false;
        if (AutoDodgeAttackInputBlocked(vKey)) return false;
        void *local = resolveLocalPlayer();
        if (!local)
            return false;
        if (vkeySendCenterSend4 && g_vkeyReceiptReady.load())
        {
            int key = vKey;
            void *intArgs=nullptr;
            if (arrayNew && dodgeIntClass)
                intArgs=arrayNew(dodgeIntClass,0);
            const int localIndex=localVKeyPlayerIndex();
            if (localIndex>=0 && localIndex<=255)
            {
                uint8_t playerId=static_cast<uint8_t>(localIndex);
                void *exception=nullptr, *result=nullptr;
                const auto receipt=esp_dodge_timing::captureVKeySend(g_vkeySendReceipt,key,localIndex,[&] {
                    void *sendArgs[]={&key,intArgs,&playerId,message};
                    result=runtimeInvoke(vkeySendCenterSend4,nullptr,sendArgs,&exception);
                });
                const bool apiReturn=!exception && result && readAt<uint8_t>(objectUnbox(result),0)!=0;
                WriteAutoCombatLog(L"ESP vkey receipt vkey="+std::to_wstring(vKey)+
                    L" player="+std::to_wstring(localIndex)+L" api_return="+std::to_wstring(apiReturn)+
                    L" delegate_seen="+std::to_wstring(receipt.observed)+
                    L" delegate_accepted="+std::to_wstring(receipt.accepted)+
                    L" delegate_calls="+std::to_wstring(receipt.calls)+
                    L" exception="+std::to_wstring(exception!=nullptr)+L"\r\n");


                if (route) *route=receipt.accepted ? L"send_center_delegate_receipt" : L"send_center_rejected_or_unobserved";
                return receipt.observed && receipt.accepted;
            }
        }
        if (!allowComponentFallback || !isPveBattle())
            return false;
        if (offActorVKeyCom && vKeyComponentInputVKeyMethod)
        {
            void *component=readAt<void *>(local,offActorVKeyCom);
            if (component)
            {
                int key=vKey;
                void *args[2]={&key,message};
                void *exception=nullptr;
                void *klass=readAt<void *>(component,0);
                void *playerInput=klass ? findMethodInChain(klass,"InputVKeyFromPlayer",2) : nullptr;
                void *input=playerInput ? playerInput : vKeyComponentInputVKeyMethod;
                if (input)
                    runtimeInvoke(input,component,args,&exception);
                if (input && !exception)
                {
                    if (route) *route=playerInput ? L"component_player_entry" : L"component_runtime_entry";
                    return true;
                }
            }
        }
        void *keyboard=findLocalKeyboardControl(local);
        if (keyboard && keyboardInputVKeyMethod)
        {
            int key=vKey;
            void *args[2]={&key,message};
            void *exception=nullptr;
            runtimeInvoke(keyboardInputVKeyMethod,keyboard,args,&exception);
            if (!exception)
            {
                if (route) *route=L"keyboard";
                return true;
            }
        }
        return false;
    }

    void *makeMoveInputMessage(const V3 &direction)
    {
        if ((!setupVKeyArgMethod && !moveDirToInputArgMethod) ||
            !uintArr1Class || !objectNew ||
            !std::isfinite(direction.x) || !std::isfinite(direction.z))
            return nullptr;
        auto fixed=[](float value) {
            return static_cast<int64_t>(std::llround(static_cast<double>(value)*4294967296.0));
        };
        FVector3 fixedDirection{fixed(direction.x),0,fixed(direction.z)};
        void *message = objectNew(uintArr1Class);
        if (!message)
            return nullptr;
        bool configured=false;
        if (setupVKeyArgMethod)
        {
            int vkey=2;
            int useLocomotion=1;
            int64_t strength=fixed(1.0f);
            void *invokeArgs[5]={ message,&vkey,&useLocomotion,&fixedDirection,&strength };
            void *exception=nullptr;
            runtimeInvoke(setupVKeyArgMethod,nullptr,invokeArgs,&exception);
            configured=!exception;
        }
        if (!configured)
        {
            void *invokeArgs[1] = { &fixedDirection };
            void *exception = nullptr;
            void *result = runtimeInvoke(moveDirToInputArgMethod,nullptr,invokeArgs,&exception);
            void *unboxed = !exception && result ? objectUnbox(result) : nullptr;
            if (!unboxed)
                return nullptr;
            const int moveArg = readAt<int>(unboxed,0);
            writeAt<uint32_t>(message,0x18,static_cast<uint32_t>(moveArg));
        }
        return message;
    }

    bool injectDodgeChord(int mask, bool down, ULONGLONG request=0,
                          int *directionDelivered=nullptr,bool *dashDelivered=nullptr)
    {
        if (directionDelivered) *directionDelivered=0;
        if (dashDelivered) *dashDelivered=false;
        if (!ready)
            return false;
        constexpr int kMoveDirectionVKey = 2;
        constexpr int kStopDirectionVKey = 10002;
        constexpr int kDashVKey = 201;
        constexpr int kDashUpVKey = 10201;
        if (!down)
        {
            const bool directionUp = mask ?
                injectLocalVKeyWithMessage(kStopDirectionVKey,nullptr,nullptr,true) : true;
            const bool dashUp = injectLocalVKeyWithMessage(kDashUpVKey,nullptr,nullptr,true);
            if (directionDelivered && directionUp) *directionDelivered=mask;
            if (dashDelivered) *dashDelivered=dashUp;
            WriteAutoCombatLog(L"ESP game dodge chord up mask="+
                std::to_wstring(mask)+L" request="+std::to_wstring(request)+
                L" tick="+std::to_wstring(GetTickCount64())+
                L" direction_sent="+std::to_wstring(directionUp ? 1 : 0)+
                L" dash_sent="+std::to_wstring(dashUp ? 1 : 0)+L"\r\n");
            return directionUp && dashUp;
        }
        if (!mask) return false;
        V3 forward{}, right{};
        if (!getCameraMovementBasis(forward,right))
        {
            V3 root{};
            Q4 rotation{};
            void *local=resolveLocalPlayer();
            if (!local || !combatRoot(local,root,rotation))
                return false;
            forward=esp_geometry::rotate(rotation,{0,0,1});
            forward.y=0;
            forward=esp_geometry::unit(forward);
            right={forward.z,0,-forward.x};
        }
        const float horizontal=((mask&8) ? 1.0f : 0.0f)-((mask&2) ? 1.0f : 0.0f);
        const float vertical=((mask&1) ? 1.0f : 0.0f)-((mask&4) ? 1.0f : 0.0f);
        V3 direction=right*horizontal+forward*vertical;
        direction.y=0;
        if (esp_geometry::length(direction)<0.01f)
            direction=forward;
        else
            direction=esp_geometry::unit(direction);
        void *moveMessage=makeMoveInputMessage(direction);
        if (!moveMessage) return false;
        if (moveMessage && !canUseLocalVKey(resolveLocalPlayer(),kDashVKey,nullptr))
        {
            WriteAutoCombatLog(L"ESP game dodge chord rejected request="+
                std::to_wstring(request)+L" tick="+std::to_wstring(GetTickCount64())+
                L" reason=native_action_unavailable\r\n");
            return false;
        }

        const bool attackReleased=injectLocalVKeyWithMessage(10101,nullptr,nullptr,true);
        const wchar_t *directionRoute=L"none", *dashRoute=L"none";
        const bool directionSent=moveMessage &&
            injectLocalVKeyWithMessage(kMoveDirectionVKey,moveMessage,&directionRoute);
        const bool dashSent=directionSent &&
            injectLocalVKeyWithMessage(kDashVKey,nullptr,&dashRoute);
        if (directionDelivered && directionSent) *directionDelivered=mask;
        if (dashDelivered) *dashDelivered=dashSent;
        WriteAutoCombatLog(L"ESP game dodge chord down mask="+
            std::to_wstring(mask)+L" request="+std::to_wstring(request)+
            L" tick="+std::to_wstring(GetTickCount64())+
            L" direction_sent="+std::to_wstring(directionSent ? 1 : 0)+
            L" dash_sent="+std::to_wstring(dashSent ? 1 : 0)+
            L" attack_release_sent="+std::to_wstring(attackReleased ? 1 : 0)+
            L" direction_route="+std::wstring(directionRoute)+
            L" dash_route="+std::wstring(dashRoute)+
            L" move_arg="+std::to_wstring(moveMessage ? readAt<uint32_t>(moveMessage,0x18) : 0)+
            L"\r\n");
        return directionSent && dashSent;
    }

    bool injectAutoActionKey(int vKey, bool down)
    {
        const int gameKey=down ? vKey : vKey+10000;
        const wchar_t *route=L"none";
        const bool sent=injectLocalVKeyWithMessage(gameKey,nullptr,&route,true);
        WriteAutoCombatLog(L"ESP game action vkey="+std::to_wstring(gameKey)+
            L" down="+std::to_wstring(down)+L" sent="+std::to_wstring(sent ? 1 : 0)+
            L" route="+std::wstring(route)+L" tick="+std::to_wstring(GetTickCount64())+L"\r\n");
        return sent;
    }

    bool guardSourceMatches(const esp_dodge_timing::GuardPlan &plan)
    {
        void *actor=reinterpret_cast<void *>(plan.actor);
        const auto &f=combatFields;
        if (!actor || plan.actionId==105) return false;
        if (!plan.skillObject)
        {
            void *action=offActorCurrAction ? readAt<void *>(actor,offActorCurrAction) : nullptr;
            if (!action || !f.actionId || readAt<int>(action,f.actionId)!=plan.actionId) return false;
        }
        if (!plan.clip) return true;
        void *motion=f.actorMotion ? readAt<void *>(actor,f.actorMotion) : nullptr;
        void *timeline=motion && f.motionTimeline ? readAt<void *>(motion,f.motionTimeline) : nullptr;
        return timeline && f.timelineClip && readAt<uintptr_t>(timeline,f.timelineClip)==plan.clip &&
            (!f.timelineSequence || readAt<uint64_t>(timeline,f.timelineSequence)==plan.playback);
    }

    uint64_t armAutoGuard(const CombatSample &enemy, int stage, double hitClockMs,
                          double releaseClockMs, bool held)
    {
        if (!autoGuardEnabledFor(enemy.attack)) return 0;
        esp_dodge_timing::GuardPlan plan;
        plan.actor=reinterpret_cast<uintptr_t>(enemy.actor);
        plan.clip=reinterpret_cast<uintptr_t>(enemy.clip);
        plan.playback=enemy.playback;
        plan.actionId=enemy.attack.actionId;
        plan.stage=stage;
        plan.skillObject=enemy.skillObject;
        plan.assist=isAssistAttack(enemy.attack);
        plan.hitClockMs=hitClockMs;
        plan.releaseClockMs=releaseClockMs;
        if (!guardSourceMatches(plan)) return 0;
        std::lock_guard<std::mutex> lock(guardTimingMutex);
        return guardTiming.arm(plan,held,DodgeClockMs());
    }

    void observeGuardActionChange(void *actor, int actionId, double clockMs)
    {
        bool release=false;
        std::wstring line;
        {
            std::lock_guard<std::mutex> lock(guardTimingMutex);
            const bool local=reinterpret_cast<uintptr_t>(actor)==guardTiming.local;
            if (guardTiming.actionStarted(reinterpret_cast<uintptr_t>(actor),actionId,
                local && actionId==203 && localBlockingAction(actor),clockMs))
            {
                const auto &plan=guardTiming.plan;
                line=L"ESP auto guard action_started request="+std::to_wstring(plan.request)+
                    L" tick="+std::to_wstring(GetTickCount64())+L" action_id="+std::to_wstring(actionId)+
                    L" request_to_action_ms="+std::to_wstring(guardTiming.latencyMs)+
                    L" sent_to_action_ms="+std::to_wstring(clockMs-plan.sentClockMs)+
                    L" hit_in_ms="+std::to_wstring(plan.hitClockMs-clockMs)+
                    L" release_in_ms="+std::to_wstring(plan.releaseClockMs-clockMs)+
                    L" source=PlayerActor.OnActionChange";
            }
            release=guardTiming.sourceChanged(reinterpret_cast<uintptr_t>(actor));
            if (release)
                line=L"ESP auto guard invalidated request="+std::to_wstring(guardTiming.plan.request)+
                    L" actor_ptr="+std::to_wstring(reinterpret_cast<uintptr_t>(actor))+
                    L" new_action_id="+std::to_wstring(actionId)+L" reason=source_action_changed";
        }
        if (!line.empty()) WriteAutoCombatLog(line);
        if (release) releaseAutoGuard(L"source_action_changed");
    }

    ULONGLONG autoAttackRequestForUseSkill(void *model,int key)
    {
        std::lock_guard<std::mutex> lock(attackInputMutex);
        return attackInput.request==g_autoAttackInputOwner.load() && attackInput.dispatched &&
            attackInput.model==reinterpret_cast<uintptr_t>(model) && attackInput.key==key ? attackInput.request : 0;
    }

    bool blockingAttackInAction(const esp_dodge_timing::ActionState &state)
    {
        void *action=reinterpret_cast<void *>(state.action);
        return action && offBlockingIsAttack && blockingActionClass &&
            isAssignableTo(readAt<void *>(action,0),blockingActionClass) && readAt<uint8_t>(action,offBlockingIsAttack)!=0;
    }

    bool autoAttackAwaitingStart(ULONGLONG request)
    {
        std::lock_guard<std::mutex> lock(attackInputMutex);
        return attackInput.request==request && !attackInput.started;
    }

    void observeAutoAttackUseSkill(ULONGLONG request,void *skill,
        const esp_dodge_timing::ActionState &before,const esp_dodge_timing::ActionState &after,bool blockingAttack)
    {
        if (!request || !after.active || (!esp_dodge_timing::actionBegan(before,after) && !blockingAttack)) return;
        bool firstStart=false;
        uintptr_t requestedSkill=0;
        AutoAttackInputObservation observation;
        {
            std::lock_guard<std::mutex> lock(attackInputMutex);
            if (attackInput.request!=request || g_autoAttackInputOwner.load()!=request) return;
            firstStart=!attackInput.started;
            requestedSkill=attackInput.skill;
            attackInput.started=true;
            attackInput.action=after;
            attackInput.skill=after.skill && !blockingAttack ? after.skill : reinterpret_cast<uintptr_t>(skill);
            attackInput.action.skill=attackInput.skill;
            attackInput.blockingAttack=blockingAttack;
            observation=attackInput;
        }
        if (firstStart && observation.kind==esp_attack_policy::Action::BlueTop)
        {
            auto it=combatHistory.find(reinterpret_cast<void *>(observation.enemy));
            const bool consumed=it!=combatHistory.end() && it->second.blueTop.confirm(request);
            const float latency=static_cast<float>(DodgeClockMs()-observation.requestClockMs);
            const uintptr_t skillKey=requestedSkill ? requestedSkill : observation.skill;
            if (latency>=0 && skillKey) qeStartLatency[skillKey].record(false,latency);
            WriteAutoCombatLog(L"ESP blue top result=action_started request="+std::to_wstring(request)+
                L" phase_consumed="+std::to_wstring(consumed)+L" startup_ms="+std::to_wstring(latency)+
                L" vkey="+std::to_wstring(observation.key));
        }
        if (firstStart)
            WriteAutoCombatLog(L"ESP auto attack input owner request="+std::to_wstring(request)+
                L" result=action_started action_id="+std::to_wstring(after.id)+
                L" active_frame="+std::to_wstring(after.activationFrame)+
                L" blocking_attack="+std::to_wstring(blockingAttack));
        std::lock_guard<std::mutex> lock(heldAutoVKeyMutex);
        for (auto &held : heldAutoVKeys)
            if (held.kind!=esp_attack_policy::Action::Guard)
            { held.releaseTick=GetTickCount64(); held.forced=true; }
    }

    void cancelAutoAttackInput(ULONGLONG request=0,const wchar_t *reason=L"cancelled")
    {
        if (!request) request=g_autoAttackInputOwner.load();
        if (!request) return;
        AutoAttackInputObservation observation;
        {
            std::lock_guard<std::mutex> lock(attackInputMutex);
            if (attackInput.request!=request) return;
            ULONGLONG expected=request;
            if (!g_autoAttackInputOwner.compare_exchange_strong(expected,0)) return;
            observation=attackInput;
            attackInput={};
        }
        if (observation.kind==esp_attack_policy::Action::BlueTop && !observation.started)
        {
            auto it=combatHistory.find(reinterpret_cast<void *>(observation.enemy));
            if (it!=combatHistory.end() && it->second.blueTop.fail(request,DodgeClockMs()))
                WriteAutoCombatLog(L"ESP blue top result=not_started request="+std::to_wstring(request)+
                    L" phase_consumed=0 retry_after_native_frame_ms="+std::to_wstring(qeInputFrameMs)+
                    L" reason="+reason+L" vkey="+std::to_wstring(observation.key));
        }
        {
            std::lock_guard<std::mutex> lock(pendingAutoVKeyMutex);
            if (pendingAutoVKey.kind!=esp_attack_policy::Action::Guard && pendingAutoVKey.tick==request)
                pendingAutoVKey={};
        }
        {
            std::lock_guard<std::mutex> lock(heldAutoVKeyMutex);
            for (auto &held : heldAutoVKeys)
                if (held.kind!=esp_attack_policy::Action::Guard)
                { held.releaseTick=GetTickCount64(); held.forced=true; }
        }
        WriteAutoCombatLog(L"ESP auto attack input owner request="+std::to_wstring(request)+
            L" result=released reason="+reason);
    }

    void sampleAutoAttackInput(void *localPlayer)
    {
        AutoAttackInputObservation observation;
        {
            std::lock_guard<std::mutex> lock(attackInputMutex);
            observation=attackInput;
        }
        if (!observation.request) return;
        if (!esp_attack_policy::actionEnabled(menu::S,observation.kind) ||
            reinterpret_cast<uintptr_t>(getActorModel(localPlayer))!=observation.model)
        { cancelAutoAttackInput(observation.request,L"controls_or_actor_changed"); return; }
        if (!observation.finishing)
        {
            const auto current=readDodgeAction(localPlayer);
            void *currentSkill=reinterpret_cast<void *>(current.skill);
            void *config=currentSkill && offSkillConfig ? readAt<void *>(currentSkill,offSkillConfig) : nullptr;
            const int skillType=config && offSkillType ? readAt<int>(config,offSkillType) : -1;
            const int skillKey=currentSkill ? getSkillActionId(currentSkill) : current.id;
            const bool blockingAttack=observation.kind==esp_attack_policy::Action::Counter && blockingAttackInAction(current);
            if (!observation.started && observation.dispatched && current.active &&
                esp_attack_policy::matchesAttackAction(observation.kind,observation.key,skillKey,skillType,blockingAttack) &&
                (esp_dodge_timing::actionBegan(observation.beforeAction,current) || blockingAttack))
            {
                observeAutoAttackUseSkill(observation.request,currentSkill,observation.beforeAction,current,blockingAttack);
                return;
            }
            const bool usingSkill=observation.skill && offSkillIsUsing &&
                readAt<uint8_t>(reinterpret_cast<void *>(observation.skill),offSkillIsUsing)!=0;
            if (observation.started)
            {
                if (observation.blockingAttack && current.action==observation.action.action)
                { if (blockingAttackInAction(current)) return; }
                else if (esp_dodge_timing::ownedActionContinues(observation.action,current,usingSkill)) return;
            }
            if (!observation.started)
            {
                if (DodgeClockMs()<observation.deadlineClockMs) return;
                cancelAutoAttackInput(observation.request,L"action_not_started");
                return;
            }
        }
        bool held=false;
        {
            std::lock_guard<std::mutex> lock(heldAutoVKeyMutex);
            for (auto &key : heldAutoVKeys)
                if (key.kind!=esp_attack_policy::Action::Guard)
                { key.releaseTick=GetTickCount64(); key.forced=true; held=true; }
        }
        if (held)
        {
            std::lock_guard<std::mutex> lock(attackInputMutex);
            if (attackInput.request==observation.request) attackInput.finishing=true;
            return;
        }
        cancelAutoAttackInput(observation.request,observation.started ? L"action_ended" : L"action_not_started");
    }

    void queueAutoVKey(int vKey, uint64_t guardRequest=0,
                       esp_attack_policy::Action kind=esp_attack_policy::Action::Grab, uintptr_t skillKey=0,
                       const CombatSample *enemy=nullptr)
    {
        const ULONGLONG request=GetTickCount64();
        if (kind!=esp_attack_policy::Action::Guard)
        {
            void *model=getActorModel(resolveLocalPlayer());
            int64_t frame=0;
            if (nativeInputFrameField) fieldStaticGetValue(nativeInputFrameField,&frame);
            std::lock_guard<std::mutex> lock(attackInputMutex);
            const double clock=DodgeClockMs();
            const float inputFrameMs=fixScalar(frame)*1000.0f;
            attackInput={request,reinterpret_cast<uintptr_t>(model),skillKey,vKey,
                dodgeStartupDeadline(clock,kind==esp_attack_policy::Action::BlueTop ?
                    qeStartupMs(skillKey,inputFrameMs) : inputFrameMs)};
            attackInput.kind=kind;
            attackInput.requestClockMs=clock;
            if (enemy) attackInput.enemy=reinterpret_cast<uintptr_t>(enemy->actor);
            g_autoDodgeAttackGate.begin((GetAsyncKeyState(VK_LBUTTON)&0x8000)!=0);
            g_autoAttackInputKind.store(kind);
            g_autoAttackInputOwner.store(request);
            WriteAutoCombatLog(L"ESP auto attack input owner request="+std::to_wstring(request)+L" result=queued");
        }
        std::lock_guard<std::mutex> lock(pendingAutoVKeyMutex);
        pendingAutoVKey={vKey,request,guardRequest,kind,skillKey};
    }

    bool scheduleAutoVKeyRelease(int vKey, ULONGLONG releaseTick, bool existingOnly=false,
                                esp_attack_policy::Action kind=esp_attack_policy::Action::Grab)
    {
        if (vKey<=0 || vKey>=10000)
            return false;
        if (vKey==203)
        {
            std::lock_guard<std::mutex> lock(guardTimingMutex);
            const double clock=DodgeClockMs();
            if (guardTiming.awaitingStartup(clock))
                releaseTick=std::max(releaseTick,GetTickCount64()+static_cast<ULONGLONG>(
                    std::ceil(guardTiming.plan.releaseClockMs-clock)));
        }
        std::lock_guard<std::mutex> lock(heldAutoVKeyMutex);
        for (HeldAutoVKey &held : heldAutoVKeys)
        {
            if (held.key==vKey)
            {
                if (!existingOnly) held.kind=kind;
                held.forced=false;
                if (vKey==203 || releaseTick>held.releaseTick)
                    held.releaseTick=releaseTick;
                return true;
            }
        }
        if (existingOnly) return false;
        heldAutoVKeys.push_back({vKey,releaseTick,false,kind});
        return true;
    }

    void yieldAutoInputsToDodge()
    {
        cancelAutoAttackInput(0,L"dodge_priority");
        counterArmed=false;
        counterBarActive=false;
        {
            std::lock_guard<std::mutex> lock(guardTimingMutex);
            guardTiming.plan.active=false;
        }
        {
            std::lock_guard<std::mutex> lock(pendingAutoVKeyMutex);
            pendingAutoVKey={};
        }
        std::lock_guard<std::mutex> lock(heldAutoVKeyMutex);
        for (HeldAutoVKey &held : heldAutoVKeys)
        {
            held.releaseTick=GetTickCount64();
            held.forced=true;
        }
    }

    void releaseAutoGuard(const wchar_t *reason=L"no_imminent_blockable_contact", bool immediate=true)
    {
        {
            std::lock_guard<std::mutex> lock(guardTimingMutex);

            if (!immediate && guardTiming.holdingContact(DodgeClockMs())) return;
            guardTiming.plan.active=false;
        }
        counterArmed=false;
        {
            std::lock_guard<std::mutex> lock(pendingAutoVKeyMutex);
            if (pendingAutoVKey.key==203) pendingAutoVKey={};
        }
        bool released=false;
        {
            std::lock_guard<std::mutex> lock(heldAutoVKeyMutex);
            for (auto &held : heldAutoVKeys)
                if (held.key==203 && !held.forced)
                {
                    held.releaseTick=GetTickCount64();
                    held.forced=true;
                    released=true;
                }
        }
        if (released)
        {
            WriteAutoCombatLog(L"ESP auto guard release queued tick="+std::to_wstring(GetTickCount64())+
                L" reason="+reason);
        }
    }

    bool recoverAutoInput()
    {
        if (!inputRecovery.pending) return true;
        if (!AutoDodgeInputAllowed() || !g_vkeyReceiptReady.load()) return false;
        const bool released=inputRecovery.flush([&](int key) {
            return injectLocalVKeyWithMessage(key,nullptr,nullptr,false);
        });
        if (released) WriteAutoCombatLog(L"ESP input recovery released=1 keys=10002,10201,10101,10203");
        return released;
    }

    void processAutoVKeyReleases()
    {
        std::vector<HeldAutoVKey> release;
        const ULONGLONG now=GetTickCount64();
        {
            std::lock_guard<std::mutex> lock(heldAutoVKeyMutex);
            for (auto it=heldAutoVKeys.begin();it!=heldAutoVKeys.end();)
            {
                if (now>=it->releaseTick || !esp_attack_policy::actionEnabled(menu::S,it->kind))
                {
                    release.push_back(*it);
                    it=heldAutoVKeys.erase(it);
                }
                else
                    ++it;
            }
        }
        for (auto held : release)
        {
            const bool sent=injectAutoActionKey(held.key,false);
            if (!sent)
            {
                held.releaseTick=now;
                std::lock_guard<std::mutex> lock(heldAutoVKeyMutex);
                heldAutoVKeys.push_back(held);
            }
            WriteAutoCombatLog(L"ESP auto VKey release vkey="+
                               std::to_wstring(held.key+10000)+L" sent="+
                               std::to_wstring(sent ? 1 : 0)+L" route=game_vkey");
        }
    }

    void releaseAllAutoKeys()
    {
        {
            std::lock_guard<std::mutex> lock(heldAutoVKeyMutex);
            for (auto &held : heldAutoVKeys)
            {
                held.releaseTick=GetTickCount64();
                held.forced=true;
            }
        }
        processAutoVKeyReleases();
    }

    bool processPendingAutoVKey()
    {
        AutoVKeyCommand command;
        {
            std::lock_guard<std::mutex> lock(pendingAutoVKeyMutex);
            command=pendingAutoVKey;
            pendingAutoVKey={};
        }
        if (command.key<=0) return false;
        const bool requiresAttackOwner=command.kind==esp_attack_policy::Action::Grab ||
            command.kind==esp_attack_policy::Action::Counter || command.kind==esp_attack_policy::Action::BlueTop;
        if (GetTickCount64()-command.tick>100 || !AutoDodgeInputAllowed() ||
            !esp_attack_policy::actionEnabled(menu::S,command.kind) ||
            (requiresAttackOwner && AutoDodgeOwnsAttackInput()))
        {
            if (command.kind!=esp_attack_policy::Action::Guard) cancelAutoAttackInput(command.tick,L"command_rejected");
            return false;
        }
        if (requiresAttackOwner && g_autoAttackInputOwner.load()!=command.tick) return false;
        if (command.kind==esp_attack_policy::Action::BlueTop &&
            !nativeQESkillReady(resolveLocalPlayer(),reinterpret_cast<void *>(command.skillKey),command.key,true))
        {
            cancelAutoAttackInput(command.tick,L"blue_top_skill_no_longer_ready");
            return false;
        }
        if (g_autoSkillDodgePriority.load() &&
            (command.key==203 || command.key==204 || command.key==211)) return false;
        if (command.key==203)
        {
            esp_dodge_timing::GuardPlan plan;
            {
                std::lock_guard<std::mutex> lock(guardTimingMutex);
                if (!guardTiming.valid(command.guardRequest,DodgeClockMs())) return false;
                plan=guardTiming.plan;
            }
            if (plan.assist && !menu::S.autoDefendAssist) return false;
            if (!guardSourceMatches(plan))
            {
                WriteAutoCombatLog(L"ESP auto guard rejected request="+std::to_wstring(command.guardRequest)+
                    L" reason=source_action_or_playback_changed");
                return false;
            }
        }
        if (command.key==203 && !localActionAcceptsVKey(resolveLocalPlayer(),command.key))
        {
            WriteAutoCombatLog(L"ESP auto VKey rejected vkey=203 reason=action_cancel_window_closed");
            return false;
        }
        if (command.key==203)
        {
            std::lock_guard<std::mutex> lock(guardTimingMutex);
            if (!guardTiming.dispatch(command.guardRequest,DodgeClockMs())) return false;
        }
        const wchar_t *route=L"game_vkey";
        const ULONGLONG previousOwner=g_automaticAttackSendOwner;
        if (command.kind!=esp_attack_policy::Action::Guard)
        {
            const auto before=readDodgeAction(resolveLocalPlayer());
            {
                std::lock_guard<std::mutex> lock(attackInputMutex);
                if (attackInput.request==command.tick)
                {
                    attackInput.dispatched=true;
                    attackInput.beforeAction=before;
                }
            }
            injectLocalVKeyWithMessage(10101,nullptr,nullptr,true);
            g_automaticAttackSendOwner=command.tick;
        }
        const bool sent=injectAutoActionKey(command.key,true);
        g_automaticAttackSendOwner=previousOwner;
        if (!sent && command.kind!=esp_attack_policy::Action::Guard) cancelAutoAttackInput(command.tick,L"input_send_failed");
        if (!sent && command.key==203)
        {
            std::lock_guard<std::mutex> lock(guardTimingMutex);
            if (guardTiming.plan.request==command.guardRequest) guardTiming.plan.active=false;
        }
        WriteAutoCombatLog(L"ESP auto VKey down vkey="+std::to_wstring(command.key)+
            L" tick="+std::to_wstring(GetTickCount64())+L" sent="+std::to_wstring(sent ? 1 : 0)+
            L" route="+route+L" guard_request="+std::to_wstring(command.guardRequest)+L"\r\n");
        if (sent && command.key>0 && command.key<10000)
        {
            ULONGLONG releaseTick=GetTickCount64();
            if (command.kind!=esp_attack_policy::Action::Guard)
            {
                std::lock_guard<std::mutex> lock(attackInputMutex);
                if (attackInput.request==command.tick && !attackInput.started)
                    releaseTick+=static_cast<ULONGLONG>(std::ceil(std::max(0.0,
                        attackInput.deadlineClockMs-DodgeClockMs())));
            }
            if (command.key==203)
            {
                std::lock_guard<std::mutex> lock(guardTimingMutex);
                const double remaining=guardTiming.valid(command.guardRequest,DodgeClockMs()) ?
                    guardTiming.plan.releaseClockMs-DodgeClockMs() : 0;
                releaseTick=GetTickCount64()+static_cast<ULONGLONG>(std::ceil(std::max(0.0,remaining)));
                WriteAutoCombatLog(L"ESP auto guard hold request="+std::to_wstring(command.guardRequest)+
                    L" hold_ms="+std::to_wstring(remaining)+L" native_input_frame_ms="+
                    std::to_wstring(guardTiming.frameMs));
            }
            scheduleAutoVKeyRelease(command.key,releaseTick,false,command.kind);
        }
        return sent;
    }

    int findTrainingAITreeId(void *localPlayer)
    {
        void *engine=readStaticPointer(engineCurrentField);
        if (!engine || !playerActorClass)
            return 0;
        void *list=nullptr;
        if (offEngineScene && offSceneActorList)
        {
            void *scene=readAt<void *>(engine,offEngineScene);
            if (scene) list=readAt<void *>(scene,offSceneActorList);
        }
        if (!list)
        {
            void *manager=offEnginePlayerManager ?
                readAt<void *>(engine,offEnginePlayerManager) : nullptr;
            if (manager)
            {
                list=offPlayerList ? readAt<void *>(manager,offPlayerList) : nullptr;
                if (!list && offPlayerRealList)
                    list=readAt<void *>(manager,offPlayerRealList);
            }
        }
        const int count=list ? readAt<int>(list,0x18) : 0;
        void *items=list ? readAt<void *>(list,0x10) : nullptr;
        if (!items || count<=0 || count>512)
            return 0;
        const char *data=static_cast<const char *>(items)+0x20;
        for (int i=0;i<count;++i)
        {
            void *actor=readAt<void *>(data,static_cast<size_t>(i)*sizeof(void *));
            if (!actor || actor==localPlayer) continue;
            if (!isAssignableTo(readAt<void *>(actor,0),playerActorClass))
                continue;
            void *value=playerGetAIEnableMethod ?
                invokeObject(playerGetAIEnableMethod,actor) : nullptr;
            if (!value || readAt<uint8_t>(objectUnbox(value),0)==0)
                continue;
            value=playerGetAITreeIdMethod ?
                invokeObject(playerGetAITreeIdMethod,actor) : nullptr;
            if (value)
            {
                const int tree=readAt<int>(objectUnbox(value),0);
                if (tree>0) return tree;
            }
        }
        return 0;
    }

    void updateAiPilot()
    {
        void *manager=readStaticPointer(battleManagerInstanceField);
        if (!menu::S.aiPilot)
        {
            aiPilotUnavailable=false;
            if (!aiPilotStarted) return;
            void *host=nullptr;
            if (manager && battleLocalTrainAIHostGetter)
                host=invokeObject(battleLocalTrainAIHostGetter,manager);
            if (host && aiStopLocalTrainAI)
            {
                void *exception=nullptr;
                runtimeInvoke(aiStopLocalTrainAI,host,nullptr,&exception);
            }
            void *localPlayer=resolveLocalPlayer();
            if (localPlayer && playerCreateOrDeleteAutoAI)
            {
                bool create=false;
                int treeId=0;
                void *args[3]={&create,&treeId,nullptr};
                void *exception=nullptr;
                runtimeInvoke(playerCreateOrDeleteAutoAI,localPlayer,args,&exception);
            }
            if (localPlayer && playerSetAIEnableMethod)
            {
                bool enabled=false;
                void *args[1]={&enabled};
                void *exception=nullptr;
                runtimeInvoke(playerSetAIEnableMethod,localPlayer,args,&exception);
            }
            aiPilotStarted=false;
            aiPilotUnavailable=false;
            WriteAutoCombatLog(L"ESP AI6 pilot stopped");
            return;
        }
        const ULONGLONG now=GetTickCount64();
        if (aiPilotUnavailable) return;
        if (aiPilotStarted)
        {
            void *host=nullptr;
            if (manager && battleLocalTrainAIHostGetter)
                host=invokeObject(battleLocalTrainAIHostGetter,manager);
            if (host) return;
            aiPilotStarted=false;
        }
        if (!manager || now-aiPilotRetryTick<1000) return;
        aiPilotRetryTick=now;
        void *host=nullptr;
        if (battleLocalTrainAIHostGetter)
            host=invokeObject(battleLocalTrainAIHostGetter,manager);
        if (!host)
        {
            aiPilotUnavailable=true;
            WriteAutoCombatLog(L"ESP AI6 pilot: LocalTrainAIHost unavailable");
            return;
        }
        int group=0;
        if (battleGetLocalGroupIdx)
        {
            void *value=invokeObject(battleGetLocalGroupIdx,manager);
            if (value) group=readAt<int>(objectUnbox(value),0);
        }
        unsigned int style=0;
        if (aiGetTargetTrainStyleID)
        {
            void *args[1]={&group};
            void *exception=nullptr;
            void *value=runtimeInvoke(aiGetTargetTrainStyleID,host,args,&exception);
            if (!exception && value)
                style=static_cast<unsigned int>(readAt<int>(objectUnbox(value),0));
        }
        const unsigned int currentStyle=style;
        if (style==0)
            style=6;
        WriteAutoCombatLog(L"ESP AI6 pilot: group="+std::to_wstring(group)+
                           L" current_style="+std::to_wstring(currentStyle)+
                           L" requested_style="+std::to_wstring(style));
        if (style!=currentStyle && aiSetTargetTrainStyleID)
        {
            void *args[2]={&group,&style};
            void *exception=nullptr;
            runtimeInvoke(aiSetTargetTrainStyleID,host,args,&exception);
            if (exception)
            {
                WriteAutoCombatLog(L"ESP AI6 pilot: SetTargetTrainStyleID exception");
                return;
            }
        }
        bool startedByPlayerList=false;
        if (aiStartTrainAIByPlayerList && methodGetParam && classFromType && objectNew)
        {
            WriteAutoCombatLog(L"ESP AI6 pilot: building player list");
            void *paramType=methodGetParam(aiStartTrainAIByPlayerList,0);
            void *dictClass=paramType ? classFromType(paramType) : nullptr;
            void *localPlayer=resolveLocalPlayer();
            if (!localPlayer)
            {
                WriteAutoCombatLog(L"ESP AI6 pilot: local player unavailable");
                aiPilotUnavailable=true;
                return;
            }
            void *dict=dictClass ? objectNew(dictClass) : nullptr;
            void *exception=nullptr;
            if (!dict)
            {
                WriteAutoCombatLog(L"ESP AI6 pilot: dictionary allocation failed");
            }
            if (dict)
            {
                void *ctor=classGetMethodFromName(dictClass,".ctor",0);
                if (ctor)
                {
                    runtimeInvoke(ctor,dict,nullptr,&exception);
                    if (!exception)
                        WriteAutoCombatLog(L"ESP AI6 pilot: dictionary constructed");
                }
            }
            if (dict && !exception)
            {
                void *add=classGetMethodFromName(dictClass,"Add",2);
                int styleValue=6;
                bool playerAdded=false;
                if (add && localPlayer)
                {
                    void *addArgs[2]={localPlayer,&styleValue};
                    runtimeInvoke(add,dict,addArgs,&exception);
                    playerAdded=!exception;
                }
                if (add && localPlayer && !exception && playerAdded)
                {
                    WriteAutoCombatLog(L"ESP AI6 pilot: local player added");
                    int count=0;
                    void *getCount=classGetMethodFromName(dictClass,"get_Count",0);
                    if (getCount)
                    {
                        void *countValue=runtimeInvoke(getCount,dict,nullptr,&exception);
                        if (!exception && countValue)
                            count=readAt<int>(objectUnbox(countValue),0);
                    }
                    WriteAutoCombatLog(L"ESP AI6 pilot: player list count="+
                                       std::to_wstring(count));
                    if (!exception && count>0)
                    {
                        if (aiStartAIRunTimeFromPlayers)
                        {
                            bool useRealPlayer=true;
                            bool restartAgent=true;
                            void *listArgs[3]={dict,&useRealPlayer,&restartAgent};
                            WriteAutoCombatLog(L"ESP AI6 pilot: calling StartAIRunTimeFromPlayers(real)");
                            runtimeInvoke(aiStartAIRunTimeFromPlayers,host,listArgs,&exception);
                            startedByPlayerList=!exception;
                        }
                        else
                        {
                            void *listArgs[1]={dict};
                            WriteAutoCombatLog(L"ESP AI6 pilot: calling StartTrainAIByPlayerList");
                            runtimeInvoke(aiStartTrainAIByPlayerList,host,listArgs,&exception);
                            startedByPlayerList=!exception;
                        }
                    }
                }
            }
            if (exception)
                WriteAutoCombatLog(L"ESP AI6 pilot: player list start exception");
        }
        if (!startedByPlayerList)
        {
            aiPilotUnavailable=true;
            WriteAutoCombatLog(L"ESP AI6 pilot: local player list start failed");
            return;
        }
        void *localPlayer=resolveLocalPlayer();
        if (localPlayer && playerSetAIEnableMethod)
        {
            bool enabled=true;
            void *args[1]={&enabled};
            void *exception=nullptr;
            runtimeInvoke(playerSetAIEnableMethod,localPlayer,args,&exception);
            if (exception)
                WriteAutoCombatLog(L"ESP AI6 pilot: PlayerActor.AIEnable exception");
        }
        bool aiEnabled=false;
        int aiTreeId=-1;
        if (localPlayer && playerGetAIEnableMethod)
        {
            void *exception=nullptr;
            void *value=invokeObject(playerGetAIEnableMethod,localPlayer);
            if (!exception && value)
                aiEnabled=readAt<uint8_t>(objectUnbox(value),0)!=0;
        }
        if (localPlayer && playerGetAITreeIdMethod)
        {
            void *exception=nullptr;
            void *value=invokeObject(playerGetAITreeIdMethod,localPlayer);
            if (!exception && value)
                aiTreeId=readAt<int>(objectUnbox(value),0);
        }
        WriteAutoCombatLog(L"ESP AI6 pilot: local_ai_enable="+
                           std::to_wstring(aiEnabled ? 1 : 0)+
                           L" local_ai_tree="+std::to_wstring(aiTreeId));
        if ((aiTreeId<=0 || !aiEnabled) && localPlayer && playerCreateOrDeleteAutoAI)
        {
            int treeId=aiTreeId>0 ? aiTreeId : findTrainingAITreeId(localPlayer);
            if (treeId>0)
            {
                bool create=true;
                void *args[3]={&create,&treeId,nullptr};
                void *exception=nullptr;
                runtimeInvoke(playerCreateOrDeleteAutoAI,localPlayer,args,&exception);
                if (!exception)
                {
                    WriteAutoCombatLog(L"ESP AI6 pilot: adopted local AI tree="+
                                       std::to_wstring(treeId));
                    if (playerSetAIEnableMethod)
                    {
                        bool enabled=true;
                        void *enableArgs[1]={&enabled};
                        runtimeInvoke(playerSetAIEnableMethod,localPlayer,enableArgs,&exception);
                    }
                }
                else
                    WriteAutoCombatLog(L"ESP AI6 pilot: CreateOrDeleteAutoAI exception");
            }
            else
                WriteAutoCombatLog(L"ESP AI6 pilot: no AI tree source");
        }
        aiPilotStarted=true;
        WriteAutoCombatLog(L"ESP AI6 pilot started group="+std::to_wstring(group)+
                           L" style="+std::to_wstring(style)+L" source="+
                           (startedByPlayerList ? L"real_player" : L"restart_local"));
    }

    int getActorConfigId(void *actor)
    {
        void *model = getActorModel(actor);
        if (!model || !offActorModelActorConfig || !offActorConfigInfoLocal || !offActorInfoLocalId)
            return 0;
        void *config = readAt<void *>(model, offActorModelActorConfig);
        if (!config)
            return 0;
        void *info = readAt<void *>(config, offActorConfigInfoLocal);
        return info ? readAt<int>(info, offActorInfoLocalId) : 0;
    }

    void rememberAllYirenCharacters()
    {
        static ULONGLONG lastTry = 0;
        static bool loaded = false;
        if (loaded)
            return;
        const ULONGLONG now = GetTickCount64();
        if (now-lastTry < 1500)
            return;
        lastTry = now;

        void *modelManagerClass = findClass("UC.Runtime.Model", "ModelManager");
        void *yirenluModelClass = findClass("UC.Runtime.Model.Yirenlu", "YirenluModel");
        void *yirenluUtilsClass = findClass("UC.Yirenlu", "YirenluUtils");
        void *yirenField = modelManagerClass ? findFieldInChain(modelManagerClass, "yirenluModel") : nullptr;
        void *infoDictMethod = yirenluModelClass ?
            findMethodInChain(yirenluModelClass, "GetYirenInfoDict", 0) : nullptr;
        void *nameMethod = yirenluUtilsClass ?
            findMethodInChain(yirenluUtilsClass, "GetYirenNameById", 1) : nullptr;
        if (!yirenField || !infoDictMethod || !fieldStaticGetValue)
            return;

        void *modelManager = nullptr;
        fieldStaticGetValue(yirenField, &modelManager);
        if (!modelManager)
            return;
        void *dictionary = invokeObject(infoDictMethod, modelManager);
        if (!dictionary)
            return;
        const int count = readAt<int>(dictionary, 0x20);
        void *entries = readAt<void *>(dictionary, 0x18);
        if (!entries || count <= 0 || count > 2048)
            return;
        const int entryLength = readAt<int>(entries, 0x18);
        if (entryLength < count || entryLength > 4096)
            return;

        bool any = false;
        for (int i = 0; i < count; ++i)
        {
            const size_t offset = 0x20 + static_cast<size_t>(i) * 0x18;
            if (readAt<int>(entries, offset) < 0)
                continue;
            const int64_t id = readAt<int64_t>(entries, offset + 0x8);
            if (id <= 0)
                continue;
            std::wstring name;
            if (nameMethod)
            {
                int64_t nameId = id;
                void *args[] = { &nameId };
                void *exception = nullptr;
                void *result = runtimeInvoke(nameMethod, nullptr, args, &exception);
                if (!exception && result)
                    name = readManagedString(result);
            }
            rememberSkillCharacter(static_cast<int>(id), name);
            any = true;
        }
        if (any)
            loaded = true;
    }

#include "esp_combat.inl"
#include "esp_dodge_motion.inl"
#include "esp_spawn_prediction.inl"
#include "esp_auto_dodge.inl"

    void attachSkillAttackData(void *actor, std::vector<SkillInfo> &skills, AttackSnapshot &attack)
    {
        void *model = getActorModel(actor);
        const int instanceId = offActorModelInstanceId ? readAt<int>(model, offActorModelInstanceId) : 0;
        auto &history = actorAttackHistory[actor];
        if (history.instanceId != instanceId)
        {
            history.skills.clear();
            history.instanceId = instanceId;
        }

        SkillInfo *matched = nullptr;

        for (SkillInfo &skill : skills)
            if (attack.runtimeSkillKey && skill.runtimeKey == attack.runtimeSkillKey)
                matched = &skill;
        if (!matched && attack.valid)
        {
            int matches = 0;
            for (SkillInfo &skill : skills)
            {
                if (!attack.skillConfigKey || skill.configKey != attack.skillConfigKey)
                    continue;
                matched = &skill;
                ++matches;
            }
            if (matches == 0 && attack.skillId > 0)
            {
                for (SkillInfo &skill : skills)
                {
                    if (skill.skillId != attack.skillId && skill.skillLocalId != attack.skillId)
                        continue;
                    matched = &skill;
                    ++matches;
                }
            }
            if (matches != 1)
                matched = nullptr;
        }
        const bool current = attack.hitTesting || attack.activeColliderCount > 0;
        if (matched && attack.valid)
        {
            if (attack.skillName.empty())
                attack.skillName = matched->name;
            auto &entry = history.skills[matched->runtimeKey];
            const bool hasColliders = attack.configColliderCount > 0 || attack.activeColliderCount > 0;
            if (hasColliders && (current || !entry.observedTick || entry.sample.attackId != attack.attackId ||
                entry.sample.configRange != attack.configRange ||
                entry.sample.configColliderCount != attack.configColliderCount))
            {
                entry.sample = attack;
                entry.observedTick = GetTickCount64();
                if (attack.activeColliderCount > 0 && attack.activeRange >= 0.0f)
                {
                    entry.lastActiveRange = attack.activeRange;
                    entry.lastActiveColliderCount = attack.activeColliderCount;
                }
            }
        }
        for (SkillInfo &skill : skills)
        {
            auto found = history.skills.find(skill.runtimeKey);
            if (found == history.skills.end())
                continue;
            skill.attack = found->second;
            skill.attack.current = &skill == matched && current &&
                                   skill.attack.sample.attackId == attack.attackId;
        }
    }

    int getSkillActionId(void *skillModel)
    {
        if (!skillModel || !offSkillConfig || !offSkillGroupActionId)
            return 0;
        void *config = readAt<void *>(skillModel, offSkillConfig);
        return config ? readAt<int>(config, offSkillGroupActionId) : 0;
    }

    void *findSkillModelInListByActionId(void *list, int actionId)
    {
        if (!list || actionId == 0)
            return nullptr;
        const int count = readAt<int>(list, 0x18);
        if (count <= 0 || count > 128)
            return nullptr;
        void *items = readAt<void *>(list, 0x10);
        if (!items)
            return nullptr;
        const char *data = static_cast<const char *>(items) + 0x20;
        for (int i = 0; i < count; ++i)
        {
            void *skill = readAt<void *>(data, static_cast<size_t>(i) * sizeof(void *));
            if (skill && getSkillActionId(skill) == actionId)
                return skill;
        }
        return nullptr;
    }

    void *findSkillModelByActionId(void *actorModel, int actionId)
    {
        if (!actorModel || actionId == 0)
            return nullptr;
        void *sets[2] = {
            offCurSkillSet ? readAt<void *>(actorModel, offCurSkillSet) : nullptr,
            offNormalSkillSet ? readAt<void *>(actorModel, offNormalSkillSet) : nullptr
        };
        for (void *skillSet : sets)
        {
            if (!skillSet)
                continue;
            void *list = offSkillModels ? readAt<void *>(skillSet, offSkillModels) : nullptr;
            void *found = findSkillModelInListByActionId(list, actionId);
            if (found)
                return found;
            list = offCommonSkillModels ? readAt<void *>(skillSet, offCommonSkillModels) : nullptr;
            found = findSkillModelInListByActionId(list, actionId);
            if (found)
                return found;
        }
        return nullptr;
    }

    void *findActorSkillModelBySlot(void *actorModel, int slot)
    {
        if (!actorModel || slot < 0)
            return nullptr;
        struct Entry { int index; void *skill; };
        std::vector<Entry> found;
        void *sets[2] = {
            offCurSkillSet ? readAt<void *>(actorModel, offCurSkillSet) : nullptr,
            offNormalSkillSet ? readAt<void *>(actorModel, offNormalSkillSet) : nullptr
        };
        for (void *skillSet : sets)
        {
            if (!skillSet)
                continue;
            void *lists[2] = {
                offSkillModels ? readAt<void *>(skillSet, offSkillModels) : nullptr,
                offCommonSkillModels ? readAt<void *>(skillSet, offCommonSkillModels) : nullptr
            };
            for (void *list : lists)
            {
                if (!list)
                    continue;
                const int count = readAt<int>(list, 0x18);
                if (count <= 0 || count > 128)
                    continue;
                void *items = readAt<void *>(list, 0x10);
                if (!items)
                    continue;
                const char *data = static_cast<const char *>(items) + 0x20;
                for (int i = 0; i < count; ++i)
                {
                    void *skill = readAt<void *>(data, static_cast<size_t>(i) * sizeof(void *));
                    if (!skill || !offSkillConfig)
                        continue;
                    void *config = readAt<void *>(skill, offSkillConfig);
                    if (!config)
                        continue;
                    if (offSkillType && readAt<int>(config, offSkillType) != 2)
                        continue;
                    bool duplicate = false;
                    for (const Entry &entry : found)
                    {
                        if (entry.skill == skill)
                        {
                            duplicate = true;
                            break;
                        }
                    }
                    if (!duplicate)
                        found.push_back({ offSkillIndex ? readAt<int>(config, offSkillIndex) : i, skill });
                }
            }
        }
        std::sort(found.begin(), found.end(),
                  [](const Entry &a, const Entry &b) { return a.index < b.index; });
        return static_cast<size_t>(slot) < found.size() ? found[static_cast<size_t>(slot)].skill : nullptr;
    }

    void *findLocalKeyboardControl(void *localPlayer)
    {
        if (!keyboardControlClass || !localPlayer)
            return nullptr;
        std::vector<void *> objects;
        if (!collectObjectsOfType(keyboardControlClass, objects, 64))
            return nullptr;
        void *fallback = nullptr;
        for (void *object : objects)
        {
            if (offKeyboardControlLogicActor &&
                readAt<void *>(object, offKeyboardControlLogicActor) == localPlayer)
                return object;
            if (!fallback && offKeyboardControlSkillModels &&
                readAt<void *>(object, offKeyboardControlSkillModels))
                fallback = object;
        }
        return fallback;
    }

    int getKeyboardVKeyFromSlot(void *component, int keyCode, int slot)
    {
        if (!component || !keyboardGetVKeyFromSlotMethod)
            return -1;
        const int argsToTry[2] = { keyCode, slot };
        for (int argument : argsToTry)
        {
            int value = argument;
            void *args[1] = { &value };
            void *exception = nullptr;
            void *result = runtimeInvoke(keyboardGetVKeyFromSlotMethod, component, args, &exception);
            if (exception || !result)
                continue;
            int *unboxed = static_cast<int *>(objectUnbox(result));
            if (unboxed && *unboxed > 0)
                return *unboxed;
        }
        return -1;
    }

    void *findKeyboardSkillModelByActionId(void *component, int actionId)
    {
        if (!component || !offKeyboardControlSkillModels || actionId == 0)
            return nullptr;
        void *list = readAt<void *>(component, offKeyboardControlSkillModels);
        return findSkillModelInListByActionId(list, actionId);
    }

    std::vector<SkillInfo> getActorSkillInfos(void *actor, int typeFilter, int maxCount, bool includeAssist=false)
    {
        void *model = getActorModel(actor);
        if (!model || !offCurSkillSet || !offSkillModels)
            return {};
        void *skillSet = readAt<void *>(model, offCurSkillSet);
        if (!skillSet && offNormalSkillSet)
            skillSet = readAt<void *>(model, offNormalSkillSet);
        if (!skillSet)
            return {};
        struct SkillEntry { int index; void *skill; int assistSlot=-1; };
        std::vector<SkillEntry> found;
        auto collectList = [&](void *list, bool assist=false) {
            if (!list)
                return;
            int count = readAt<int>(list, 0x18);
            if (count <= 0 || count > 128)
                return;
            void *items = readAt<void *>(list, 0x10);
            if (!items)
                return;
            const char *data = static_cast<const char *>(items) + 0x20;
            for (int i = 0; i < count; ++i)
            {
                void *skill = readAt<void *>(data, static_cast<size_t>(i) * sizeof(void *));
                if (!skill || !offSkillConfig)
                    continue;
                void *config = readAt<void *>(skill, offSkillConfig);
                if (!config)
                    continue;
                if (typeFilter >= 0 && offSkillType && readAt<int>(config, offSkillType) != typeFilter)
                    continue;
                int index = offSkillIndex ? readAt<int>(config, offSkillIndex) : i;
                bool duplicate = false;
                for (SkillEntry &entry : found)
                {
                    if (entry.skill == skill)
                    {
                        duplicate = true;
                        if (assist) entry.assistSlot=i;
                        break;
                    }
                }
                if (!duplicate)
                    found.push_back({ index, skill, assist ? i : -1 });
            }
        };
        collectList(readAt<void *>(skillSet, offSkillModels));
        if (offCommonSkillModels)
            collectList(readAt<void *>(skillSet, offCommonSkillModels));
        if (includeAssist && getAssistSkillModelsMethod && objectNew)
        {

            void *base=readAt<void *>(skillSet,offSkillModels);
            void *listClass=base ? readAt<void *>(base,0) : nullptr;
            void *ctor=listClass ? findMethodInChain(listClass,".ctor",0) : nullptr;
            void *list=ctor ? objectNew(listClass) : nullptr;
            if (list)
            {
                void *exception=nullptr;
                runtimeInvoke(ctor,list,nullptr,&exception);
                if (!exception)
                {
                    void *args[]={list};
                    runtimeInvoke(getAssistSkillModelsMethod,model,args,&exception);
                    if (!exception) collectList(list,true);
                }
            }
        }
        if (found.empty())
            return {};
        std::sort(found.begin(), found.end(),
                  [](const SkillEntry &a, const SkillEntry &b) { return a.index < b.index; });
        if (maxCount < 1)
            maxCount = 1;
        if (maxCount > 128)
            maxCount = 128;
        if (found.size() > static_cast<size_t>(maxCount))
            found.resize(static_cast<size_t>(maxCount));
        std::vector<SkillInfo> result;
        result.reserve(found.size());
        int actorConfigId = 0;
        void *actorConfig = offActorModelActorConfig ? readAt<void *>(model, offActorModelActorConfig) : nullptr;
        void *actorInfo = actorConfig && offActorConfigInfoLocal ? readAt<void *>(actorConfig, offActorConfigInfoLocal) : nullptr;
        if (actorInfo && offActorInfoLocalId)
            actorConfigId = readAt<int>(actorInfo, offActorInfoLocalId);
        void *pveValue = invokeObject(battleIsPveMethod, nullptr);
        const bool isPve = pveValue && readAt<uint8_t>(objectUnbox(pveValue), 0) != 0;
        for (size_t i = 0; i < found.size(); ++i)
        {
            void *skill = found[i].skill;
            void *config = offSkillConfig ? readAt<void *>(skill, offSkillConfig) : nullptr;
            SkillInfo info;
            info.runtimeKey = reinterpret_cast<uintptr_t>(skill);
            info.assistSlot=found[i].assistSlot;
            info.configKey = reinterpret_cast<uintptr_t>(config);
            info.skillType = config && offSkillType ? readAt<int>(config, offSkillType) : typeFilter;
            info.usingSkill = offSkillIsUsing &&
                              readAt<uint8_t>(skill, offSkillIsUsing) != 0;
            if (config && offSkillGroupName)
                info.name = readManagedString(readAt<void *>(config, offSkillGroupName));
            if (getSkillTotalCdMethod)
            {
                void *exc = nullptr;
                void *value = runtimeInvoke(getSkillTotalCdMethod, skill, nullptr, &exc);
                if (!exc && value)
                {
                    int64_t *raw = static_cast<int64_t *>(objectUnbox(value));
                    if (raw)
                    {
                        info.totalCd = fixScalar(*raw);
                        info.totalCdKnown = true;
                    }
                }
            }



            if (getSkillLastTimeMethod && getSkillClockCurTimeMethod && info.totalCdKnown)
            {
                float lastTime=0.0f, clockTime=0.0f;
                bool lastValid=false, clockValid=false;
                {
                    void *exc = nullptr;
                    void *value = runtimeInvoke(getSkillLastTimeMethod, skill, nullptr, &exc);
                    if (!exc && value)
                    {
                        int64_t *raw = static_cast<int64_t *>(objectUnbox(value));
                        if (raw)
                        {
                            lastTime=fixScalar(*raw);
                            lastValid=std::isfinite(lastTime);
                        }
                    }
                }
                {
                    void *exc = nullptr;
                    void *value = runtimeInvoke(getSkillClockCurTimeMethod, skill, nullptr, &exc);
                    if (!exc && value)
                    {
                        int64_t *raw = static_cast<int64_t *>(objectUnbox(value));
                        if (raw)
                        {
                            clockTime=fixScalar(*raw);
                            clockValid=std::isfinite(clockTime);
                        }
                    }
                }
                if (lastValid && clockValid)
                {
                    info.cd=std::max(0.0f,info.totalCd+lastTime-clockTime);
                    info.cdKnown=true;
                }
            }
            if (!info.cdKnown && getSkillRestCdMethod)
            {
                void *exc = nullptr;
                void *args[1] = { skill };
                void *value = runtimeInvoke(getSkillRestCdMethod, nullptr, args, &exc);
                if (!exc && value)
                {
                    int64_t *raw = static_cast<int64_t *>(objectUnbox(value));
                    if (raw)
                    {
                        info.cd=fixScalar(*raw);
                        info.cdKnown=true;
                    }
                }
            }
            if (!info.cdKnown && getSkillShowCdMethod)
            {
                void *exc = nullptr;
                void *value = runtimeInvoke(getSkillShowCdMethod, skill, nullptr, &exc);
                if (!exc && value)
                {
                    int64_t *raw = static_cast<int64_t *>(objectUnbox(value));
                    if (raw)
                    {
                        info.cd=fixScalar(*raw);
                        info.cdKnown=true;
                    }
                }
            }
            if (getSkillIdMethod)
            {
                void *exc = nullptr;
                void *value = runtimeInvoke(getSkillIdMethod, skill, nullptr, &exc);
                if (!exc && value)
                {
                    int *id = static_cast<int *>(objectUnbox(value));
                    if (id)
                        info.skillId = *id;
                }
            }
            if (config && offSkillGroupId)
                info.skillLocalId = readAt<int>(config, offSkillGroupId);
            if (info.skillId == 0)
                info.skillId = info.skillLocalId;
            if (config && offSkillGroupKey)
                info.skillKey = readAt<int>(config, offSkillGroupKey);
            const int suffix = (info.skillLocalId > 0 ? info.skillLocalId : info.skillId) % 1000;
            if (suffix == 201)
                info.binding = L"空格";
            else if (suffix == 202)
                info.binding = L"Shift";
            else if (info.skillType == 4)
                info.binding = L"空格";
            else if (info.skillType == 18)
                info.binding = L"Shift";
            if (info.name.empty() && pveValue)
            {
                const int level = offSkillRuntimeLevel ? std::max(1, readAt<int>(skill, offSkillRuntimeLevel)) : 1;
                info.name = getResolvedSkillName(actorConfigId,
                    info.skillLocalId > 0 ? info.skillLocalId : info.skillId, level, isPve);
            }
            if (menu::S.espSkills)
                info.reference = getEditorSkillData(actorConfigId, info);
            if (info.name.empty() && info.reference.available)
                info.name = info.reference.matchedName;
            if (info.binding == L"空格")
                info.name = L"垫步";
            else if (info.binding == L"Shift")
                info.name = L"受击闪";
            result.push_back(std::move(info));
        }
        return result;
    }

    std::wstring getResolvedSkillName(int actorConfigId, int skillConfigId, int runtimeLevel, bool isPve)
    {
        if (!resolveBattleSkillNameMethod || actorConfigId <= 0 || skillConfigId <= 0)
            return {};
        const std::wstring key = std::to_wstring(actorConfigId) + L":" + std::to_wstring(skillConfigId) +
            L":" + std::to_wstring(runtimeLevel) + (isPve ? L":pve" : L":pvp");
        auto &entry = skillNameCache[key];
        const DWORD now = GetTickCount();
        if (!entry.name.empty() || (entry.lastAttempt && now - entry.lastAttempt < 5000))
            return entry.name;
        entry.lastAttempt = now;
        int64_t ownerId = actorConfigId;
        int64_t skillId = skillConfigId;
        int64_t level = runtimeLevel;
        void *context = stringNew("ESP skill details");
        void *args[] = { &ownerId, &skillId, &isPve, &level, context };
        void *exception = nullptr;
        void *value = runtimeInvoke(resolveBattleSkillNameMethod, nullptr, args, &exception);
        if (!exception && value)
            entry.name = readManagedString(value);
        return entry.name;
    }

    void *findUniqueEditorSkillById(void *manager, int id, SkillReferenceStatus &status)
    {
        if (!getEditorSkillInfoDicMethod || !arrayNew)
        {
            status = SkillReferenceStatus::ApiUnavailable;
            return nullptr;
        }
        void *table = invokeObject(getEditorSkillInfoDicMethod, manager);
        if (!table)
        {
            status = SkillReferenceStatus::TableUnavailable;
            return nullptr;
        }
        void *tableClass = readAt<void *>(table, 0);
        void *tableCount = invokeObject(findMethodInChain(tableClass, "get_Count", 0), table);
        if (!tableCount || readAt<int>(objectUnbox(tableCount), 0) == 0)
        {
            status = SkillReferenceStatus::TableUnavailable;
            return nullptr;
        }
        void *lookup = findMethodInChain(tableClass, "TryGetValue", 2);
        if (!lookup)
        {
            status = SkillReferenceStatus::ApiUnavailable;
            return nullptr;
        }
        void *rows = nullptr;
        void *args[] = { &id, &rows };
        void *exception = nullptr;
        runtimeInvoke(lookup, table, args, &exception);
        if (exception || !rows)
            return nullptr;
        void *rowsClass = readAt<void *>(rows, 0);
        void *countValue = invokeObject(findMethodInChain(rowsClass, "get_Count", 0), rows);
        if (!countValue)
            return nullptr;
        const int count = readAt<int>(objectUnbox(countValue), 0);
        if (count != 1)
        {
            if (count > 1)
                status = SkillReferenceStatus::Ambiguous;
            return nullptr;
        }
        void *values = invokeObject(findMethodInChain(rowsClass, "get_Values", 0), rows);
        if (!values)
            return nullptr;
        void *copyTo = findMethodInChain(readAt<void *>(values, 0), "CopyTo", 2);
        if (!copyTo)
            return nullptr;
        void *array = arrayNew(editorSkillInfoClass, 1);
        if (!array)
            return nullptr;
        int index = 0;
        void *copyArgs[] = { array, &index };
        exception = nullptr;
        runtimeInvoke(copyTo, values, copyArgs, &exception);
        return exception ? nullptr : readAt<void *>(array, 0x20);
    }

    EditorSkillData getEditorSkillData(int actorConfigId, const SkillInfo &skill)
    {
        EditorSkillData result;
        if (!editorSkillFieldsReady || !getEditorSkillInfoMethod ||
            !dataConfigManagerGetInstance)
        {
            result.status = SkillReferenceStatus::ApiUnavailable;
            return result;
        }

        const int ids[] = { skill.skillId, skill.skillLocalId, skill.skillKey, actorConfigId };
        const DWORD now = GetTickCount();
        void *manager = nullptr;
        void *name = nullptr;
        for (int i = 0; i < 4; ++i)
        {
            int id = ids[i];
            if (id <= 0 || std::find(ids, ids + i, id) != ids + i)
                continue;
            auto &entry = editorSkillCache[id][skill.name];
            if (entry.data.available)
                return entry.data;
            if (entry.lastAttempt && now - entry.lastAttempt < 5000)
            {
                if (entry.data.status != SkillReferenceStatus::NotFound)
                    result.status = entry.data.status;
                continue;
            }
            const bool firstAttempt = entry.lastAttempt == 0;
            entry.lastAttempt = now;
            entry.data.status = SkillReferenceStatus::NotFound;
            if (!manager)
                manager = invokeObject(dataConfigManagerGetInstance, nullptr);
            if (!manager)
            {
                entry.data.status = SkillReferenceStatus::TableUnavailable;
                return entry.data;
            }
            void *value = nullptr;
            if (!skill.name.empty())
            {
                if (!name)
                    name = stringNew(utf8FromWide(skill.name).c_str());
                if (!name)
                    return result;
                void *args[] = { &id, name };
                void *exception = nullptr;
                value = runtimeInvoke(getEditorSkillInfoMethod, manager, args, &exception);
                if (exception || (value &&
                    readManagedString(readAt<void *>(value, editorSkillOffsets[EditorName])) != skill.name))
                    value = nullptr;
            }


            if (!value && (id == skill.skillId || id == skill.skillLocalId || id == skill.skillKey))
                value = findUniqueEditorSkillById(manager, id, entry.data.status);
            if (!value || readAt<int>(value, editorSkillOffsets[EditorId]) != id)
            {
                if (entry.data.status != SkillReferenceStatus::NotFound)
                    result.status = entry.data.status;
                if (firstAttempt)
                    introSkipLog((L"ESP: editor lookup miss id=" + std::to_wstring(id) +
                                  L" name=" + skill.name + L" status=" +
                                  std::to_wstring(static_cast<int>(entry.data.status))).c_str());
                continue;
            }
            EditorSkillData &data = entry.data;
            data.matchedName = readManagedString(readAt<void *>(value, editorSkillOffsets[EditorName]));
            data.attackRange = fixScalar(readAt<int64_t>(value, editorSkillOffsets[EditorRange]));
            data.attackDistance = fixScalar(readAt<int64_t>(value, editorSkillOffsets[EditorDistance]));
            data.colliderCount = readAt<int>(value, editorSkillOffsets[EditorColliderCount]);
            data.startTime = readAt<int>(value, editorSkillOffsets[EditorStartTime]);
            data.stateTime = readAt<int>(value, editorSkillOffsets[EditorStateTime]);
            data.releaseTime = fixScalar(readAt<int64_t>(value, editorSkillOffsets[EditorReleaseTime]));
            data.closeTime = fixScalar(readAt<int64_t>(value, editorSkillOffsets[EditorCloseTime]));
            data.moveTime = readAt<int>(value, editorSkillOffsets[EditorMoveTime]);
            data.moveDistance = fixScalar(readAt<int64_t>(value, editorSkillOffsets[EditorMoveDistance]));
            data.available = true;
            introSkipLog((L"ESP: editor skill matched id=" + std::to_wstring(id) + L" name=" + skill.name).c_str());
            return data;
        }
        return result;
    }

    static std::string utf8FromWide(const std::wstring &text)
    {
        if (text.empty())
            return {};
        int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0, nullptr, nullptr);
        if (length <= 0)
            return {};
        std::string result(static_cast<size_t>(length), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                            result.data(), length, nullptr, nullptr);
        return result;
    }

    void scanUiAtlases()
    {
        if (uiAtlasesScanned && !uiAtlasObjects.empty())
            return;
        const DWORD now = GetTickCount();
        if (uiAtlasesScanned && now - lastUiAtlasScanTick < 1000)
            return;
        uiAtlasesScanned = true;
        lastUiAtlasScanTick = now;
        uiAtlasObjects.clear();
        if (!uiAtlasClass || !findObjectsOfTypeAllMethod)
        {
            if (!uiAtlasDiagLogged)
            {
                introSkipLog(L"ESP: UI atlas scan unavailable");
                uiAtlasDiagLogged = true;
            }
            return;
        }
        if (!collectObjectsOfType(uiAtlasClass, uiAtlasObjects, 512))
        {
            if (!uiAtlasDiagLogged)
            {
                introSkipLog(L"ESP: UI atlas scan failed");
                uiAtlasDiagLogged = true;
            }
            return;
        }
        if (!uiAtlasObjects.empty())
            introSkipLog((L"ESP: UI atlases=" + std::to_wstring(uiAtlasObjects.size())).c_str());
        else if (!uiAtlasDiagLogged)
        {
            introSkipLog(L"ESP: UI atlas scan empty");
            uiAtlasDiagLogged = true;
        }
    }

    void *findSkillIconSprite(int skillId, int skillLocalId, int skillKey, const std::wstring &name)
    {
        if (!uiAtlasGetSprite || !stringNew)
            return nullptr;
        scanUiAtlases();
        std::vector<void *> atlases = uiAtlasObjects;
        if (atlasManagerGetAtlas && stringNew)
        {
            static const char *const atlasNames[] = {
                "SkillIcon", "SkillIconFlash", "AssistSkill", "AssistSkillAtlas",
                "assistSkill", "assistskill"
            };
            for (const char *atlasName : atlasNames)
            {
                void *managedName = stringNew(atlasName);
                if (!managedName)
                    continue;
                void *args[1] = { managedName };
                void *exc = nullptr;
                void *atlas = runtimeInvoke(atlasManagerGetAtlas, nullptr, args, &exc);
                if (!exc && atlas)
                    atlases.push_back(atlas);
            }
        }

        std::vector<std::string> candidates;
        auto addId = [&](int id) {
            if (id <= 0)
                return;
            const std::string text = std::to_string(id);
            candidates.push_back(text);
            candidates.push_back("skill_" + text);
            candidates.push_back("icon_" + text);
            candidates.push_back("skillicon_" + text);
        };
        addId(skillId);
        if (skillLocalId != skillId)
            addId(skillLocalId);
        if (skillKey != skillId)
        {
            addId(skillKey);
        }
        if (!name.empty())
            candidates.push_back(utf8FromWide(name));

        for (const std::string &candidate : candidates)
        {
            if (candidate.empty())
                continue;
            void *managed = stringNew(candidate.c_str());
            if (!managed)
                continue;
            void *args[1] = { managed };
            for (void *atlas : atlases)
            {
                void *exc = nullptr;
                void *info = runtimeInvoke(uiAtlasGetSprite, atlas, args, &exc);
                if (exc || !info || !offSpriteInfoSprite)
                    continue;
                void *sprite = readAt<void *>(info, offSpriteInfoSprite);
                if (sprite)
                    return sprite;
            }
        }
        return nullptr;
    }

    void *findIconTextureConstructor()
    {
        if (!classGetMethods || !methodGetName || !methodGetParamCount || !methodGetParam || !classFromType) return nullptr;
        void *expected[]={findClass("System","Int32"),findClass("System","Int32"),
            findClass("UnityEngine.Experimental.Rendering","GraphicsFormat"),
            findClass("UnityEngine.Experimental.Rendering","TextureCreationFlags")};
        for (void *type : expected) if (!type) return nullptr;
        void *iterator=nullptr;
        while (void *method=classGetMethods(texture2dClass,&iterator))
        {
            if (std::strcmp(methodGetName(method),".ctor") || methodGetParamCount(method)!=4) continue;
            bool matches=true;
            for (uint32_t i=0;i<4 && matches;++i) matches=classFromType(methodGetParam(method,i))==expected[i];
            if (matches) return method;
        }
        return nullptr;
    }

    std::wstring iconResourcePath(void *setter,const std::wstring &id)
    {
        if (!setter || !iconBuildResPath || !stringNew || id.empty()) return {};
        void *managed=stringNew(utf8FromWide(id).c_str());
        void *args[]={managed};
        void *exception=nullptr;
        void *path=runtimeInvoke(iconBuildResPath,setter,args,&exception);
        return !exception && path ? readManagedString(path,4096) : std::wstring();
    }

    ImTextureID snapshotSkillTexture(void *source,int cacheKey)
    {
        void *copy=nullptr;
        esp_icon_cache::SnapshotSpec spec;
        void *exception=nullptr;
        const auto fail=[&](const wchar_t *stage) -> ImTextureID {
            std::wstring message;
            if (exception)
            {
                void *text=invokeObject(findMethodInChain(readAt<void *>(exception,0),"get_Message",0),exception);
                if (text) message=readManagedString(text,512);
            }
            if (copy && iconTextureDestroy)
            {
                void *destroyArgs[]={copy};
                void *destroyException=nullptr;
                runtimeInvoke(iconTextureDestroy,nullptr,destroyArgs,&destroyException);
            }
            const std::wstring line=L"ESP icon snapshot failed id="+std::to_wstring(cacheKey)+
                L" stage="+stage+L" size="+std::to_wstring(spec.width)+L"x"+std::to_wstring(spec.height)+
                L" graphics_format="+std::to_wstring(spec.format)+L" error="+message;
            introSkipLog(line.c_str());
            WriteAutoCombatLog(line);
            return 0;
        };
        if (!source || cacheKey<=0 || !iconTextureConstructor || !iconTextureFormat || !iconTextureMipLimit ||
            !iconTextureCopy || !iconTextureDestroy || !objectNew || !gcHandleNew || !gcHandleFree)
            return fail(L"api_unavailable");
        if (!isAssignableTo(readAt<void *>(source,0),texture2dClass)) return fail(L"source_not_texture2d");
        const auto readProperty=[&](void *method,int &value) {
            if (!method) return false;
            void *boxed=runtimeInvoke(method,source,nullptr,&exception);
            if (exception || !boxed) return false;
            value=readAt<int>(objectUnbox(boxed),0);
            return true;
        };
        int sourceWidth=0,sourceHeight=0,format=0,mipLimit=0;
        if (!readProperty(textureGetWidth,sourceWidth) || !readProperty(textureGetHeight,sourceHeight) ||
            !readProperty(iconTextureFormat,format) || !readProperty(iconTextureMipLimit,mipLimit)) return fail(L"source_properties");
        spec=esp_icon_cache::snapshotSpec(sourceWidth,sourceHeight,format,mipLimit);
        if (!spec.valid()) return fail(L"source_properties");
        copy=objectNew(texture2dClass);
        if (!copy) return fail(L"allocate");
        const uint32_t handle=gcHandleNew(copy,true);
        const auto freeHandle=gcHandleFree;
        std::shared_ptr<void> owner(handle ? copy : nullptr,[handle,freeHandle](void *) { if (handle) freeHandle(handle); });
        if (!handle) return fail(L"retain");
        void *args[]={&spec.width,&spec.height,&spec.format,&spec.flags};
        runtimeInvoke(iconTextureConstructor,copy,args,&exception);
        if (exception) return fail(L"construct");
        int zero=0;

        void *copyArgs[]={source,&zero,&zero,&zero,&zero,&sourceWidth,&sourceHeight,copy,&zero,&zero,&zero,&zero};
        runtimeInvoke(iconTextureCopy,nullptr,copyArgs,&exception);
        if (exception) return fail(L"gpu_copy");
        void *nativeValue=runtimeInvoke(textureGetNativeTexturePtr,copy,nullptr,&exception);
        if (exception || !nativeValue) return fail(L"native_texture");
        void *native=readAt<void *>(objectUnbox(nativeValue),0);
        void *sourceValue=runtimeInvoke(textureGetNativeTexturePtr,source,nullptr,&exception);
        if (exception || !sourceValue) return fail(L"native_texture");
        void *sourceNative=readAt<void *>(objectUnbox(sourceValue),0);
        if (!native || !sourceNative) return fail(L"native_texture");
        if (native==sourceNative) return fail(L"native_alias");
        const auto srv=D3D12OverlayCreateTextureSrv(native);
        if (!srv) return fail(L"descriptor");
        skillIconCache[cacheKey].snapshotOwner=std::move(owner);
        const std::wstring line=L"ESP icon snapshot id="+std::to_wstring(cacheKey)+
            L" size="+std::to_wstring(spec.width)+L"x"+std::to_wstring(spec.height)+
            L" graphics_format="+std::to_wstring(spec.format)+L" source=gpu_copy_new_texture";
        introSkipLog(line.c_str());
        WriteAutoCombatLog(line);
        return static_cast<ImTextureID>(srv);
    }

    bool getSkillIcon(int skillId, int skillLocalId, int skillKey, int skillType, const std::wstring &name,
                      ImTextureID &texture, float &u0, float &v0, float &u1, float &v1)
    {
        processDynamicIconLoader();
        const int cacheKey = skillId > 0 ? skillId : (skillLocalId > 0 ? skillLocalId : skillKey);
        if (cacheKey <= 0)
            return false;
        SkillIconEntry &entry = skillIconCache[cacheKey];
        if (entry.texture)
        {
            texture = entry.texture;
            u0 = entry.u0;
            v0 = entry.v0;
            u1 = entry.u1;
            v1 = entry.v1;
            return true;
        }
        if (!D3D12OverlayIsActive())
            return false;
        const DWORD now = GetTickCount();
        if (!entry.firstSeen)
        {
            entry.firstSeen = now;
            introSkipLog((L"ESP: icon lookup id=" + std::to_wstring(skillId) +
                          L" local=" + std::to_wstring(skillLocalId) +
                          L" key=" + std::to_wstring(skillKey) +
                          L" type=" + std::to_wstring(skillType) +
                          L" name=" + name).c_str());
        }
        int requestIds[3] = {};
        int requestCount = 0;
        auto addRequestId = [&](int id) {
            if (id <= 0)
                return;
            for (int i = 0; i < requestCount; ++i)
                if (requestIds[i] == id)
                    return;
            if (requestCount < 3)
                requestIds[requestCount++] = id;
        };
        addRequestId(skillId);
        addRequestId(skillLocalId);
        addRequestId(skillKey);
        auto fallback = [&]() -> bool {
            if (!iconLoaderBusy &&
                (!entry.dynamicStarted || now - entry.dynamicLastAttempt > 5000) &&
                requestCount > 0)
            {
                const int requestId = requestIds[entry.dynamicTries % requestCount];
                if (startDynamicIconLoad(cacheKey, requestId, skillType))
                {
                    entry.dynamicStarted = true;
                    entry.dynamicLastAttempt = now;
                    ++entry.dynamicTries;
                }
            }
            return false;
        };
        if (entry.attempted && now - entry.lastAttempt < 1500)
            return fallback();
        entry.attempted = true;
        entry.lastAttempt = now;

        if (findHudSkillIcon(skillId, skillLocalId, skillKey, texture, u0, v0, u1, v1,cacheKey))
        {
            entry.texture = texture;
            entry.u0 = u0;
            entry.v0 = v0;
            entry.u1 = u1;
            entry.v1 = v1;
            return true;
        }

        if (!spriteGetTexture || !spriteGetTextureRect || !textureGetWidth || !textureGetHeight ||
            !textureGetNativeTexturePtr)
            return fallback();
        void *sprite = findSkillIconSprite(skillId, skillLocalId, skillKey, name);
        if (!sprite)
            return fallback();

        void *exc = nullptr;
        void *textureObject = runtimeInvoke(spriteGetTexture, sprite, nullptr, &exc);
        if (exc || !textureObject)
            return fallback();
        void *widthValue = runtimeInvoke(textureGetWidth, textureObject, nullptr, &exc);
        if (exc || !widthValue)
            return fallback();
        void *heightValue = runtimeInvoke(textureGetHeight, textureObject, nullptr, &exc);
        if (exc || !heightValue)
            return fallback();
        int *widthRaw = static_cast<int *>(objectUnbox(widthValue));
        int *heightRaw = static_cast<int *>(objectUnbox(heightValue));
        if (!widthRaw || !heightRaw || *widthRaw <= 0 || *heightRaw <= 0)
            return fallback();

        exc = nullptr;
        void *rectValue = runtimeInvoke(spriteGetTextureRect, sprite, nullptr, &exc);
        if (exc || !rectValue)
            return fallback();
        RectF rect = *static_cast<RectF *>(objectUnbox(rectValue));
        if (rect.width <= 0.0f || rect.height <= 0.0f)
            return fallback();

        const float textureWidth = static_cast<float>(*widthRaw);
        const float textureHeight = static_cast<float>(*heightRaw);
        if (!esp_icon_cache::validUv(rect.x/textureWidth,rect.y/textureHeight,
            rect.width/textureWidth,rect.height/textureHeight)) return fallback();
        float left = std::clamp(rect.x / textureWidth, 0.0f, 1.0f);
        float right = std::clamp((rect.x + rect.width) / textureWidth, 0.0f, 1.0f);
        float top = std::clamp((rect.y + rect.height) / textureHeight, 0.0f, 1.0f);
        float bottom = std::clamp(rect.y / textureHeight, 0.0f, 1.0f);
        if (right <= left || top <= bottom)
            return fallback();
        const ImTextureID srv=snapshotSkillTexture(textureObject,cacheKey);
        if (!srv) return fallback();

        entry.texture = static_cast<ImTextureID>(srv);
        entry.u0 = left;
        entry.v0 = top;
        entry.u1 = right;
        entry.v1 = bottom;
        texture = entry.texture;
        u0 = entry.u0;
        v0 = entry.v0;
        u1 = entry.u1;
        v1 = entry.v1;
        return true;
    }

    void scanActionButtons()
    {
        const DWORD now = GetTickCount();
        if (actionButtonIconsScanned && now - lastActionButtonScanTick < 1000)
            return;
        actionButtonIconsScanned = true;
        lastActionButtonScanTick = now;
        actionButtonIcons.clear();
        if (!actionButtonIconClass)
            return;
        collectObjectsOfType(actionButtonIconClass, actionButtonIcons, 256);
    }

    bool isActionButtonActive(void *buttonIcon)
    {
        if (!componentGetGameObjectMethod || !gameObjectGetActiveInHierarchyMethod)
            return true;
        void *exc = nullptr;
        void *gameObject = runtimeInvoke(componentGetGameObjectMethod, buttonIcon, nullptr, &exc);
        if (exc || !gameObject)
            return false;
        exc = nullptr;
        void *value = runtimeInvoke(gameObjectGetActiveInHierarchyMethod, gameObject, nullptr, &exc);
        if (exc || !value)
            return false;
        bool *active = static_cast<bool *>(objectUnbox(value));
        return active ? *active : false;
    }

    bool chooseIconLoader(int skillType)
    {
        if (iconLoaderSetter)
            return true;
        if (!actionButtonIconIconField || !offActionButtonIconIcon || !offSetterRawImage)
            return false;
        scanActionButtons();
        int bestScore = -1;
        void *bestSetter = nullptr;
        void *bestRawImage = nullptr;
        bool bestInactive = false;
        std::wstring bestPathKey;
        for (void *buttonIcon : actionButtonIcons)
        {
            if (!buttonIcon)
                continue;
            void *setter = readAt<void *>(buttonIcon, offActionButtonIconIcon);
            if (!setter)
                continue;
            if (offSetterOnDestroyCalled && readAt<uint8_t>(setter, offSetterOnDestroyCalled) != 0)
                continue;
            if (offSetterInit && readAt<uint8_t>(setter, offSetterInit) == 0)
                continue;
            void *rawImage = readAt<void *>(setter, offSetterRawImage);
            if (!rawImage)
                continue;
            std::wstring pathKey;
            if (offSetterPathKey)
                pathKey = readManagedString(readAt<void *>(setter, offSetterPathKey));
            if (pathKey.empty())
                continue;
            const bool inactive = !isActionButtonActive(buttonIcon);
            const bool skillPath = pathKey.find(L"Skill") != std::wstring::npos ||
                                   pathKey.find(L"skill") != std::wstring::npos;
            const bool assistPath = pathKey.find(L"Assist") != std::wstring::npos ||
                                    pathKey.find(L"assist") != std::wstring::npos;
            int score = 0;
            if (inactive) score += 4;
            if (skillPath) score += 8;
            if (skillType == 8)
            {
                if (assistPath) score += 12;
            }
            else if (skillPath && !assistPath)
            {
                score += 6;
            }
            if (score > bestScore)
            {
                bestScore = score;
                bestSetter = setter;
                bestRawImage = rawImage;
                bestInactive = inactive;
                bestPathKey = pathKey;
            }
        }
        if (!bestSetter)
            return false;
        iconLoaderSetter = bestSetter;
        iconLoaderRawImage = bestRawImage;
        iconLoaderInactive = bestInactive;
        introSkipLog((std::wstring(L"ESP: icon loader setter selected, inactive=") +
                      (bestInactive ? L"1" : L"0") + L" path=" + bestPathKey).c_str());
        return true;
    }

    bool readRawImageState(void *rawImage, void *&nativeTexture, RectF &rect)
    {
        nativeTexture = nullptr;
        rect = { 0.0f, 0.0f, 1.0f, 1.0f };
        if (!rawImage || !uiRawImageGetTextureMethod || !uiRawImageGetUvRectMethod)
            return false;
        void *exc = nullptr;
        void *rectValue = runtimeInvoke(uiRawImageGetUvRectMethod, rawImage, nullptr, &exc);
        if (!exc && rectValue)
            rect = *static_cast<RectF *>(objectUnbox(rectValue));
        exc = nullptr;
        void *textureObject = runtimeInvoke(uiRawImageGetTextureMethod, rawImage, nullptr, &exc);
        if (exc || !textureObject || !textureGetNativeTexturePtr)
            return true;
        exc = nullptr;
        void *nativeValue = runtimeInvoke(textureGetNativeTexturePtr, textureObject, nullptr, &exc);
        if (!exc && nativeValue)
            nativeTexture = *static_cast<void **>(objectUnbox(nativeValue));
        return true;
    }

    bool extractRawImageIcon(void *rawImage, ImTextureID &texture,
                             float &u0, float &v0, float &u1, float &v1,
                             bool squareCrop = false,int snapshotKey=0)
    {
        if (!rawImage || !uiRawImageGetTextureMethod || !uiRawImageGetUvRectMethod ||
            !textureGetNativeTexturePtr)
            return false;
        void *exc = nullptr;
        void *textureObject = runtimeInvoke(uiRawImageGetTextureMethod, rawImage, nullptr, &exc);
        if (exc || !textureObject)
            return false;
        void *rectValue = runtimeInvoke(uiRawImageGetUvRectMethod, rawImage, nullptr, &exc);
        if (exc || !rectValue)
            return false;
        RectF rect = *static_cast<RectF *>(objectUnbox(rectValue));
        if (!esp_icon_cache::validUv(rect.x,rect.y,rect.width,rect.height))
            return false;
        exc = nullptr;
        unsigned long long srv=0;
        if (snapshotKey>0) srv=snapshotSkillTexture(textureObject,snapshotKey);
        else
        {
            void *nativeValue = runtimeInvoke(textureGetNativeTexturePtr, textureObject, nullptr, &exc);
            if (exc || !nativeValue) return false;
            void *nativeTexture = *static_cast<void **>(objectUnbox(nativeValue));
            if (!nativeTexture) return false;
            srv=D3D12OverlayCreateTextureSrv(nativeTexture);
        }
        if (!srv)
            return false;
        u0 = std::clamp(rect.x, 0.0f, 1.0f);
        u1 = std::clamp(rect.x + rect.width, 0.0f, 1.0f);


        v0 = std::clamp(rect.y + rect.height, 0.0f, 1.0f);
        v1 = std::clamp(rect.y, 0.0f, 1.0f);
        if (u1 == u0 || v1 == v0)
            return false;
        if (squareCrop)
        {
            void *widthValue = invokeObject(textureGetWidth, textureObject);
            void *heightValue = invokeObject(textureGetHeight, textureObject);
            if (!widthValue || !heightValue)
                return false;
            const int *width = static_cast<int *>(objectUnbox(widthValue));
            const int *height = static_cast<int *>(objectUnbox(heightValue));
            if (!width || !height || *width <= 0 || *height <= 0)
                return false;



            const float pixelWidth = std::fabs(u1 - u0) * static_cast<float>(*width);
            const float pixelHeight = std::fabs(v1 - v0) * static_cast<float>(*height);
            if (pixelWidth > pixelHeight)
            {
                const float center = (u0 + u1) * 0.5f;
                const float halfSpan = (u1 - u0) * 0.5f * pixelHeight / pixelWidth;
                u0 = center - halfSpan;
                u1 = center + halfSpan;
            }
            else if (pixelHeight > pixelWidth)
            {
                const float center = (v0 + v1) * 0.5f;
                const float halfSpan = (v1 - v0) * 0.5f * pixelWidth / pixelHeight;
                v0 = center - halfSpan;
                v1 = center + halfSpan;
            }
        }
        texture = static_cast<ImTextureID>(srv);
        return true;
    }

    bool findHudSkillIcon(int skillId, int skillLocalId, int skillKey, ImTextureID &texture,
                          float &u0, float &v0, float &u1, float &v1,int snapshotKey)
    {
        if (!offActionButtonIconIcon || !offSetterRawImage)
            return false;
        scanActionButtons();
        if (actionButtonIcons.empty())
            return false;
        static bool loggedHudIds = false;
        if (!loggedHudIds)
        {
            loggedHudIds = true;
            std::wstring ids;
            int shown = 0;
            for (void *buttonIcon : actionButtonIcons)
            {
                if (!buttonIcon || !isActionButtonActive(buttonIcon))
                    continue;
                void *setter = readAt<void *>(buttonIcon, offActionButtonIconIcon);
                if (!setter)
                    continue;
                const std::wstring current = offSetterCurId
                    ? readManagedString(readAt<void *>(setter, offSetterCurId))
                    : std::wstring();
                if (current.empty())
                    continue;
                if (!ids.empty())
                    ids += L",";
                ids += current;
                if (++shown >= 12)
                    break;
            }
            introSkipLog((L"ESP: HUD action icon ids=" + ids).c_str());
        }
        std::wstring targets[3];
        int targetCount = 0;
        if (skillId > 0)
            targets[targetCount++] = std::to_wstring(skillId);
        if (skillLocalId > 0 && skillLocalId != skillId)
            targets[targetCount++] = std::to_wstring(skillLocalId);
        if (skillKey > 0 && skillKey != skillId)
            targets[targetCount++] = std::to_wstring(skillKey);
        if (targetCount == 0)
            return false;
        for (void *buttonIcon : actionButtonIcons)
        {
            if (!buttonIcon)
                continue;
            void *setter = readAt<void *>(buttonIcon, offActionButtonIconIcon);
            if (!setter)
                continue;
            if (offSetterOnDestroyCalled && readAt<uint8_t>(setter, offSetterOnDestroyCalled) != 0)
                continue;
            if (offSetterIsLoading && readAt<uint8_t>(setter, offSetterIsLoading) != 0)
                continue;
            void *rawImage = readAt<void *>(setter, offSetterRawImage);
            if (!rawImage)
                continue;
            const std::wstring current = offSetterCurId
                ? readManagedString(readAt<void *>(setter, offSetterCurId))
                : std::wstring();
            if (current.empty())
                continue;
            bool match = false;
            for (int i = 0; i < targetCount; ++i)
                if (current == targets[i])
                {
                    match = true;
                    break;
                }
            if (!match)
                continue;
            const std::wstring expectedPath=iconResourcePath(setter,current);
            const std::wstring appliedPath=offSetterAppliedPath ?
                readManagedString(readAt<void *>(setter,offSetterAppliedPath),4096) : std::wstring();
            if (!esp_icon_cache::imageApplied(false,current,current,expectedPath,appliedPath)) continue;
            if (!isActionButtonActive(buttonIcon))
                continue;
            if (extractRawImageIcon(rawImage, texture, u0, v0, u1, v1,false,snapshotKey))
            {
                introSkipLog((L"ESP: HUD icon matched " +
                              (skillId > 0 ? std::to_wstring(skillId)
                                           : std::to_wstring(skillKey))).c_str());
                return true;
            }
            static DWORD lastHudFailLog = 0;
            const DWORD failNow = GetTickCount();
            if (failNow - lastHudFailLog > 3000)
            {
                lastHudFailLog = failNow;
                introSkipLog((L"ESP: HUD icon matched but texture extraction failed id=" +
                              current).c_str());
            }
        }
        return false;
    }

    void scanActorAvatars()
    {
        const DWORD now = GetTickCount();
        if (lastActorAvatarScanTick && now - lastActorAvatarScanTick < 1000)
            return;
        lastActorAvatarScanTick = now;
        actorPortraitIds.clear();
        rolePortraitImages.clear();
        std::vector<void *> components;
        if (actorInfoIconNameClass && offActorInfoIconNameActor && offActorInfoIconNameIconId)
        {
            collectObjectsOfType(actorInfoIconNameClass, components, 128);
            for (void *component : components)
            {
                if (!component || !isActionButtonActive(component))
                    continue;
                void *actor = readAt<void *>(component, offActorInfoIconNameActor);
                std::wstring id = readManagedString(readAt<void *>(component, offActorInfoIconNameIconId));
                if (actor && !id.empty())
                    actorPortraitIds[actor] = std::move(id);
            }
        }

        if (!dynamicRawSetterClass || !offSetterRawImage || !offSetterPathKey || !offSetterCurId)
            return;
        components.clear();
        collectObjectsOfType(dynamicRawSetterClass, components, 2048);
        for (void *setter : components)
        {
            if (!setter ||
                (offSetterOnDestroyCalled && readAt<uint8_t>(setter, offSetterOnDestroyCalled)) ||
                (offSetterInit && !readAt<uint8_t>(setter, offSetterInit)) ||
                (offSetterIsLoading && readAt<uint8_t>(setter, offSetterIsLoading)))
                continue;
            const std::wstring path = readManagedString(readAt<void *>(setter, offSetterPathKey));
            int priority = path == L"ActorHeadBattle" ? 40 :
                           path == L"ActorHeadM_V2" ? 30 :
                           path == L"ActorHeadM" ? 20 :
                           path == L"ActorHeadL" ? 15 :
                           path == L"ActorHeadS" ? 10 :
                           path == L"ActorHeadXL" ? 5 : 0;
            if (!priority)
                continue;
            std::wstring id = readManagedString(readAt<void *>(setter, offSetterCurId));
            void *rawImage = readAt<void *>(setter, offSetterRawImage);
            if (id.empty() || !rawImage)
                continue;
            if (isActionButtonActive(setter))
                ++priority;
            auto existing = rolePortraitImages.find(id);
            if (existing == rolePortraitImages.end() || existing->second.second < priority)
                rolePortraitImages[id] = { rawImage, priority };
        }
    }

    bool getActorAvatarTexture(void *actor, ImTextureID &texture,
                               float &u0, float &v0, float &u1, float &v1)
    {
        void *display = getDisplayActor(actor);
        if (!display)
            return false;
        scanActorAvatars();


        auto actorId = actorPortraitIds.find(display);
        std::wstring resourceId = actorId != actorPortraitIds.end()
            ? actorId->second : readManagedString(invokeObject(vActorGetResourceId, display));
        auto portrait = rolePortraitImages.find(resourceId);
        if (portrait == rolePortraitImages.end() && actorId != actorPortraitIds.end())
        {
            resourceId = readManagedString(invokeObject(vActorGetResourceId, display));
            portrait = rolePortraitImages.find(resourceId);
        }
        if (portrait == rolePortraitImages.end())
        {
            static DWORD lastMissingLog = 0;
            const DWORD now = GetTickCount();
            if (now - lastMissingLog > 5000)
            {
                lastMissingLog = now;
                introSkipLog((L"ESP: role portrait unavailable id=" + resourceId +
                              L" loaded_heads=" + std::to_wstring(rolePortraitImages.size())).c_str());
            }
            return false;
        }
        void *rawImage = portrait->second.first;
        const DWORD now = GetTickCount();
        auto cached = actorAvatarTextureCache.find(rawImage);
        if (cached != actorAvatarTextureCache.end() && cached->second.texture &&
            cached->second.resourceId == resourceId && now - cached->second.lastCheckTick < 100)
        {
            texture = cached->second.texture;
            u0 = cached->second.u0;
            v0 = cached->second.v0;
            u1 = cached->second.u1;
            v1 = cached->second.v1;
            return true;
        }
        void *nativeTexture = nullptr;
        RectF currentRect;
        if (!readRawImageState(rawImage, nativeTexture, currentRect) || !nativeTexture)
            return false;
        if (cached != actorAvatarTextureCache.end() && cached->second.texture &&
            cached->second.nativeTexture == nativeTexture &&
            std::fabs(cached->second.rect.x - currentRect.x) < 0.0001f &&
            std::fabs(cached->second.rect.y - currentRect.y) < 0.0001f &&
            std::fabs(cached->second.rect.width - currentRect.width) < 0.0001f &&
            std::fabs(cached->second.rect.height - currentRect.height) < 0.0001f)
        {
            cached->second.resourceId = resourceId;
            cached->second.lastCheckTick = now;
            texture = cached->second.texture;
            u0 = cached->second.u0;
            v0 = cached->second.v0;
            u1 = cached->second.u1;
            v1 = cached->second.v1;
            return true;
        }
        if (!extractRawImageIcon(rawImage, texture, u0, v0, u1, v1, true))
            return false;
        AvatarTextureCacheEntry entry;
        entry.texture = texture;
        entry.u0 = u0;
        entry.v0 = v0;
        entry.u1 = u1;
        entry.v1 = v1;
        entry.nativeTexture = nativeTexture;
        entry.resourceId = resourceId;
        entry.rect = currentRect;
        entry.lastCheckTick = now;
        actorAvatarTextureCache[rawImage] = std::move(entry);
        introSkipLog((L"ESP: role portrait loaded id=" + resourceId).c_str());
        return true;
    }

    void restoreIconLoader()
    {
        if (iconLoaderPackToAtlasSaved && iconLoaderSetter && offSetterPackToAtlas)
        {
            *reinterpret_cast<uint8_t *>(static_cast<char *>(iconLoaderSetter) +
                                         offSetterPackToAtlas) = iconLoaderSavedPackToAtlas;
            iconLoaderPackToAtlasSaved = false;
        }
        if (!iconLoaderSetter)
        {
            iconLoaderBusy = false;
            return;
        }
        if (iconLoaderOriginalId.empty())
        {
            if (setDefaultImageMethod)
            {
                void *exc = nullptr;
                runtimeInvoke(setDefaultImageMethod, iconLoaderSetter, nullptr, &exc);
            }
            iconLoaderBusy = false;
            iconLoaderRestoring = false;
            return;
        }
        if (!setDynamicImageStringMethod || !stringNew)
        {
            iconLoaderBusy = false;
            iconLoaderRestoring = false;
            return;
        }
        std::string original = utf8FromWide(iconLoaderOriginalId);
        void *managed = stringNew(original.c_str());
        if (!managed)
        {
            iconLoaderBusy = false;
            iconLoaderRestoring = false;
            return;
        }
        uint8_t autoLoad = 1;



        void *args[5] = { managed, &autoLoad, nullptr, nullptr, nullptr };
        void *exc = nullptr;
        runtimeInvoke(setDynamicImageStringMethod, iconLoaderSetter, args, &exc);
        if (exc)
        {
            iconLoaderBusy = false;
            iconLoaderRestoring = false;
            return;
        }
        iconLoaderRestoring = true;
        iconLoaderStart = GetTickCount();
        iconLoaderTarget = iconLoaderOriginalId;
        iconLoaderTargetPath=iconResourcePath(iconLoaderSetter,iconLoaderTarget);
    }

    void processDynamicIconLoader()
    {
        if (!iconLoaderBusy || !iconLoaderSetter)
            return;
        const bool destroyed = offSetterOnDestroyCalled &&
                               readAt<uint8_t>(iconLoaderSetter, offSetterOnDestroyCalled) != 0;
        const bool initialized = !offSetterInit ||
                                 readAt<uint8_t>(iconLoaderSetter, offSetterInit) != 0;
        if (destroyed || !initialized)
        {
            iconLoaderBusy = false;
            iconLoaderRestoring = false;
            iconLoaderSetter = nullptr;
            iconLoaderRawImage = nullptr;
            return;
        }
        const DWORD now = GetTickCount();
        if (iconLoaderRestoring && now - iconLoaderStart > 3000)
        {
            iconLoaderBusy = false;
            iconLoaderRestoring = false;
            return;
        }
        if (!iconLoaderRestoring && now - iconLoaderStart > 4000)
        {
            restoreIconLoader();
            return;
        }
        bool loading = false;
        if (offSetterIsLoading)
            loading = readAt<uint8_t>(iconLoaderSetter, offSetterIsLoading) != 0;
        std::wstring current;
        if (offSetterCurId)
            current = readManagedString(readAt<void *>(iconLoaderSetter, offSetterCurId));
        if (loading)
            return;
        if (iconLoaderRestoring)
        {
            const std::wstring applied=offSetterAppliedPath ?
                readManagedString(readAt<void *>(iconLoaderSetter,offSetterAppliedPath),4096) : std::wstring();
            if (esp_icon_cache::imageApplied(loading,iconLoaderTarget,current,iconLoaderTargetPath,applied))
            {
                iconLoaderBusy = false;
                iconLoaderRestoring = false;
            }
            return;
        }
        if (offSetterCurId && !iconLoaderTarget.empty() && current != iconLoaderTarget)
        {
            static DWORD lastMismatchLog = 0;
            const DWORD mismatchNow = GetTickCount();
            if (!lastMismatchLog || mismatchNow - lastMismatchLog > 2000)
            {
                lastMismatchLog = mismatchNow;
                introSkipLog((L"ESP: icon id mismatch target=" + iconLoaderTarget +
                              L" current=" + current).c_str());
            }
            return;
        }

        const std::wstring appliedPath=offSetterAppliedPath ?
            readManagedString(readAt<void *>(iconLoaderSetter,offSetterAppliedPath),4096) : std::wstring();
        if (!esp_icon_cache::imageApplied(loading,iconLoaderTarget,current,iconLoaderTargetPath,appliedPath)) return;

        ImTextureID texture = 0;
        float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
        bool extracted = extractRawImageIcon(iconLoaderRawImage, texture, u0, v0, u1, v1,false,iconLoaderSkillId);
        introSkipLog((L"ESP: icon load " + std::to_wstring(iconLoaderSkillId) +
                      (extracted ? L" extracted" : L" done without texture") +
                      (extracted ? (L" uv=" + std::to_wstring(u0) + L"," +
                                    std::to_wstring(v0) + L"," +
                                    std::to_wstring(u1) + L"," +
                                    std::to_wstring(v1))
                                 : std::wstring())+L" load_ms="+std::to_wstring(now-iconLoaderStart)).c_str());
        if (extracted && iconLoaderSkillId > 0)
        {
            SkillIconEntry &entry = skillIconCache[iconLoaderSkillId];
            entry.texture = texture;
            entry.u0 = u0;
            entry.v0 = v0;
            entry.u1 = u1;
            entry.v1 = v1;
            entry.attempted = true;
            entry.lastAttempt = now;
        }
        restoreIconLoader();
    }

    bool startDynamicIconLoad(int cacheKey, int requestId, int skillType)
    {
        if (iconLoaderBusy || cacheKey <= 0 || requestId <= 0)
            return false;
        iconLoaderSetter = nullptr;
        iconLoaderRawImage = nullptr;
        actionButtonIconsScanned = false;
        if (!chooseIconLoader(skillType) || !iconLoaderRawImage)
            return false;
        iconLoaderPackToAtlasSaved = false;
        if (offSetterPackToAtlas)
        {
            iconLoaderSavedPackToAtlas =
                readAt<uint8_t>(iconLoaderSetter, offSetterPackToAtlas);
            if (iconLoaderSavedPackToAtlas != 0)
            {
                *reinterpret_cast<uint8_t *>(static_cast<char *>(iconLoaderSetter) +
                                             offSetterPackToAtlas) = 0;
                iconLoaderPackToAtlasSaved = true;
            }
        }
        auto failStart = [&]() -> bool {
            if (iconLoaderPackToAtlasSaved && iconLoaderSetter)
            {
                *reinterpret_cast<uint8_t *>(static_cast<char *>(iconLoaderSetter) +
                                             offSetterPackToAtlas) =
                    iconLoaderSavedPackToAtlas;
                iconLoaderPackToAtlasSaved = false;
            }
            return false;
        };
        iconLoaderSkillId = cacheKey;
        iconLoaderRequestId = requestId;
        iconLoaderTarget = std::to_wstring(requestId);
        iconLoaderTargetPath=iconResourcePath(iconLoaderSetter,iconLoaderTarget);
        if (iconLoaderTargetPath.empty()) return failStart();
        iconLoaderOriginalId.clear();
        if (offSetterCurId)
            iconLoaderOriginalId = readManagedString(readAt<void *>(iconLoaderSetter, offSetterCurId));
        introSkipLog((L"ESP: icon request " + iconLoaderTarget +
                      L" cache=" + std::to_wstring(cacheKey) +
                      L" path=" + iconLoaderTargetPath +
                      L" original=" + iconLoaderOriginalId +
                      L" pack=" + std::to_wstring(
                          iconLoaderPackToAtlasSaved ? 1 : 0)).c_str());
        void *exc = nullptr;




        if (setDynamicImageStringMethod && stringNew)
        {
            const std::string idText = std::to_string(requestId);
            void *managed = stringNew(idText.c_str());
            if (!managed)
                return failStart();
            uint8_t autoLoad = 1;
            void *args[5] = { managed, &autoLoad, nullptr, nullptr, nullptr };
            runtimeInvoke(setDynamicImageStringMethod, iconLoaderSetter, args, &exc);
        }
        else if (setDynamicImageLongMethod)
        {
            int64_t id = requestId;
            uint8_t autoLoad = 1;
            void *args[4] = { &id, &autoLoad, nullptr, nullptr };
            runtimeInvoke(setDynamicImageLongMethod, iconLoaderSetter, args, &exc);
        }
        else
        {
            return failStart();
        }
        if (exc)
            return failStart();
        iconLoaderBusy = true;
        iconLoaderRestoring = false;
        iconLoaderStart = GetTickCount();
        return true;
    }

    bool getActorHp(void *actor, int64_t &cur, int64_t &max)
    {
        void *model = getActorModel(actor);
        if (!model || !getCurHpMethod || !getCurHpMaxMethod)
            return false;
        void *exc = nullptr;
        void *curResult = runtimeInvoke(getCurHpMethod, model, nullptr, &exc);
        if (exc || !curResult)
            return false;
        void *maxResult = runtimeInvoke(getCurHpMaxMethod, model, nullptr, &exc);
        if (exc || !maxResult)
            return false;
        int64_t *curValue = static_cast<int64_t *>(objectUnbox(curResult));
        int64_t *maxValue = static_cast<int64_t *>(objectUnbox(maxResult));
        if (!curValue || !maxValue)
            return false;
        cur = *curValue;
        max = *maxValue;
        return max > 0;
    }

    bool getActorMp(void *actor, int &cur, int &max)
    {
        void *model = getActorModel(actor);
        if (!model || !getCurMpMethod || !getCurMpMaxMethod)
            return false;
        void *exc = nullptr;
        void *curResult = runtimeInvoke(getCurMpMethod, model, nullptr, &exc);
        if (exc || !curResult)
            return false;
        void *maxResult = runtimeInvoke(getCurMpMaxMethod, model, nullptr, &exc);
        if (exc || !maxResult)
            return false;
        int *curValue = static_cast<int *>(objectUnbox(curResult));
        int *maxValue = static_cast<int *>(objectUnbox(maxResult));
        if (!curValue || !maxValue)
            return false;
        cur = *curValue;
        max = *maxValue;
        return max > 0;
    }

    int getEnduranceItemValue()
    {
        int value = 0;
        if (enduranceItemValueField)
            fieldStaticGetValue(enduranceItemValueField, &value);
        return value > 0 ? value : 100;
    }

    bool getActorEndurance(void *actor, int &cur, int &max)
    {
        void *model = getActorModel(actor);
        if (!model || !getCurEnduranceMethod || !getEnduranceMaxMethod)
            return false;
        void *exc = nullptr;
        void *curResult = runtimeInvoke(getCurEnduranceMethod, model, nullptr, &exc);
        if (exc || !curResult)
            return false;
        void *maxResult = runtimeInvoke(getEnduranceMaxMethod, model, nullptr, &exc);
        if (exc || !maxResult)
            return false;
        int *curValue = static_cast<int *>(objectUnbox(curResult));
        int *maxValue = static_cast<int *>(objectUnbox(maxResult));
        if (!curValue || !maxValue)
            return false;
        cur = *curValue;
        max = *maxValue;
        return max > 0;
    }

    bool isWindowActive(void *ctrl)
    {
        if (!ctrl)
            return false;
        if (offWindowOpened && readAt<uint8_t>(ctrl, offWindowOpened) == 0)
            return false;
        if (offWindowPureHidden && readAt<uint8_t>(ctrl, offWindowPureHidden) != 0)
            return false;
        if (offWindowHidden && readAt<uint8_t>(ctrl, offWindowHidden) != 0)
            return false;
        return true;
    }

    void *getUiWindowAssignableTo(void *baseClass)
    {
        if (!baseClass || !uiManagerInstanceField || !uiManagerWindowCollectionField || !windowCollectionListField)
            return nullptr;
        void *manager = readStaticPointer(uiManagerInstanceField);
        if (!manager)
            return nullptr;
        void *collection = readAt<void *>(manager, offUiManagerWindowCollection);
        if (!collection)
            return nullptr;
        void *list = readAt<void *>(collection, offWindowCollectionList);
        if (!list)
            return nullptr;
        int count = readAt<int>(list, 0x18);
        void *items = readAt<void *>(list, 0x10);
        if (!items || count <= 0 || count > 512)
            return nullptr;
        void *data = static_cast<char *>(items) + 0x20;
        for (int i = 0; i < count; ++i)
        {
            void *ctrl = readAt<void *>(data, static_cast<size_t>(i) * sizeof(void *));
            if (!ctrl || !isWindowActive(ctrl))
                continue;
            void *klass = readAt<void *>(ctrl, 0);
            if (isAssignableTo(klass, baseClass))
                return ctrl;
        }
        return nullptr;
    }

    bool skipLoginVideo(bool force = false)
    {
        if ((loginSkipInvoked && !force) || !uiCommonBgClass || !skipLoginMethod)
            return false;
        attachCurrentThread();
        void *bg = getUiCommonBg();
        if (!bg)
            return false;
        if (!loginBgLogged)
        {
            introSkipLog(L"UICommonBg found");
            loginBgLogged = true;
        }
        if (uiCommonBgBindField && !readAt<void *>(bg, offUiCommonBgBind))
        {
            if (!loginBindLogged)
            {
                introSkipLog(L"UICommonBg waiting for bind");
                loginBindLogged = true;
            }
            return false;
        }
        if (uiCommonBgCurrentVideoField && !readAt<void *>(bg, offUiCommonBgCurrentVideo))
        {
            if (!loginVideoLogged)
            {
                introSkipLog(L"UICommonBg waiting for video");
                loginVideoLogged = true;
            }
            return false;
        }
        void *exc = nullptr;
        runtimeInvoke(skipLoginMethod, bg, nullptr, &exc);
        if (exc)
        {
            if (!loginExceptionLogged)
            {
                introSkipLog(L"OnSkipClicked exception");
                loginExceptionLogged = true;
            }
            return false;
        }
        loginSkipInvoked = true;
        introSkipLog(L"OnSkipClicked invoked");
        return true;
    }

    bool skipActiveCg()
    {
        if (!timelineClass || (!skipCgMethod && !trySkipCgMethod))
            return false;
        attachCurrentThread();
        std::vector<void *> timelines;
        collectObjectsOfType(timelineClass, timelines, 16);
        void *method = skipCgMethod ? skipCgMethod : trySkipCgMethod;
        if (timelines.empty())
        {
            introSkipLog(L"CG skip: no playing UCRuntimeTimeline");
            return false;
        }
        bool invoked = false;
        for (void *timeline : timelines)
        {
            if (timelineIsPlayingField &&
                readAt<uint8_t>(timeline, offTimelineIsPlaying) == 0)
                continue;
            void *exc = nullptr;
            void *args[1] = { timeline };
            runtimeInvoke(method, nullptr, args, &exc);
            if (!exc)
                invoked = true;
        }
        if (invoked)
            introSkipLog(L"CGDirectorUtil.SkipCG invoked");
        else if (!timelines.empty())
            introSkipLog(L"CGDirectorUtil.SkipCG exception");
        return invoked;
    }

    bool skipStoryCg()
    {
        if (!storySkipCtrlClass || !storySkipMethod)
            return false;
        DWORD now = GetTickCount();
        if (lastStorySkipTick && now - lastStorySkipTick < 1500)
            return false;
        attachCurrentThread();
        void *ctrl = getUiWindowByClass(storySkipCtrlClass);
        if (!ctrl)
        {
            introSkipLog(L"CG skip: no active UIStorySkipCtrl");
            return false;
        }
        void *exc = nullptr;
        runtimeInvoke(storySkipMethod, ctrl, nullptr, &exc);
        if (exc)
        {
            introSkipLog(L"UIStorySkipCtrl.OnManualSkipClicked exception");
            return false;
        }
        lastStorySkipTick = now;
        introSkipLog(L"UIStorySkipCtrl.OnManualSkipClicked invoked");
        return true;
    }

    bool beginTutorialSkip()
    {
        if (tutorialSkipPending)
            return true;
        attachCurrentThread();
        int fightType = -1;
        if (abandonAiTutorialMethod && battleManagerInstanceField)
        {
            void *battleManager = readStaticPointer(battleManagerInstanceField);
            if (battleManager)
            {
                if (fightTypeMethod)
                {
                    void *typeExc = nullptr;
                    void *typeResult = runtimeInvoke(fightTypeMethod, battleManager, nullptr, &typeExc);
                    if (!typeExc && typeResult)
                    {
                        int *value = static_cast<int *>(objectUnbox(typeResult));
                        if (value)
                            fightType = *value;
                    }
                }
                introSkipLog((std::wstring(L"tutorial skip: fight_type=") +
                              std::to_wstring(fightType)).c_str());
                if (fightType != 17 && giveUpBattleMethod)
                {
                    void *giveExc = nullptr;
                    runtimeInvoke(giveUpBattleMethod, battleManager, nullptr, &giveExc);
                    if (!giveExc)
                    {
                        tutorialSkipPending = false;
                        introSkipLog(L"tutorial skip: OnGiveUpBattle invoked");
                        return false;
                    }
                    introSkipLog(L"tutorial skip: OnGiveUpBattle exception");
                }
                void *exc = nullptr;
                runtimeInvoke(abandonAiTutorialMethod, battleManager, nullptr, &exc);
                if (!exc)
                {
                    tutorialSkipPending = false;
                    introSkipLog(L"tutorial skip: AbandonAiTutorialAndExit invoked");
                    return false;
                }
                introSkipLog(L"tutorial skip: AbandonAiTutorialAndExit exception");
            }
        }
        if (!bggHardMaskClass || !requestSkipGuideMethod)
        {
            introSkipLog(L"tutorial skip API missing");
            return false;
        }
        void *ctrl = bggInstanceField ? readStaticPointer(bggInstanceField) : nullptr;
        if (!ctrl)
            ctrl = getUiWindowAssignableTo(bggHardMaskClass);
        if (!ctrl)
        {
            introSkipLog(L"tutorial skip: no active BGGHardMaskCtrl");
            return false;
        }
        void *exc = nullptr;
        runtimeInvoke(requestSkipGuideMethod, ctrl, nullptr, &exc);
        if (exc)
        {
            introSkipLog(L"tutorial skip: request exception");
            return false;
        }
        tutorialSkipPending = true;
        tutorialSkipTicks = 0;
        introSkipLog(L"tutorial skip: request sent");
        return true;
    }

    bool tickTutorialSkip()
    {
        if (!tutorialSkipPending)
            return true;
        ++tutorialSkipTicks;
        void *popup = getUiWindowAssignableTo(popupConfirmClass);
        if (popup)
        {
            void *klass = readAt<void *>(popup, 0);
            void *method = klass ? findMethodInChain(klass, "OnClickBtnRight", 0) : nullptr;
            if (method)
            {
                void *exc = nullptr;
                runtimeInvoke(method, popup, nullptr, &exc);
                if (!exc)
                {
                    tutorialSkipPending = false;
                    introSkipLog(L"tutorial skip: confirm clicked");
                    return true;
                }
            }
        }
        if (tutorialSkipTicks > 60)
        {
            tutorialSkipPending = false;
            introSkipLog(L"tutorial skip: confirm popup timeout");
            return true;
        }
        return false;
    }

    bool project(void *camera, float x, float y, float z, float &sx, float &sy)
    {
        V3 input{x, y, z};
        void *args[1] = { &input };
        void *exc = nullptr;
        void *result = runtimeInvoke(cameraWorldToViewport, camera, args, &exc);
        if (exc || !result)
            return false;
        V3 *value = static_cast<V3 *>(objectUnbox(result));
        if (!value || !std::isfinite(value->x) || !std::isfinite(value->y) || !std::isfinite(value->z))
            return false;
        if (value->z <= 0.0f)
            return false;
        sx = value->x;
        sy = 1.0f - value->y;
        return std::isfinite(sx) && std::isfinite(sy);
    }
};

static GameApi g_api;

static const int kBonePairs[][2] = {
    { 0, 7 }, { 7, 8 }, { 8, 9 }, { 9, 10 },
    { 8, 11 }, { 11, 13 }, { 13, 15 }, { 15, 17 },
    { 8, 12 }, { 12, 14 }, { 14, 16 }, { 16, 18 },
    { 0, 1 }, { 1, 3 }, { 3, 5 },
    { 0, 2 }, { 2, 4 }, { 4, 6 },
};

static const int kVisualBonePairs[][2] = {
    { 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 4 },
    { 2, 5 }, { 5, 6 }, { 6, 7 },
    { 2, 8 }, { 8, 9 }, { 9, 10 },
    { 0, 11 }, { 11, 12 }, { 12, 13 },
    { 0, 14 }, { 14, 15 }, { 15, 16 },
};

static float fixScalar(int64_t raw)
{
    return static_cast<float>(static_cast<double>(raw) / 4294967296.0);
}

static void collectSkeleton(EspFrame &frame, void *camera)
{
    g_api.flushCombatLogs(!menu::S.esp);
    const bool needAuto = menu::S.autoBackStep || menu::S.autoParry || menu::S.autoBlueTop || menu::S.autoInterruptGrab ||
        (menu::S.autoOffense && (menu::S.autoGrab || menu::S.autoCounter));
    if ((!menu::S.esp && !needAuto) || !camera)
    {
        g_autoDodgeSampleTick.store(0);
        g_autoDodgeRequest.store(0);
        g_api.dodgeMotion={};
        return;
    }
    auto logStatus = [](const std::wstring &text) {
        static DWORD lastLog = 0;
        DWORD now = GetTickCount();
        if (now - lastLog < 2000)
            return;
        lastLog = now;
        introSkipLog(text.c_str());
    };

    void *engine = g_api.readStaticPointer(g_api.engineCurrentField);
    if (!engine)
    {
        g_api.actorAttackHistory.clear();
        g_api.combatHistory.clear();
        g_api.clipAttackWindows.clear();
        g_api.clearSpawnPrototypes();
        g_api.escapeResult={};
        g_api.attackHistoryScene = nullptr;
        g_api.dodgeMotion={};
        g_autoDodgeSampleTick.store(0);
        g_autoDodgeRequest.store(0);
        logStatus(L"ESP: KFEngine.Current missing");
        return;
    }
    static float viewAspect = 9.0f / 16.0f;
    {
        static DWORD lastAspectTick = 0;
        const DWORD aspectNow = GetTickCount();
        if (!lastAspectTick || aspectNow - lastAspectTick > 1000)
        {
            lastAspectTick = aspectNow;
            HWND game = findGameWindow();
            RECT client = {};
            if (game && GetClientRect(game, &client) && client.right > client.left &&
                client.bottom > client.top)
                viewAspect = static_cast<float>(client.bottom - client.top) /
                             static_cast<float>(client.right - client.left);
        }
    }

    void *scene = nullptr;
    void *list = nullptr;
    if (g_api.sceneField && g_api.offSceneActorList)
    {
        scene = GameApi::readAt<void *>(engine, g_api.offEngineScene);
        if (scene)
            list = GameApi::readAt<void *>(scene, g_api.offSceneActorList);
    }
    int count = list ? GameApi::readAt<int>(list, 0x18) : 0;
    if (!list || count <= 0)
    {
        void *playerManager = GameApi::readAt<void *>(engine, g_api.offEnginePlayerManager);
        if (!playerManager)
            return;
        list = GameApi::readAt<void *>(playerManager, g_api.offPlayerList);
        if (!list)
            list = GameApi::readAt<void *>(playerManager, g_api.offPlayerRealList);
        count = list ? GameApi::readAt<int>(list, 0x18) : 0;
    }
    if (!list)
    {
        logStatus(L"ESP: actor list missing");
        return;
    }

    if (count <= 0 || count > 512)
    {
        logStatus(L"ESP: actor list empty");
        return;
    }
    void *items = GameApi::readAt<void *>(list, 0x10);
    if (!items)
        return;
    void *data = static_cast<char *>(items) + 0x20;
    if (g_api.attackHistoryScene != scene)
    {
        g_api.actorAttackHistory.clear();
        g_api.combatHistory.clear();
        g_api.clipAttackWindows.clear();
        g_api.clearSpawnPrototypes();
        g_api.escapeResult={};
        g_api.intersectionFailed=false;
        g_api.attackHistoryScene = scene;
        g_api.dodgeMotion={};
        g_autoDodgeSampleTick.store(0);
        g_autoDodgeRequest.store(0);
    }
    for (auto it = g_api.actorAttackHistory.begin(); it != g_api.actorAttackHistory.end();)
    {
        bool present = false;
        for (int i = 0; i < count && !present; ++i)
            present = GameApi::readAt<void *>(data, static_cast<size_t>(i) * sizeof(void *)) == it->first;
        if (!present)
            it = g_api.actorAttackHistory.erase(it);
        else
            ++it;
    }
    void *localPlayer = g_api.getLocalPlayer(engine, data, count);
    if (!localPlayer)
    {
        g_api.dodgeMotion={};
        g_autoDodgeSampleTick.store(0);
        g_autoDodgeRequest.store(0);
        logStatus(L"ESP: local control actor unresolved; waiting for player identity");
        return;
    }
    void *localModel = g_api.getActorModel(localPlayer);
    const int localInstance = g_api.offActorModelInstanceId && localModel
        ? GameApi::readAt<int>(localModel, g_api.offActorModelInstanceId) : -1;
    const int localGroup = g_api.getGroup(localPlayer);
    V3 localPos{};
    const bool localPosOk = g_api.getActorWorldPosition(localPlayer, localPos);
    for (auto it=g_api.combatHistory.begin();it!=g_api.combatHistory.end();)
    {
        bool present=false;
        for (int i=0;i<count && !present;++i)
            present=GameApi::readAt<void *>(data,static_cast<size_t>(i)*sizeof(void *))==it->first;
        if (!present) it=g_api.combatHistory.erase(it); else ++it;
    }
    std::vector<CombatSample> combatSamples;
    combatSamples.reserve(32);
    struct SkillObjectSource { void *actor; CombatSource source; };
    std::vector<SkillObjectSource> skillObjects;
    bool combatComplete=true;
    const bool needCombat=menu::S.espHitboxes || menu::S.espEscape || menu::S.espAttackPhase || needAuto;
    if (needCombat)
    {
        for (int i=0;i<count;++i)
        {
            void *actor=GameApi::readAt<void *>(data,static_cast<size_t>(i)*sizeof(void *));
            if (!actor || actor==localPlayer) continue;
            void *model=g_api.getActorModel(actor);
            if (!model || model==localModel || (localInstance>=0 && g_api.offActorModelInstanceId &&
                GameApi::readAt<int>(model,g_api.offActorModelInstanceId)==localInstance)) continue;
            const int subtype=g_api.offActorModelSubType ? GameApi::readAt<int>(model,g_api.offActorModelSubType) : 101;
            const bool character=subtype==101 || subtype==102 || subtype==201 || subtype==202;
            if (!character)
            {
                if (!needAuto || localGroup<0) continue;
                const auto &f=g_api.combatFields;
                const auto source=g_api.readCombatSource(actor);
                int group=g_api.getGroup(source.teamActor);
                if (group<0) group=g_api.getGroup(source.caster);
                if (group<0) group=g_api.getGroup(actor);
                if (source.caster!=localPlayer && source.teamActor!=localPlayer && group>=0 && group!=localGroup &&
                    (!f.actorActive || GameApi::readAt<uint8_t>(actor,f.actorActive)))
                    skillObjects.push_back({actor,source});
                continue;
            }
            const int group=g_api.getGroup(actor);
            if (localGroup>=0 && group>=0 && group==localGroup) continue;
            V3 position;
            if (combatSamples.size()<8 && g_api.getActorWorldPosition(actor,position))
                combatSamples.push_back(g_api.sampleCombat(actor,localPlayer,position));
            else combatComplete=false;
        }
        for (const auto &object : skillObjects)
        {
            V3 position;
            if (combatSamples.size()>=32) { combatComplete=false; break; }
            if (!g_api.getActorWorldPosition(object.actor,position)) continue;
            CombatSample sample=g_api.sampleCombat(object.actor,localPlayer,position,
                object.source.caster,object.source.teamActor);
            if (sample.actorSubtype==103 || sample.activeNow || sample.predictionComplete ||
                !g_api.readClipAttackWindows(sample.clip).windows.empty())
                combatSamples.push_back(std::move(sample));
        }
    }
    for (const auto &sample : combatSamples) g_api.rememberSpawnPrototype(sample,combatSamples,localPlayer);

    g_api.updateAutoDodge(localPlayer,combatSamples);
    DispatchAutoInput(L"prediction_sample");
    int boneActors = 0;
    int visualActors = 0;
    int drawn = 0;
    int groupSkipped = 0;
    int nonCharacterSkipped = 0;
    int hasBonesTrue = 0;
    int bonesMissing = 0;
    int segmentCount = 0;
    int boxCount = 0;
    int barCount = 0;
    int textCount = 0;
    int rigStages[7] = {};
    float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
    struct BonePoint { float x, y; bool ok; };

    auto addSegment = [&](float x1, float y1, float x2, float y2) {
        frame.segments.push_back({ x1, y1, x2, y2 });
        minX = std::min({ minX, x1, x2 });
        minY = std::min({ minY, y1, y2 });
        maxX = std::max({ maxX, x1, x2 });
        maxY = std::max({ maxY, y1, y2 });
        ++segmentCount;
    };

    auto addBonePairs = [&](const BonePoint *points, const int (*pairs)[2], int pairCount) {
        bool any = false;
        for (int p = 0; p < pairCount; ++p)
        {
            const BonePoint &a = points[pairs[p][0]];
            const BonePoint &b = points[pairs[p][1]];
            if (a.ok && b.ok)
            {
                addSegment(a.x, a.y, b.x, b.y);
                any = true;
            }
        }
        return any;
    };

    auto projectPoint = [&](float x, float y, float z, BonePoint &point) {
        point.ok = g_api.project(camera, x, y, z, point.x, point.y);
        if (point.ok && (point.x < -0.25f || point.x > 1.25f ||
                         point.y < -0.25f || point.y > 1.25f))
            point.ok = false;
        return point.ok;
    };

    auto sampleVisualSkeleton = [&](void *actor, BonePoint *points) {
        if (!g_api.offActorDisplayBridge || !g_api.offVModelRigCurrentItem ||
            (!g_api.offVActorModelRig && (!g_api.offVActorAnimatorComp || !g_api.offVAnimatorModelRig)) ||
            !g_api.gameObjectGetTransform ||
            !g_api.transformGetPosition)
            return 0;
        int stage = 0;
        void *rigItem = g_api.getDisplayRigItem(actor, &stage);
        if (stage >= 0 && stage < 7)
            ++rigStages[stage];
        if (!rigItem)
            return 0;
        int validNodes = 0;
        for (int b = 0; b < 17; ++b)
        {
            if (!g_api.rigBoneOffsets[b])
                continue;
            void *node = GameApi::readAt<void *>(rigItem, g_api.rigBoneOffsets[b]);
            V3 world{};
            if (!g_api.getNodeWorldPosition(node, world))
                continue;
            projectPoint(world.x, world.y, world.z, points[b]);
            if (points[b].ok)
                ++validNodes;
        }
        return validNodes;
    };

    auto sampleLogicSkeleton = [&](void *actor, BonePoint *points) {
        if (g_api.offActorHasBones)
        {
            bool hasBones = GameApi::readAt<uint8_t>(actor, g_api.offActorHasBones) != 0;
            if (hasBones)
                ++hasBonesTrue;
        }
        void *bones = GameApi::readAt<void *>(actor, g_api.offActorBones);
        if (!bones)
        {
            ++bonesMissing;
            return 0;
        }
        int boneCount = GameApi::readAt<int>(bones, 0x18);
        if (boneCount < 19)
        {
            ++bonesMissing;
            return 0;
        }
        ++boneActors;
        const char *boneData = static_cast<const char *>(bones) + 0x20;
        int validNodes = 0;
        for (int b = 0; b < 19; ++b)
        {
            FVector3 v = GameApi::readAt<FVector3>(boneData, static_cast<size_t>(b) * sizeof(FVector3));
            projectPoint(fixScalar(v.x), fixScalar(v.y), fixScalar(v.z), points[b]);
            if (points[b].ok)
                ++validNodes;
        }
        return validNodes;
    };

    for (int i = 0; i < count; ++i)
    {
        void *actor = GameApi::readAt<void *>(data, static_cast<size_t>(i) * sizeof(void *));
        if (!actor || actor == localPlayer)
            continue;
        void *model = g_api.getActorModel(actor);
        if (model && (model == localModel || (localInstance >= 0 && g_api.offActorModelInstanceId &&
            GameApi::readAt<int>(model, g_api.offActorModelInstanceId) == localInstance)))
            continue;

        if (g_api.offActorModelSubType)
        {
            if (!model)
            {
                ++nonCharacterSkipped;
                continue;
            }

            switch (GameApi::readAt<int>(model, g_api.offActorModelSubType))
            {
            case 101:
            case 102:
            case 201:
            case 202:
                break;
            default:
                ++nonCharacterSkipped;
                continue;
            }
        }

        if (localGroup >= 0)
        {
            int group = g_api.getGroup(actor);
            if (group >= 0 && group == localGroup)
            {
                ++groupSkipped;
                continue;
            }
        }

        int combatIndex=-1;
        for (size_t index=0;index<combatSamples.size();++index)
            if (combatSamples[index].actor==actor) { combatIndex=static_cast<int>(index); break; }



        V3 actorRootPos{};
        float actorRootHeight = g_api.getVActorHeight(actor);
        float rootBoxL = 0.0f, rootBoxR = 0.0f, rootBoxT = 0.0f, rootBoxB = 0.0f;
        bool haveRootBox = false;
        void *displayActor = g_api.getDisplayActor(actor);
        void *displayObject = displayActor
            ? g_api.invokeObject(g_api.componentGetGameObjectMethod, displayActor) : nullptr;
        if (actorRootHeight > 0.2f && actorRootHeight < 6.0f &&
            g_api.getNodeWorldPosition(displayObject, actorRootPos))
        {
            V3 topPos = actorRootPos;
            topPos.y += actorRootHeight;
            BonePoint bottomPoint{};
            BonePoint topPoint{};
            const bool bottomOk = projectPoint(actorRootPos.x, actorRootPos.y, actorRootPos.z,
                                               bottomPoint);
            const bool topOk = projectPoint(topPos.x, topPos.y, topPos.z, topPoint);
            if (!bottomOk && !topOk)
                continue;
            if (bottomOk && topOk)
            {
                float screenHeight = std::fabs(bottomPoint.y - topPoint.y);
                if (screenHeight > 0.01f)
                {
                    float centerX = (bottomPoint.x + topPoint.x) * 0.5f;
                    float width = screenHeight * 0.62f * viewAspect;
                    rootBoxL = centerX - width * 0.5f;
                    rootBoxR = centerX + width * 0.5f;
                    rootBoxT = std::min(bottomPoint.y, topPoint.y) - screenHeight * 0.03f;
                    rootBoxB = std::max(bottomPoint.y, topPoint.y) + screenHeight * 0.03f;
                    haveRootBox = true;
                    if (rootBoxR < -0.08f || rootBoxL > 1.08f ||
                        rootBoxB < -0.08f || rootBoxT > 1.08f)
                        continue;
                }
            }
        }

        BonePoint points[19] = {};
        int validNodes = sampleVisualSkeleton(actor, points);
        bool visual = validNodes >= 3;
        if (visual)
            ++visualActors;
        else
        {
            for (BonePoint &point : points)
                point = {};
            validNodes = sampleLogicSkeleton(actor, points);
        }


        const bool hasPoints = validNodes >= 2;

        const int (*pairs)[2] = visual ? kVisualBonePairs : kBonePairs;
        const int pairCount = static_cast<int>(visual
            ? sizeof(kVisualBonePairs) / sizeof(kVisualBonePairs[0])
            : sizeof(kBonePairs) / sizeof(kBonePairs[0]));
        const int pointCount = visual ? 17 : 19;

        bool hasSegment = false;
        if (menu::S.espBones && hasPoints)
            hasSegment = addBonePairs(points, pairs, pairCount);
        if (hasSegment)
            ++drawn;

        float actorMinX = 1e9f, actorMinY = 1e9f, actorMaxX = -1e9f, actorMaxY = -1e9f;
        if (hasPoints)
        {
            for (int p = 0; p < pointCount; ++p)
            {
                if (!points[p].ok)
                    continue;
                actorMinX = std::min(actorMinX, points[p].x);
                actorMinY = std::min(actorMinY, points[p].y);
                actorMaxX = std::max(actorMaxX, points[p].x);
                actorMaxY = std::max(actorMaxY, points[p].y);
            }
        }
        float boxL = 0.0f, boxR = 0.0f, boxT = 0.0f, boxB = 0.0f;
        bool haveBox = false;
        if (hasPoints && actorMinX <= actorMaxX && actorMinY <= actorMaxY)
        {
            float boxWidth = actorMaxX - actorMinX;
            float boxHeight = actorMaxY - actorMinY;
            boxL = actorMinX - std::max(0.008f, boxWidth * 0.12f);
            boxR = actorMaxX + std::max(0.008f, boxWidth * 0.12f);
            boxT = actorMinY - std::max(0.012f, boxHeight * 0.08f);
            boxB = actorMaxY + std::max(0.012f, boxHeight * 0.08f);
            haveBox = true;
            if (visual)
            {
                const int topIdx[4] = { 4, 3, 2, 0 };
                const int footIdx[2] = { 13, 16 };
                float top = 1e9f, bottom = -1e9f;
                float bodyMinX = 1e9f, bodyMaxX = -1e9f;
                for (int idx : topIdx)
                {
                    if (!points[idx].ok)
                        continue;
                    top = std::min(top, points[idx].y);
                    bodyMinX = std::min(bodyMinX, points[idx].x);
                    bodyMaxX = std::max(bodyMaxX, points[idx].x);
                }
                for (int idx : footIdx)
                {
                    if (!points[idx].ok)
                        continue;
                    bottom = std::max(bottom, points[idx].y);
                    bodyMinX = std::min(bodyMinX, points[idx].x);
                    bodyMaxX = std::max(bodyMaxX, points[idx].x);
                }
                if (top < 1e8f && bottom > -1e8f && bottom > top && bodyMaxX >= bodyMinX)
                {
                    float h = bottom - top;
                    float centerX = (bodyMinX + bodyMaxX) * 0.5f;
                    float width = std::max(h * 0.56f * viewAspect, (bodyMaxX - bodyMinX) * 1.15f);
                    float widthPad = std::max(0.008f, width * 0.10f);
                    float heightPad = std::max(0.010f, h * 0.08f);
                    boxL = centerX - width * 0.5f - widthPad;
                    boxR = centerX + width * 0.5f + widthPad;
                    boxT = top - heightPad;
                    boxB = bottom + heightPad;
                }
            }
        }
        if (!haveBox && haveRootBox)
        {
            boxL = rootBoxL;
            boxR = rootBoxR;
            boxT = rootBoxT;
            boxB = rootBoxB;
            haveBox = true;
        }
        if (!haveBox || boxR < 0.0f || boxL > 1.0f || boxB < 0.0f || boxT > 1.0f)
            continue;
        auto colorByte = [](float value) {
            if (!(value >= 0.0f)) return 0;
            if (value > 1.0f) value = 1.0f;
            return static_cast<int>(value * 255.0f + 0.5f);
        };
        COLORREF boneColor = RGB(colorByte(menu::S.espBoneCol[0]),
                                 colorByte(menu::S.espBoneCol[1]),
                                 colorByte(menu::S.espBoneCol[2]));
        if (menu::S.espBox)
        {
            frame.boxes.push_back({ boxL, boxT, boxR, boxB, boneColor });
            ++boxCount;
        }

        const float skillTileSize = 0.030f;
        const float cardW = 6.5f * skillTileSize * viewAspect;
        const float boxCenterX = (boxL + boxR) * 0.5f;
        float cardX = std::clamp(boxCenterX - cardW * 0.5f, 0.003f,
                                 std::max(0.003f, 0.997f - cardW));
        const float cardCenterX = cardX + cardW * 0.5f;
        float skillBottom = boxT - 0.006f;
        float skillTop = menu::S.espSkills ? skillBottom - skillTileSize : skillBottom;
        float headerGap = 0.004f;
        float headerBottom = skillTop - headerGap;
        float avatarH = skillTileSize * 1.16f;
        float cardTop = headerBottom - avatarH;
        float avatarW = avatarH * viewAspect;
        float rightX = cardX + avatarW + 0.0035f;
        float rightW = std::max(0.008f, cardX + cardW - rightX);
        float barH = 0.0036f;
        float barGap = 0.0011f;
        float barTop = cardTop + 0.0185f;

        frame.panels.push_back({ cardX, cardTop, cardX + cardW, headerBottom });

        std::wstring displayName = g_api.getActorDisplayName(actor);
        if (displayName.size() >= 2 && displayName.front() == L'[' && displayName.back() == L']')
            displayName = displayName.substr(1, displayName.size() - 2);
        std::wstring title = L"[" + g_api.getActorControlLabel(actor) + L"]";
        if (!displayName.empty())
            title += L"[" + displayName + L"]";
        std::wstring idText = g_api.getActorIdText(actor);
        if (!idText.empty())
            title += L"ID:" + idText;
        if (title.empty())
            title = L"ID:?";
        frame.texts.push_back({ rightX, cardTop + 0.0015f, title, RGB(238, 240, 248), 0, 0.78f });
        ++textCount;

        AvatarItem avatar;
        avatar.x = cardX;
        avatar.y = cardTop;
        avatar.size = avatarH;
        avatar.label = displayName.empty() ? L"?" : std::wstring(1, displayName[0]);
        float avatarU0 = 0.0f, avatarV0 = 0.0f, avatarU1 = 1.0f, avatarV1 = 1.0f;
        if (g_api.getActorAvatarTexture(actor, avatar.texture,
                                       avatarU0, avatarV0, avatarU1, avatarV1))
        {
            avatar.u0 = avatarU0;
            avatar.v0 = avatarV0;
            avatar.u1 = avatarU1;
            avatar.v1 = avatarV1;
        }
        frame.avatars.push_back(std::move(avatar));

        std::vector<SkillInfo> actorSkills;
        if (menu::S.espShift || menu::S.espSkills || menu::S.espAttack)
            actorSkills = g_api.getActorSkillInfos(actor, -1, 128,menu::S.espSkills);
        AttackSnapshot attack;
        if (menu::S.espAttack || menu::S.espSkills)
        {
            attack = combatIndex>=0 ? combatSamples[combatIndex].attack : g_api.getActorAttackSnapshot(actor, localPlayer);
            g_api.attachSkillAttackData(actor, actorSkills, attack);
        }
        if (menu::S.espAttackPhase && combatIndex>=0)
        {
            const CombatSample &combat=combatSamples[combatIndex];
            if (combat.phase!=AttackPhase::Idle)
            {
                const std::wstring label=std::wstring(GameApi::combatPhaseName(combat.phase))+
                    (combat.inferred ? L"（推断）" : L"")+L" 已持续 "+
                    std::to_wstring(GetTickCount64()-combat.phaseSince)+L"ms";
                frame.texts.push_back({cardX,cardTop-.057f,label,
                    combat.phase==AttackPhase::Active ? RGB(255,100,55) : RGB(130,180,235),0,.78f});
                ++textCount;
            }
        }

        if (menu::S.espDistance && localPosOk)
        {
            V3 pos{};
            if (g_api.getActorWorldPosition(actor, pos))
            {
                float dx = pos.x - localPos.x;
                float dy = pos.y - localPos.y;
                float dz = pos.z - localPos.z;
                float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                frame.texts.push_back({ cardX + cardW, cardTop + 0.0015f,
                                    std::to_wstring(static_cast<int>(dist + 0.5f)) + L"m",
                                    RGB(245, 205, 70), 1, 0.78f });
                ++textCount;
            }
        }
        if (menu::S.espState)
        {
            std::wstring action = g_api.getActorActionName(actor);
            if (action.empty())
                action = L"空闲";
            frame.texts.push_back({ cardX, cardTop - 0.019f, L"状态 " + action,
                                RGB(255, 190, 80), 0, 0.78f });
            ++textCount;
        }
        if (menu::S.espAttack && attack.valid)
        {
            std::wstring skill = attack.skillName;
            if (skill.empty())
                skill = attack.actionName;
            if (skill.empty())
                skill = L"未知";
            const bool attacking = attack.hitTesting || attack.activeColliderCount > 0;
            std::wstring line = (attacking ? L"攻击 " : L"最近攻击 ") + skill;
            if (attack.skillIndex > 0)
                line += L" 序" + std::to_wstring(attack.skillIndex);
            if (attack.attackId != 0)
                line += L" #" + std::to_wstring(attack.attackId);
            if (attack.hitTesting)
                line += L" [判定中]";
            if (attack.aimsLocal)
                line += L" 判定你";
            if (attack.hurtLocal)
                line += L" 命中记录";
            const float range = attack.activeColliderCount > 0 && attack.activeRange >= 0.0f
                ? attack.activeRange : attack.configRange;
            if (range > 0.0f)
            {
                line += L" 范围约" + std::to_wstring(static_cast<int>(range + 0.5f));
                if (attack.activeColliderCount == 0 || attack.activeRange < 0.0f)
                    line += L"(配置)";
            }
            const COLORREF attackColor = (attack.aimsLocal || attack.hurtLocal)
                ? RGB(255, 72, 72)
                : (attack.hitTesting ? RGB(255, 176, 64) : RGB(196, 202, 214));
            frame.texts.push_back({ cardX, cardTop - 0.038f, line, attackColor, 0, 0.78f });
            ++textCount;

            static DWORD lastAttackLog = 0;
            const DWORD now = GetTickCount();
            if ((attack.hitTesting || attack.aimsLocal) && now - lastAttackLog > 1000)
            {
                lastAttackLog = now;
                introSkipLog((L"ESP attack actor=" + displayName +
                              L" skill=" + skill +
                              L" id=" + std::to_wstring(attack.attackId) +
                              L" skill_id=" + std::to_wstring(attack.skillId) +
                              L" hit_testing=" + std::to_wstring(attack.hitTesting) +
                              L" aim_local=" + std::to_wstring(attack.aimsLocal) +
                              L" hurt_local=" + std::to_wstring(attack.hurtLocal) +
                              L" active_colliders=" + std::to_wstring(attack.activeColliderCount) +
                              L" config_colliders=" + std::to_wstring(attack.configColliderCount) +
                              L" active_range=" + std::to_wstring(attack.activeRange) +
                              L" config_range=" + std::to_wstring(attack.configRange)).c_str());
            }
        }

        if (menu::S.espEnergy)
        {
            int endurance = 0, maxEndurance = 1;
            if (g_api.getActorEndurance(actor, endurance, maxEndurance))
            {
                float frac = std::clamp(static_cast<float>(endurance) /
                                        static_cast<float>(maxEndurance), 0.0f, 1.0f);
                frame.bars.push_back({ rightX, barTop, rightW, barH, frac,
                                   RGB(245, 205, 70), 5 });
                ++barCount;
            }
        }
        if (menu::S.espHealth)
        {
            int64_t hp = 0, maxHp = 1;
            if (g_api.getActorHp(actor, hp, maxHp))
            {
                float frac = std::clamp(static_cast<float>(hp) /
                                        static_cast<float>(maxHp), 0.0f, 1.0f);
                frame.bars.push_back({ rightX, barTop + barH + barGap, rightW, barH, frac,
                                   RGB(235, 70, 70), 1 });
                ++barCount;
            }
        }
        if (menu::S.espShift)
        {
            const auto step = std::find_if(actorSkills.begin(), actorSkills.end(),
                                           [](const SkillInfo &skill) { return skill.binding == L"Shift"; });
            if (step != actorSkills.end() && step->cdKnown && !frame.avatars.empty())
            {
                const SkillInfo &skill = *step;
                AvatarItem &avatar = frame.avatars.back();
                avatar.shiftKnown = true;
                avatar.shiftCd = std::max(0.0f, skill.cd);
                avatar.shiftTotal = skill.totalCd;
            }
        }

        if (menu::S.espSkills)
        {
            std::vector<SkillInfo *> own;
            std::vector<SkillInfo *> assist;
            SkillInfo *ex = nullptr;
            for (SkillInfo &skill : actorSkills)
            {
                if (skill.assistSlot>=0)
                    assist.push_back(&skill);
                else if (skill.skillType == 2 && own.size() < 3)
                    own.push_back(&skill);
                else if (skill.skillType == 3 && !ex)
                    ex = &skill;
                else if (skill.skillType == 8 && assist.size() < 3)
                    assist.push_back(&skill);
            }
            std::stable_sort(assist.begin(),assist.end(),[](const SkillInfo *a,const SkillInfo *b) {
                return (a->assistSlot>=0 ? a->assistSlot : 3)<(b->assistSlot>=0 ? b->assistSlot : 3);
            });
            SkillRow row;
            row.centerX = cardCenterX;
            row.topY = skillTop;
            row.tileSize = skillTileSize;
            const wchar_t *keys[6] = { L"Q", L"E", L"R", L"1", L"2", L"3" };
            for (int k = 0; k < 6; ++k)
                row.tiles[k].key = keys[k];
            auto assign = [&](int index, SkillInfo &info) {
                info.binding = keys[index];
                SkillTile &tile = row.tiles[index];
                tile.present = true;
                tile.name = info.name;
                tile.usingSkill = info.usingSkill;
                tile.skillId = info.skillId;
                tile.cdSec = info.cd > 0.05f
                    ? static_cast<int>(std::ceil(info.cd))
                    : 0;
                if (info.usingSkill)
                    tile.cdFrac = 0.0f;
                else if (info.totalCd > 0.01f && info.cd > 0.0f)
                    tile.cdFrac = std::clamp(info.cd / info.totalCd, 0.0f, 1.0f);
                else
                    tile.cdFrac = info.cd > 0.05f ? 1.0f : 0.0f;
                if (info.skillId > 0 || info.skillKey > 0)
                    g_api.getSkillIcon(info.skillId, info.skillLocalId, info.skillKey,
                                       info.skillType, info.name, tile.icon,
                                       tile.iconU0, tile.iconV0, tile.iconU1, tile.iconV1);
            };
            if (ex)
            {
                if (own.size() > 0) assign(0, *own[0]);
                if (own.size() > 1) assign(1, *own[1]);
                assign(2, *ex);
            }
            else
            {
                if (own.size() > 0) assign(0, *own[0]);
                if (own.size() > 1) assign(1, *own[1]);
                if (own.size() > 2) assign(2, *own[2]);
            }
            for (size_t i = 0; i < assist.size() && i < 3; ++i)
                assign(3 + static_cast<int>(i), *assist[i]);
            frame.skillRows.push_back(std::move(row));
            frame.actorSkills.push_back({ reinterpret_cast<uintptr_t>(actor), title, std::move(actorSkills) });
        }
    }
    for (const CombatSample &combat : combatSamples)
        if (!combat.active.empty()) g_api.appendCombatShapes(frame,camera,combat);
    for (const CombatSample &combat : combatSamples)
        if (combat.active.empty()) g_api.appendCombatShapes(frame,camera,combat);
    g_api.appendEscape(frame,camera,localPlayer,combatSamples,combatComplete);
    logStatus(std::wstring(L"ESP: actors=") + std::to_wstring(count) +
              L" bones=" + std::to_wstring(boneActors) +
              L" visual=" + std::to_wstring(visualActors) +
              L" drawn=" + std::to_wstring(drawn) +
              L" group_skipped=" + std::to_wstring(groupSkipped) +
              L" non_character_skipped=" + std::to_wstring(nonCharacterSkipped) +
              L" hasbones_true=" + std::to_wstring(hasBonesTrue) +
              L" bones_missing=" + std::to_wstring(bonesMissing) +
              L" segments=" + std::to_wstring(segmentCount) +
              L" boxes=" + std::to_wstring(boxCount) +
              L" bars=" + std::to_wstring(barCount) +
              L" texts=" + std::to_wstring(textCount) +
              L" skill_rows=" + std::to_wstring(frame.skillRows.size()) +
              L" rig_stages=" + std::to_wstring(rigStages[0]) + L"," +
              std::to_wstring(rigStages[1]) + L"," +
              std::to_wstring(rigStages[2]) + L"," +
              std::to_wstring(rigStages[3]) + L"," +
              std::to_wstring(rigStages[4]) + L"," +
              std::to_wstring(rigStages[5]) + L"," +
              std::to_wstring(rigStages[6]) +
              L" local_group=" + std::to_wstring(localGroup) +
              L" local_instance=" + std::to_wstring(localInstance) +
              L" hitbox_lines=" + std::to_wstring(frame.shapeSegments.size()) +
              L" escape_arrows=" + std::to_wstring(frame.escapeArrows.size()) +
              (segmentCount ? (L" range=" + std::to_wstring(minX) + L"," +
                               std::to_wstring(minY) + L".." +
                               std::to_wstring(maxX) + L"," +
                               std::to_wstring(maxY)) : L""));
}



using RenderLoopFn = void (*)(void *, void *, void *, const void *);
static RenderLoopFn g_renderLoop = nullptr;

static void __stdcall PublishEspRenderFrame(int eventId)
{
    std::shared_ptr<EspFrame> frame;
    {
        std::lock_guard<std::mutex> lock(g_pendingEspFramesMutex);
        auto pending = g_pendingEspFrames.find(eventId);
        if (pending == g_pendingEspFrames.end())
            return;
        frame = std::move(pending->second);
        g_pendingEspFrames.erase(pending);
    }
    frame->sampleTick = GetTickCount64();
    g_lastEspPrimaryFrameTick.store(frame->sampleTick);
    std::atomic_store(&g_espFrame, std::shared_ptr<const EspFrame>(std::move(frame)));
    static bool logged = false;
    if (!logged)
    {
        logged = true;
        introSkipLog(L"ESP v3: render-thread frame handoff active");
    }
}

using UseSkillFn = int (__fastcall *)(void *actorModel, void *skillModel, int vKey, void *arg);

static UseSkillFn g_useSkillOriginal = nullptr;
static bool g_useSkillHookAttempted = false;
static std::atomic<int> g_pendingUseSkillSlot{ -1 };
static std::mutex g_useSkillLogMutex;
static std::once_flag g_useSkillLogOnce;
static std::wstring g_useSkillLogPath;
static thread_local bool g_inUseSkillHook = false;

static std::wstring SkillLogTimestamp()
{
    SYSTEMTIME st{};
    GetLocalTime(&st);
    return std::to_wstring(st.wYear) + L"-" + std::to_wstring(st.wMonth) + L"-" +
           std::to_wstring(st.wDay) + L" " + std::to_wstring(st.wHour) + L":" +
           std::to_wstring(st.wMinute) + L":" + std::to_wstring(st.wSecond) + L"." +
           std::to_wstring(st.wMilliseconds);
}

static void EnsureUseSkillLogPath()
{
    std::call_once(g_useSkillLogOnce, [] {
        HMODULE module = GetModuleHandleW(L"function.dll");
        if (!module)
            module = GetModuleHandleW(L"nebula_menu.dll");
        wchar_t modulePath[MAX_PATH] = {};
        if (!module || !GetModuleFileNameW(module, modulePath, MAX_PATH))
            return;
        std::wstring dir(modulePath);
        const size_t fileSlash = dir.find_last_of(L"\\/");
        if (fileSlash == std::wstring::npos)
            return;
        dir.resize(fileSlash);
        const size_t parentSlash = dir.find_last_of(L"\\/");
        if (parentSlash != std::wstring::npos &&
            _wcsicmp(dir.c_str() + parentSlash + 1, L"startup") == 0)
            dir.resize(parentSlash);
        dir += L"\\log";
        CreateDirectoryW(dir.c_str(), nullptr);
        g_useSkillLogPath = dir + L"\\skill_use.log";
    });
}

static void WriteUseSkillLog(const std::wstring &line)
{
    EnsureUseSkillLogPath();
    if (g_useSkillLogPath.empty())
        return;
    std::wstring full = line + L"\r\n";
    std::lock_guard<std::mutex> lock(g_useSkillLogMutex);
    HANDLE file = CreateFileW(g_useSkillLogPath.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    WriteFile(file, full.data(), static_cast<DWORD>(full.size() * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(file);
}

static std::mutex g_flyLogMutex;
static std::once_flag g_flyLogOnce;
static std::wstring g_flyLogPath;

static void EnsureFlyLogPath()
{
    std::call_once(g_flyLogOnce, [] {
        HMODULE module = GetModuleHandleW(L"function.dll");
        if (!module)
            module = GetModuleHandleW(L"nebula_menu.dll");
        wchar_t modulePath[MAX_PATH] = {};
        if (!module || !GetModuleFileNameW(module, modulePath, MAX_PATH))
            return;
        std::wstring dir(modulePath);
        const size_t fileSlash = dir.find_last_of(L"\\/");
        if (fileSlash == std::wstring::npos)
            return;
        dir.resize(fileSlash);
        const size_t parentSlash = dir.find_last_of(L"\\/");
        if (parentSlash != std::wstring::npos &&
            _wcsicmp(dir.c_str() + parentSlash + 1, L"startup") == 0)
            dir.resize(parentSlash);
        dir += L"\\log";
        CreateDirectoryW(dir.c_str(), nullptr);
        g_flyLogPath = dir + L"\\fly.log";
    });
}

static void WriteFlyLog(const std::wstring &line)
{
    EnsureFlyLogPath();
    if (g_flyLogPath.empty())
        return;
    std::wstring full = line + L"\r\n";
    std::lock_guard<std::mutex> lock(g_flyLogMutex);
    HANDLE file = CreateFileW(g_flyLogPath.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    WriteFile(file, full.data(), static_cast<DWORD>(full.size() * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(file);
}

static std::mutex g_damageLogMutex;
static std::once_flag g_damageLogOnce;
static std::wstring g_damageLogPath;

static void EnsureDamageLogPath()
{
    std::call_once(g_damageLogOnce, [] {
        HMODULE module = GetModuleHandleW(L"function.dll");
        if (!module)
            module = GetModuleHandleW(L"nebula_menu.dll");
        wchar_t modulePath[MAX_PATH] = {};
        if (!module || !GetModuleFileNameW(module, modulePath, MAX_PATH))
            return;
        std::wstring dir(modulePath);
        const size_t fileSlash = dir.find_last_of(L"\\/");
        if (fileSlash == std::wstring::npos)
            return;
        dir.resize(fileSlash);
        const size_t parentSlash = dir.find_last_of(L"\\/");
        if (parentSlash != std::wstring::npos &&
            _wcsicmp(dir.c_str() + parentSlash + 1, L"startup") == 0)
            dir.resize(parentSlash);
        dir += L"\\log";
        CreateDirectoryW(dir.c_str(), nullptr);
        g_damageLogPath = dir + L"\\damage.log";
    });
}

static void WriteDamageLog(const std::wstring &line)
{
    EnsureDamageLogPath();
    if (g_damageLogPath.empty())
        return;
    std::wstring full = line + L"\r\n";
    std::lock_guard<std::mutex> lock(g_damageLogMutex);
    HANDLE file = CreateFileW(g_damageLogPath.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    WriteFile(file, full.data(), static_cast<DWORD>(full.size() * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(file);
}

static void LogUseSkillUse(void *actorModel, void *skillModel, int vKey, int result, void *arg)
{
    if (!g_api.ready || !actorModel)
        return;
    void *localPlayer = g_api.resolveLocalPlayer();
    if (!localPlayer)
        return;
    void *actor = g_api.offActorModelActor
        ? GameApi::readAt<void *>(actorModel, g_api.offActorModelActor) : nullptr;
    if (!actor)
        return;
    if (localPlayer && actor == localPlayer)
        return;

    void *config = (skillModel && g_api.offSkillConfig)
        ? GameApi::readAt<void *>(skillModel, g_api.offSkillConfig) : nullptr;
    std::wstring skillName;
    int skillId = 0, skillLocalId = 0, skillKey = 0, skillIndex = 0, skillType = 0, actionId = 0;
    if (config)
    {
        if (g_api.offSkillGroupName)
            skillName = g_api.readManagedString(GameApi::readAt<void *>(config, g_api.offSkillGroupName));
        if (g_api.offSkillGroupId)
            skillLocalId = GameApi::readAt<int>(config, g_api.offSkillGroupId);
        if (g_api.offSkillGroupKey)
            skillKey = GameApi::readAt<int>(config, g_api.offSkillGroupKey);
        if (g_api.offSkillType)
            skillType = GameApi::readAt<int>(config, g_api.offSkillType);
        if (g_api.offSkillIndex)
            skillIndex = GameApi::readAt<int>(config, g_api.offSkillIndex);
        if (g_api.offSkillGroupActionId)
            actionId = GameApi::readAt<int>(config, g_api.offSkillGroupActionId);
    }

    skillId = skillLocalId;
    if (skillModel && g_api.getSkillIdMethod)
    {
        void *exception = nullptr;
        void *value = g_api.runtimeInvoke(g_api.getSkillIdMethod, skillModel, nullptr, &exception);
        if (!exception && value)
        {
            int *unboxed = static_cast<int *>(g_api.objectUnbox(value));
            if (unboxed && *unboxed > 0)
                skillId = *unboxed;
        }
    }

    int groupActionId = 0, groupType = 0;
    float groupCd = 0.0f;
    std::wstring groupName;
    if (skillModel && g_api.offSkillModelGroupConfig)
    {
        void *group = GameApi::readAt<void *>(skillModel, g_api.offSkillModelGroupConfig);
        if (group)
        {
            if (g_api.offSkillGroupConfigName)
                groupName = g_api.readManagedString(
                    GameApi::readAt<void *>(group, g_api.offSkillGroupConfigName));
            if (g_api.offSkillGroupConfigActionId)
                groupActionId = GameApi::readAt<int>(group, g_api.offSkillGroupConfigActionId);
            if (g_api.offSkillGroupConfigCdTime)
                groupCd = fixScalar(GameApi::readAt<int64_t>(group, g_api.offSkillGroupConfigCdTime));
            if (g_api.offSkillGroupConfigSkillType)
                groupType = GameApi::readAt<int>(group, g_api.offSkillGroupConfigSkillType);
        }
    }
    if (skillName.empty())
        skillName = groupName;

    SkillInfo info;
    info.name = skillName;
    info.skillId = skillId;
    info.skillLocalId = skillLocalId;
    info.skillKey = skillKey;
    info.skillType = skillType;
    EditorSkillData reference;
    const int actorConfigId = g_api.getActorConfigId(actor);
    if (!skillName.empty() && actorConfigId)
        reference = g_api.getEditorSkillData(actorConfigId, info);

    const std::wstring actorName = g_api.getActorDisplayName(actor);
    const std::wstring actorId = g_api.getActorIdText(actor);
    const int subType = g_api.offActorModelSubType
        ? GameApi::readAt<int>(actorModel, g_api.offActorModelSubType) : 0;
    const bool isUsingAfter = skillModel && g_api.offSkillIsUsing &&
        GameApi::readAt<uint8_t>(skillModel, g_api.offSkillIsUsing) != 0;

    std::wstring line = SkillLogTimestamp();
    line += L" [UseSkill] actor=" + actorName + L" actorId=" + actorId +
            L" actorPtr=" + std::to_wstring(reinterpret_cast<uintptr_t>(actor)) +
            L" modelPtr=" + std::to_wstring(reinterpret_cast<uintptr_t>(actorModel)) +
            L" subtype=" + std::to_wstring(subType) +
            L" vKey=" + std::to_wstring(vKey) +
            L" result=" + std::to_wstring(result) +
            L" skill=" + (skillName.empty() ? std::wstring(L"<empty>") : skillName) +
            L" groupName=" + groupName +
            L" skillId=" + std::to_wstring(skillId) +
            L" localId=" + std::to_wstring(skillLocalId) +
            L" key=" + std::to_wstring(skillKey) +
            L" index=" + std::to_wstring(skillIndex) +
            L" type=" + std::to_wstring(skillType) +
            L" actionId=" + std::to_wstring(actionId) +
            L" groupActionId=" + std::to_wstring(groupActionId) +
            L" groupCd=" + std::to_wstring(groupCd) +
            L" groupType=" + std::to_wstring(groupType) +
            L" isUsingAfter=" + std::to_wstring(isUsingAfter ? 1 : 0) +
            L" editor=" + std::to_wstring(reference.available ? 1 : 0) +
            L" range=" + std::to_wstring(reference.attackRange) +
            L" distance=" + std::to_wstring(reference.attackDistance) +
            L" colliders=" + std::to_wstring(reference.colliderCount) +
            L" release=" + std::to_wstring(reference.releaseTime) +
            L" close=" + std::to_wstring(reference.closeTime) +
            L" start=" + std::to_wstring(reference.startTime) +
            L" state=" + std::to_wstring(reference.stateTime) +
            L" arg=" + std::to_wstring(reinterpret_cast<uintptr_t>(arg));
    WriteUseSkillLog(line);
}

static int __fastcall UseSkillHook(void *actorModel, void *skillModel, int vKey, void *arg)
{
    if (!g_useSkillOriginal)
        return 0;
    if (g_inUseSkillHook)
        return g_useSkillOriginal(actorModel, skillModel, vKey, arg);
    g_inUseSkillHook = true;
    const ULONGLONG attackRequest=g_api.autoAttackRequestForUseSkill(actorModel,vKey);
    const ULONGLONG request=g_autoDodgeActiveRequest.load();
    const bool track=request && g_api.combatFields.skillStart &&
        g_api.pendingDodgeSkill.load()==reinterpret_cast<uintptr_t>(skillModel) &&
        g_autoDodgeActionStartRequest.load()!=request;
    void *actor=(track || attackRequest) && g_api.offActorModelActor ?
        GameApi::readAt<void *>(actorModel,g_api.offActorModelActor) : nullptr;
    const auto beforeAction=track || attackRequest ? g_api.readDodgeAction(actor) : esp_dodge_timing::ActionState{};
    const bool beforeBlockingAttack=attackRequest && g_api.blockingAttackInAction(beforeAction);
    const int64_t before=track ? GameApi::readAt<int64_t>(skillModel,g_api.combatFields.skillStart) : 0;
    const int result = g_useSkillOriginal(actorModel, skillModel, vKey, arg);
    const bool startChanged=track && GameApi::readAt<int64_t>(skillModel,g_api.combatFields.skillStart)!=before;
    const auto afterAction=track || attackRequest ? g_api.readDodgeAction(actor) : esp_dodge_timing::ActionState{};
    if (attackRequest) g_api.observeAutoAttackUseSkill(attackRequest,skillModel,beforeAction,afterAction,
        !beforeBlockingAttack && g_api.blockingAttackInAction(afterAction));
    const bool actionStarted=track && esp_dodge_timing::actionStarted(beforeAction,afterAction,true);
    if (actionStarted)
    {
        g_autoDodgeAttackOwner.store(request);
        g_autoDodgeActionStartClockMs.store(DodgeClockMs());
        g_autoDodgeActionStartTick.store(GetTickCount64());
        g_autoDodgeActionStartRequest.store(request);
    }
    if (track)
        WriteAutoCombatLog(L"ESP dodge UseSkill request="+std::to_wstring(request)+
            L" tick="+std::to_wstring(GetTickCount64())+L" vkey="+std::to_wstring(vKey)+
            L" result="+std::to_wstring(result)+L" start_changed="+std::to_wstring(startChanged ? 1 : 0)+
            L" action_started="+std::to_wstring(actionStarted ? 1 : 0)+
            L" local_action_id="+std::to_wstring(afterAction.id)+
            L" dash_active="+std::to_wstring(afterAction.dash && afterAction.active ? 1 : 0));
    LogUseSkillUse(actorModel, skillModel, vKey, result, arg);
    g_inUseSkillHook = false;
    return result;
}

static void InstallUseSkillHook()
{
    if (g_useSkillHookAttempted || !g_api.ready || !g_api.actorModelClass)
        return;
    g_useSkillHookAttempted = true;
    void *method = g_api.findMethodInChain(g_api.actorModelClass, "UseSkill", 3);
    void *target = method ? GameApi::readAt<void *>(method, 0) : nullptr;
    if (!target)
    {
        HMODULE gameAssembly = GetModuleHandleW(L"GameAssembly.dll");
        if (gameAssembly)
            target = reinterpret_cast<void *>(
                reinterpret_cast<uintptr_t>(gameAssembly) + 0x76CA500);
    }
    if (!target)
    {
        introSkipLog(L"UseSkill hook: method not found");
        return;
    }
    const MH_STATUS initStatus = MH_Initialize();
    if (initStatus != MH_OK && initStatus != MH_ERROR_ALREADY_INITIALIZED)
    {
        introSkipLog((L"UseSkill hook: MH_Initialize failed status=" +
                      std::to_wstring(initStatus)).c_str());
        return;
    }
    const MH_STATUS createStatus = MH_CreateHook(
        target, reinterpret_cast<void *>(&UseSkillHook),
        reinterpret_cast<void **>(&g_useSkillOriginal));
    if (createStatus != MH_OK)
    {
        introSkipLog((L"UseSkill hook: create failed status=" +
                      std::to_wstring(createStatus)).c_str());
        return;
    }
    if (MH_EnableHook(target) != MH_OK)
    {
        MH_RemoveHook(target);
        g_useSkillOriginal = nullptr;
        introSkipLog(L"UseSkill hook: enable failed");
        return;
    }
    EnsureUseSkillLogPath();
    introSkipLog(L"UseSkill hook: installed (ActorModel.UseSkill)");
}

using ActionChangeFn = void (__fastcall *)(void *actor, int actionID);
static ActionChangeFn g_actionChangeOriginal = nullptr;
static bool g_actionChangeHookAttempted = false;
static thread_local bool g_inActionChangeHook = false;

static void __fastcall ActionChangeHook(void *actor, int actionID)
{
    if (!g_actionChangeOriginal)
        return;
    if (g_inActionChangeHook)
    {
        g_actionChangeOriginal(actor, actionID);
        return;
    }
    g_inActionChangeHook = true;
    g_actionChangeOriginal(actor, actionID);
    if (g_api.ready && actor)
    {
        g_api.observeGuardActionChange(actor,actionID,DodgeClockMs());
        const void *localPlayer = g_api.resolveLocalPlayer();
        if (localPlayer && actor!=localPlayer && actionID==206)
        {
            g_enemyShiftActor.store(actor);
            g_enemyShiftTick.store(GetTickCount64());
        }
        if (actor==localPlayer && g_autoDodgeAttackOwner.load())
        {
            const auto action=g_api.readDodgeAction(actor);
            if (!action.dash || !action.active) g_autoDodgeAttackOwner.store(0);
        }
        if (!localPlayer || actor != localPlayer)
        {
            WriteAutoCombatLog(
                L"ESP action change actor="+g_api.getActorDisplayName(actor)+
                L" actor_ptr="+std::to_wstring(reinterpret_cast<uintptr_t>(actor))+
                L" action_id="+std::to_wstring(actionID)+
                L" tick="+std::to_wstring(GetTickCount64())+L"\r\n");
        }
    }
    g_inActionChangeHook = false;
}

static void InstallActionChangeHook()
{
    if (g_actionChangeHookAttempted || !g_api.ready)
        return;
    g_actionChangeHookAttempted = true;
    if (!g_api.playerActorClass)
    {
        introSkipLog(L"ActionChange hook: PlayerActor class unavailable");
        return;
    }
    void *method = g_api.findMethodInChain(g_api.playerActorClass, "OnActionChange", 1);
    void *target = method ? GameApi::readAt<void *>(method, 0) : nullptr;
    if (!target)
    {
        introSkipLog(L"ActionChange hook: method not found");
        return;
    }
    const MH_STATUS initStatus = MH_Initialize();
    if (initStatus != MH_OK && initStatus != MH_ERROR_ALREADY_INITIALIZED)
    {
        introSkipLog((L"ActionChange hook: MH_Initialize failed status=" +
                      std::to_wstring(initStatus)).c_str());
        return;
    }
    const MH_STATUS createStatus = MH_CreateHook(
        target, reinterpret_cast<void *>(&ActionChangeHook),
        reinterpret_cast<void **>(&g_actionChangeOriginal));
    if (createStatus != MH_OK)
    {
        introSkipLog((L"ActionChange hook: create failed status=" +
                      std::to_wstring(createStatus)).c_str());
        return;
    }
    if (MH_EnableHook(target) != MH_OK)
    {
        MH_RemoveHook(target);
        g_actionChangeOriginal = nullptr;
        introSkipLog(L"ActionChange hook: enable failed");
        return;
    }
    introSkipLog(L"ActionChange hook: installed (PlayerActor.OnActionChange)");
}

using LocalInputSendFn=bool (__fastcall *)(void *,int,void *,uint8_t,void *,const void *);
static LocalInputSendFn g_localInputSendOriginal=nullptr;
using LocalInputSend3Fn=bool (__fastcall *)(int,void *,void *,const void *);
static LocalInputSend3Fn g_localInputSend3Original=nullptr;
using LocalVKeyResponseFn=void (__fastcall *)(void *,int,void *);
static LocalVKeyResponseFn g_localVKeyResponseOriginal=nullptr;
static bool g_localAttackFilterAttempted=false;

static bool AutoGuardBlockActive()
{
    if (!g_api.ready || !menu::S.autoParry || !g_autoGuardSuccess.load())
        return false;
    void *localPlayer=g_api.resolveLocalPlayer();
    return localPlayer && g_api.localBlockingAction(localPlayer);
}

static bool IsLocalVKeyComponent(void *component)
{
    if (!component || !g_api.ready || !g_api.offActorVKeyCom)
        return false;
    void *localPlayer=g_api.resolveLocalPlayer();
    void *localComponent=localPlayer ?
        GameApi::readAt<void *>(localPlayer,g_api.offActorVKeyCom) : nullptr;
    return localComponent && component==localComponent;
}

static void __fastcall LocalVKeyResponseHook(void *component,int vKey,void *arg)
{
    if (vKey==101 && AutoGuardBlockActive() && IsLocalVKeyComponent(component))
    {
        static std::atomic<ULONGLONG> logged{0};
        const ULONGLONG now=GetTickCount64();
        if (logged.exchange(now)==0 || now-logged.load()>500)
            WriteAutoCombatLog(L"ESP guard response blocks manual attack tick="+
                std::to_wstring(now)+L" source=local_vkey_response\r\n");
        return;
    }
    if (g_localVKeyResponseOriginal)
        g_localVKeyResponseOriginal(component,vKey,arg);
}

static bool __fastcall LocalInputSend3Hook(int key,void *args,void *message,const void *method)
{
    if (AutoDodgeAttackInputBlocked(key)) return false;
    return g_localInputSend3Original && g_localInputSend3Original(key,args,message,method);
}

static bool __fastcall LocalInputSendHook(void *center,int key,void *args,uint8_t player,void *message,const void *method)
{
    if ((key==101 || key==10101) && player==g_api.localVKeyPlayerIndex() &&
        AutoDodgeAttackInputBlocked(key))
    {
        g_vkeySendReceipt.record(key,player,false);
        return false;
    }
    const bool accepted=g_localInputSendOriginal && g_localInputSendOriginal(center,key,args,player,message,method);
    g_vkeySendReceipt.record(key,player,accepted);
    return accepted;
}

static void InstallLocalAttackFilter()
{
    if (g_localAttackFilterAttempted || !g_api.ready || !g_api.vkeySendCenterClass) return;
    g_localAttackFilterAttempted=true;
    const MH_STATUS init=MH_Initialize();
    if (init!=MH_OK && init!=MH_ERROR_ALREADY_INITIALIZED) return;

    void *method=g_api.findMethodInChain(g_api.vkeySendCenterClass,"InnerSendVKey",4);
    void *target=method ? GameApi::readAt<void *>(method,0) : nullptr;
    if (!target || MH_CreateHook(target,reinterpret_cast<void *>(&LocalInputSendHook),
        reinterpret_cast<void **>(&g_localInputSendOriginal))!=MH_OK)
    {
        introSkipLog(L"Dodge attack filter: install failed at VKeySendCenter.InnerSendVKey");
        return;
    }
    if (MH_EnableHook(target)!=MH_OK)
    {
        MH_RemoveHook(target);
        g_localInputSendOriginal=nullptr;
        introSkipLog(L"Dodge attack filter: enable failed");
        return;
    }
    g_vkeyReceiptReady.store(true);
    introSkipLog(L"VKey receipt and attack filter: installed at VKeySendCenter.InnerSendVKey");

    void *manualTarget=g_api.vkeySendCenterSend3 ? GameApi::readAt<void *>(g_api.vkeySendCenterSend3,0) : nullptr;
    const bool created=manualTarget && MH_CreateHook(manualTarget,reinterpret_cast<void *>(&LocalInputSend3Hook),
        reinterpret_cast<void **>(&g_localInputSend3Original))==MH_OK;
    if (created && MH_EnableHook(manualTarget)==MH_OK)
        WriteAutoCombatLog(L"ESP attack filter ready=1 entry=default_local_SendVKey3");
    else
    {
        if (created) MH_RemoveHook(manualTarget);
        g_localInputSend3Original=nullptr;
        WriteAutoCombatLog(L"ESP attack filter ready=0 entry=default_local_SendVKey3");
    }
}

static bool (__fastcall *g_aiVkeySendOriginal)(void *, int, void *) = nullptr;
static bool g_aiVkeySendHookAttempted = false;

static bool __fastcall AiVkeySendHook(void *actor, int vKey, void *arg)
{
    if (!g_aiVkeySendOriginal)
        return false;
    if (actor)
        markAiControlledActor(actor);
    if (menu::S.aiPilot && actor)
    {
        void *local = g_api.resolveLocalPlayer();
        if (local && actor == local && vKey > 0)
        {
            static bool logged = false;
            if (!logged)
            {
                logged = true;
                WriteAutoCombatLog(L"ESP AI6 shadow VKey captured vk="+
                                   std::to_wstring(vKey));
            }
            if (g_api.injectLocalVKey(vKey))
                return true;
        }
    }
    return g_aiVkeySendOriginal(actor, vKey, arg);
}

static void InstallAiVkeySendHook()
{
    if (g_aiVkeySendHookAttempted || !g_api.ready || !g_api.aiPvpRoomClass)
        return;
    g_aiVkeySendHookAttempted = true;
    void *method = g_api.findMethodInChain(g_api.aiPvpRoomClass, "AIVkeySend", 3);
    void *target = method ? GameApi::readAt<void *>(method, 0) : nullptr;
    if (!target)
    {
        introSkipLog(L"AI VKey hook: method not found");
        return;
    }
    const MH_STATUS initStatus = MH_Initialize();
    if (initStatus != MH_OK && initStatus != MH_ERROR_ALREADY_INITIALIZED)
        return;
    const MH_STATUS createStatus = MH_CreateHook(
        target, reinterpret_cast<void *>(&AiVkeySendHook),
        reinterpret_cast<void **>(&g_aiVkeySendOriginal));
    if (createStatus != MH_OK)
        return;
    if (MH_EnableHook(target) != MH_OK)
    {
        MH_RemoveHook(target);
        g_aiVkeySendOriginal = nullptr;
        return;
    }
    introSkipLog(L"AI VKey hook: installed (AIPVPRoom.AIVkeySend)");
}

static bool CallUseSkillSlot(int slot)
{
    const int keyCodes[2] = { 113, 101 };
    const wchar_t *slotNames[2] = { L"Q", L"E" };
    if (slot < 0 || slot > 1 || !g_useSkillOriginal)
        return false;
    void *localPlayer = g_api.resolveLocalPlayer();
    void *localModel = localPlayer ? g_api.getActorModel(localPlayer) : nullptr;
    if (!localModel)
    {
        WriteUseSkillLog(SkillLogTimestamp() + L" [UseSkillCall] slot=" + std::to_wstring(slot) +
                         L" key=" + slotNames[slot] + L" failed=local_model_missing");
        return false;
    }
    void *keyboard = g_api.findLocalKeyboardControl(localPlayer);
    int slotVKey = -1;
    int keyCodeVKey = -1;
    if (keyboard)
    {
        slotVKey = g_api.getKeyboardVKeyFromSlot(keyboard, slot, slot);
        keyCodeVKey = g_api.getKeyboardVKeyFromSlot(keyboard, keyCodes[slot], keyCodes[slot]);
    }

    auto resolveSkill = [&](int candidateVKey) -> void * {
        if (candidateVKey <= 0)
            return nullptr;
        void *candidate = g_api.findKeyboardSkillModelByActionId(keyboard, candidateVKey);
        if (!candidate)
            candidate = g_api.findSkillModelByActionId(localModel, candidateVKey);
        if (!candidate)
            return nullptr;
        if (g_api.offSkillConfig && g_api.offSkillType)
        {
            void *config = GameApi::readAt<void *>(candidate, g_api.offSkillConfig);
            if (config && GameApi::readAt<int>(config, g_api.offSkillType) != 2)
                return nullptr;
        }
        return candidate;
    };

    int vKey = -1;
    void *skill = nullptr;
    const int candidates[2] = { slotVKey, keyCodeVKey };
    for (int candidateVKey : candidates)
    {
        skill = resolveSkill(candidateVKey);
        if (skill)
        {
            vKey = candidateVKey;
            break;
        }
    }
    if (!skill)
    {
        skill = g_api.findActorSkillModelBySlot(localModel, slot);
        if (skill)
        {
            const int fallbackAction = g_api.getSkillActionId(skill);
            if (fallbackAction > 0)
                vKey = fallbackAction;
        }
    }
    if (!skill || vKey <= 0)
    {
        std::wstring line = SkillLogTimestamp() + L" [UseSkillCall] slot=" +
            std::to_wstring(slot) + L" key=" + slotNames[slot] +
            L" keyboard=" + std::to_wstring(reinterpret_cast<uintptr_t>(keyboard)) +
            L" slotVKey=" + std::to_wstring(slotVKey) +
            L" keyCodeVKey=" + std::to_wstring(keyCodeVKey) +
            L" vKey=" + std::to_wstring(vKey) +
            L" skillFound=" + std::to_wstring(skill ? 1 : 0) + L" failed";
        if (skill && g_api.offSkillConfig)
        {
            void *config = GameApi::readAt<void *>(skill, g_api.offSkillConfig);
            if (config && g_api.offSkillGroupName)
                line += L" skill=" + g_api.readManagedString(
                    GameApi::readAt<void *>(config, g_api.offSkillGroupName));
        }
        WriteUseSkillLog(line);
        return false;
    }
    std::wstring skillName;
    if (g_api.offSkillConfig)
    {
        void *config = GameApi::readAt<void *>(skill, g_api.offSkillConfig);
        if (config && g_api.offSkillGroupName)
            skillName = g_api.readManagedString(GameApi::readAt<void *>(config, g_api.offSkillGroupName));
    }

    const std::wstring localName = g_api.getActorDisplayName(localPlayer);
    void *keyboardActor = g_api.offKeyboardControlLogicActor && keyboard
        ? GameApi::readAt<void *>(keyboard, g_api.offKeyboardControlLogicActor) : nullptr;

    void *vKeyCom = g_api.offActorVKeyCom
        ? GameApi::readAt<void *>(localPlayer, g_api.offActorVKeyCom) : nullptr;
    if (vKeyCom && g_api.vKeyComponentInputVKeyMethod)
    {
        int inputVKey = vKey;
        void *args[2] = { &inputVKey, nullptr };
        void *exception = nullptr;
        g_api.runtimeInvoke(g_api.vKeyComponentInputVKeyMethod, vKeyCom, args, &exception);
        WriteUseSkillLog(SkillLogTimestamp() + L" [UseSkillCall] slot=" + std::to_wstring(slot) +
                         L" key=" + slotNames[slot] +
                         L" method=KFVKeyComponent.InputVKey" +
                         L" thread=" + std::to_wstring(GetCurrentThreadId()) +
                         L" local=" + localName +
                         L" vKeyCom=" + std::to_wstring(reinterpret_cast<uintptr_t>(vKeyCom)) +
                         L" localPtr=" + std::to_wstring(reinterpret_cast<uintptr_t>(localPlayer)) +
                         L" slotVKey=" + std::to_wstring(slotVKey) +
                         L" keyCodeVKey=" + std::to_wstring(keyCodeVKey) +
                         L" vKey=" + std::to_wstring(vKey) +
                         L" skill=" + (skillName.empty() ? std::wstring(L"<empty>") : skillName) +
                         L" exception=" + std::to_wstring(exception ? 1 : 0));
        if (!exception)
            return true;
    }


    if (keyboard && g_api.keyboardInputVKeyMethod)
    {
        int inputVKey = vKey;
        void *args[2] = { &inputVKey, nullptr };
        void *exception = nullptr;
        g_api.runtimeInvoke(g_api.keyboardInputVKeyMethod, keyboard, args, &exception);
        WriteUseSkillLog(SkillLogTimestamp() + L" [UseSkillCall] slot=" + std::to_wstring(slot) +
                         L" key=" + slotNames[slot] +
                         L" method=InputVKey" +
                         L" thread=" + std::to_wstring(GetCurrentThreadId()) +
                         L" local=" + localName +
                         L" keyboard=" + std::to_wstring(reinterpret_cast<uintptr_t>(keyboard)) +
                         L" keyboardActor=" + std::to_wstring(reinterpret_cast<uintptr_t>(keyboardActor)) +
                         L" localPtr=" + std::to_wstring(reinterpret_cast<uintptr_t>(localPlayer)) +
                         L" slotVKey=" + std::to_wstring(slotVKey) +
                         L" keyCodeVKey=" + std::to_wstring(keyCodeVKey) +
                         L" vKey=" + std::to_wstring(vKey) +
                         L" skill=" + (skillName.empty() ? std::wstring(L"<empty>") : skillName) +
                         L" exception=" + std::to_wstring(exception ? 1 : 0));
        if (!exception)
            return true;
    }




    if (g_api.actorModelActMethod && g_api.skillTryUseSkillMethod)
    {
        bool now = false;
        void *tryArgs[2] = { &now, nullptr };
        void *tryException = nullptr;
        void *tryValue = g_api.runtimeInvoke(
            g_api.skillTryUseSkillMethod, skill, tryArgs, &tryException);
        bool tryResult = false;
        if (!tryException && tryValue)
        {
            bool *unboxed = static_cast<bool *>(g_api.objectUnbox(tryValue));
            if (unboxed)
                tryResult = *unboxed;
        }

        int actionID = g_api.getSkillActionId(skill);
        if (actionID <= 0)
            actionID = vKey;
        int index = 0;
        int actVKey = vKey;
        void *actArgs[4] = { &actionID, &index, &actVKey, nullptr };
        void *actException = nullptr;
        void *actValue = g_api.runtimeInvoke(
            g_api.actorModelActMethod, localModel, actArgs, &actException);
        int actResult = 0;
        if (!actException && actValue)
        {
            int *unboxed = static_cast<int *>(g_api.objectUnbox(actValue));
            if (unboxed)
                actResult = *unboxed;
        }

        WriteUseSkillLog(SkillLogTimestamp() + L" [UseSkillCall] slot=" + std::to_wstring(slot) +
                         L" key=" + slotNames[slot] +
                         L" method=TryUseSkill+Act" +
                         L" thread=" + std::to_wstring(GetCurrentThreadId()) +
                         L" local=" + localName +
                         L" keyboard=" + std::to_wstring(reinterpret_cast<uintptr_t>(keyboard)) +
                         L" keyboardActor=" + std::to_wstring(reinterpret_cast<uintptr_t>(keyboardActor)) +
                         L" localPtr=" + std::to_wstring(reinterpret_cast<uintptr_t>(localPlayer)) +
                         L" slotVKey=" + std::to_wstring(slotVKey) +
                         L" keyCodeVKey=" + std::to_wstring(keyCodeVKey) +
                         L" vKey=" + std::to_wstring(vKey) +
                         L" actionID=" + std::to_wstring(actionID) +
                         L" index=" + std::to_wstring(index) +
                         L" skill=" + (skillName.empty() ? std::wstring(L"<empty>") : skillName) +
                         L" try=" + std::to_wstring(tryResult ? 1 : 0) +
                         L" tryException=" + std::to_wstring(tryException ? 1 : 0) +
                         L" result=" + std::to_wstring(actResult) +
                         L" actException=" + std::to_wstring(actException ? 1 : 0));
        if (!actException)
            return true;
    }

    const int result = g_useSkillOriginal(localModel, skill, vKey, nullptr);
    WriteUseSkillLog(SkillLogTimestamp() + L" [UseSkillCall] slot=" + std::to_wstring(slot) +
                     L" key=" + slotNames[slot] +
                     L" method=UseSkillFallback" +
                     L" keyboard=" + std::to_wstring(reinterpret_cast<uintptr_t>(keyboard)) +
                     L" vKey=" + std::to_wstring(vKey) +
                     L" skill=" + (skillName.empty() ? std::wstring(L"<empty>") : skillName) +
                     L" result=" + std::to_wstring(result));
    return true;
}

static void ProcessPendingUseSkillCall()
{
    const int slot = g_pendingUseSkillSlot.exchange(-1);
    if (slot >= 0)
        CallUseSkillSlot(slot);
}

static void *g_flyActor = nullptr;
static void *g_flyMove = nullptr;
static void *g_flySetPositionY = nullptr;
static float g_flyTargetY = 0.0f;
static bool g_flyTargetValid = false;
static ULONGLONG g_flyLastTick = 0;
static ULONGLONG g_flyLastLog = 0;
static bool g_flyFailureLogged = false;
using MoveOnTickFn = void (__fastcall *)(void *, int64_t);
static MoveOnTickFn g_moveOnTickOriginal = nullptr;
static bool g_moveTickHookAttempted = false;
static bool g_moveTickHookInstalled = false;

static bool ApplyFlyPosition(void *move)
{
    if (!move || !g_flyTargetValid || !g_flySetPositionY)
        return false;
    int64_t rawY = static_cast<int64_t>(
        static_cast<double>(g_flyTargetY) * 4294967296.0);
    void *args[1] = { &rawY };
    void *exception = nullptr;
    g_api.runtimeInvoke(g_flySetPositionY, move, args, &exception);
    return !exception;
}

static void DispatchAutoInput(const wchar_t *source)
{
    if (!g_api.ready || GetCurrentThreadId()!=g_autoInputThread.load()) return;
    int key=0;
    {
        std::lock_guard<std::mutex> lock(g_api.pendingAutoVKeyMutex);
        key=g_api.pendingAutoVKey.key;
    }
    const auto request=g_autoDodgeRequest.load();
    if (request || key>0)
        WriteAutoCombatLog(L"ESP input dispatch source="+std::wstring(source)+
            L" tick="+std::to_wstring(GetTickCount64())+L" request="+std::to_wstring(request)+
            L" pending_vkey="+std::to_wstring(key)+L" thread="+std::to_wstring(GetCurrentThreadId()));
    g_api.processAutoVKeyReleases();
    if (!g_api.recoverAutoInput()) return;
    TickAutoDodgeInput();
    g_api.processPendingAutoVKey();
}

static void __fastcall MoveOnTickHook(void *self, int64_t deltaTime)
{
    if (!g_moveOnTickOriginal)
        return;
    g_moveOnTickOriginal(self, deltaTime);
    if (g_moveTickHookInstalled && menu::S.espFly && g_flyTargetValid && self == g_flyMove)
        ApplyFlyPosition(self);

    if (g_moveTickHookInstalled && g_api.ready)
    {
        g_autoInputThread.store(GetCurrentThreadId());
        DispatchAutoInput(L"movement_tick");
    }
}

static void InstallMoveTickHook()
{
    if (g_moveTickHookAttempted || !g_api.ready)
        return;
    g_moveTickHookAttempted = true;
    void *method = g_api.moveOnTickMethod;
    void *target = method ? GameApi::readAt<void *>(method, 0) : nullptr;
    if (!target)
    {
        HMODULE gameAssembly = GetModuleHandleW(L"GameAssembly.dll");
        if (gameAssembly)
            target = reinterpret_cast<void *>(
                reinterpret_cast<uintptr_t>(gameAssembly) + 0x7759E50);
    }
    if (!target)
    {
        introSkipLog(L"MoveTick hook: method not found");
        return;
    }
    const MH_STATUS initStatus = MH_Initialize();
    if (initStatus != MH_OK && initStatus != MH_ERROR_ALREADY_INITIALIZED)
    {
        introSkipLog((L"MoveTick hook: MH_Initialize failed status=" +
                      std::to_wstring(initStatus)).c_str());
        return;
    }
    const MH_STATUS createStatus = MH_CreateHook(
        target, reinterpret_cast<void *>(&MoveOnTickHook),
        reinterpret_cast<void **>(&g_moveOnTickOriginal));
    if (createStatus != MH_OK)
    {
        introSkipLog((L"MoveTick hook: create failed status=" +
                      std::to_wstring(createStatus)).c_str());
        return;
    }
    if (MH_EnableHook(target) != MH_OK)
    {
        MH_RemoveHook(target);
        g_moveOnTickOriginal = nullptr;
        introSkipLog(L"MoveTick hook: enable failed");
        return;
    }
    g_moveTickHookInstalled = true;
    introSkipLog(L"MoveTick hook: installed (KFMoveComponent.OnTick)");
}

using AcceptDmgFn = bool (__fastcall *)(void *, void *, bool);
using SetDmgValueFn = void (__fastcall *)(void *, int64_t);

static AcceptDmgFn g_acceptDmgOriginal = nullptr;
static bool g_damageHookAttempted = false;
static bool g_damageHookInstalled = false;
static void *g_damageLocalActor = nullptr;
static thread_local bool g_inDamageHook = false;

static bool __fastcall AcceptDmgHook(void *self, void *attackInfo, bool useHpSeg);

static void InstallDamageHook()
{
    if (g_damageHookAttempted || !g_api.ready)
        return;
    g_damageHookAttempted = true;
    void *target = g_api.attackAcceptDmgMethod;
    if (!target)
    {
        HMODULE gameAssembly = GetModuleHandleW(L"GameAssembly.dll");
        if (gameAssembly)
            target = reinterpret_cast<void *>(
                reinterpret_cast<uintptr_t>(gameAssembly) + 0x6F3D8C0);
    }
    if (!target)
    {
        introSkipLog(L"Damage hook: method not found");
        return;
    }
    const MH_STATUS initStatus = MH_Initialize();
    if (initStatus != MH_OK && initStatus != MH_ERROR_ALREADY_INITIALIZED)
    {
        introSkipLog((L"Damage hook: MH_Initialize failed status=" +
                      std::to_wstring(initStatus)).c_str());
        return;
    }
    const MH_STATUS createStatus = MH_CreateHook(
        target, reinterpret_cast<void *>(&AcceptDmgHook),
        reinterpret_cast<void **>(&g_acceptDmgOriginal));
    if (createStatus != MH_OK)
    {
        introSkipLog((L"Damage hook: create failed status=" +
                      std::to_wstring(createStatus)).c_str());
        return;
    }
    if (MH_EnableHook(target) != MH_OK)
    {
        MH_RemoveHook(target);
        g_acceptDmgOriginal = nullptr;
        introSkipLog(L"Damage hook: enable failed");
        return;
    }
    g_damageHookInstalled = true;
    introSkipLog(L"Damage hook: installed (AttackComponent.AcceptDmg)");
}

static bool __fastcall AcceptDmgHook(void *self, void *attackInfo, bool useHpSeg)
{
    if (!g_acceptDmgOriginal)
        return false;
    if (!g_inDamageHook && attackInfo && g_api.ready)
    {
        void *local = g_api.resolveLocalPlayer();
        void *attacker = g_api.offAttackOwner
            ? GameApi::readAt<void *>(attackInfo, g_api.offAttackOwner) : nullptr;
        if (!attacker && g_api.offAttackActorModel)
        {
            void *model = GameApi::readAt<void *>(attackInfo, g_api.offAttackActorModel);
            if (model && g_api.offActorModelActor)
                attacker = GameApi::readAt<void *>(model, g_api.offActorModelActor);
        }
        void *victim = g_api.offAttackHurtActor
            ? GameApi::readAt<void *>(attackInfo, g_api.offAttackHurtActor) : nullptr;
        if (local && attacker == local && victim && victim != local)
        {
            g_localHitVictim.store(victim);
            g_localHitTick.store(GetTickCount64());
        }
    }
    if (g_inDamageHook || !menu::S.damageHook || !attackInfo || !g_damageLocalActor)
        return g_acceptDmgOriginal(self, attackInfo, useHpSeg);

    void *attacker = g_api.offAttackOwner
        ? GameApi::readAt<void *>(attackInfo, g_api.offAttackOwner) : nullptr;
    if (!attacker && g_api.offAttackActorModel)
    {
        void *model = GameApi::readAt<void *>(attackInfo, g_api.offAttackActorModel);
        if (model && g_api.offActorModelActor)
            attacker = GameApi::readAt<void *>(model, g_api.offActorModelActor);
    }
    void *victim = g_api.offAttackHurtActor
        ? GameApi::readAt<void *>(attackInfo, g_api.offAttackHurtActor) : nullptr;
    if (attacker != g_damageLocalActor || (victim && victim == g_damageLocalActor))
        return g_acceptDmgOriginal(self, attackInfo, useHpSeg);

    void *setDmgMethod = g_api.attackInfoSetDmgValueMethod;
    if (!setDmgMethod)
    {
        HMODULE gameAssembly = GetModuleHandleW(L"GameAssembly.dll");
        if (gameAssembly)
            setDmgMethod = reinterpret_cast<void *>(
                reinterpret_cast<uintptr_t>(gameAssembly) + 0x71C4670);
    }
    if (!setDmgMethod)
        return g_acceptDmgOriginal(self, attackInfo, useHpSeg);

    const int64_t boostedDamage = 100000000;
    g_inDamageHook = true;
    reinterpret_cast<SetDmgValueFn>(setDmgMethod)(attackInfo, boostedDamage);
    g_inDamageHook = false;
    WriteDamageLog(SkillLogTimestamp() + L" [Damage] boost attackId=" +
                   std::to_wstring(g_api.offAttackId
                       ? GameApi::readAt<int>(attackInfo, g_api.offAttackId) : 0) +
                   L" attacker=" + std::to_wstring(reinterpret_cast<uintptr_t>(attacker)) +
                   L" victim=" + std::to_wstring(reinterpret_cast<uintptr_t>(victim)) +
                   L" dmg=" + std::to_wstring(boostedDamage));
    return g_acceptDmgOriginal(self, attackInfo, useHpSeg);
}

static void UpdateDamageHookLocal()
{
    if (!menu::S.damageHook || !g_api.ready)
    {
        g_damageLocalActor = nullptr;
        return;
    }
    g_damageLocalActor = g_api.resolveLocalPlayer();
}

using AddAttackColliderFn = void (__fastcall *)(void *, void *, bool);

static AddAttackColliderFn g_addAttackColliderOriginal = nullptr;
static bool g_rangeHookAttempted = false;
static bool g_rangeHookInstalled = false;
static void *g_rangeLocalColliderCom = nullptr;
static void *g_rangeLocalActor = nullptr;
static void *g_rangeAttackData = nullptr;
using HitTest3DFn = void *(__fastcall *)(void *, void *, bool);
static HitTest3DFn g_hitTest3DOriginal = nullptr;
static bool g_hitTestHookAttempted = false;
static bool g_hitTestHookInstalled = false;
static thread_local bool g_inHitTestHook = false;

struct RangeShapeBackup
{
    void *shape = nullptr;
    int type = 0;
    int64_t a = 0, b = 0, c = 0, d = 0;
};

static bool BackupAndScaleShape(void *shape, std::vector<RangeShapeBackup> &backups)
{
    if (!shape)
        return false;
    const int type = GameApi::readAt<int>(shape, 0x10);
    RangeShapeBackup backup;
    backup.shape = shape;
    backup.type = type;
    const int64_t factor = 1000;
    if (type == 0)
    {
        const FVector3 half = GameApi::readAt<FVector3>(shape, 0x18);
        backup.a = half.x;
        backup.b = half.y;
        backup.c = half.z;
        backup.d = GameApi::readAt<int64_t>(shape, 0x30);
        GameApi::writeAt<FVector3>(shape, 0x18, { half.x * factor, half.y * factor, half.z * factor });
        GameApi::writeAt<int64_t>(shape, 0x30, backup.d * factor);
    }
    else if (type == 1)
    {
        backup.a = GameApi::readAt<int64_t>(shape, 0x18);
        GameApi::writeAt<int64_t>(shape, 0x18, backup.a * factor);
    }
    else if (type == 2 || type == 4)
    {
        backup.a = GameApi::readAt<int64_t>(shape, 0x18);
        backup.b = GameApi::readAt<int64_t>(shape, 0x20);
        GameApi::writeAt<int64_t>(shape, 0x18, backup.a * factor);
        GameApi::writeAt<int64_t>(shape, 0x20, backup.b * factor);
    }
    else
        return false;
    backups.push_back(backup);
    return true;
}

static void RestoreRangeShapes(std::vector<RangeShapeBackup> &backups)
{
    for (const RangeShapeBackup &backup : backups)
    {
        if (!backup.shape)
            continue;
        if (backup.type == 0)
        {
            GameApi::writeAt<FVector3>(backup.shape, 0x18, { backup.a, backup.b, backup.c });
            GameApi::writeAt<int64_t>(backup.shape, 0x30, backup.d);
        }
        else if (backup.type == 1)
            GameApi::writeAt<int64_t>(backup.shape, 0x18, backup.a);
        else if (backup.type == 2 || backup.type == 4)
        {
            GameApi::writeAt<int64_t>(backup.shape, 0x18, backup.a);
            GameApi::writeAt<int64_t>(backup.shape, 0x20, backup.b);
        }
    }
}

static void *__fastcall HitTest3DHook(void *hitActor, void *hurtActor, bool fixHurtEffectPos)
{
    if (!g_hitTest3DOriginal)
        return nullptr;
    if (g_inHitTestHook || !menu::S.attackRange || !hitActor ||
        hitActor != g_rangeLocalActor || hurtActor == g_rangeLocalActor)
        return g_hitTest3DOriginal(hitActor, hurtActor, fixHurtEffectPos);

    std::vector<RangeShapeBackup> backups;
    void *colliderCom = g_api.offActorColliderCom
        ? GameApi::readAt<void *>(hitActor, g_api.offActorColliderCom) : nullptr;
    void *attackData = (colliderCom && g_api.offColliderAttackData)
        ? GameApi::readAt<void *>(colliderCom, g_api.offColliderAttackData) : nullptr;
    if (!attackData)
        attackData = g_rangeAttackData;
    void *list = attackData ? GameApi::readAt<void *>(attackData, 0x10) : nullptr;
    const int count = list ? GameApi::readAt<int>(list, 0x18) : 0;
    void *items = list ? GameApi::readAt<void *>(list, 0x10) : nullptr;
    if (items && count > 0 && count <= 64)
    {
        const char *data = static_cast<const char *>(items) + 0x20;
        for (int i = 0; i < count; ++i)
        {
            void *colliderData = GameApi::readAt<void *>(
                data, static_cast<size_t>(i) * sizeof(void *));
            if (!colliderData)
                continue;
            void *shape = GameApi::readAt<void *>(colliderData, 0x48);
            BackupAndScaleShape(shape, backups);
        }
    }

    g_inHitTestHook = true;
    void *result = g_hitTest3DOriginal(hitActor, hurtActor, fixHurtEffectPos);
    g_inHitTestHook = false;
    RestoreRangeShapes(backups);
    return result;
}

static void InstallHitTestHook()
{
    if (g_hitTestHookAttempted || !g_api.ready)
        return;
    g_hitTestHookAttempted = true;
    void *target = g_api.hitTest3DMethod;
    if (!target)
    {
        HMODULE gameAssembly = GetModuleHandleW(L"GameAssembly.dll");
        if (gameAssembly)
            target = reinterpret_cast<void *>(
                reinterpret_cast<uintptr_t>(gameAssembly) + 0x7750320);
    }
    if (!target)
    {
        introSkipLog(L"HitTest hook: method not found");
        return;
    }
    const MH_STATUS initStatus = MH_Initialize();
    if (initStatus != MH_OK && initStatus != MH_ERROR_ALREADY_INITIALIZED)
    {
        introSkipLog((L"HitTest hook: MH_Initialize failed status=" +
                      std::to_wstring(initStatus)).c_str());
        return;
    }
    const MH_STATUS createStatus = MH_CreateHook(
        target, reinterpret_cast<void *>(&HitTest3DHook),
        reinterpret_cast<void **>(&g_hitTest3DOriginal));
    if (createStatus != MH_OK)
    {
        introSkipLog((L"HitTest hook: create failed status=" +
                      std::to_wstring(createStatus)).c_str());
        return;
    }
    if (MH_EnableHook(target) != MH_OK)
    {
        MH_RemoveHook(target);
        g_hitTest3DOriginal = nullptr;
        introSkipLog(L"HitTest hook: enable failed");
        return;
    }
    g_hitTestHookInstalled = true;
    introSkipLog(L"HitTest hook: installed (KFCollision3D.HitTest3D)");
}

using SyncBattleHashFn = void (__fastcall *)(void *);
using PVPSyncErrorFn = void (__fastcall *)(void *, void *);

static SyncBattleHashFn g_syncBattleHashOriginal = nullptr;
static PVPSyncErrorFn g_pvpSyncErrorOriginal = nullptr;
static bool g_syncBypassAttempted = false;
static bool g_syncBypassInstalled = false;

static bool SyncBypassActive()
{
    return menu::S.damageHook || menu::S.attackRange;
}

static void __fastcall SyncBattleHashHook(void *self)
{
    if (SyncBypassActive())
        return;
    if (g_syncBattleHashOriginal)
        g_syncBattleHashOriginal(self);
}

static void __fastcall PVPSyncErrorHook(void *self, void *syncCommand)
{
    if (SyncBypassActive())
        return;
    if (g_pvpSyncErrorOriginal)
        g_pvpSyncErrorOriginal(self, syncCommand);
}

static void InstallSyncBypassHooks()
{
    if (g_syncBypassAttempted || !g_api.ready)
        return;
    g_syncBypassAttempted = true;
    HMODULE gameAssembly = GetModuleHandleW(L"GameAssembly.dll");
    void *hashTarget = g_api.syncBattleHashMethod;
    void *errorTarget = g_api.pvpSyncErrorMethod;
    if (!hashTarget && gameAssembly)
        hashTarget = reinterpret_cast<void *>(
            reinterpret_cast<uintptr_t>(gameAssembly) + 0x71C8D60);
    if (!errorTarget && gameAssembly)
        errorTarget = reinterpret_cast<void *>(
            reinterpret_cast<uintptr_t>(gameAssembly) + 0x6D8E8F0);
    if (!hashTarget || !errorTarget)
    {
        introSkipLog(L"SyncBypass hooks: method not found");
        return;
    }
    const MH_STATUS initStatus = MH_Initialize();
    if (initStatus != MH_OK && initStatus != MH_ERROR_ALREADY_INITIALIZED)
    {
        introSkipLog((L"SyncBypass hooks: MH_Initialize failed status=" +
                      std::to_wstring(initStatus)).c_str());
        return;
    }
    MH_STATUS createHash = MH_CreateHook(
        hashTarget, reinterpret_cast<void *>(&SyncBattleHashHook),
        reinterpret_cast<void **>(&g_syncBattleHashOriginal));
    MH_STATUS createError = MH_CreateHook(
        errorTarget, reinterpret_cast<void *>(&PVPSyncErrorHook),
        reinterpret_cast<void **>(&g_pvpSyncErrorOriginal));
    if (createHash != MH_OK || createError != MH_OK)
    {
        if (createHash == MH_OK)
            MH_RemoveHook(hashTarget);
        if (createError == MH_OK)
            MH_RemoveHook(errorTarget);
        g_syncBattleHashOriginal = nullptr;
        g_pvpSyncErrorOriginal = nullptr;
        introSkipLog((L"SyncBypass hooks: create failed hash=" +
                      std::to_wstring(createHash) + L" error=" +
                      std::to_wstring(createError)).c_str());
        return;
    }
    if (MH_EnableHook(hashTarget) != MH_OK ||
        MH_EnableHook(errorTarget) != MH_OK)
    {
        MH_RemoveHook(hashTarget);
        MH_RemoveHook(errorTarget);
        g_syncBattleHashOriginal = nullptr;
        g_pvpSyncErrorOriginal = nullptr;
        introSkipLog(L"SyncBypass hooks: enable failed");
        return;
    }
    g_syncBypassInstalled = true;
    introSkipLog(L"SyncBypass hooks: installed (BattleSyncComponent.SyncBattleHash + LockStepEntry.OnVKeyPVPSyncError)");
}

static int ApplyRangeScale(void *colliderComponent)
{
    if (!colliderComponent || !g_api.offColliderAttackList || !g_api.offLColliderScale)
        return 0;
    void *list = GameApi::readAt<void *>(colliderComponent, g_api.offColliderAttackList);
    if (!list)
        return 0;
    const int count = GameApi::readAt<int>(list, 0x18);
    if (count <= 0 || count > 256)
        return 0;
    void *items = GameApi::readAt<void *>(list, 0x10);
    if (!items)
        return 0;
    const int64_t hugeScale = static_cast<int64_t>(
        10000.0 * 4294967296.0);
    int scaled = 0;
    const char *data = static_cast<const char *>(items) + 0x20;
    for (int i = 0; i < count; ++i)
    {
        void *collider = GameApi::readAt<void *>(data, static_cast<size_t>(i) * sizeof(void *));
        if (!collider)
            continue;
        GameApi::writeAt<int64_t>(collider, g_api.offLColliderScale, hugeScale);
        ++scaled;
    }
    return scaled;
}

static void __fastcall AddAttackColliderHook(void *self, void *attackData, bool needCollider)
{
    if (g_addAttackColliderOriginal)
        g_addAttackColliderOriginal(self, attackData, needCollider);
    if (g_rangeHookInstalled && menu::S.attackRange && self == g_rangeLocalColliderCom)
        ApplyRangeScale(self);
}

static void InstallRangeHook()
{
    if (g_rangeHookAttempted || !g_api.ready)
        return;
    g_rangeHookAttempted = true;
    void *target = g_api.attackAddColliderMethod;
    if (!target)
    {
        HMODULE gameAssembly = GetModuleHandleW(L"GameAssembly.dll");
        if (gameAssembly)
            target = reinterpret_cast<void *>(
                reinterpret_cast<uintptr_t>(gameAssembly) + 0x7723490);
    }
    if (!target)
    {
        introSkipLog(L"Range hook: method not found");
        return;
    }
    const MH_STATUS initStatus = MH_Initialize();
    if (initStatus != MH_OK && initStatus != MH_ERROR_ALREADY_INITIALIZED)
    {
        introSkipLog((L"Range hook: MH_Initialize failed status=" +
                      std::to_wstring(initStatus)).c_str());
        return;
    }
    const MH_STATUS createStatus = MH_CreateHook(
        target, reinterpret_cast<void *>(&AddAttackColliderHook),
        reinterpret_cast<void **>(&g_addAttackColliderOriginal));
    if (createStatus != MH_OK)
    {
        introSkipLog((L"Range hook: create failed status=" +
                      std::to_wstring(createStatus)).c_str());
        return;
    }
    if (MH_EnableHook(target) != MH_OK)
    {
        MH_RemoveHook(target);
        g_addAttackColliderOriginal = nullptr;
        introSkipLog(L"Range hook: enable failed");
        return;
    }
    g_rangeHookInstalled = true;
    introSkipLog(L"Range hook: installed (KFColliderComponent.AddAttackColliderFromData)");
}

static void UpdateAttackRange()
{
    if (!menu::S.attackRange || !g_api.ready)
    {
        g_rangeLocalColliderCom = nullptr;
        g_rangeLocalActor = nullptr;
        g_rangeAttackData = nullptr;
        return;
    }
    void *local = g_api.resolveLocalPlayer();
    if (!local || !g_api.offActorColliderCom)
    {
        g_rangeLocalColliderCom = nullptr;
        g_rangeLocalActor = nullptr;
        g_rangeAttackData = nullptr;
        return;
    }
    g_rangeLocalActor = local;
    g_rangeLocalColliderCom = GameApi::readAt<void *>(local, g_api.offActorColliderCom);
    g_rangeAttackData = (g_rangeLocalColliderCom && g_api.offColliderAttackData)
        ? GameApi::readAt<void *>(g_rangeLocalColliderCom, g_api.offColliderAttackData) : nullptr;
    if (!g_rangeAttackData && g_api.offActorAttackCom && g_api.offAttackInfo && g_api.offAttackColliderData)
    {
        void *attackCom = GameApi::readAt<void *>(local, g_api.offActorAttackCom);
        void *attackInfo = attackCom ? GameApi::readAt<void *>(attackCom, g_api.offAttackInfo) : nullptr;
        if (attackInfo)
            g_rangeAttackData = GameApi::readAt<void *>(attackInfo, g_api.offAttackColliderData);
    }
    if (g_rangeLocalColliderCom)
        ApplyRangeScale(g_rangeLocalColliderCom);
}

static void UpdateFly()
{
    if (!menu::S.espFly)
    {
        g_flyActor = nullptr;
        g_flyMove = nullptr;
        g_flyTargetValid = false;
        g_flyFailureLogged = false;
        return;
    }
    if (!g_api.ready)
        return;
    g_flySetPositionY = g_api.moveSetPositionYMethod;
    if (!g_flySetPositionY)
    {
        HMODULE gameAssembly = GetModuleHandleW(L"GameAssembly.dll");
        if (gameAssembly)
            g_flySetPositionY = reinterpret_cast<void *>(
                reinterpret_cast<uintptr_t>(gameAssembly) + 0x76E8200);
    }
    if (!g_flySetPositionY)
    {
        if (!g_flyFailureLogged)
        {
            g_flyFailureLogged = true;
            WriteFlyLog(SkillLogTimestamp() + L" [Fly] failed method_missing");
        }
        return;
    }
    const size_t moveOffset = g_api.offActorMoveCom ? g_api.offActorMoveCom : 0x100;
    void *actor = g_api.resolveLocalPlayer();
    if (!actor)
    {
        g_flyActor = nullptr;
        g_flyMove = nullptr;
        g_flyTargetValid = false;
        return;
    }
    void *move = GameApi::readAt<void *>(actor, moveOffset);
    if (!move)
    {
        if (!g_flyFailureLogged)
        {
            g_flyFailureLogged = true;
            WriteFlyLog(SkillLogTimestamp() + L" [Fly] failed move_component_missing");
        }
        return;
    }
    g_flyMove = move;
    if (actor != g_flyActor || !g_flyTargetValid)
    {
        V3 pos{};
        if (!g_api.getActorWorldPosition(actor, pos))
            return;
        g_flyActor = actor;
        g_flyTargetY = pos.y;
        g_flyTargetValid = true;
        g_flyLastTick = GetTickCount64();
        g_flyFailureLogged = false;
        WriteFlyLog(SkillLogTimestamp() + L" [Fly] start actor=" +
                    g_api.getActorDisplayName(actor) +
                    L" actorPtr=" + std::to_wstring(reinterpret_cast<uintptr_t>(actor)) +
                    L" move=" + std::to_wstring(reinterpret_cast<uintptr_t>(move)) +
                    L" y=" + std::to_wstring(pos.y) +
                    L" hook=" + std::to_wstring(g_moveTickHookInstalled ? 1 : 0));
    }
    const ULONGLONG now = GetTickCount64();
    const float dt = g_flyLastTick
        ? std::min(0.1f, static_cast<float>(now - g_flyLastTick) / 1000.0f) : 0.016f;
    g_flyLastTick = now;
    const bool up = (GetAsyncKeyState(VK_SPACE) & 0x8000) != 0;
    const bool down = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    if (up && !down)
        g_flyTargetY += 6.0f * dt;
    else if (down && !up)
        g_flyTargetY -= 6.0f * dt;

    if (!g_moveTickHookInstalled && !ApplyFlyPosition(move))
    {
        if (!g_flyFailureLogged)
        {
            g_flyFailureLogged = true;
            WriteFlyLog(SkillLogTimestamp() + L" [Fly] failed set_position_y_exception");
        }
        return;
    }
    if (now - g_flyLastLog >= 1000)
    {
        g_flyLastLog = now;
        V3 current{};
        if (g_api.getActorWorldPosition(actor, current))
            WriteFlyLog(SkillLogTimestamp() + L" [Fly] state targetY=" +
                        std::to_wstring(g_flyTargetY) +
                        L" currentY=" + std::to_wstring(current.y) +
                        L" move=" + std::to_wstring(reinterpret_cast<uintptr_t>(move)) +
                        L" hook=" + std::to_wstring(g_moveTickHookInstalled ? 1 : 0) +
                        L" up=" + std::to_wstring(up ? 1 : 0) +
                        L" down=" + std::to_wstring(down ? 1 : 0));
    }
}

extern "C" __declspec(dllexport) int __stdcall FuckEtwoUseSkill(int slot)
{
    if (slot < 0 || slot > 1)
        return 0;
    g_pendingUseSkillSlot.store(slot);
    return 1;
}

static void RenderLoopHook(void *pipelineAsset, void *loopPointer,
                           void *renderRequest, const void *method)
{
    g_renderLoop(pipelineAsset, loopPointer, renderRequest, method);
    static bool logged = false;
    if (!logged)
    {
        logged = true;
        introSkipLog(L"ESP v3: native render loop entered");
    }
    auto frame = std::make_shared<EspFrame>();
    collectSkeleton(*frame, g_api.getCamera());
    frame->sampleTick = GetTickCount64();
    if (!g_issueEspRenderEvent)
    {
        g_lastEspPrimaryFrameTick.store(frame->sampleTick);
        std::atomic_store(&g_espFrame, std::shared_ptr<const EspFrame>(std::move(frame)));
        return;
    }
    int eventId = static_cast<int>((++g_nextEspFrameId) & 0x7FFFFFFFu);
    {
        std::lock_guard<std::mutex> lock(g_pendingEspFramesMutex);
        if (g_pendingEspFrames.size() >= 16)
        {
            g_pendingEspFrames.clear();
            g_issueEspRenderEvent = nullptr;
            introSkipLog(L"ESP v3: render events not draining; using main-thread frames");
        }
        else
            g_pendingEspFrames.emplace(eventId, frame);
    }
    if (!g_issueEspRenderEvent)
    {
        g_lastEspPrimaryFrameTick.store(frame->sampleTick);
        std::atomic_store(&g_espFrame, std::shared_ptr<const EspFrame>(std::move(frame)));
        return;
    }
    void *callback = reinterpret_cast<void *>(&PublishEspRenderFrame);
    void *args[] = { &callback, &eventId };
    void *exception = nullptr;

    g_api.runtimeInvoke(g_issueEspRenderEvent, nullptr, args, &exception);
    if (exception)
    {
        {
            std::lock_guard<std::mutex> lock(g_pendingEspFramesMutex);
            g_pendingEspFrames.erase(eventId);
        }
        g_issueEspRenderEvent = nullptr;
        g_lastEspPrimaryFrameTick.store(frame->sampleTick);
        std::atomic_store(&g_espFrame, std::shared_ptr<const EspFrame>(std::move(frame)));
        introSkipLog(L"ESP v3: render event failed; using main-thread frames");
    }
}

static void InstallEspRenderLoopHook()
{
    static bool attempted = false;
    if (attempted)
        return;
    attempted = true;
    InstallUseSkillHook();
    InstallActionChangeHook();
    InstallLocalAttackFilter();
    void *klass = g_api.findClass("UnityEngine.Rendering", "RenderPipelineManager");
    void *method = g_api.findMethodInChain(klass, "DoRenderLoop_Internal", 3);
    void *target = method ? GameApi::readAt<void *>(method, 0) : nullptr;
    void *glClass = g_api.findClass("UnityEngine", "GL");
    g_issueEspRenderEvent = g_api.findMethodInChain(glClass, "IssuePluginEvent", 2);
    if (!target)
    {
        introSkipLog(L"ESP v3: render loop unavailable; main-thread timer remains active");
        return;
    }
    const MH_STATUS init = MH_Initialize();
    if (init != MH_OK && init != MH_ERROR_ALREADY_INITIALIZED)
    {
        introSkipLog(L"ESP v3: render hook initialization failed; timer remains active");
        return;
    }
    const MH_STATUS created = MH_CreateHook(target, reinterpret_cast<void *>(&RenderLoopHook),
                                            reinterpret_cast<void **>(&g_renderLoop));
    if (created != MH_OK)
    {
        introSkipLog((L"ESP v3: render hook create failed status=" + std::to_wstring(created)).c_str());
        return;
    }
    if (MH_EnableHook(target) != MH_OK)
    {
        MH_RemoveHook(target);
        g_renderLoop = nullptr;
        introSkipLog(L"ESP v3: render hook enable failed; timer remains active");
        return;
    }
    introSkipLog(L"ESP v3: native render-loop hook installed; timer fallback ready");
}





static const wchar_t *kControllerClass = L"NebulaEspMessages";
static const UINT kSkipLoginMessage = WM_APP + 0x51;
static const UINT_PTR kTutorialTimer = 0x4E51;
static const UINT_PTR kEspSampleTimer = 0x4E52;
static std::atomic<HWND> g_gameHwnd{nullptr};
static WNDPROC g_gameOldWndProc = nullptr;
struct FindWindowCtx
{
    DWORD pid;
    HWND best;
    LONG area;
};

static BOOL CALLBACK FindGameWindowProc(HWND hwnd, LPARAM lparam)
{
    FindWindowCtx *ctx = reinterpret_cast<FindWindowCtx *>(lparam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ctx->pid || !IsWindowVisible(hwnd) || IsIconic(hwnd))
        return TRUE;
    wchar_t cls[128] = {};
    GetClassNameW(hwnd, cls, IM_ARRAYSIZE(cls));
    if (wcscmp(cls, L"NebulaMenu") == 0 ||
        wcscmp(cls, kControllerClass) == 0 ||
        wcscmp(cls, L"NebulaGpuOverlay") == 0)
        return TRUE;
    RECT rc = {};
    GetClientRect(hwnd, &rc);
    LONG area = (rc.right - rc.left) * (rc.bottom - rc.top);
    if (area > ctx->area)
    {
        ctx->area = area;
        ctx->best = hwnd;
    }
    return TRUE;
}

static HWND findGameWindow()
{
    FindWindowCtx ctx{ GetCurrentProcessId(), nullptr, 0 };
    EnumWindows(FindGameWindowProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.best;
}

#include "esp_dodge_input.inl"

static LRESULT CALLBACK GameWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (msg == WM_TIMER && wparam == kEspSampleTimer)
    {
        const ULONGLONG now = GetTickCount64();
        if (!g_api.init())
        {
            ReleaseAutoDodgeInput();
            g_api.releaseAllAutoKeys();
            return 0;
        }
        static bool backendLogged=false;
        if (!backendLogged)
        {
    WriteAutoCombatLog(L"ESP runtime build=continuous-contact-r57-perfect-motion-prediction cd_direct=1 stationary_hold=1 escape=predicted skill_near_contact=1 observed_motion_fallback=1 contact_hold=deadline spawn_birth_pose=1 manual_filter=send3 shift_slot=avatar_left anti_interrupt_grab=1 blue_top=ranked_qe_confirmed_start_retry auto_skill_break=shift206 counterattack_cancel=shift206 counter_input=state_gate_any_window dodge_punish=on_enemy201_attack gap=forced_target_mask_retry_attack chase_timeout=native_start_deadline release=state_or_action_start hold=action_start_or_deadline self_cancel=state_key anti_interrupt=state_key auto_grab=state_key guard_success=block_left_click left_gate=pending_or_moving_or_uncancelable_dodge left_replay=native_attack_cancel_window bot_label=ai_flags icon_cache=gpu_copy_new_texture icon_ready=applied_path dodge_input=new_action_epoch_release attack_gate=owned_left_actions_and_qe_start offense=after_threat_resolution guard_filter=center_atomic_success_live_block generic_movement_dodge=merge_manual body_skill_policy=qe_guard_first_r_dodge_only dispatch=immediate-game-thread collider_clock=simulation motion_forecast=scripted_linear_curve motion_boundary=checked variable_move=1 delegate_receipt=1 input_backend=VKeySendCenter counter_key=LButton grab_key=LButton");
            backendLogged=true;
        }
        InstallUseSkillHook();
        InstallActionChangeHook();
        InstallLocalAttackFilter();
        InstallMoveTickHook();
        InstallDamageHook();
        InstallRangeHook();
        InstallHitTestHook();
        InstallAiVkeySendHook();
        UpdateDamageHookLocal();
        UpdateAttackRange();
        ProcessPendingUseSkillCall();
        UpdateFly();
        if (now - g_lastEspPrimaryFrameTick.load() <= 100)
            return 0;
        auto frame = std::make_shared<EspFrame>();
        collectSkeleton(*frame, g_api.getCamera());
        frame->sampleTick = GetTickCount64();
        std::atomic_store(&g_espFrame, std::shared_ptr<const EspFrame>(std::move(frame)));
        static bool logged = false;
        if (!logged)
        {
            logged = true;
            introSkipLog(L"ESP v3: main-thread timer sampling active");
        }
        return 0;
    }
    if (msg == WM_TIMER && wparam == kTutorialTimer)
    {
        if (g_api.init() && g_api.tickTutorialSkip())
            KillTimer(hwnd, kTutorialTimer);
        return 0;
    }
    if (msg == kSkipLoginMessage)
    {
        if (g_api.init())
        {
            InstallEspRenderLoopHook();
            if (wparam == 2)
            {
                if (g_api.beginTutorialSkip())
                    SetTimer(hwnd, kTutorialTimer, 120, nullptr);
                return 0;
            }
            bool manual = wparam != 0;
            if (manual)
            {
                if (!g_api.skipStoryCg())
                    g_api.skipLoginVideo(true);
            }
            else
                g_api.skipLoginVideo(false);
        }
        return 0;
    }
    if (g_gameOldWndProc)
        return CallWindowProcW(g_gameOldWndProc, hwnd, msg, wparam, lparam);
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

static void ensureGameSubclass(HWND game)
{
    if (game == g_gameHwnd)
        return;
    g_autoInputThread.store(0);
    g_autoDodgeActiveRequest.store(0);
    g_autoDodgeAttackOwner.store(0);
    g_api.cancelAutoAttackInput(0,L"game_window_changed");
    g_autoDodgeRequest.store(0);
    g_autoDodgeSampleTick.store(0);
    ReleaseAutoDodgeInput();
    g_api.releaseAllAutoKeys();
    if (g_gameHwnd && g_gameOldWndProc && IsWindow(g_gameHwnd))
    {
        KillTimer(g_gameHwnd, kEspSampleTimer);
        SetWindowLongPtrW(g_gameHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_gameOldWndProc));
    }
    g_gameHwnd = game;
    g_gameOldWndProc = nullptr;
    if (!game)
        return;
    SetLastError(0);
    LONG_PTR old = SetWindowLongPtrW(game, GWLP_WNDPROC,
                                     reinterpret_cast<LONG_PTR>(&GameWndProc));
    if (old != 0 || GetLastError() == 0)
    {
        g_gameOldWndProc = reinterpret_cast<WNDPROC>(old);
        if (!SetTimer(game, kEspSampleTimer, 16, nullptr))
            introSkipLog(L"ESP v3: fallback timer creation failed");
    }
}

static LRESULT CALLBACK EspControllerWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_ERASEBKGND:
        return 1;
    case WM_TIMER:
    {
        static DWORD lastFind = 0;
        static HWND game = nullptr;
        static bool apiAttached = false;
        static DWORD lastSkipPost = 0;
        DWORD now = GetTickCount();
        if (!game || now - lastFind > 500)
        {
            game = findGameWindow();
            lastFind = now;
        }
        ensureGameSubclass(game);
        if (g_api.init() && !apiAttached)
        {
            g_api.attachCurrentThread();
            apiAttached = true;
        }
        if (!game)
            std::atomic_store(&g_espFrame, std::shared_ptr<const EspFrame>{});
        {
            static bool visionWasDown = false;
            static bool endWasDown = false;
            bool capturing = menu::S.captureMenuKey || menu::S.captureVisionKey || menu::S.captureEndGameKey;
            bool visionDown = menu::S.visionVK > 0 &&
                              (GetAsyncKeyState(menu::S.visionVK) & 0x8000) != 0;
            bool endDown = menu::S.endGameVK > 0 &&
                           (GetAsyncKeyState(menu::S.endGameVK) & 0x8000) != 0;
            if (capturing)
            {
                visionWasDown = visionDown;
                endWasDown = endDown;
            }
            else
            {
                if (visionDown && !visionWasDown)
                {
                    menu::S.esp = !menu::S.esp;
                    menu::settings::Save();
                }
                if (endDown && !endWasDown)
                {
                    menu::settings::Save();
                    ReleaseAutoDodgeInput();
                    g_api.releaseAllAutoKeys();
                    TerminateProcess(GetCurrentProcess(), 0);
                }
                visionWasDown = visionDown;
                endWasDown = endDown;
            }
        }
        {
            static bool f6WasDown = false;
            static bool f7WasDown = false;
            static bool f8WasDown = false;
            static bool f10WasDown = false;
            static bool f11WasDown = false;
            const bool f6Down = (GetAsyncKeyState(VK_F6) & 0x8000) != 0;
            const bool f7Down = (GetAsyncKeyState(VK_F7) & 0x8000) != 0;
            const bool f8Down = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
            const bool f10Down = (GetAsyncKeyState(VK_F10) & 0x8000) != 0;
            const bool f11Down = (GetAsyncKeyState(VK_F11) & 0x8000) != 0;
            if (menu::S.pveEnabled && f6Down && !f6WasDown)
            {
                menu::S.espFly = !menu::S.espFly;
                menu::settings::Save();
                WriteFlyLog(SkillLogTimestamp() + L" [Fly] toggle=" +
                            std::to_wstring(menu::S.espFly ? 1 : 0));
            }
            if (menu::S.pveEnabled && f7Down && !f7WasDown)
            {
                menu::S.damageHook = !menu::S.damageHook;
                menu::settings::Save();
                WriteDamageLog(SkillLogTimestamp() + L" [Damage] toggle=" +
                               std::to_wstring(menu::S.damageHook ? 1 : 0));
            }
            if (menu::S.pveEnabled && f8Down && !f8WasDown)
            {
                menu::S.attackRange = !menu::S.attackRange;
                menu::settings::Save();
                WriteDamageLog(SkillLogTimestamp() + L" [Range] toggle=" +
                            std::to_wstring(menu::S.attackRange ? 1 : 0));
            }
            if (f10Down && !f10WasDown)
            {
                intro_skip::Request();
                introSkipLog(L"Hotkey F10: skip CG requested");
            }
            if (f11Down && !f11WasDown)
            {
                intro_skip::RequestTutorialSkip();
                introSkipLog(L"Hotkey F11: tutorial skip requested");
            }
            f6WasDown = f6Down;
            f7WasDown = f7Down;
            f8WasDown = f8Down;
            f10WasDown = f10Down;
            f11WasDown = f11Down;
        }
        if (game && g_api.ready && now - lastSkipPost > 1000)
        {
            PostMessageW(game, kSkipLoginMessage, 0, 0);
            lastSkipPost = now;
        }
        if (intro_skip::IsRequested() && game && g_api.ready && intro_skip::ConsumeRequest())
            PostMessageW(game, kSkipLoginMessage, 1, 0);
        if (intro_skip::IsTutorialSkipRequested() && game && g_api.ready &&
            intro_skip::ConsumeTutorialSkipRequest())
            PostMessageW(game, kSkipLoginMessage, 2, 0);
        return 0;
    }
    case WM_DESTROY:
        KillTimer(hwnd, 1);
        ReleaseAutoDodgeInput();
        g_api.releaseAllAutoKeys();
        ensureGameSubclass(nullptr);
        std::atomic_store(&g_espFrame, std::shared_ptr<const EspFrame>{});
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

}

DWORD WINAPI EspThread(LPVOID)
{
    introSkipLog(L"ESP v3: render-loop sync + timer fallback + role portraits");
    WriteAutoCombatLog(L"auto combat log initialized");
    menu::settings::Load();
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = EspControllerWndProc;
    wc.hInstance = inst;
    wc.lpszClassName = kControllerClass;
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, kControllerClass, L"", 0,
                                 0, 0, 0, 0, HWND_MESSAGE, nullptr, inst, nullptr);
    if (!hwnd)
        return 1;
    SetTimer(hwnd, 1, 16, nullptr);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

static std::string WideToUtf8(const std::wstring &text)
{
    if (text.empty())
        return {};
    int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                     nullptr, 0, nullptr, nullptr);
    if (length <= 0)
        return {};
    std::string result(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        result.data(), length, nullptr, nullptr);
    return result;
}

static ImU32 ColorRefToImU32(COLORREF color, int alpha = 255)
{
    return IM_COL32(GetRValue(color), GetGValue(color), GetBValue(color), alpha);
}

static ImU32 BoneColorToImU32()
{
    auto channel = [](float value) -> int {
        if (!std::isfinite(value))
            return 0;
        value = std::clamp(value, 0.0f, 1.0f);
        return static_cast<int>(value * 255.0f + 0.5f);
    };
    return IM_COL32(channel(menu::S.espBoneCol[0]),
                    channel(menu::S.espBoneCol[1]),
                    channel(menu::S.espBoneCol[2]), 255);
}

static void AddEspText(ImDrawList *drawList, ImFont *font, float fontSize,
                       const ImVec2 &position, ImU32 color, const std::string &text)
{
    if (!font || text.empty())
        return;
    drawList->AddText(font, fontSize, ImVec2(position.x + 1.0f, position.y + 1.0f),
                      IM_COL32(0, 0, 0, 190), text.c_str());
    drawList->AddText(font, fontSize, position, color, text.c_str());
}

static void AddCenteredEspText(ImDrawList *drawList, ImFont *font, float fontSize,
                               const ImVec2 &center, ImU32 color, const std::string &text)
{
    if (!font || text.empty())
        return;
    ImVec2 size = font->CalcTextSizeA(fontSize, 4096.0f, 0.0f, text.c_str());
    ImVec2 position(center.x - size.x * 0.5f, center.y - size.y * 0.5f);
    drawList->AddText(font, fontSize, ImVec2(position.x + 1.0f, position.y + 1.0f),
                      IM_COL32(0, 0, 0, 190), text.c_str());
    drawList->AddText(font, fontSize, position, color, text.c_str());
}

void DrawEspSkillDetailsImGui()
{
    if (!menu::S.esp || !menu::S.espSkills)
    {
        ImGui::TextDisabled("开启 ESP 和“显示技能状态”后查看。");
        return;
    }
    const auto frame = std::atomic_load(&g_espFrame);
    if (!frame || GetTickCount64() - frame->sampleTick > 1000 || frame->actorSkills.empty())
    {
        ImGui::TextDisabled("当前画面暂无对方技能数据。");
        return;
    }
    ImGui::TextWrapped("点击技能展开详情。攻击数据按技能关联，释放后保留最近观测。范围为碰撞体外包络估算（游戏单位），不代表一定命中。");
    for (const ActorSkillDetails &actor : frame->actorSkills)
    {
        ImGui::PushID(reinterpret_cast<const void *>(actor.actorKey));
        const std::string title = WideToUtf8(actor.title);
        if (ImGui::CollapsingHeader(title.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        {
            if (actor.skills.empty())
                ImGui::TextDisabled("尚未读取到当前技能组。");
            for (size_t i = 0; i < actor.skills.size(); ++i)
            {
                const SkillInfo &skill = actor.skills[i];
                ImGui::PushID(static_cast<int>(i));
                const std::wstring label = (skill.binding.empty() ? std::wstring() : skill.binding + L" · ") +
                    (skill.name.empty() ? L"技能名称未读取" : skill.name);
                const std::string name = WideToUtf8(label);
                const bool open = ImGui::TreeNodeEx("##skill", ImGuiTreeNodeFlags_None,
                                                   "%s  [ID:%d]", name.c_str(), skill.skillId);
                ImGui::SameLine();
                if (skill.usingSkill)
                    ImGui::TextColored(ImVec4(0.96f, 0.71f, 0.24f, 1.0f), "释放中");
                else if (!skill.cdKnown)
                    ImGui::TextDisabled("CD 未知");
                else if (skill.cd > 0.05f)
                    ImGui::Text("CD %.1f", skill.cd);
                else
                    ImGui::TextColored(ImVec4(0.27f, 0.78f, 0.47f, 1.0f), "冷却结束");
                if (open)
                {
                    if (skill.cdKnown)
                        ImGui::Text("剩余 CD：%.2f", skill.cd);
                    else
                        ImGui::TextDisabled("剩余 CD：未知");
                    ImGui::SameLine();
                    if (skill.totalCdKnown)
                        ImGui::Text("总 CD：%.2f", skill.totalCd);
                    else
                        ImGui::TextDisabled("总 CD：未知");
                    const SkillAttackData &observed = skill.attack;
                    if (observed.observedTick)
                    {
                        const AttackSnapshot &attack = observed.sample;
                        if (observed.current)
                            ImGui::TextColored(ImVec4(0.96f, 0.71f, 0.24f, 1.0f), "攻击碰撞数据：当前判定");
                        else
                            ImGui::Text("攻击碰撞数据：最近观测（%.1f 秒前）",
                                static_cast<double>(GetTickCount64() - observed.observedTick) / 1000.0);
                        ImGui::Text("来源技能 ID：%d    攻击事件：%d    配置序号：%d",
                                    attack.skillId, attack.attackId, attack.skillIndex);
                        if (attack.configColliderCount > 0)
                        {
                            if (attack.configRange >= 0.0f)
                                ImGui::Text("AttackInfo 配置范围参考：%.3f    碰撞体：%d",
                                            attack.configRange, attack.configColliderCount);
                            else
                                ImGui::Text("配置碰撞体：%d（形状数据不完整，范围未知）", attack.configColliderCount);
                        }
                        else
                            ImGui::TextDisabled("尚未取得此攻击的碰撞配置。");
                        if (observed.current && attack.activeColliderCount > 0)
                        {
                            if (attack.activeRange >= 0.0f)
                                ImGui::Text("实时范围参考：%.3f    活动碰撞体：%d",
                                            attack.activeRange, attack.activeColliderCount);
                            else
                                ImGui::Text("活动碰撞体：%d（范围未知）", attack.activeColliderCount);
                        }
                        else if (observed.lastActiveRange >= 0.0f)
                            ImGui::Text("最近活动范围参考：%.3f    当时碰撞体：%d",
                                        observed.lastActiveRange, observed.lastActiveColliderCount);
                        else
                            ImGui::TextDisabled("尚未采集到活动碰撞体范围；配置范围仅供参考。");
                        if (observed.current)
                            ImGui::Text("正在命中检测：%s    当前目标是自己：%s",
                                        attack.hitTesting ? "是" : "否", attack.currentAimLocal ? "是" : "否");
                    }
                    else
                        ImGui::TextDisabled("尚未观测到此技能的攻击数据；释放后记录范围。");

                    const EditorSkillData &data = skill.reference;
                    if (data.available)
                    {
                        ImGui::TextUnformatted("编辑器静态参考：");
                        ImGui::Text("攻击距离参考：%.3f    攻击范围参考：%.3f", data.attackDistance, data.attackRange);
                        ImGui::Text("攻击碰撞体数量：%d", data.colliderCount);
                        ImGui::Text("释放时间参考：%.3f    结束时间参考：%.3f", data.releaseTime, data.closeTime);
                        ImGui::Text("开始时间：%d    状态时间：%d", data.startTime, data.stateTime);
                        ImGui::Text("移动时间：%d    移动距离参考：%.3f", data.moveTime, data.moveDistance);
                    }
                    else
                    {
                        switch (data.status)
                        {
                        case SkillReferenceStatus::ApiUnavailable:
                            ImGui::TextDisabled("编辑器静态配置接口暂不可用。");
                            break;
                        case SkillReferenceStatus::TableUnavailable:
                            ImGui::TextDisabled("编辑器静态表未取得；距离 / 释放时间 / 结束时间未知。");
                            break;
                        case SkillReferenceStatus::Ambiguous:
                            ImGui::TextDisabled("此 ID 对应多个编辑器配置，尚未唯一匹配。");
                            break;
                        default:
                            ImGui::TextDisabled("未找到此技能的编辑器静态范围 / 时间配置。");
                            break;
                        }
                    }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
        }
        ImGui::PopID();
    }
}

void DrawEspOverlayImGui()
{
    ImGuiIO &io = ImGui::GetIO();
    ImDrawList *drawList = ImGui::GetBackgroundDrawList();
    ImFont *font = ImGui::GetFont();
    if (!drawList || !font || io.DisplaySize.x <= 0.0f || io.DisplaySize.y <= 0.0f)
        return;

    const float w = io.DisplaySize.x;
    const float h = io.DisplaySize.y;
    const ImU32 boneColor = BoneColorToImU32();
    const float lineWidth = std::max(1.0f, h / 800.0f);

    const auto frame = std::atomic_load(&g_espFrame);
    if (!menu::S.esp || !frame || GetTickCount64() - frame->sampleTick > 100)
        return;
    const auto &segments = frame->segments;
    const auto &boxes = frame->boxes;
    const auto &bars = frame->bars;
    const auto &texts = frame->texts;
    const auto &skillRows = frame->skillRows;
    const auto &panels = frame->panels;
    const auto &avatars = frame->avatars;

    for (const PanelItem &panel : panels)
    {
        drawList->AddRectFilled(ImVec2(panel.x0 * w, panel.y0 * h),
                                ImVec2(panel.x1 * w, panel.y1 * h),
                                IM_COL32(18, 20, 27, 220), 5.0f);
    }
    for (const AvatarItem &avatar : avatars)
    {
        const float size = std::max(1.0f, avatar.size * h);
        const ImVec2 a(avatar.x * w, avatar.y * h);
        const ImVec2 b(a.x + size, a.y + size);
        if (avatar.texture)
        {
            drawList->AddImageRounded(ImTextureRef(avatar.texture), a, b,
                                      ImVec2(avatar.u0, avatar.v0),
                                      ImVec2(avatar.u1, avatar.v1),
                                      IM_COL32(255, 255, 255, 255), 4.0f);
        }
        else
        {
            drawList->AddRectFilled(a, b, IM_COL32(34, 38, 48, 255), 4.0f);
            std::string initial = WideToUtf8(avatar.label);
            AddCenteredEspText(drawList, font, size * 0.48f,
                               ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f),
                               IM_COL32(225, 228, 238, 255), initial);
        }
        drawList->AddRect(a, b, IM_COL32(70, 74, 88, 255), 4.0f);
        if (avatar.shiftKnown)
        {
            const bool ready = avatar.shiftCd <= 0.05f;
            const int seconds = ready ? 0 : static_cast<int>(std::ceil(avatar.shiftCd));
            const std::wstring label = ready ? std::wstring(L"Shift 就绪") :
                L"Shift " + std::to_wstring(seconds);
            const std::string utf8 = WideToUtf8(label);
            const float fontSize = std::max(12.0f, h / 60.0f) * 0.75f;
            const float gap = std::max(4.0f, size * 0.10f);
            const ImVec2 textSize = font->CalcTextSizeA(fontSize, 4096.0f, 0.0f, utf8.c_str());
            const ImVec2 textPos(std::max(2.0f, a.x - gap - textSize.x),
                                 std::max(2.0f, a.y + size * 0.18f));
            AddEspText(drawList, font, fontSize, textPos,
                       ready ? IM_COL32(80, 230, 120, 255) : IM_COL32(255, 190, 80, 255),
                       utf8);
            const float barW = std::max(8.0f, size * 0.62f);
            const float barH = std::max(2.0f, h / 540.0f);
            const float barRight = a.x - gap;
            const ImVec2 barMin(std::max(2.0f, barRight - barW),
                                std::max(2.0f, a.y + size * 0.62f));
            const ImVec2 barMax(barMin.x + barW, barMin.y + barH);
            drawList->AddRectFilled(barMin, barMax, IM_COL32(20, 24, 32, 220), 2.0f);
            float frac = ready ? 1.0f : 0.0f;
            if (!ready && avatar.shiftTotal > 0.01f)
                frac = std::clamp(1.0f - avatar.shiftCd / avatar.shiftTotal, 0.0f, 1.0f);
            if (frac > 0.0f)
                drawList->AddRectFilled(barMin, ImVec2(barMin.x + barW * frac, barMax.y),
                    ready ? IM_COL32(80, 230, 120, 255) : IM_COL32(255, 190, 80, 255), 2.0f);
        }
    }

    for (const Segment &segment : segments)
    {
        drawList->AddLine(ImVec2(segment.x1 * w, segment.y1 * h),
                          ImVec2(segment.x2 * w, segment.y2 * h),
                          boneColor, lineWidth);
    }
    if (menu::S.espHitboxes)
        for (const ShapeSegment &line : frame->shapeSegments)
            drawList->AddLine(ImVec2(line.x1*w,line.y1*h),ImVec2(line.x2*w,line.y2*h),line.color,lineWidth);
    if (menu::S.espEscape)
        for (const EscapeArrow &arrow : frame->escapeArrows)
        {
            const ImVec2 a(arrow.x1*w,arrow.y1*h), b(arrow.x2*w,arrow.y2*h);
            const float dx=b.x-a.x,dy=b.y-a.y;
            const float length=std::sqrt(dx*dx+dy*dy);
            if (length<3) continue;
            const float ux=dx/length,uy=dy/length;
            const float head=std::min(12.f,length*.35f);
            drawList->AddLine(a,b,arrow.color,lineWidth*1.7f);
            drawList->AddLine(b,ImVec2(b.x-head*ux+head*.5f*uy,b.y-head*uy-head*.5f*ux),arrow.color,lineWidth*1.7f);
            drawList->AddLine(b,ImVec2(b.x-head*ux-head*.5f*uy,b.y-head*uy+head*.5f*ux),arrow.color,lineWidth*1.7f);
        }
    for (const BoxItem &box : boxes)
    {
        drawList->AddRect(ImVec2(box.x0 * w, box.y0 * h),
                          ImVec2(box.x1 * w, box.y1 * h),
                          ColorRefToImU32(box.color), 0.0f, 0, lineWidth);
    }
    for (const BarItem &bar : bars)
    {
        const float x = bar.x * w;
        const float y = bar.y * h;
        const float bw = std::max(1.0f, bar.w * w);
        const float bh = std::max(2.0f, bar.h * h);
        int count = std::max(1, bar.segments);
        float gap = count > 1 ? 2.0f : 0.0f;
        float segmentWidth = (bw - gap * static_cast<float>(count - 1)) / static_cast<float>(count);
        if (segmentWidth < 1.0f)
        {
            gap = 0.0f;
            segmentWidth = std::max(1.0f, bw / static_cast<float>(count));
        }
        float units = std::clamp(bar.frac, 0.0f, 1.0f) * static_cast<float>(count);
        for (int s = 0; s < count; ++s)
        {
            const float sx = x + static_cast<float>(s) * (segmentWidth + gap);
            drawList->AddRectFilled(ImVec2(sx, y), ImVec2(sx + segmentWidth, y + bh),
                                    IM_COL32(28, 28, 28, 255));
            float fill = std::clamp(units - static_cast<float>(s), 0.0f, 1.0f);
            if (fill > 0.001f)
            {
                ImU32 fillColor = ColorRefToImU32(bar.color);
                drawList->AddRectFilled(ImVec2(sx, y),
                                        ImVec2(sx + segmentWidth * fill, y + bh),
                                        fillColor);
            }
        }
    }

    for (const SkillRow &row : skillRows)
    {
        const float tile = std::max(16.0f, row.tileSize * h);
        const float gap = std::max(2.0f, tile / 10.0f);
        const float totalWidth = tile * 6.0f + gap * 5.0f;
        const float startX = row.centerX * w - totalWidth * 0.5f;
        const float top = row.topY * h;
        for (int k = 0; k < 6; ++k)
        {
            const SkillTile &skill = row.tiles[k];
            const float x = startX + static_cast<float>(k) * (tile + gap);
            ImU32 border = IM_COL32(55, 58, 70, 255);
            if (skill.present)
            {
                if (skill.usingSkill)
                    border = IM_COL32(245, 180, 60, 255);
                else if (skill.cdFrac > 0.01f)
                    border = IM_COL32(140, 145, 160, 255);
                else
                    border = IM_COL32(70, 200, 120, 255);
            }
            const float rounding = std::max(2.0f, tile / 8.0f);
            drawList->AddRectFilled(ImVec2(x, top), ImVec2(x + tile, top + tile),
                                    IM_COL32(20, 23, 32, 255), rounding);
            drawList->AddRect(ImVec2(x, top), ImVec2(x + tile, top + tile),
                              border, rounding, 0, 1.0f);
            if (skill.icon)
            {
                drawList->AddImage(ImTextureRef(skill.icon),
                                   ImVec2(x, top), ImVec2(x + tile, top + tile),
                                   ImVec2(skill.iconU0, skill.iconV0),
                                   ImVec2(skill.iconU1, skill.iconV1));
            }

            const float maskFrac = skill.cdFrac;
            if (maskFrac > 0.001f)
            {
                drawList->AddRectFilled(ImVec2(x, top),
                                        ImVec2(x + tile, top + tile * maskFrac),
                                        IM_COL32(8, 9, 12, 110), rounding);
            }

            std::wstring centerText;
            if (skill.usingSkill)
                centerText = L"用";
            else if (skill.cdSec > 0)
                centerText = std::to_wstring(skill.cdSec);
            std::string centerUtf8 = WideToUtf8(centerText);
            std::string keyUtf8 = WideToUtf8(skill.key);
            ImU32 centerColor = skill.present ? IM_COL32(235, 240, 250, 255)
                                              : IM_COL32(95, 100, 115, 255);
            ImU32 keyColor = skill.present ? IM_COL32(210, 215, 230, 255)
                                           : IM_COL32(85, 90, 105, 255);
            AddCenteredEspText(drawList, font, tile * 0.50f,
                               ImVec2(x + tile * 0.5f, top + tile * 0.38f),
                               centerColor, centerUtf8);
            AddCenteredEspText(drawList, font, tile * 0.26f,
                               ImVec2(x + tile * 0.5f, top + tile * 0.83f),
                               keyColor, keyUtf8);
        }
    }

    for (const TextItem &text : texts)
    {
        std::string utf8 = WideToUtf8(text.text);
        const float fontSize = std::max(12.0f, h / 60.0f) * text.scale;
        ImVec2 position(text.x * w, text.y * h);
        if (text.align == 1)
        {
            const ImVec2 size = font->CalcTextSizeA(fontSize, 4096.0f, 0.0f, utf8.c_str());
            position.x -= size.x;
        }
        else if (text.align == 2)
        {
            const ImVec2 size = font->CalcTextSizeA(fontSize, 4096.0f, 0.0f, utf8.c_str());
            position.x -= size.x * .5f;
        }
        AddEspText(drawList, font, fontSize,
                   position,
                   ColorRefToImU32(text.color), utf8);
    }
}
