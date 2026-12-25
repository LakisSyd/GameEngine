#pragma once

#include <algorithm>
#include "Gameplay/AI/Components/NPCComponents.h"
#include "ECSRegistry.h"
#include "Gameplay/AI/Navigation/NpcNavMeshSystem.h"
#include "Gameplay/AI/Navigation/NpcRouteGeometry.h"
#include "Gameplay/AI/Decisions/NpcCombatDecisionRules.h"
#include "Gameplay/AI/Cover/NpcCoverLifecycle.h"
#include "Gameplay/AI/Cover/NpcCoverTransitionDecision.h"
#include "Gameplay/AI/Cover/NpcTacticalTimers.h"
#include "Gameplay/Combat/WeaponSystem.h"
#include "Gameplay/AI/Cover/NpcCoverQuery.h"
#include "Gameplay/AI/Decisions/NpcTacticalDecisionSystem.h"
#include <cmath>
#include <optional>

// Координатор ЖИЗНЕННОГО ЦИКЛА индивидуального укрытия.
//
// Этот файл связывает три независимых слоя:
//   * NpcTacticalDecisionSystem решает, НУЖНО ли укрытие;
//   * NpcCoverQuery решает, ГДЕ находится лучшая защищённая позиция;
//   * NpcCoverTransitionDecision сравнивает текущее A с альтернативой B;
//   * StateSystem физически исполняет записанный сюда moveTarget.
//
// Внутри остаются только фазы поведения:
//   выбор → движение → ожидание за стеной → peek → возврат/сравнение/смена.
// Проверки кандидатов намеренно находятся в NpcCoverQuery.h, чтобы новый способ
// поиска можно было подключить как ещё один поставщик результата.
//
// reservedCover — это БРОНЬ ОТ ДВОЙНОГО НАЗНАЧЕНИЯ: пока Entity хранится в
// NpcTacticalComponent одного бойца, координатор не должен отдавать ту же точку
// другому. rejectedCover + rejectedCoverTimer — короткий чёрный список, чтобы
// застрявший NPC не выбирал одну и ту же плохую точку каждый кадр.
// При плановой смене reservedCover НЕ очищается до сравнения: иначе хорошее A
// исчезло бы из решения, а плохое B победило бы просто как «лучшее оставшееся».
//
// ВАЖНО: flankTarget — не Cover Point. Это временная точка на NavMesh для
// обхода сбоку; она не обещает физическую защиту и не резервируется как укрытие.
class NpcCoverSystem
{
public:
    // Один кадр управления фазами индивидуального укрытия.
    // registry хранит состояния, deltaTime обновляет runtime-таймеры, world
    // передаётся NpcCoverQuery для проверки физической защиты.
    static void Update(
        ECSRegistry& registry,
        float deltaTime,
        btDynamicsWorld* world)
    {
        // Для raycast нужен физический мир. Некорректное время также нельзя
        // использовать для обновления таймеров тактического компонента.
        if (!world || !std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return;
        }

        // NPCCombatComponent означает, что сущность участвует в боевом цикле.
        registry.ForEach<NPCCombatComponent>(
            [&](Entity npcEntity, NPCCombatComponent& combat)
            {
                // Получаем все данные, необходимые именно для выбора укрытия.
                auto* npcBrain =
                    registry.GetComponent<NpcBrainComponent>(npcEntity);

                auto* npcTactical =
                    registry.GetComponent<NpcTacticalComponent>(npcEntity);

                const auto* npcFaction =
                    registry.GetComponent<FactionComponent>(npcEntity);

                const auto* npcTransform =
                    registry.GetComponent<TransformComponent>(npcEntity);

                const auto* npc =
                    registry.GetComponent<NPCComponent>(npcEntity);

                const auto* vitals =
                    registry.GetComponent<CharacterVitalsComponent>(npcEntity);

                // Сущность без полного набора индивидуального AI пропускаем.
                if (!npc ||
                    !npcBrain ||
                    !npcTactical ||
                    !npcFaction ||
                    !npcTransform ||
                    !vitals)
                {
                    return;
                }

                const bool waitedForBuddy = npcTactical->waitingForSquadReload;
                npcTactical->waitingForSquadReload = false;

                // Меняем диагностический текст только при реальном переходе.
                // Так Inspector объясняет текущее решение, а Capture создаёт
                // одну запись в журнале вместо одинаковой строки каждый кадр.
                const auto setTacticalStatus =
                    [&](const char* status, const char* transition)
                    {
                        SetTacticalStatus(*npcTactical, status, transition);
                    };

                const auto* modules =
                    registry.GetComponent<NpcCombatModulesComponent>(npcEntity);

                // Обновляем время до любых ранних выходов из выбора укрытия. Из
                // результата ниже нужен факт попадания для проверки защиты.
                const auto threatSignal = NpcTacticalTimers::Advance(
                    *npcTactical, npcBrain->state, deltaTime);
                const bool receivedDamage = threatSignal.wasHit;

                // Пока укрытием владеет Combat Lab, автоматический селектор не
                // меняет его за спиной пользователя. Движение, коллизии и
                // ручные Peek/Return по-прежнему исполняются StateSystem.
                if (npcTactical->debugForcedCoverAction)
                {
                    setTacticalStatus(
                        "Combat Lab owns the current cover order",
                        "Automatic cover decisions paused for forced testing");
                    return;
                }

                if (modules && !modules->coverSelection)
                {
                    setTacticalStatus(
                        "Cover selection module disabled",
                        "Combat Lab disabled automatic cover decisions");
                    return;
                }

                // Выключенный или мёртвый NPC решений больше не принимает.
                if (!registry.HasComponent<ActiveComponent>(npcEntity))
                {
                    setTacticalStatus(
                        "Cover logic inactive: NPC entity is disabled",
                        "NPC became inactive");
                    return;
                }

                if (vitals->health <= 0.0f)
                {
                    setTacticalStatus(
                        "Cover logic inactive: NPC is dead",
                        "NPC can no longer make tactical decisions");
                    return;
                }

                // Ручная команда имеет приоритет над автономным выбором укрытия.
                if (npcBrain->command.IsActive())
                {
                    setTacticalStatus(
                        "Cover logic paused by manual command",
                        "Manual command has priority over autonomous cover");
                    return;
                }

                // Для выбора защиты нужна существующая активная цель.
                if (combat.targetEntity == INVALID_ENTITY ||
                    !registry.IsAlive(combat.targetEntity) ||
                    !registry.HasComponent<ActiveComponent>(combat.targetEntity))
                {
                    setTacticalStatus(
                        "Cover idle: no active combat target",
                        "No enemy is currently selected");
                    return;
                }

                // Не читаем Transform скрытой цели. Укрытие оценивается только
                // относительно последней позиции, которую NPC реально наблюдал.
                if (!combat.hasLastKnownPosition)
                {
                    setTacticalStatus(
                        "Cover idle: target position is not confirmed",
                        "NPC has no personally observed target position");
                    return;
                }
                if (npcTactical->coverSeparationEnemy != combat.targetEntity)
                {
                    npcTactical->coverSeparationEnemy = combat.targetEntity;
                    npcTactical->coverSeparationAttempts = 0;
                    npcTactical->coverSeparationCooldown = 0.0f;
                }
                if (npcTactical->coverSeparationActive)
                {
                    setTacticalStatus("Separating before another cover search",
                        "The prior protected routes crossed a visible opponent");
                    return;
                }

                // Защищаемся только от сущности вражеской фракции.
                const auto* targetFaction =
                    registry.GetComponent<FactionComponent>(combat.targetEntity);

                if (!targetFaction ||
                    !AreEnemies(npcFaction->faction, targetFaction->faction))
                {
                    setTacticalStatus(
                        "Cover idle: selected target is not an enemy",
                        "Faction check rejected the combat target");
                    return;
                }

                // Выбираем индивидуальный стиль только по известным самому NPC
                // данным. Transform скрытой цели здесь намеренно не читается:
                // иначе AI снова будет постоянно знать, где находится игрок.
                if (!modules || modules->automaticTactics)
                {
                    NpcTacticalDecisionSystem::UpdateStyle(
                        *npcTactical,
                        npcTransform->position,
                        combat,
                        npcEntity,
                        npcBrain->state);
                }

                // Авторское укрытие хранит Entity в reservedCover. Динамическое
                // укрытие Entity не имеет, поэтому учитываем отдельный флаг.
                const bool hasCurrentCover =
                    npcTactical->reservedCover != INVALID_ENTITY ||
                    npcTactical->dynamicCoverActive;
                bool forceCoverReevaluation = false;
                // true означает мягкую смену: старое укрытие всё ещё валидно
                // и остаётся зарезервированным до сравнения с альтернативой.
                bool compareAlternativeWithCurrentCover = false;

                if (combat.targetVisible && npcTactical->HasActiveContactPhase())
                    npcTactical->ResetContactPhase();

                if (!hasCurrentCover && npcTactical->HasActiveContactPhase())
                {
                    npcTactical->ResetContactPhase();
                    npcBrain->state = NpcState::Searching;
                    NpcNavMeshSystem::InvalidatePath(npcEntity);
                    setTacticalStatus(
                        "Searching after contact loss without cover",
                        "The reserved cover disappeared before observation");
                    return;
                }

                const auto orderReturnBehindCover =
                    [&](const char* status, const char* transition)
                    {
                        const bool orderChanged =
                            npcBrain->state != NpcState::TakingCover ||
                            npcTactical->movingToPeek ||
                            npcTactical->exposed ||
                            npcTactical->wantsPeek;
                        npcTactical->isPeeking = false;
                        npcTactical->wantsPeek = false;
                        npcTactical->peekState =
                            NpcTacticalComponent::PeekSide::none;
                        npcTactical->exposed = false;
                        npcTactical->movingToPeek = false;
                        npcTactical->moveTarget = npcTactical->coverPosition;
                        npcBrain->state = NpcState::TakingCover;
                        if (orderChanged)
                            NpcNavMeshSystem::InvalidatePath(npcEntity);
                        setTacticalStatus(status, transition);
                    };

                if (npcTactical->contactPhase ==
                    NpcTacticalComponent::ContactPhase::ReturnToCover)
                {
                    const bool alreadyProtected =
                        npcBrain->state == NpcState::InCover &&
                        !npcTactical->exposed &&
                        !npcTactical->movingToPeek;
                    if (alreadyProtected)
                    {
                        const float observationDelay =
                            npcTactical->activeStyle == NpcTacticalStyle::Defensive
                                ? 0.35f : 0.15f;
                        npcTactical->BeginContactObservation(observationDelay);
                        setTacticalStatus(
                            "Preparing one contact observation",
                            "Reached protected cover after losing sight");
                    }
                    else
                    {
                        orderReturnBehindCover(
                            "Returning after visual contact loss",
                            "A remembered cover position remains available");
                    }
                    return;
                }

                if (npcTactical->contactPhase ==
                    NpcTacticalComponent::ContactPhase::HandOffToSearch)
                {
                    const bool alreadyProtected =
                        npcBrain->state == NpcState::InCover &&
                        !npcTactical->exposed &&
                        !npcTactical->movingToPeek;
                    if (alreadyProtected)
                    {
                        npcTactical->ResetContactPhase();
                        npcBrain->state = NpcState::Searching;
                        NpcNavMeshSystem::InvalidatePath(npcEntity);
                        setTacticalStatus(
                            "Searching after the observation peek",
                            "The remembered position was not reacquired");
                    }
                    else
                    {
                        orderReturnBehindCover(
                            "Returning after contact observation",
                            "Search begins only after reaching protection");
                    }
                    return;
                }

                const auto* routeContact = combat.RecentRouteContact();
                const char* crossingReason = combat.targetVisible
                    ? "Cover route crosses a visible opponent"
                    : "Cover route crosses a recent personal sighting";
                // Own impairments affect the position ranking even when the
                // author selected an aggressive style. No enemy data is added.
                npcTactical->injuryCaution = vitals->body.NeedsProtection(vitals->maxHealth) ? 1.0f
                    : std::clamp((1.0f - vitals->body.MovementScale(vitals->maxHealth)) +
                        (vitals->body.AimDelayScale(vitals->maxHealth) - 1.0f) * 0.5f, 0.0f, 1.0f);
                const float healthRouteLimit = NpcCoverRouteLengthLimit(
                    npcTactical->underFireTime > 0.0f, vitals->health, vitals->maxHealth);
                float routeLimit = npcTactical->injuryCaution >= 1.0f
                    ? (std::min)(8.0f, healthRouteLimit) : healthRouteLimit;
                // Пока пара уже держит контакт, здоровый флангер не должен
                // бежать к далёкой стене ради идеального угла. Если рядом
                // нет защиты, запасной маршрут к напарнику и совместный огонь
                // остаются доступными. Под обстрелом лимит побега не сужаем.
                if (npcTactical->role == NpcSquadRole::Flanker &&
                    npcTactical->squadBuddy != INVALID_ENTITY &&
                    (npcTactical->squadCoveringFireReady ||
                        npcTactical->squadHintTime > 0.0f) &&
                    npcTactical->underFireTime <= 0.0f)
                    routeLimit = (std::min)(8.0f, routeLimit);
                bool squadFlankSearchPending = false;
                if (npcTactical->squadFlankContact != combat.targetEntity)
                {
                    npcTactical->squadFlankContact = combat.targetEntity;
                    npcTactical->squadFlankRetryTimer = 0.0f;
                    npcTactical->squadFlankOrder = false;
                }
                const bool needsSquadFlank =
                    npcTactical->role == NpcSquadRole::Flanker &&
                    npcTactical->squadCoveringFireReady &&
                    npcTactical->squadFlankRetryTimer <= 0.0f &&
                    combat.targetVisible &&
                    !NpcCombatDecisionRules::HasUsefulSquadCrossfire(
                        *npcTactical,
                        npcTransform->position,
                        combat.lastKnownPosition);
                if (hasCurrentCover && needsSquadFlank &&
                    (!modules || modules->coverReposition))
                {
                    // Запоминаем решение ещё на огневой точке. Когда NPC
                    // вернётся за стену, личная видимость может уже пропасть,
                    // но выданный приказ на безопасную смену угла сохранится.
                    npcTactical->coverChangeRequested = true;
                    npcTactical->squadFlankOrder = true;
                    npcTactical->coverHoldTimer = 0.0f;
                }

                if (hasCurrentCover)
                {
                    // Если другая система уже вывела NPC из Attacking, peek
                    // считается прерванным немедленно. Defensive сначала
                    // возвращается за стену, остальные стили освобождают точку
                    // и продолжают движение — без залипшего exposed/peekPose.
                    // Validate committed transfers at a bounded rate as the
                    // observed NPC moves. Peek and return phases have their own policy.
                    if (npcTactical->travellingToAssignedCover &&
                        npcBrain->state == NpcState::TakingCover)
                    {
                        const char* failure = nullptr;
                        npcTactical->coverRouteCheckTimer -= deltaTime;
                        if (npcTactical->coverRouteCheckTimer <= 0.0f)
                        {
                            npcTactical->coverRouteCheckTimer = 0.15f;
                            if (routeContact || std::isfinite(routeLimit))
                            {
                                std::vector<DirectX::XMFLOAT3> route;
                                DirectX::XMFLOAT3 reachable{};
                                if (NpcNavMeshSystem::FindReachablePoint(registry,
                                    npcBrain->currentRoom, npcTransform->position,
                                    npcTactical->moveTarget, reachable, &route))
                                {
                                    const auto travel = NpcRouteGeometry::Assess(route, routeContact);
                                    npcTactical->lastCoverRouteLength = travel.length;
                                    if (travel.crossesContact)
                                        failure = crossingReason;
                                    else if (travel.length > routeLimit)
                                        failure = npcTactical->coverTravelHits >= 2
                                            ? "Repeated hits on a long cover route"
                                            : "Cover route exceeds the wounded escape budget";
                                }
                            }
                        }
                        if (failure)
                        {
                            npcTactical->lastCoverRouteDecision = failure;
                            setTacticalStatus("Aborted unsafe cover route", failure);
                            if (NpcBattleTelemetry::active)
                                NpcBattleTelemetry::RecordDecision({
                                    npcEntity, npcBrain->state, "cover_route_safety", "abort",
                                    failure, "Stop the unsafe cover transfer", "reservation_released",
                                    "rule", {{"keep_route", false}, {"abort", true}}
                                });
                            ReleaseCurrentCover(*npcTactical);
                            npcTactical->decisionTimer = (std::max)(0.5f, npcTactical->decisionInterval);
                            npcBrain->state = combat.targetVisible &&
                                NpcCombatModuleOperational(modules, NpcCombatModule::Engagement)
                                ? NpcState::Attacking : NpcState::Idle;
                            NpcNavMeshSystem::InvalidatePath(npcEntity);
                            return;
                        }
                    }

                    if (npcTactical->exposed &&
                        npcTactical->contactPhase !=
                            NpcTacticalComponent::ContactPhase::ObserveFromCover &&
                        npcBrain->state != NpcState::Attacking)
                    {
                        npcTactical->isPeeking = false;
                        npcTactical->wantsPeek = false;
                        npcTactical->peekState =
                            NpcTacticalComponent::PeekSide::none;


                        npcTactical->exposed = false;
                        npcTactical->movingToPeek = false;
                        npcTactical->moveTarget =
                            npcTactical->coverPosition;
                        npcBrain->state = NpcState::TakingCover;
                        NpcNavMeshSystem::InvalidatePath(npcEntity);
                        setTacticalStatus(
                            "Returning after interrupted peek",
                            "Interrupted peek returns to reserved cover before another decision");
                        return;
                    }

                    // У авторской точки берём настроенную высоту защиты.
                    // Динамическая позиция проверяется на уровне корпуса стоящего
                    // NPC: низкая стенка пока не считается полноценной защитой.
                    const auto* currentCover =
                        npcTactical->reservedCover != INVALID_ENTITY
                            ? registry.GetComponent<NpcCoverPointComponent>(
                                npcTactical->reservedCover)
                            : nullptr;

                    const bool coverEntityValid =
                        npcTactical->dynamicCoverActive ||
                        (registry.IsAlive(npcTactical->reservedCover) &&
                            currentCover && currentCover->enabled);

                    const float protectionHeight = currentCover
                        ? currentCover->protectionHeight
                        : (npcTactical->coverUsesCrouch ? 1.10f : 1.25f);

                    // Занятую позицию проверяем по месту, где реально остановился NPC.
                    // Истечение допуска после потери защиты разрешает сменить назначение.
                    npcTactical->coverValidationCooldown -= deltaTime;
                    bool protectionValid = coverEntityValid &&
                        npcTactical->coverValidationFailureTime <= 0.0f;
                    if (coverEntityValid && (npcTactical->coverValidationCooldown <= 0.0f || receivedDamage))
                    {
                        // При ожидании проверяем фактическое положение капсулы.
                        // Во время выхода и возврата оцениваем саму точку укрытия.
                        const bool waiting = npcBrain->state == NpcState::InCover;
                        const auto& position = waiting
                            ? npcTransform->position : npcTactical->coverPosition;
                        const auto* body = registry.GetComponent<CharacterController>(npcEntity);
                        NpcCoverProtection::Assessment assessment;
                        protectionValid = NpcCoverProtection::IsProtected(*world,
                            combat.lastKnownPosition, position, protectionHeight,
                            body ? body->capsuleRadius : 0.4f, npcTactical->coverUsesCrouch, &assessment);
                        npcTactical->currentProtectionRays = assessment.rays;
                        for (int zone = 0; zone < 3; ++zone)
                            npcTactical->currentBodyProtection[zone] = assessment.tested[zone]
                                ? float(assessment.blocked[zone]) / assessment.tested[zone] : 0.0f;
                        npcTactical->coverValidationCooldown = 0.15f;
                        const bool fullyExposed = assessment.blocked[0] == 0 &&
                            assessment.blocked[1] == 0 && assessment.blocked[2] == 0;
                        if (!protectionValid && (receivedDamage || fullyExposed) && waiting)
                            npcTactical->coverValidationFailureTime =
                                npcTactical->coverValidationGraceDuration + deltaTime;
                    }

                    // Один неудачный raycast ещё не доказывает, что позиция
                    // действительно раскрыта. Например, луч мог на один кадр
                    // пройти возле края движущегося коллайдера.
                    // A reserved destination is evaluated for route safety above.
                    // Its cover grace starts only after the NPC actually arrives;
                    // counting failed protection while still crossing open floor
                    // caused an immediate release and another cover sprint.
                    if (npcTactical->travellingToAssignedCover || protectionValid)
                    {
                        npcTactical->coverValidationFailureTime = 0.0f;
                    }
                    else
                    {
                        npcTactical->coverValidationFailureTime += deltaTime;
                    }

                    const bool coverStillValid =
                        protectionValid ||
                        npcTactical->coverValidationFailureTime <
                            (std::max)(0.0f,
                                npcTactical->coverValidationGraceDuration);

                    if (coverStillValid)
                    {
                        if (npcTactical->contactPhase ==
                            NpcTacticalComponent::ContactPhase::ObserveFromCover)
                        {
                            if (npcTactical->movingToPeek)
                                return;

                            if (npcTactical->exposed)
                            {
                                if (npcTactical->contactPhaseTimer > 0.0f)
                                    return;

                                npcTactical->BeginContactSearchHandoff();
                                orderReturnBehindCover(
                                    "Returning after one contact observation",
                                    "No target was reacquired from the peek position");
                                return;
                            }

                            const bool waitingBehindCover =
                                npcBrain->state == NpcState::InCover &&
                                !npcTactical->movingToPeek;
                            if (!waitingBehindCover)
                            {
                                if (npcBrain->state != NpcState::TakingCover)
                                {
                                    npcTactical->BeginContactSearchHandoff();
                                    orderReturnBehindCover(
                                        "Recovering an interrupted contact observation",
                                        "The observation state ended outside protection");
                                }
                                return;
                            }
                            if (npcTactical->contactPhaseTimer > 0.0f)
                            {
                                return;
                            }

                            const bool peekEnabled =
                                !modules || modules->peekCycle;
                            if (!peekEnabled ||
                                npcTactical->contactObservationAttempts > 0)
                            {
                                npcTactical->ResetContactPhase();
                                npcBrain->state = NpcState::Searching;
                                NpcNavMeshSystem::InvalidatePath(npcEntity);
                                setTacticalStatus(
                                    "Searching without another observation",
                                    peekEnabled
                                        ? "The one-observation budget was consumed"
                                        : "The peek module is disabled");
                                return;
                            }

                            npcTactical->firedFromCurrentPeek = false;
                            npcTactical->firstPeekPending = false;
                            npcTactical->movingToPeek = true;
                            npcTactical->wantsPeek = true;
                            npcTactical->moveTarget = npcTactical->peekPosition;
                            npcBrain->state = NpcState::TakingCover;
                            setTacticalStatus(
                                "Checking the last known position from cover",
                                "Starting the single lost-contact observation peek");
                            NpcNavMeshSystem::InvalidatePath(npcEntity);
                            return;
                        }

                        const bool hitWhileExposed =
                            receivedDamage && npcTactical->exposed;

                        const bool exposureExpired =
                            npcTactical->phaseTimer <= 0.0f;

                        const bool defensiveLostContact =
                            npcTactical->activeStyle ==
                                NpcTacticalStyle::Defensive &&
                            !combat.targetVisible &&
                            !combat.IsRecheckingContact();

                        // Возвращаемся за стену после окна огня или сразу после
                        // попадания. Скобки обязательны: hitWhileExposed не должен
                        // срабатывать для NPC, который вообще не выглядывал.
                        if (npcTactical->exposed &&
                            ((npcBrain->state == NpcState::Attacking &&
                                (exposureExpired || hitWhileExposed)) ||
                                defensiveLostContact))
                        {
                            // Peek считается полезным циклом только после
                            // реального ответного выстрела. Раньше один таймер
                            // увеличивал completedPeekCount даже у подавленного
                            // NPC, который не успевал нажать на спуск.
                            if (npcTactical->firedFromCurrentPeek)
                                ++npcTactical->completedPeekCount;

                            // Только попадание, а не обычное окончание таймера,
                            // делает выглядывание неудачным.
                            if (hitWhileExposed)
                                ++npcTactical->failedPeekCount;
                            if (hitWhileExposed || !npcTactical->firedFromCurrentPeek)
                                ++npcTactical->ineffectivePeekCount;
                            else
                                npcTactical->ineffectivePeekCount = 0;

                            // Two unproductive openings request a nearby change
                            // only after returning behind the wall. Remember the
                            // opening, so a new candidate cannot retry it immediately.
                            if (npcTactical->ineffectivePeekCount >= 2 &&
                                (!modules || modules->coverReposition))
                            {
                                npcTactical->blockedPeekPosition = npcTactical->peekPosition;
                                npcTactical->blockedPeekTime = 8.0f;
                                npcTactical->localCoverChangeRequested = true;
                            }

                            // The next hidden phase receives a deterministic
                            // pause from this NPC's own RNG. No other character's
                            // state influences the cadence.
                            npcBrain->randomState = npcBrain->randomState * 1664525u + 1013904223u;
                            const float variation = static_cast<float>(
                                (npcBrain->randomState >> 8) & 0xFFFFu) / 65535.0f;
                            npcTactical->pendingPeekDelay = 0.15f + variation * 0.65f +
                                (hitWhileExposed ? 0.6f : 0.0f) +
                                (vitals->body.NeedsProtection(vitals->maxHealth) ? 0.5f : 0.0f);

                            // A successful opening is evidence for keeping this
                            // reservation. Failed openings and lost protection
                            // have their own local and global recovery paths.
                            npcTactical->coverChangeRequested =
                                npcTactical->squadFlankOrder ||
                                ((!modules || modules->coverReposition) &&
                                    NpcCombatDecisionRules::ShouldRelocateAfterFailedPeeks(
                                        npcTactical->failedPeekCount,
                                        npcTactical->failedPeeksBeforeRelocate));

                            // Следующий выход должен самостоятельно подтвердить
                            // свой выстрел и не наследовать успех прошлой фазы.
                            npcTactical->firedFromCurrentPeek = false;

                            npcTactical->isPeeking = false;
                            npcTactical->wantsPeek = false;
                            npcTactical->exposed = false;
                            npcTactical->movingToPeek = false;
                            npcTactical->moveTarget = npcTactical->coverPosition;
                            npcBrain->state = NpcState::TakingCover;
                            NpcNavMeshSystem::InvalidatePath(npcEntity);
                            setTacticalStatus(
                                "Returning behind cover",
                                defensiveLostContact
                                    ? "Defensive style lost visual contact"
                                    : hitWhileExposed
                                    ? "Hit while exposed"
                                    : "Exposure timer expired");
                        }

                        // Запрошенную смену выполняем лишь после минимального
                        // времени удержания позиции и только из защищённой фазы.
                        // Это убирает бесконечный бег «дошёл — выстрелил — убежал».
                        const bool waitingBehindCover =
                            npcBrain->state == NpcState::InCover &&
                            !npcTactical->exposed && !npcTactical->movingToPeek;
                        const bool peekEnabled = !modules || modules->peekCycle;
                        const auto* weapon = waitingBehindCover && peekEnabled
                            ? registry.GetComponent<WeaponComponent>(
                                WeaponSystem::GetEquippedWeaponEntity(registry, npcEntity))
                            : nullptr;
                        if (waitingBehindCover && npcTactical->pendingPeekDelay > 0.0f)
                        {
                            npcTactical->phaseTimer += npcTactical->pendingPeekDelay;
                            npcTactical->pendingPeekDelay = 0.0f;
                        }

                        // The shared weapon API owns the reload timer and ammo
                        // transfer. An AI request is limited to a protected,
                        // stationary phase with a genuinely low loaded magazine.
                        const auto* locomotion = registry.GetComponent<CharacterMovement>(npcEntity);
                        const bool wantsPartialReload = protectionValid && weapon && !weapon->isReloading &&
                            locomotion && !locomotion->isMoving && weapon->magazineSize > 0 &&
                            weapon->ammoInMagazine > 0 &&
                            weapon->ammoInMagazine <= (std::max)(1, weapon->magazineSize / 4) &&
                            weapon->reserveAmmo > 0;
                        // Read the buddy's live reload on the simulation thread. A reload
                        // started earlier in this tick is already visible to the second NPC.
                        if (wantsPartialReload && npcTactical->squadBuddy != INVALID_ENTITY)
                        {
                            const auto* buddyWeapon = registry.GetComponent<WeaponComponent>(
                                WeaponSystem::GetEquippedWeaponEntity(registry, npcTactical->squadBuddy));
                            npcTactical->waitingForSquadReload = buddyWeapon && buddyWeapon->isReloading;
                            if (npcTactical->waitingForSquadReload && !waitedForBuddy && NpcBattleTelemetry::active)
                                NpcBattleTelemetry::RecordDecision({
                                    npcEntity, npcBrain->state, "squad_reload", "wait_for_partner",
                                    "The assigned partner is already reloading",
                                    "Keep the remaining rounds available", "partial_reload_deferred",
                                    "rule", {{"wait_for_partner", true}, {"reload", false}}
                                });
                        }
                        if (wantsPartialReload && !npcTactical->waitingForSquadReload &&
                            WeaponSystem::RequestReload(registry, npcEntity))
                        {
                            ++npcTactical->protectedReloads;
                            setTacticalStatus("Reloading a low magazine behind cover",
                                "Protected wait provides time for a partial reload");
                            if (NpcBattleTelemetry::active)
                                NpcBattleTelemetry::RecordDecision({
                                    npcEntity, npcBrain->state, "protected_reload", "reload",
                                    "Low magazine while protected and stationary",
                                    "Complete a normal weapon reload", "reload_started",
                                    "rule", {{"peek", false}, {"reload", true}}
                                });
                        }
                        const bool readyToPeek = weapon &&
                            !NpcCombatDecisionRules::ShouldHoldCoverForWeapon(
                                weapon->isReloading, weapon->ammoInMagazine, weapon->reserveAmmo);
                        // В узком проходе допустим один огневой угол на двоих,
                        // но два одновременных выхода ставят бойцов на один луч
                        // от врага. Ждём окончания выхода напарника за защитой;
                        // после его возврата наш обычный таймер разрешит смену.
                        bool buddyOccupiesShotLane = false;
                        if (npcTactical->squadBuddy != INVALID_ENTITY &&
                            combat.hasLastKnownPosition)
                        {
                            const auto* buddyTactical = registry.GetComponent<NpcTacticalComponent>(
                                npcTactical->squadBuddy);
                            const auto* buddyCombat = registry.GetComponent<NPCCombatComponent>(
                                npcTactical->squadBuddy);
                            const bool sameContact = buddyCombat &&
                                combat.targetEntity != INVALID_ENTITY &&
                                combat.targetEntity == buddyCombat->targetEntity;
                            buddyOccupiesShotLane = sameContact && buddyTactical &&
                                (buddyTactical->movingToPeek || buddyTactical->exposed) &&
                                NpcCombatDecisionRules::SharesEnemyShotLane(
                                    combat.lastKnownPosition, npcTactical->peekPosition,
                                    npcTactical->squadBuddyFiringPoint);
                        }

                        // Local retries run before the ordinary exclusion radius
                        // around the current cover. Limit their frequency and
                        // count across assignments, preserving useful protection.
                        if (protectionValid && waitingBehindCover &&
                            npcTactical->localCoverChangeRequested &&
                            npcTactical->localRepositionCooldown <= 0.0f &&
                            !combat.IsRecheckingContact())
                        {
                            NpcCoverSearchResult local{};
                            if (npcTactical->localRepositionAttempts < 2)
                            {
                                ++npcTactical->localRepositionAttempts;
                                npcTactical->localRepositionWindow = 12.0f;
                                local = NpcCoverQuery::FindLocalAlternative(registry, npcEntity,
                                    combat.targetEntity, npcBrain->currentRoom, npcTransform->position,
                                    combat.lastKnownPosition, *npcTactical, world, routeContact, routeLimit,
                                    !modules || modules->coverSelection);
                            }
                            npcTactical->localRepositionCooldown = 2.5f;
                            npcTactical->localCoverChangeRequested = false;
                            if (NpcBattleTelemetry::active)
                                NpcBattleTelemetry::RecordDecision({
                                    npcEntity, npcBrain->state, "cover_local_reposition",
                                    local.found ? "shift_along_wall" : "search_other_cover",
                                    local.found ? "A different opening on the same wall is reachable"
                                        : "No safe local opening found within the retry budget",
                                    "Stop repeating the failed opening",
                                    local.found ? "local_route_committed" : "local_options_exhausted",
                                    "lower_is_better", {{"repeat_peek", false},
                                        {"shift_along_wall", local.found, local.found
                                            ? std::optional<float>{local.rank} : std::nullopt}}
                                });
                            if (local.found)
                            {
                                NpcCoverLifecycle::Assign(*npcTactical, local.coverEntity, local.dynamic,
                                    local.coverPosition, local.peekPosition, local.crouched,
                                    npcTransform->position, false);
                                ++npcTactical->localRepositions;
                                npcTactical->lastCoverRouteLength = local.routeLength;
                                npcTactical->lastCoverRouteDecision = "Local cover route assigned";
                                npcTactical->coverRouteCheckTimer = 0.15f;
                                npcBrain->state = NpcState::TakingCover;
                                setTacticalStatus("Changing opening along the same wall",
                                    "The previous opening produced repeated failed peeks");
                                NpcNavMeshSystem::InvalidatePath(npcEntity);
                                return;
                            }
                            npcTactical->coverFireUnavailable = true;
                            npcTactical->coverChangeRequested = true;
                            npcTactical->coverHoldTimer = 0.0f;
                        }

                        // Наблюдавшаяся перезарядка ускоряет только короткий выход
                        // из уже проверенного укрытия. Прямой отрезок даёт
                        // предварительную оценку времени; путь и огонь по-прежнему
                        // проверяют NavMesh и боевая система.
                        const auto* movement = registry.GetComponent<NPCMovementComponent>(npcEntity);
                        const float peekDistance = std::sqrt(NpcCombatMath::HorizontalDistanceSquared(
                            npcTransform->position, npcTactical->peekPosition));
                        // Use the same effective locomotion and aim budgets as
                        // the character controller and ranged executor. Injured
                        // limbs must not turn a short observed reload into an
                        // opportunity the NPC can no longer physically complete.
                        const float peekSpeed = (movement ? movement->speed : npcTactical->peekMoveSpeed) *
                            vitals->body.MovementScale(vitals->maxHealth);
                        const float peekAimDelay = combat.rangedAimDelay *
                            vitals->body.AimDelayScale(vitals->maxHealth);
                        const bool reloadOpportunity = protectionValid && waitingBehindCover &&
                            readyToPeek && !buddyOccupiesShotLane && !receivedDamage && peekSpeed > 0.0f &&
                            combat.HasObservedReloadWindow(peekDistance / peekSpeed, peekAimDelay);

                        if (waitingBehindCover && npcTactical->squadFlankOrder &&
                            npcTactical->coverChangeRequested &&
                            npcTactical->decisionTimer <= 0.0f &&
                            npcTactical->coverHoldTimer <= 0.0f)
                        {
                            // Приказ выдавался во время личного контакта и
                            // сохранился после возврата за стену. Без
                            // подтверждённого прикрытия перестроение отменяем.
                            npcTactical->squadFlankOrder = false;
                            if (!npcTactical->squadCoveringFireReady ||
                                !combat.hasLastKnownPosition)
                            {
                                npcTactical->coverChangeRequested = false;
                                npcTactical->squadFlankRetryTimer = 2.0f;
                                setTacticalStatus("Holding current squad cover",
                                    "Covering fire ended before the flank could start");
                                return;
                            }

                            // Сначала проверяем короткий путь вдоль той же
                            // физической стены. При неудаче ниже будет ровно
                            // один общий поиск с ограничением длины маршрута.
                            npcTactical->squadFlankRetryTimer = 6.0f;
                            const auto localFlank = NpcCoverQuery::FindLocalAlternative(
                                registry, npcEntity, combat.targetEntity,
                                npcBrain->currentRoom, npcTransform->position,
                                combat.lastKnownPosition, *npcTactical, world,
                                routeContact, (std::min)(3.5f, routeLimit),
                                !modules || modules->dynamicCover, true);
                            if (localFlank.found)
                            {
                                NpcCoverLifecycle::Assign(*npcTactical,
                                    localFlank.coverEntity, localFlank.dynamic,
                                    localFlank.coverPosition, localFlank.peekPosition,
                                    localFlank.crouched, npcTransform->position, false);
                                npcTactical->lastCoverRouteLength = localFlank.routeLength;
                                npcTactical->lastCoverRouteDecision =
                                    "Short covered squad shift along the same wall";
                                npcTactical->coverRouteCheckTimer = 0.15f;
                                npcBrain->state = NpcState::TakingCover;
                                setTacticalStatus("Shifting along cover with squad fire",
                                    "A nearby opening breaks the shared shot lane");
                                if (NpcBattleTelemetry::active)
                                    NpcBattleTelemetry::RecordDecision({npcEntity,
                                        npcBrain->state, "squad_flank", "short_shift",
                                        "A reachable opening on the same wall breaks the shared shot lane",
                                        "Reach the nearby protected firing point",
                                        "route_committed", "route_check",
                                        {{"short_shift", true, localFlank.routeLength}}});
                                NpcNavMeshSystem::InvalidatePath(npcEntity);
                                return;
                            }
                            squadFlankSearchPending = true;
                            setTacticalStatus("Checking one covered flank",
                                "No short opening on the current wall");
                        }
                        else if (waitingBehindCover && readyToPeek && buddyOccupiesShotLane)
                        {
                            setTacticalStatus(
                                "Waiting for partner to clear the firing lane",
                                "Both firing points share one shot lane from the known contact");
                        }

                        const bool mayChangeCover =
                            (!modules || modules->coverReposition) &&
                            npcTactical->coverChangeRequested &&
                            npcTactical->decisionTimer <= 0.0f &&
                            npcTactical->coverHoldTimer <= 0.0f &&
                            waitingBehindCover &&
                            (squadFlankSearchPending || !reloadOpportunity) &&
                            (!combat.IsRecheckingContact() || squadFlankSearchPending);

                        if (mayChangeCover)
                        {
                            // Не освобождаем хорошее A до поиска B. Точка
                            // остаётся зарезервированной за этим NPC, а ниже
                            // кандидат сравнивается с ней с учётом перебежки.
                            forceCoverReevaluation = true;
                            compareAlternativeWithCurrentCover = true;
                            npcTactical->decisionTimer = 0.0f;
                            setTacticalStatus(
                                "Evaluating a safer firing angle",
                                "Current cover remains reserved while alternatives are compared");
                            // Не выходим: ниже в этом же кадре ищем замену.
                        }
                        // Если смена не началась, после паузы снова резко выходим
                        // к peekPosition. Во время возврата TakingCover эту ветку
                        // StateSystem сам доведёт до InCover.
                        else if (protectionValid && waitingBehindCover && readyToPeek &&
                            !buddyOccupiesShotLane &&
                            (reloadOpportunity ||
                                (!npcTactical->coverChangeRequested &&
                                    (!combat.IsRecheckingContact() ||
                                        npcTactical->firstPeekPending) &&
                                    npcTactical->phaseTimer <= 0.0f)))
                        {
                            // Новый выход начинает чистую попытку: только
                            // NpcRangedCombatSystem сможет подтвердить выстрел.
                            npcTactical->firedFromCurrentPeek = false;
                            npcTactical->firstPeekPending = false;
                            npcTactical->movingToPeek = true;
							npcTactical->wantsPeek = true;
                            npcTactical->moveTarget =
                                npcTactical->peekPosition;

                            npcBrain->state = NpcState::TakingCover;

                            setTacticalStatus(
                                "Leaving cover for a firing peek",
                                reloadOpportunity
                                    ? "Observed enemy reload; checked short peek opportunity"
                                    : "Hide timer expired; moving to peek position");

                            NpcNavMeshSystem::InvalidatePath(npcEntity);
                        }

                        if (!mayChangeCover)
                        {
                            return;
                        }
                    }
                    else
                    {
                        // Защита отсутствует непрерывно дольше grace-периода.
                        // Авторскую точку временно запрещаем выбирать повторно;
                        // динамическая точка просто забывается.
						if (NpcBattleTelemetry::active)
							NpcBattleTelemetry::RecordDecision({
								npcEntity, npcBrain->state, "cover_protection", "release",
								"Current point failed sustained protection checks",
								"Find protection against the observed contact",
								"reservation_released", "rule",
								{{"target_visible", combat.targetVisible},
								 {"under_fire", npcTactical->underFireTime > 0.0f},
								 {"current_cover_entity_valid", coverEntityValid},
								 {"failed_seconds", true,
									 npcTactical->coverValidationFailureTime}}
							});
						npcTactical->wantsPeek = false;
                        npcTactical->coverDepartureReason = "Protection lost: geometry or known threat angle changed";
                        npcTactical->ResetContactPhase();
                        ReleaseCurrentCover(*npcTactical);
                        npcTactical->decisionTimer = 0.0f;
                        npcBrain->state = combat.targetVisible
                            ? NpcState::Chasing
                            : NpcState::Searching;
                        forceCoverReevaluation = true;

                        setTacticalStatus(
                            "Current cover no longer protects",
                            "Cover angle or waiting position failed protection checks");
                    }
                }

                // У каждого стиля своя устойчивость к подавлению:
                //  * Defensive заранее занимает защиту;
                //  * Balanced реагирует и на near miss, и на попадание;
                //  * Assault не разворачивается от первой пули. Он отступает,
                //    только получив короткую серию реальных попаданий либо
                //    потеряв большую часть здоровья.
                NpcCoverRequestDecision coverRequest =
                    NpcTacticalDecisionSystem::EvaluateCoverRequest(
                        *npcTactical,
                        *vitals);

                // Пока подавляющий видит цель и не получает огонь, он держит
                // стрельбу для напарника. Ранение и реальная угроза по-прежнему
                // разрешают немедленно искать защиту.
                if (!hasCurrentCover &&
                    npcTactical->role == NpcSquadRole::Suppressor &&
                    combat.targetVisible &&
                    npcTactical->underFireTime <= 0.0f &&
                    !vitals->body.NeedsProtection(vitals->maxHealth))
                    coverRequest = {false, "Suppressor holds visible fire for the squad"};

                // Личный контакт на открытой позиции ещё не повод бежать к
                // далёкой стене ради идеального угла. Флангер сначала пробует
                // стрелять с достигнутой линии. Если он уже в укрытии, плохой
                // peek по-прежнему может запустить поиск другого края.
                if (needsSquadFlank && hasCurrentCover &&
                    (!modules || modules->coverSelection))
                {
                    coverRequest = {true,
                        "Suppressor is firing; flanker needs a separate firing angle"};
                    if (hasCurrentCover)
                    {
                        forceCoverReevaluation = true;
                        compareAlternativeWithCurrentCover = true;
                    }
                }

                if (!coverRequest.requested && !forceCoverReevaluation)
                {
                    setTacticalStatus(
                        "Holding firing position: no recent incoming fire",
                        coverRequest.reason);
                    return;
                }

                if (npcTactical->decisionTimer > 0.0f)
                {
                    setTacticalStatus(
                        "Waiting before next cover evaluation",
                        "Cover decision cooldown is active");
                    return;
                }

                // NpcCoverSystem больше не знает, КАК искать позицию. Он
                // передаёт подтверждённые факты геометрическому модулю и
                // получает одинаковый результат для авторского и динамического
                // поставщика укрытий. При мягкой смене область текущего A
                // исключается из поиска, но само A пока остаётся занятым.
                const DirectX::XMFLOAT3* excludedCoverPosition =
                    compareAlternativeWithCurrentCover
                        ? &npcTactical->coverPosition
                        : nullptr;
                const NpcCoverSearchResult searchResult =
                    NpcCoverQuery::FindBest(
                        registry,
                        npcEntity,
                        combat.targetEntity,
                        npcBrain->currentRoom,
                        npcTransform->position,
                        combat.lastKnownPosition,
                        *npcTactical,
                        world,
                        !modules || modules->coverSelection,
                        excludedCoverPosition,
                        1.5f,
                        routeContact,
                        squadFlankSearchPending ? (std::min)(8.0f, routeLimit)
                            : routeLimit);

                if (!searchResult.found)
                {
                    npcTactical->lastCoverRouteLength = 0.0f;
                    npcTactical->lastCoverRouteDecision = npcTactical->coverRejectedContactRoute > 0
                        ? crossingReason
                        : npcTactical->coverRejectedLongRoute > 0
                            ? "Cover route exceeds the tactical travel budget"
                            : "No reachable protected cover route";
                    // Не повторяем поиск на месте, если все пути к укрытию
                    // проходят через врага. Один короткий шаг открывает новый
                    // набор путей; максимум две попытки на текущую цель.
                    if (!hasCurrentCover && combat.targetVisible &&
                        npcTactical->coverRejectedContactRoute > 0 &&
                        npcTactical->coverSeparationAttempts < 2 &&
                        npcTactical->coverSeparationCooldown <= 0.0f)
                    {
                        const auto step = NpcCoverQuery::FindSafeSeparationStep(
                            registry, npcBrain->currentRoom,
                            npcTransform->position, combat.lastKnownPosition);
                        if (step.found)
                        {
                            npcTactical->coverSeparationActive = true;
                            npcTactical->coverSeparationTarget = step.position;
                            npcTactical->coverSeparationCooldown = 1.0f;
                            ++npcTactical->coverSeparationAttempts;
                            npcTactical->lastCoverRouteLength = step.routeLength;
                            npcTactical->lastCoverRouteDecision =
                                "Short safe step before another cover search";
                            npcBrain->state = NpcState::Chasing;
                            setTacticalStatus("Separating from contact to find cover",
                                npcTactical->lastCoverRouteDecision);
                            NpcNavMeshSystem::InvalidatePath(npcEntity);
                            if (NpcBattleTelemetry::active)
                                NpcBattleTelemetry::RecordDecision({
                                    npcEntity, npcBrain->state, "cover_separation",
                                    "move", "Every protected route crossed the visible contact",
                                    "Reopen a safe route to cover", "short_route_committed",
                                    "route_check", {{"move", true}, {"keep_firing", true}}
                                });
                            return;
                        }
                    }
                    if (NpcBattleTelemetry::active)
                        NpcBattleTelemetry::RecordDecision({
                            npcEntity, npcBrain->state, "cover_search",
                            compareAlternativeWithCurrentCover ? "keep" : "continue",
                            npcTactical->lastCoverRouteDecision,
                            "Preserve the current order", "candidate_unavailable",
                            "lower_is_better", {{"keep", true}, {"move_to_cover", false}}
                        });
                    npcTactical->decisionTimer = (std::max)(
                        0.2f,
                        npcTactical->decisionInterval);
                    if (compareAlternativeWithCurrentCover)
                    {
                        // Текущее укрытие не освобождалось, поэтому отсутствие
                        // альтернативы безопасно завершает переоценку на месте.
                        npcTactical->coverChangeRequested = false;
                        npcTactical->completedPeekCount = 0;
                        npcTactical->failedPeekCount = 0;
                        npcTactical->noSuitableCover = false;
                        npcTactical->phaseTimer = squadFlankSearchPending
                            ? (std::min)(npcTactical->phaseTimer, 0.5f)
                            : (std::max)(npcTactical->phaseTimer,
                                npcTactical->hideDuration);
                        setTacticalStatus(squadFlankSearchPending
                                ? "Firing together from current cover"
                                : "Keeping current protected cover",
                            squadFlankSearchPending
                                ? "No reachable protected flank within the short route budget"
                                : "No valid alternative was found");
                        if (squadFlankSearchPending && NpcBattleTelemetry::active)
                            NpcBattleTelemetry::RecordDecision({npcEntity,
                                npcBrain->state, "squad_flank", "fight_together",
                                "No protected flank passed the route budget",
                                "Resume firing from the current cover",
                                "current_cover_retained", "rule",
                                {{"fight_together", true}}});
                    }
                    else
                    {
                        npcTactical->noSuitableCover = true;
                        setTacticalStatus(
                            "No suitable individual cover",
                            npcTactical->lastCoverRouteDecision);
                    }
                    return;
                }

                // A support NPC should not exchange a safe waiting area for
                // an isolated forward position while its buddy is still far
                // behind. Incoming fire keeps the ordinary escape policy.
                if (NpcCombatDecisionRules::ShouldWaitForSquadBeforeAdvancing(
                        *npcTactical, npcTransform->position,
                        searchResult.coverPosition, combat.lastKnownPosition))
                {
                    npcTactical->decisionTimer = (std::max)(0.5f, npcTactical->decisionInterval);
                    setTacticalStatus("Waiting for squad before advancing",
                        "The proposed cover isolates the support role ahead of its partner");
                    return;
                }

                if (compareAlternativeWithCurrentCover)
                {
                    if (!AcceptCoverReplacement(npcEntity, *npcBrain,
                            *npcTactical, npcTransform->position,
                            combat.lastKnownPosition, searchResult))
                    {
                        if (squadFlankSearchPending)
                        {
                            npcTactical->phaseTimer = (std::min)(
                                npcTactical->phaseTimer, 0.5f);
                            setTacticalStatus("Firing together from current cover",
                                "The available flank did not improve the protected position");
                            if (NpcBattleTelemetry::active)
                                NpcBattleTelemetry::RecordDecision({npcEntity,
                                    npcBrain->state, "squad_flank", "fight_together",
                                    "The candidate did not improve the protected position",
                                    "Resume firing from the current cover",
                                    "current_cover_retained", "rule",
                                    {{"fight_together", true}}});
                        }
                        return;
                    }
                }
                else if (NpcBattleTelemetry::active)
                {
                    NpcBattleTelemetry::RecordDecision({
                        npcEntity, npcBrain->state, "cover_search", "move_to_cover",
                        coverRequest.reason, "Reach the selected protected position",
                        "route_committed", "lower_is_better",
                        {{"continue", true}, {"move_to_cover", true, searchResult.rank}}
                    });
                }

                // Сохраняем результат выбора. StateSystem увидит TakingCover
                // и самостоятельно построит/исполнит маршрут к moveTarget.
                CommitCoverOrder(npcEntity, *npcBrain, *npcTactical,
                    npcTransform->position, searchResult,
                    compareAlternativeWithCurrentCover, forceCoverReevaluation);
            });
    }

private:
    // Обновляем объяснение для Inspector только при смене решения. Иначе
    // одинаковый текст каждый кадр скрывал бы реальные переходы в журнале.
    static void SetTacticalStatus(NpcTacticalComponent& tactical,
        const char* status, const char* transition)
    {
        if (tactical.status == status &&
            tactical.lastTacticalTransition == transition)
            return;
        tactical.status = status;
        tactical.lastTacticalTransition = transition;
    }

