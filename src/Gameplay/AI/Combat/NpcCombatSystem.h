#pragma once

#include <cmath>
#include <algorithm>
#include <vector>
#include <ECSRegistry.h>

#include "Gameplay/AI/Components/NPCComponents.h"
#include "Components.h"
#include "Physics/PhysicsRaycast.h"
#include "PhysicsDebugRenderer.h"
#include "Gameplay/Combat/WeaponComponent.h"
#include "Gameplay/Combat/WeaponSystem.h"
#include "Gameplay/AI/Decisions/NpcCombatDecisionRules.h"
#include "Gameplay/AI/Combat/NpcEngagementPosition.h"
#include "Gameplay/AI/Combat/NpcCombatMath.h"
#include "Gameplay/AI/Components/NpcCombatModules.h"
#include "Gameplay/AI/Navigation/NpcNavMeshSystem.h"
#include "Gameplay/AI/Debug/NpcBattleTelemetry.h"
#include "Animation/AnimationComponent.h"
#include "Render/Model/assimpmodelclass.h"

// =============================================================================
// NpcCombatSystem — зрение, выбор противника и переходы боя
// =============================================================================
//
// Эта система НЕ выпускает пулю и НЕ двигает capsule. За кадр она:
//
//   1. сохраняет видимую цель либо выбирает ближайшего из видимых врагов;
//   2. проверяет дальность, сектор зрения и видимость частей текущей позы;
//   3. запоминает подтверждённую позицию, скорость и видимую перезарядку;
//   4. обновляет targetEntity, targetVisible и visibleAimPoint;
//   5. переводит brain в Chasing/Attacking/Searching;
//   6. сбрасывает накопленное прицеливание, когда его условия перестают выполняться.
//
// Затем StateSystem исполняет движение, а NpcRangedCombatSystem отдельно
// проверяет оружие, дуло и безопасную линию огня перед реальным выстрелом.
// Такое разделение важно: «я вижу врага» ещё не означает «можно стрелять».
//
// НИКОГДА не подставляй Transform скрытой цели в lastKnownPosition. Иначе NPC
// начнёт честно рисовать поиск, но фактически будет видеть игрока сквозь стены.
class NpcCombatSystem
{
public:
    // registry — все компоненты мира; deltaTime — секунды текущего кадра;
    // dynamicsWorld — Bullet-мир для лучей видимости; debugRenderer/settings
    // только визуализируют проверки и не влияют на принятие решения.
    static void Update(
        ECSRegistry& registry,
        float deltaTime,
        btDynamicsWorld* dynamicsWorld,
        PhysicsDebugRenderer* debugRenderer,
        const PhysicsDebugSettings& debugSettings)
    {
        const NpcBattleTelemetry::Scope telemetry(NpcBattleTelemetry::TimedSection::Perception);
        struct Actor
        {
            Entity entity;
            FactionId faction;
            const TransformComponent* transform;
        };
        struct Candidate
        {
            const Actor* actor;
            float distanceSquared;
        };
        std::vector<Actor> roster;
        std::vector<Candidate> candidates;
        bool rosterReady = false;

        // Life, faction and transforms stay stable during the perception pass.
        // Share one roster across all observers. Its use is limited to proposing
        // candidates for personal FOV/ray checks, never to updating hidden memory.
        const auto prepareRoster = [&]
        {
            if (rosterReady)
                return;
            rosterReady = true;
            registry.ForEach<FactionComponent, TransformComponent>(
                [&](Entity entity, const FactionComponent& faction, const TransformComponent& transform)
                {
                    if (!registry.HasComponent<ActiveComponent>(entity) ||
                        (!registry.HasComponent<NPCComponent>(entity) &&
                            !registry.HasComponent<PlayerComponent>(entity)))
                        return;
                    const auto* vitals = registry.GetComponent<CharacterVitalsComponent>(entity);
                    if (vitals && vitals->health > 0.0f)
                        roster.push_back({entity, faction.faction, &transform});
                });
            std::sort(roster.begin(), roster.end(), [](const Actor& a, const Actor& b)
            {
                return a.entity < b.entity;
            });
            candidates.reserve(roster.size());
        };

        registry.ForEach<NPCCombatComponent>(
            [&](Entity npcEntity, NPCCombatComponent& combat)
            {

                const auto* modules =
                    registry.GetComponent<NpcCombatModulesComponent>(npcEntity);
                auto* brain =
                    registry.GetComponent<NpcBrainComponent>(npcEntity);
                auto* tactical =
                    registry.GetComponent<NpcTacticalComponent>(npcEntity);

                // Фиксация позиции обязана стареть даже при выключенном зрении
                // или раннем выходе из восприятия. Жизненным циклом полей
                // занимается отдельный модуль, а не эта система восприятия.
                NpcEngagementPosition::Tick(tactical, deltaTime);
                combat.TickTargetObservation(deltaTime);

                if (!NpcCombatModuleOperational(
                    modules,
                    NpcCombatModule::Perception))
                {
                    combat.targetVisible = false;
                    combat.rangedAimTime = 0.0f;
                    combat.observedReloadTime = 0.0f;
                    combat.rangedStatus = "Perception module disabled";
                    if (tactical)
                        tactical->movingAimTime = 0.0f;
                    if (brain)
                    {
                        UpdateLostTargetMemory(
                            registry,
                            npcEntity,
                            combat,
                            *brain,
                            deltaTime);
                    }
                    return;
                }

                const auto* npcData = registry.GetComponent<NPCComponent>(npcEntity);
                const auto* npcTransform = registry.GetComponent<TransformComponent>(npcEntity);
                const auto* observerFaction = registry.GetComponent<FactionComponent>(npcEntity);
                if (!npcData || !brain || !npcTransform || !observerFaction ||
                    !registry.HasComponent<ActiveComponent>(npcEntity))
                {
                    combat.targetVisible = false;
                    combat.rangedAimTime = 0.0f;
                    return;
                }
                if (brain->command.IsActive())
                {
                    combat.targetVisible = false;
                    combat.rangedAimTime = 0.0f;
                    return;
                }

                combat.stanceTimeRemaining = (std::max)(0.0f,
                    combat.stanceTimeRemaining - (std::max)(0.0f, deltaTime));
                XMFLOAT3 eye = OffsetHeight(npcTransform->position, 1.6f);
                TryGetSightBone(registry, npcEntity, *npcTransform, "mixamorig:Head", 0.08f, eye);

                prepareRoster();
                const auto remembered = std::lower_bound(roster.begin(), roster.end(), combat.targetEntity,
                    [](const Actor& actor, Entity target) { return actor.entity < target; });
                const bool rememberedTargetAlive = remembered != roster.end() &&
                    remembered->entity == combat.targetEntity && remembered->entity != npcEntity &&
                    AreEnemies(observerFaction->faction, remembered->faction);
                if (!rememberedTargetAlive && combat.targetEntity != INVALID_ENTITY)
                {
                    combat.ForgetTarget();
                    NpcEngagementPosition::Release(tactical);
                    if (tactical)
                        tactical->ResetContactPhase();
                }

                const auto inRange = [&](float distanceSquared) {
                    // Broad phase leaves room for the body pose offset.
                    // CanSeePoint applies the exact range to each point.
                    return NpcCombatMath::IsWithinDistanceSquared(
                        distanceSquared, combat.seeRange + 2.5f);
                };

                const auto canSee = [&](const XMFLOAT3& point, Entity target, bool debug)
                {
                    return CanSeePoint(eye, point, npcTransform->rotation.y, combat,
                        npcEntity, target, dynamicsWorld, debug ? debugRenderer : nullptr,
                        debugSettings);
                };
                Entity bestTargetEntity = INVALID_ENTITY;
                const TransformComponent* targetTransform = nullptr;
                const Actor* playerThreat = nullptr;
                if (combat.recentPlayerThreat != INVALID_ENTITY)
                {
                    const auto found = std::lower_bound(roster.begin(), roster.end(),
                        combat.recentPlayerThreat,
                        [](const Actor& actor, Entity target) { return actor.entity < target; });
                    if (found != roster.end() &&
                        found->entity == combat.recentPlayerThreat &&
                        registry.HasComponent<PlayerComponent>(found->entity) &&
                        AreEnemies(observerFaction->faction, found->faction))
                        playerThreat = &*found;
                }
                const auto observe = [&](const Actor& actor)
                {
                    const auto* transform = actor.transform;
                    XMFLOAT3 chest = OffsetHeight(transform->position, 1.0f);
                    XMFLOAT3 hips = OffsetHeight(transform->position, 0.55f);
                    const auto* camera = registry.GetComponent<PlayCameraComponent>(actor.entity);
                    XMFLOAT3 head = OffsetHeight(transform->position,
                        camera ? camera->firstPersonEyeOffset.y : 1.6f);
                    TryGetSightBone(registry, actor.entity, *transform, "mixamorig:Spine2", 0.08f, chest);
                    TryGetSightBone(registry, actor.entity, *transform, "mixamorig:Head", 0.08f, head);
                    TryGetSightBone(registry, actor.entity, *transform, "mixamorig:Hips", 0.0f, hips);

                    // У выглядывающего NPC голова смещается за край стены,
                    // хотя центр капсулы остаётся прежним. Лучи идут в текущую
                    // позу модели, с прежними высотами для сущностей без рига.
                    for (const XMFLOAT3& point : {chest, head, hips})
                    {
                        if (!canSee(point, actor.entity, true))
                            continue;
                        combat.visibleAimPoint = point;
                        bestTargetEntity = actor.entity;
                        targetTransform = transform;
                        return true;
                    }
                    return false;
                };

                // После ухода игрока за укрытие NPC вправе стрелять в другого
                // видимого врага. Но короткая память об игроке заставляет
                // периодически проверить его снова, даже когда бот всё ещё
                // перед глазами. Скрытый Transform не становится контактом:
                // смена цели возможна только через обычные лучи observe().
                const bool keepCloseFocus = rememberedTargetAlive && combat.targetVisible &&
                    NpcCombatMath::IsWithinDistanceSquared(NpcCombatMath::DistanceSquared(
                        npcTransform->position, combat.lastKnownPosition), 6.0f);
                if (!keepCloseFocus && combat.recentPlayerThreat != INVALID_ENTITY &&
                    (combat.recentPlayerThreat != combat.targetEntity ||
                        (tactical && tactical->role == NpcSquadRole::Flanker &&
                            !combat.targetVisible)) &&
                    combat.playerThreatProbeTime <= 0.0f)
                {
                    combat.playerThreatProbeTime = 0.2f;
                    if (playerThreat &&
                        inRange(NpcCombatMath::DistanceSquared(npcTransform->position,
                            playerThreat->transform->position)))
                        observe(*playerThreat);
                }
                const bool guardPlayerFlank = !keepCloseFocus && playerThreat && !targetTransform &&
                    tactical && tactical->role == NpcSquadRole::Flanker &&
                    combat.recentPlayerThreatTime > 0.0f;
                if (guardPlayerFlank && combat.targetEntity != playerThreat->entity)
                {
                    // Другой видимый враг не стирает последний лично увиденный
                    // фланг. Один боец группы проверяет старый сектор, пока
                    // напарник может продолжать бой с текущей целью.
                    combat.SelectVisibleTarget(playerThreat->entity);
                    combat.lastKnownPosition = combat.recentPlayerThreatPosition;
                    combat.hasLastKnownPosition = true;
                    combat.targetVisible = false;
                }

                // The locked target already has priority over the broad phase
                // sort. A confirmed contact therefore costs one lookup and no
                // scan of other actors. On loss, preserve the baseline order
                // of candidates by squared distance and Entity tie-break.
                if (!targetTransform && rememberedTargetAlive &&
                    (!guardPlayerFlank || remembered->entity == playerThreat->entity))
                {
                    NpcBattleTelemetry::PerceptionCandidate();
                    if (inRange(NpcCombatMath::DistanceSquared(npcTransform->position,
                        remembered->transform->position)))
                        observe(*remembered);
                }
                // Recheck nearby contacts at 4 Hz. Only observe() may commit a
                // challenger. A blocked ray preserves the confirmed aim point.
                const bool probeClose = targetTransform && bestTargetEntity == combat.targetEntity &&
                    combat.focusHoldTime <= 0.0f && combat.closeProbeTime <= 0.0f &&
                    roster.size() > 2;
                if ((!targetTransform && !guardPlayerFlank) || probeClose)
                {
                    if (probeClose)
                        combat.closeProbeTime = 0.25f;
                    const float lockedSq = probeClose ? NpcCombatMath::DistanceSquared(
                        npcTransform->position, targetTransform->position) : 0.0f;
                    candidates.clear();
                    for (const Actor& actor : roster)
                    {
                        if (actor.entity == npcEntity || actor.entity == combat.targetEntity)
                            continue;
                        NpcBattleTelemetry::PerceptionCandidate();
                        if (!AreEnemies(observerFaction->faction, actor.faction))
                            continue;
                        const float distanceSquared = NpcCombatMath::DistanceSquared(
                            npcTransform->position, actor.transform->position);
                        if (inRange(distanceSquared) && (!probeClose ||
                            NpcCombatMath::IsCloseChallenger(lockedSq, distanceSquared)))
                            candidates.push_back({&actor, distanceSquared});
                    }
                    if (candidates.size() > 1)
                    {
                        NpcBattleTelemetry::PerceptionSort();
                        std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b)
                        {
                            if (a.distanceSquared == b.distanceSquared)
                                return a.actor->entity < b.actor->entity;
                            return a.distanceSquared < b.distanceSquared;
                        });
                    }
                    for (const Candidate& candidate : candidates)
                        if (observe(*candidate.actor))
                            break;
                }

                // Начиная с этого блока, цель подтверждена только при заполнении
                // указателя через observe. Таймеры следующего шага опираются на этот факт.
                const bool entityVisible = targetTransform != nullptr;
                const bool wasTargetVisible = combat.targetVisible;

                // Предыдущую видимость можно переиспользовать только для той же
                // цели. Иначе скорость новой цели вычислилась бы из позиции старой.
                const bool targetChanged = combat.targetEntity != bestTargetEntity;
                const bool previouslyVisible = !targetChanged && wasTargetVisible;
                const bool wasRechecking = combat.IsRecheckingContact();
                combat.targetVisible = entityVisible;
                const bool lostContactThisFrame =
                    wasTargetVisible && !entityVisible;

                if (lostContactThisFrame && tactical)
                {
                    const bool hasAssignedCover =
                        tactical->reservedCover != INVALID_ENTITY ||
                        tactical->dynamicCoverActive;
                    const bool coverAutomationEnabled =
                        NpcCombatModuleOperational(
                            modules,
                            NpcCombatModule::CoverSelection);
                    const bool usingCoverPosition =
                        tactical->exposed ||
                        tactical->movingToPeek ||
                        brain->state == NpcState::InCover ||
                        (brain->state == NpcState::TakingCover &&
                            !tactical->travellingToAssignedCover);
                    if (hasAssignedCover && usingCoverPosition &&
                        coverAutomationEnabled &&
                        !tactical->debugForcedCoverAction)
                        tactical->BeginContactLoss();
                    else
                        tactical->ResetContactPhase();
                }
                if (entityVisible && targetChanged)
                {
                    combat.SelectVisibleTarget(bestTargetEntity);
                    // The shot budget and pause belong to the weapon burst.
                    // A new target must not refill a partially spent burst.
                    if (tactical)
                        tactical->movingAimTime = 0.0f;
                }
                if (tactical)
                {
                    // Здесь виден режим движения предыдущего кадра. В момент
                    // выстрела тот же фильтр проверит уже применённое движение.
                    const auto* movement = registry.GetComponent<CharacterMovement>(npcEntity);
                    const bool movingFireEnabled =
                        NpcCombatModuleOperational(
                            modules,
                            NpcCombatModule::MovingFire);
                    tactical->movingAimTime = movingFireEnabled && movement &&
                        NpcCombatDecisionRules::CanUseMovingFire(
                            brain->state, entityVisible, *movement)
                        ? tactical->movingAimTime + (std::max)(0.0f, deltaTime)
                        : 0.0f;
                }

                if (entityVisible)
                {
                    if (registry.HasComponent<PlayerComponent>(bestTargetEntity))
                    {
                        combat.recentPlayerThreat = bestTargetEntity;
                        combat.recentPlayerThreatTime = 8.0f;
                        combat.recentPlayerThreatPosition = targetTransform->position;
                    }
                    if (tactical)
                        tactical->suppressionShotsRemaining = 2;
                    const auto* weapon = registry.GetComponent<WeaponComponent>(
                        WeaponSystem::GetEquippedWeaponEntity(registry, npcEntity));
                    // Обновляем факт и скорость только здесь, после проверки
                    // зрения. При скрытой цели её текущая позиция в память не идёт.
                    combat.ObserveVisibleTarget(targetTransform->position,
                        deltaTime, previouslyVisible, weapon != nullptr);

                    if (tactical && !previouslyVisible)
                        tactical->ResetContactPhase();

                    // Новая цель или контакт после полноценного поиска начинают
                    // новый бюджет секторов. Мелькание на краю стены его не сбрасывает.
                    if (tactical && !previouslyVisible && (targetChanged || !wasRechecking))
                    {
                        tactical->searchSectorsAssigned = 0;
                        tactical->searchRouteFailures = 0;
                        tactical->searchRetryTime = 0.0f;
                        tactical->searchingSector = false;
                        tactical->hasLastSearchDestination = false;
                    }

                    // Состояние перезарядки доступно как игровой сигнал лишь
                    // пока наблюдатель видит кисть. За стеной короткое окно
                    // стареет само и не сверяется с таймером чужого оружия.
                    XMFLOAT3 hand{};
                    if ((TryGetSightBone(registry, bestTargetEntity, *targetTransform,
                             "mixamorig:RightHand", 0.0f, hand) && canSee(hand, bestTargetEntity, false)) ||
                        (TryGetSightBone(registry, bestTargetEntity, *targetTransform,
                             "mixamorig:LeftHand", 0.0f, hand) && canSee(hand, bestTargetEntity, false)))
                    {
                        const auto* targetWeapon = registry.GetComponent<WeaponComponent>(
                            WeaponSystem::GetEquippedWeaponEntity(registry, bestTargetEntity));
                        combat.ObserveReload(targetWeapon && targetWeapon->isReloading);
                    }

                    const float targetDistanceSquared =
                        NpcCombatMath::DistanceSquared(npcTransform->position, targetTransform->position);
                    const bool unarmed = weapon == nullptr;
                    const bool wasAttacking = brain->state == NpcState::Attacking;
                    const float shootingRange = weapon ? (std::max)(0.0f,
                        (std::min)(combat.rangedAttackRange, weapon->range)) : 0.0f;
                    const bool attackStance = unarmed
                        ? combat.ShouldHoldMeleeStance(targetDistanceSquared, wasAttacking)
                        : targetDistanceSquared <= shootingRange * shootingRange;
                    if (unarmed && attackStance && !wasAttacking)
                        combat.EnterMeleeStance();
                    const bool executingCoverOrder = tactical &&
                        (tactical->reservedCover != INVALID_ENTITY ||
                            tactical->dynamicCoverActive) &&
                        !tactical->exposed &&
                        (brain->state == NpcState::TakingCover ||
                            brain->state == NpcState::InCover);
                    // Обычная реакция зрения не должна каждый кадр отменять
                    // уже назначенный путь к укрытию. На peek-фазе exposed=true,
                    // поэтому там снова разрешена стандартная атака.
                    if (!executingCoverOrder)
                    {
                        const bool engagementEnabled =
                            NpcCombatModuleOperational(
                                modules,
                                NpcCombatModule::Engagement);
                        const bool pursuitEnabled =
                            NpcCombatModuleOperational(
                                modules,
                                NpcCombatModule::Pursuit);
                        if (attackStance && engagementEnabled)
                        {
                            // Подходящая дистанция и личная видимость образуют
                            // огневую позицию. Её координата фиксируется один раз,
                            // а таймер обновляется каждый видимый кадр. Поэтому
                            // краткое исчезновение цели не вызывает погоню.
                            NpcEngagementPosition::Refresh(
                                tactical,
                                npcTransform->position);
                            brain->state = NpcState::Attacking;
                        }
                        else if (pursuitEnabled)
                        {
                            // Цель видна, но находится вне рабочей дистанции.
                            // Старая позиция больше не удерживается: после
                            // сближения NPC должен запомнить уже новое место.
                            NpcEngagementPosition::Release(tactical);
                            brain->state = NpcState::Chasing;
                        }
                        else
                        {
                            NpcEngagementPosition::Release(tactical);
                            brain->state = NpcState::Idle;
                        }
                    }
                }
                else if (combat.targetEntity != INVALID_ENTITY)
                {
                    const bool pursuitEnabled =
                        NpcCombatModuleOperational(
                            modules,
                            NpcCombatModule::Pursuit);
                    const bool searchEnabled =
                        NpcCombatModuleOperational(
                            modules,
                            NpcCombatModule::Search);

                    if (!pursuitEnabled && !searchEnabled)
                    {
                        combat.ForgetTarget();
                        NpcEngagementPosition::Release(tactical);
                        if (tactical)
                        {
                            tactical->ResetContactPhase();
                            tactical->searchingSector = false;
                            tactical->hasFlankTarget = false;
                            tactical->searchSectorsAssigned = 0;
                            tactical->searchRouteFailures = 0;
                            tactical->searchRetryTime = 0.0f;
                        }
                        brain->state = NpcState::Idle;
                        NpcNavMeshSystem::InvalidatePath(npcEntity);
                        return;
                    }

                    if (!pursuitEnabled && searchEnabled &&
                        brain->state == NpcState::Idle)
                    {
                        brain->state = NpcState::Searching;
                    }

                    UpdateLostTargetMemory(
                        registry,
                        npcEntity,
                        combat,
                        *brain,
                        deltaTime);
                }

                // Накопление прицеливания разрешено только стоящему стрелку
                // с видимой целью. В остальных состояниях начнём его заново.
                if (!combat.targetVisible ||
                    brain->state != NpcState::Attacking ||
                    !NpcCombatModuleOperational(
                        modules,
                        NpcCombatModule::Engagement) ||
                    !NpcCombatModuleOperational(
                        modules,
                        NpcCombatModule::StationaryFire))
                    combat.rangedAimTime = 0.0f;

            });
    }

