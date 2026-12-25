#pragma once
#include "ECSTypes.h"
#include <DirectXMath.h>
#include <algorithm>
#include <cmath>
#include <vector>
#include <unordered_map>
#include <string>

enum class AnimationState
{
    Idle = 0,
    Walk = 1,
    Run = 2,
    RifleIdle = 3,
    RifleGun = 4,
    RifleRun = 5,
    RifleWalk = 6,
    RifleHipIdle = 7,
    Punch = 8,
    PistolIdle = 9,
    PistolWalk = 10,
    PistolShot = 11,
    CrouchIdle = 12,
    CrouchWalk = 13,
    CrouchPistolIdle = 14,
    CrouchPistolWalk = 15,
    CrouchRifleIdle = 16,
    CrouchRifleWalk = 17,
    Search1 = 18,
    Search2 = 19,
    Search3 = 20,
    RiflePeekLeft = 21,
    RiflePeekRight = 22,
    GetUpBack,
};

struct AnimationBinding
{
    AnimationState state;
    std::string name;
    int index = -1;
};

struct AnimationPoseKey
{
    std::string clip;
    std::string bone;
    int variant = -1; // -1: общий ключ; 0 и выше: конкретный вариант удара.
    float time = 0.0f;
    DirectX::XMFLOAT3 position = {};
    DirectX::XMFLOAT3 rotation = {}; // Углы в градусах, добавляются к исходной анимации.
};

// Virtual Animation Studio controls. They are deliberately not real skeleton
// nodes: translating a deform bone changes its local length and stretches the
// skin. The hand target controls reach, while the elbow pole controls the bend
// plane; both are solved by rotating joints and preserving segment lengths.
inline constexpr const char* kAnimationLeftHandIKControl = "@CTRL_Hand_IK.L";
inline constexpr const char* kAnimationRightHandIKControl = "@CTRL_Hand_IK.R";
inline constexpr const char* kAnimationLeftElbowPoleControl = "@CTRL_Elbow_Pole.L";
inline constexpr const char* kAnimationRightElbowPoleControl = "@CTRL_Elbow_Pole.R";
inline constexpr const char* kAnimationHeadLookIKControl = "@CTRL_Head_Look";

inline bool IsAnimationHandIKControl(const std::string& name)
{
    return name == kAnimationLeftHandIKControl ||
        name == kAnimationRightHandIKControl;
}

inline bool IsRightAnimationHandIKControl(const std::string& name)
{
    return name == kAnimationRightHandIKControl;
}

inline bool IsAnimationElbowPoleControl(const std::string& name)
{
    return name == kAnimationLeftElbowPoleControl ||
        name == kAnimationRightElbowPoleControl;
}

inline bool IsRightAnimationElbowPoleControl(const std::string& name)
{
    return name == kAnimationRightElbowPoleControl;
}

inline bool IsAnimationArmIKControl(const std::string& name)
{
    return IsAnimationHandIKControl(name) ||
        IsAnimationElbowPoleControl(name);
}

inline bool IsAnimationHeadIKControl(const std::string& name)
{
    return name == kAnimationHeadLookIKControl;
}

inline bool IsAnimationIKControl(const std::string& name)
{
    return IsAnimationArmIKControl(name) || IsAnimationHeadIKControl(name);
}

// Virtual counterpart of Blender's CTRL_Fist.L / CTRL_Fist.R. The authored
// control is baked out of the game GLB, so the engine keeps one scalar curve
// and applies the captured Blender finger rotations at runtime.
struct AnimationFistKey
{
    std::string clip;
    int variant = -1;
    float time = 0.0f;
    bool rightHand = false;
    float amount = 0.0f; // -1 opens, 0 keeps the imported clip, 1 closes.
};

// Camera-space adjustment for one first-person clip. Variant -1 is shared;
// numbered variants may use the same GLB clip with different framing.
struct FirstPersonClipOffset
{
    std::string clip;
    int variant = -1;
    DirectX::XMFLOAT3 position = {};
    DirectX::XMFLOAT3 rotation = {}; // Degrees, added to the base view rotation.
};