    // Сравниваем уже занятое укрытие A с кандидатом B с учётом длины перебежки.
    // Возвращаем false, когда A лучше: вызывающий код завершает кадр без нового
    // маршрута. Резервирование A снимается только после доказанного выигрыша B.
    static bool AcceptCoverReplacement(Entity npcEntity,
        NpcBrainComponent& brain, NpcTacticalComponent& tactical,
        const DirectX::XMFLOAT3& currentPosition,
        const DirectX::XMFLOAT3& lastKnownThreat,
        const NpcCoverSearchResult& candidate)
    {
        const float currentScore = NpcCoverQuery::ScorePosition(
            tactical, currentPosition, lastKnownThreat,
            tactical.coverPosition, &tactical.peekPosition);
        const float travelDistanceSquared =
            candidate.routeLength * candidate.routeLength;
        const bool openingExhausted = tactical.coverFireUnavailable;
        NpcCoverTransitionResult transition =
            NpcCoverTransitionDecision::Evaluate(
                currentScore, candidate.score, travelDistanceSquared,
                tactical.underFireTime > 0.0f, !openingExhausted);
        if (openingExhausted && transition.shouldSwitch)
            transition.reason =
                "Current cover cannot support fire after bounded local retries";

        if (NpcBattleTelemetry::active)
            NpcBattleTelemetry::RecordDecision({
                npcEntity, brain.state, "cover_transition",
                transition.shouldSwitch ? "move_to_cover" : "keep",
                transition.reason,
                transition.shouldSwitch ? "Reach a better protected position"
                    : "Retain protection at the current point",
                transition.shouldSwitch ? "route_committed" : "current_cover_retained",
                "lower_is_better",
                {{"keep", true, currentScore},
                    {"move_to_cover", true, transition.adjustedCandidateScore}}
            });

        tactical.currentPositionScore = currentScore;
        tactical.selectedPositionScore = transition.adjustedCandidateScore;
        tactical.coverDepartureReason = transition.reason;
        if (!transition.shouldSwitch)
        {
            // Лучшее среди свободных B ещё не обязано быть лучше занятого A.
            // Возобновляем peek из прежней защиты без маятника между точками.
            tactical.coverChangeRequested = false;
            tactical.completedPeekCount = 0;
            tactical.failedPeekCount = 0;
            tactical.phaseTimer = (std::max)(
                tactical.phaseTimer, tactical.hideDuration);
            tactical.decisionTimer = (std::max)(
                0.2f, tactical.decisionInterval);
            tactical.lastCoverRouteDecision = "Kept current cover after comparison";
            SetTacticalStatus(tactical,
                "Keeping current protected cover", transition.reason);
            return false;
        }

        ReleaseCurrentCover(tactical);
        return true;
    }