private:
    static XMFLOAT3 OffsetHeight(XMFLOAT3 point, float height)
    {
        point.y += height;
        return point;
    }

    static bool TryGetSightBone(ECSRegistry& registry, Entity entity,
        const TransformComponent& transform, const char* bone, float height, XMFLOAT3& point)
    {
        const auto* mesh = registry.GetComponent<MeshRendererComponent>(entity);
        const auto* animation = registry.GetComponent<AnimationComponent>(entity);
        DirectX::XMMATRIX boneTransform;
        if (!mesh || !mesh->model || !animation ||
            !mesh->model->TryGetBoneModelTransform(*animation, bone, boneTransform))
            return false;

        DirectX::XMStoreFloat3(&point, DirectX::XMVector3TransformCoord(
            DirectX::XMVectorSet(0.0f, height, 0.0f, 1.0f),
            boneTransform * transform.GetWorldMatrix()));
        return true;
    }

    static bool CanSeePoint(const XMFLOAT3& eye, const XMFLOAT3& point,
        float yaw, const NPCCombatComponent& combat, Entity observer, Entity target,
        btDynamicsWorld* world, PhysicsDebugRenderer* debugRenderer,
        const PhysicsDebugSettings& debugSettings)
    {
        const XMFLOAT3 offset{point.x - eye.x, point.y - eye.y, point.z - eye.z};
        const float horizontalSquared = offset.x * offset.x + offset.z * offset.z;
        const float squared = horizontalSquared + offset.y * offset.y;
        if (!world || squared <= 0.000001f ||
            !NpcCombatMath::IsWithinDistanceSquared(squared, combat.seeRange) ||
            (!NpcCombatDecisionRules::HasCloseProximityAwareness(
                horizontalSquared, combat.closeAwarenessRange) &&
                !NpcCombatMath::IsInsideViewCone(yaw, offset.x, offset.z, combat.fieldOfViewDegrees)))
            return false;

        const float distance = std::sqrt(squared);
        const XMFLOAT3 direction{offset.x / distance, offset.y / distance, offset.z / distance};
        PhysicsRaycastHit hit{};
        PhysicsRaycast::CastRay(eye, direction, world, distance, observer, nullptr, hit);
        const bool visible = !hit.collisionObject || hit.entity == target;
        NpcBattleTelemetry::PerceptionRay(visible);
        if (debugRenderer && debugSettings.showNpcSightRays)
            debugRenderer->AddNpcSightRay(eye, hit.collisionObject ? hit.position : point,
                visible, debugSettings.npcSightRayLifetime);
        return visible;
    }

    static void UpdateLostTargetMemory(
        ECSRegistry& registry,
        Entity npcEntity,
        NPCCombatComponent& combat,
        NpcBrainComponent& brain,
        float deltaTime)
    {
        // Забывание принадлежит памяти/поиску, а не зрению. Поэтому этот код
        // выполняется и при выключенном Perception: отключённый сенсор не должен
        // превращать последнюю позицию в вечное знание.
        if (combat.IsRecheckingContact() || brain.state != NpcState::Searching ||
            !combat.searchPlanReady ||
            combat.investigatingPrediction)
        {
            return;
        }

        combat.timeSinceTargetSeen += (std::max)(0.0f, deltaTime);
        auto* searchTactical =
            registry.GetComponent<NpcTacticalComponent>(npcEntity);
        const int searchSectorLimit = !searchTactical
            ? 0
            : searchTactical->activeStyle == NpcTacticalStyle::Assault
                ? 3
                : searchTactical->activeStyle == NpcTacticalStyle::Balanced
                    ? 1
                    : 0;
        const bool sectorsPending = searchTactical &&
            WeaponSystem::GetEquippedWeaponEntity(registry, npcEntity) !=
                INVALID_ENTITY &&
            (searchTactical->hasFlankTarget ||
                (searchTactical->searchSectorsAssigned < searchSectorLimit &&
                    searchTactical->searchRouteFailures < 10));
        if (sectorsPending ||
            combat.timeSinceTargetSeen < combat.loseTargetDelay ||
            combat.searchTurnRemaining > 0.0f)
        {
            return;
        }

        combat.ForgetTarget();
        if (searchTactical)
        {
            searchTactical->ResetContactPhase();
            searchTactical->searchingSector = false;
            searchTactical->hasFlankTarget = false;
        }
        brain.state = NpcState::Idle;
        NpcNavMeshSystem::InvalidatePath(npcEntity);
    }
};