struct AnimationClipSpeed
{
    std::string clip;
    float speed = 1.0f;
};

struct PunchVariant
{
    std::string name;
    // Эти клипы могут называться одинаково, потому что ищутся в разных GLB:
    // worldClip — в полной модели, firstPersonClip — в модели рук.
    std::string worldClip; // Пустое значение использует обычный Punch binding.
    std::string firstPersonClip; // Проигрывается только на FirstPersonView.
    bool rightHand = false;
    float contactPhase = -1.0f; // Отрицательное значение использует общую настройку игрока.
    float weight = 1.0f; // Относительный шанс выбора; 0 исключает вариант.
    // Runtime punch-IK tuning. Strength < 0 inherits the owner default
    // (PlayerComponent for the player, full correction for an NPC).
    float ikStrength = -1.0f;
    // Local contact point measured from the wrist and an additive wrist
    // rotation applied after the arm reaches the IK target.
    DirectX::XMFLOAT3 fistOffset = {};
    DirectX::XMFLOAT3 handRotation = {}; // Degrees.
    // Aim correction uses the current aim basis: X is sideways, Y is up,
    // and Z moves the target along the punch direction.
    DirectX::XMFLOAT3 aimOffset = {};
    // Explicit model-space elbow bend direction measured from the shoulder.
    // Zero preserves the bend plane authored by the animation. Only the
    // direction matters; the solver normalizes the vector before using it.
    DirectX::XMFLOAT3 elbowPoleOffset = {};
    float armExtension = 0.92f; // Fraction of total arm length used by IK.
    // Normalized clip interval in which punch IK is allowed to affect the arm.
    // The correction fades from zero at start to full at contact, then back to
    // zero at end. Narrowing this window keeps the authored wind-up/recovery.
    float ikStartPhase = 0.0f;
    float ikEndPhase = 1.0f;
};

struct MeleeActionConfig
{
    bool guardEnabled = true;
    std::string guardWorldClip = "Kevin_Melee_Guard";
    std::string guardFirstPersonClip = "Kevin_Melee_Guard";
    // Optional full-body movement clip; empty keeps locomotion plus guard arms.
    std::string guardMoveWorldClip;
    std::string guardMoveFirstPersonClip;
    // Full-body clip below the upper-body punch. Empty uses guardWorldClip
    // for planted fighting feet, for both players and unarmed NPCs.
    std::string attackBaseWorldClip;
    bool attackRequiresGuard = true;
};


// Per actor, never serialized. Depth-first locals are captured before IK.
struct MotionBlend
{
    const void* root = nullptr;
    std::vector<DirectX::XMFLOAT4X4> pose, from;
    size_t cursor = 0;
    int base = -1, upper = -1;
    float elapsed = 0, legs = 0, torso = 0;
    float step = 0, bodySeconds = 0, armSeconds = 0;
    float idleTime = 0, idleWeight = 0, personality = 0;
    bool enabled = false;

    void Begin(const void* skeleton, int nextBase, int nextUpper)
    {
        cursor = 0;
        if (root != skeleton)
        {
            root = skeleton;
            pose.clear();
            from.clear();
        }
        if (base != nextBase || upper != nextUpper)
        {
            from = pose;
            elapsed = 0;
            legs = base != nextBase ? bodySeconds : 0;
            torso = armSeconds;
            base = nextBase;
            upper = nextUpper;
        }
        elapsed += step;
        if (elapsed >= (std::max)(legs, torso)) from.clear();
    }
};