    // Фиксируем уже проверенную точку как приказ TakingCover. Поиск здесь не
    // повторяется: StateSystem в следующем шаге проложит и исполнит маршрут.
    static void CommitCoverOrder(Entity npcEntity, NpcBrainComponent& brain,
        NpcTacticalComponent& tactical,
        const DirectX::XMFLOAT3& currentPosition,
        const NpcCoverSearchResult& selected,
        bool comparedWithCurrent, bool protectionFailed)
    {
        NpcCoverLifecycle::Assign(tactical, selected.coverEntity,
            selected.dynamic, selected.coverPosition, selected.peekPosition,
            selected.crouched, currentPosition, false);
        tactical.coverSeparationActive = false;
        tactical.coverSeparationAttempts = 0;
        tactical.coverRouteCheckTimer = 0.15f;
        tactical.lastCoverRouteLength = selected.routeLength;
        tactical.lastCoverRouteDecision = comparedWithCurrent
            ? "Cover route assigned after comparison"
            : protectionFailed ? "Cover route assigned after protection failed"
            : "Cover route assigned";
        SetTacticalStatus(tactical,
            selected.routeLength < 0.1f
                ? "Using protection at the current position"
                : "Moving to dynamically discovered cover",
            tactical.coverSelectionReason.c_str());
        brain.state = NpcState::TakingCover;
        // Старый путь преследования больше не соответствует новой цели.
        NpcNavMeshSystem::InvalidatePath(npcEntity);
    }

    // Полностью освобождает текущую позицию перед новым выбором. Для авторской
    // точки одновременно ставится короткий запрет на немедленное переизбрание.
    static void ReleaseCurrentCover(NpcTacticalComponent& tactical)
    {
        tactical.squadFlankOrder = false;
        if (tactical.reservedCover != INVALID_ENTITY)
        {
            tactical.rejectedCover = tactical.reservedCover;
            tactical.rejectedCoverTimer = 4.0f;
        }

        NpcCoverLifecycle::Clear(tactical);
    }

};