// Four damped modes, in normalized Kevin bind space (Y up, left handed).
// State belongs to the actor. No mutable simulation data lives on a shared mesh.
// Order matches DXFabric v1 in the shirt GLB. Distances are centimetres.
struct FabricZone {
    float stiffness,damping,inertia,limit,gravity,wind,vertical,horizontal;
    int preset=0;
};
inline constexpr FabricZone fabricPresets[] = {
    {17.00f,10.00f,1.00f,2.40f,0.28f,0.36f,1.00f,1.00f,0},
    {25.00f,16.00f,0.55f,1.30f,0.16f,0.12f,0.65f,0.60f,1},
    {29.00f,19.00f,0.40f,0.90f,0.09f,0.07f,0.45f,0.50f,2},
    {13.00f,7.00f,1.28f,3.80f,0.22f,0.85f,1.16f,1.24f,3},
    {23.00f,14.00f,0.68f,1.60f,0.18f,0.16f,0.76f,0.72f,4}
};
struct FabricSettings {
    FabricZone zones[4]{fabricPresets[0],fabricPresets[4],fabricPresets[0],fabricPresets[0]};
    float strength=15;
    float flapLength=22,flapDamping=8,flapInertia=1,flapWind=1;
    bool freeEdge=false;
    std::string kind="SHIRT", label="Shirt";
    std::string regions[4]{};
};
struct ShirtMotion {
    inline static float strengthPercent = 15.f;
    float previous[4]{}, lag[4]{}, speed[4]{};
    bool ready = false;

    void step(const float (&p)[4], float dt) {
        if (dt <= 0.f) return;
        for (int i=0; i<4; ++i) {
            float change = p[i]-previous[i];
            previous[i]=p[i];
            if (!ready || dt>.15f || std::abs(change)>.27f || !std::isfinite(change)) {
                lag[i]=speed[i]=0;
                continue;
            }
            // Exact underdamped spring over dt with the anchor moving linearly.
            const float damping=i<2 ? 10.f : 14.f, omega=i<2 ? 17.f : 23.f;
            const float e=std::exp(-damping*dt), cs=std::cos(omega*dt), sn=std::sin(omega*dt);
            const float x=lag[i]-change*.5f, v=speed[i];
            lag[i]=std::clamp(e*(x*cs+(v+damping*x)*sn/omega)-change*.5f,-.095f,.095f);
            speed[i]=e*(v*cs-(damping*v+(omega*omega+damping*damping)*x)*sn/omega);
        }
        ready=true;
    }
    // Three chained angular springs. A zero mask is the attachment, one the tip.
    float angle[3]{}, angular[3]{}, lastAnchor=0, anchorSpeed=0;
    DirectX::XMFLOAT4 flap[3]{};
    void stepFlap(float anchor,float dt,const FabricSettings& settings,bool reset) {
        if(!(dt>0))return;
        if(reset || dt>.15f || std::abs(anchor-lastAnchor)>.30f){
            for(int j=0;j<3;j++){angle[j]=angular[j]=0;flap[j]={};}
            lastAnchor=anchor;anchorSpeed=0;return;
        }
        float velocity=(anchor-lastAnchor)/dt;
        float accel=std::clamp((velocity-anchorSpeed)/dt,-35.f,35.f);
        lastAnchor=anchor;anchorSpeed=velocity;
        const int steps=std::max<int>(1,int(std::ceil(dt*120.f)));
        const float h=dt/steps;
        for(int sub=0;sub<steps;sub++){
            for(int j=0;j<3;j++){
                const float freq=16.f-2*j;
                float drive=(j?angle[j-1]*.83f:0.f)+(.04f+.025f*j)*std::sin(5*elapsed-.8f*j)*settings.flapWind
                           -accel*(j?.003f:.017f)*settings.flapInertia;
                angular[j]+=h*(freq*freq*(drive-angle[j])-settings.flapDamping*angular[j]);
                angle[j]=std::clamp(angle[j]+h*angular[j],-1.f,1.f);
            }
        }
        float side=0,up=0;
        for(int j=0;j<3;j++){
            float a=std::clamp(angle[j]*settings.strength/15.f,-1.f,1.f);
            side+=std::sin(a)*settings.flapLength/300.f;
            up+=(1-std::cos(a))*settings.flapLength/300.f;
            flap[j]={side*.8f,up,side*.6f,0};
        }
    }
    float elapsed=0;
    void stepFabric(const float (&p)[4], float dt, const FabricSettings& settings) {
        if (!(dt>0.f)) return;
        elapsed=std::fmod(elapsed+dt,628.31853f);
        for(int i=0;i<4;i++){
            const auto& z=settings.zones[i];
            const float change=p[i]-previous[i];
            previous[i]=p[i];
            if (!ready || dt>.15f || std::abs(change)>.27f || !std::isfinite(change)) {
                lag[i]=speed[i]=0; continue;
            }
            const float w=z.stiffness, d=z.damping;
            const float e=std::exp(-d*dt),cs=std::cos(w*dt),sn=std::sin(w*dt);
            const float x=lag[i]-.5f*change,v=speed[i];
            lag[i]=std::clamp(e*(x*cs+(v+d*x)*sn/w)-.5f*change,-.095f,.095f);
            speed[i]=e*(v*cs-(d*v+(w*w+d*d)*x)*sn/w);
        }
        ready=true;
    }
    DirectX::XMFLOAT4 offset(int i,const FabricSettings& settings) const {
        const auto& z=settings.zones[i];
        float t=elapsed*3.1f+i*1.1f;
        float gust=z.wind*(.72f*std::sin(t)+.28f*std::sin(2*t))*.01f;
        float sway=lag[i]*(i<2?.55f:.25f)*z.inertia;
        float x=z.horizontal*(sway*.46f+gust);
        float y=z.vertical*(sway-z.gravity*.01f);
        float f=z.horizontal*(sway*(i<2?.32f:.85f)+.4f*gust);
        const float length=std::sqrt(x*x+y*y+f*f);
        float scale=settings.strength/15.f;
        if(length*scale>z.limit*.01f && length>0) scale=z.limit*.01f/length;
        return {x*scale,y*scale,f*scale,0};
    }
    float weight(int i) const {
        return std::clamp(lag[i]*(i<2 ? 3.6f : 1.65f),-.155f,.155f)
            * std::clamp(strengthPercent,0.f,30.f)*.01f;
    }
};

struct AnimationComponent
{
    MotionBlend motion;
    ShirtMotion shirt;
    std::vector<ShirtMotion> outfitMotion;
    AnimationState currentState = AnimationState::Idle;

    int animationIndex = 0;
    float currentTime = 0.0f;
    // Zero loops the base clip. Peek uses +1 to play and hold, -1 to return.
    int peekPlaybackDirection = 0;
    bool isPlaying = true;
    // Animation stance only. Capsule resizing belongs to the movement system.
    bool crouchPose = false;
    // Поиск: выбранный слот и остаток времени клипа. Это временные данные,
    // а имена трёх клипов хранятся в обычных AnimationBinding ниже.
    int searchAnimationSlot = -1;
    float searchAnimationTimeRemaining = 0.0f;
    bool searchAnimationActive = false;

    // Основная анимация тела и слой рук имеют независимые таймеры.
    int upperBodyAnimationIndex = -1;
    float upperBodyTime = 0.0f;
    std::string upperBodyRoot = "mixamorig:Spine";
    // Состояние воспроизведения выстрела. Удержание кнопки не должно зацикливать
    // отдачу между настоящими выстрелами и оставлять персонажа в позе стрельбы.
    Entity rifleAnimationWeapon = INVALID_ENTITY;
    unsigned int observedShotsFired = 0;
    float rifleShotTimeRemaining = 0.0f;

    // Одноразовая анимация, запрошенная игровой логикой: удар, перезарядка,
    // реакция на попадание и т.п. Контроллер принимает запрос один раз и
    // удерживает клип до завершения, не давая анимациям ожидания или ходьбы
    // его перезаписать.
    AnimationState oneShotState = AnimationState::Idle;
    bool oneShotRequested = false;
    float oneShotTimeRemaining = 0.0f;
    bool leftHandIKApplied = false;
    float leftHandIKError = 0.0f;
    // Runtime-only pose inspection for the socket studio.
    bool socketPreviewEnabled = false;
    bool socketPreviewPlaying = false;
    bool previewSourceOnly = false; // Runtime-only, never serialized.
    bool socketPreviewApplyIK = true;
    // Preview a world/3P clip on the first-person arms by matching its name
    // and phase, then apply the FP component's own pose keys and framing.
    bool socketPreviewFirstPersonFromWorld = false;
    bool socketPreviewPunch = false;
    bool socketPreviewApplyPunchIK = false;
    int socketPreviewPunchVariant = 0;
    int socketPreviewPunchMovement = 0; // Automatic fallback: 0 Idle, 1 Walk, 2 Run.
    bool socketPreviewPunchUseCameraAim = false;
    float socketPreviewPunchAimDistance = 1.25f;
    float socketPreviewPunchAimError = 0.0f;
    // Animation Studio can reproduce the runtime lower-body + upper-body
    // composition while authoring additive keys on either source clip.
    bool socketPreviewBlendEnabled = false;
    int socketPreviewUpperClip = -1;
    float socketPreviewUpperTime = 0.0f;
    bool socketPreviewSyncLayerPhase = true;
    int socketPreviewClip = 0; // Индекс любого импортированного клипа модели.
    float socketPreviewTime = 0.0f;
    std::vector<AnimationPoseKey> poseKeys;
    std::vector<AnimationFistKey> fistKeys;
    std::vector<FirstPersonClipOffset> firstPersonClipOffsets;
    std::vector<AnimationClipSpeed> clipSpeeds;
    int poseVariant = -1;
    std::string profileName; // assets/config/animations/<name>.json, read on scene load.
    MeleeActionConfig meleeActions;
    std::vector<PunchVariant> punchVariants = {
        { "Left jab", "Kevin_Melee_Jab_L", "Kevin_Melee_Jab_L", false, -1.0f, 1.0f },
        { "Right cross", "Kevin_Melee_Cross_R", "Kevin_Melee_Cross_R", true, -1.0f, 1.0f } };

    std::vector<AnimationBinding> animations =
    {
        { AnimationState::Idle, "Idle" },
        { AnimationState::Walk, "Walk" },
        { AnimationState::Run, "Run" },
        { AnimationState::RifleIdle, "" },
        { AnimationState::RifleGun, "" },
        { AnimationState::RifleRun, "Kevin_Rifle_Run" },
        { AnimationState::RifleWalk, "Kevin_Walk_R_I" },
        { AnimationState::RifleHipIdle, "Kevin_Idle_Gun_R_SoftSway" },
        { AnimationState::Punch, "Kevin_Punch.1" },
        { AnimationState::PistolIdle, "Kevin_Pistol_Idle" },
        { AnimationState::PistolWalk, "Kevin_Pistol_Walk" },
        { AnimationState::PistolShot, "Kevin_Pistol_Shot" },
        { AnimationState::CrouchIdle, "Kevin_Crouch_Idle" },
        { AnimationState::CrouchWalk, "Kevin_Crouch_Walk" },
        { AnimationState::CrouchPistolIdle, "Kevin_Crouch_Pistol_Idle" },
        { AnimationState::CrouchPistolWalk, "Kevin_Crouch_Pistol_Walk" },
        { AnimationState::CrouchRifleIdle, "Kevin_Crouch_Rifle_Idle" },
        { AnimationState::CrouchRifleWalk, "Kevin_Crouch_Rifle_Walk" },
        { AnimationState::RiflePeekLeft, "Kevin_Rifle_Peek_Left" },
        { AnimationState::RiflePeekRight, "Kevin_Rifle_Peek_Right" },
        // Пустой слот пропускается. Пока клипы не назначены, NPC просто стоит.
        { AnimationState::Search1, "" },
        { AnimationState::Search2, "" },
        { AnimationState::Search3, "" },
        { AnimationState::GetUpBack, "Kevin_GetUp" }
    };

    std::vector<DirectX::XMFLOAT4X4> finalBoneMatrices;
    // Per-instance overrides by glTF target name. Erase to resume pose driving.
    std::unordered_map<std::string, float> shapeKeyWeights;

    float GetClipSpeed(const std::string& clip) const
    {
        for (const auto& setting : clipSpeeds)
            if (setting.clip == clip && std::isfinite(setting.speed))
                return std::clamp(setting.speed, 0.1f, 5.0f);
        return 1.0f;
    }
};
