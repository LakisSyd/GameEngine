#pragma once
#include "Gameplay/AI/Components/NPCComponents.h"
#include "Gameplay/AI/Combat/NpcCombatMath.h"

// Чистые правила, общие для исполнения и регрессионных тестов.
namespace NpcCombatDecisionRules
{
    // В проекции сверху оба бойца занимают один луч от известной позиции врага:
    // расстояние поперёк линии мало, а один стоит за другим. Это риск для
    // будущих пробивных выстрелов, даже если оружие пока бьёт только первого.
    inline bool SharesEnemyShotLane(const DirectX::XMFLOAT3& threat,
        const DirectX::XMFLOAT3& first, const DirectX::XMFLOAT3& second)
    {
        const float ax = first.x - threat.x, az = first.z - threat.z;
        const float bx = second.x - threat.x, bz = second.z - threat.z;
        const float a = std::hypot(ax, az), b = std::hypot(bx, bz);
        if (a < 0.5f || b < 0.5f || std::abs(a - b) < 0.6f)
            return false;
        // Проекция дальней точки на луч к ближней должна быть положительной.
        const float nearX = a < b ? ax : bx, nearZ = a < b ? az : bz;
        const float farX = a < b ? bx : ax, farZ = a < b ? bz : az;
        const float nearLength = (std::min)(a, b);
        const float forward = (farX * nearX + farZ * nearZ) / nearLength;
        const float lateral = std::abs(farX * nearZ - farZ * nearX) / nearLength;
        return forward > nearLength && lateral < 1.15f;
    }

    // Два союзника на одной палубе должны иметь место для собственного
    // корпуса и оружия. Физические капсулы могут не пересекаться уже при
    // меньшем зазоре, но стоять и выглядывать рядом им всё равно неудобно.
    inline bool CrowdsAlly(const DirectX::XMFLOAT3& candidate,
        const DirectX::XMFLOAT3& ally)
    {
        return std::abs(candidate.y - ally.y) <= 1.5f &&
            NpcCombatMath::HorizontalDistanceSquared(candidate, ally) < 4.0f;
    }

    // true означает, что флангер уже образует с подавляющим заметный угол
    // относительно последней известной позиции противника. Координаты цели
    // берутся только из личной боевой памяти, а не из скрытого Transform.
    inline bool HasUsefulSquadCrossfire(
        const NpcTacticalComponent& tactical,
        const DirectX::XMFLOAT3& position,
        const DirectX::XMFLOAT3& lastKnownThreat)
    {
        if (tactical.role != NpcSquadRole::Flanker ||
            tactical.squadBuddy == INVALID_ENTITY)
            return true;

        const float ax = position.x - lastKnownThreat.x;
        const float az = position.z - lastKnownThreat.z;
        const float bx = tactical.squadBuddyFiringPoint.x - lastKnownThreat.x;
        const float bz = tactical.squadBuddyFiringPoint.z - lastKnownThreat.z;
        const float aLength = std::sqrt(ax * ax + az * az);
        const float bLength = std::sqrt(bx * bx + bz * bz);
        if (aLength < 0.25f || bLength < 0.25f)
            return false;

        const float alignment = std::clamp(
            (ax * bx + az * bz) / (aLength * bLength), -1.0f, 1.0f);
        const float gapSquared = NpcCombatMath::HorizontalDistanceSquared(
            position, tactical.squadBuddyFiringPoint);
        // cos(35 degrees) ~= 0.819. Больший угол уже разрывает одну линию
        // огня; минимум 4 м не даёт двум капсулам выглядывать из одного края.
        return alignment <= 0.819152f && gapSquared >= 16.0f;
    }

    // Проверяем конечную точку до построения маршрута. Пара может обходить
    // противника сбоку, но не должна расходиться дальше ради одной позиции.
    // Уже разошедшейся паре разрешено сокращать разрыв; выход из ближнего
    // контакта и бегство под огнём сохраняют приоритет самосохранения.
    inline bool AllowsSquadDestination(
        const NpcTacticalComponent& tactical,
        const DirectX::XMFLOAT3& current,
        const DirectX::XMFLOAT3& destination,
        const DirectX::XMFLOAT3& lastKnownThreat)
    {
        if (tactical.role == NpcSquadRole::None ||
            tactical.squadBuddy == INVALID_ENTITY)
            return true;

        const float currentThreat = std::sqrt(
            NpcCombatMath::HorizontalDistanceSquared(current, lastKnownThreat));
        const float nextThreat = std::sqrt(
            NpcCombatMath::HorizontalDistanceSquared(destination, lastKnownThreat));
        // Не направляем стрелка к стене прямо у последнего контакта.
        // Если он уже оказался близко, разрешаем только выход из опасной зоны.
        if (nextThreat < 5.0f && nextThreat + 0.25f < currentThreat)
            return false;
        if (tactical.underFireTime > 0.0f)
            return true;
        // Фланг — боковой угол, а не отступление за спину всего отряда.
        // Защита раненого и выход из ближнего контакта важнее этого правила.
        if (tactical.role == NpcSquadRole::Flanker &&
            tactical.injuryCaution < 0.5f && currentThreat >= 4.0f &&
            nextThreat > currentThreat + 4.0f)
            return false;
        if (tactical.role == NpcSquadRole::Flanker &&
            tactical.underFireTime <= 0.0f &&
            (destination.x - lastKnownThreat.x) *
                (tactical.squadBuddyAnchor.x - lastKnownThreat.x) +
            (destination.z - lastKnownThreat.z) *
                (tactical.squadBuddyAnchor.z - lastKnownThreat.z) < 0.0f)
            return false;

        const float currentGap = std::sqrt(
            NpcCombatMath::HorizontalDistanceSquared(current, tactical.squadBuddyAnchor));
        const float nextGap = std::sqrt(
            NpcCombatMath::HorizontalDistanceSquared(destination, tactical.squadBuddyAnchor));
        const bool escapingCloseContact = currentThreat < 4.0f &&
            nextThreat > currentThreat + 1.0f;
        const float squadGapLimit = tactical.role == NpcSquadRole::Flanker &&
            (tactical.squadCoveringFireReady || tactical.squadHintTime > 0.0f)
            ? 20.0f : 11.0f;
        if (!escapingCloseContact && nextGap > (std::max)(squadGapLimit, currentGap + 1.5f))
            return false;
        return true;
    }

    // Подавляющий ждёт пару, если новое укрытие ведёт его вперёд к контакту,
    // а напарник остаётся дальше 10 м. Угроза и тяжёлая травма отменяют ожидание:
    // в этих случаях сначала нужна безопасная позиция для самого бойца.
    inline bool ShouldWaitForSquadBeforeAdvancing(
        const NpcTacticalComponent& tactical,
        const DirectX::XMFLOAT3& current,
        const DirectX::XMFLOAT3& proposedCover,
        const DirectX::XMFLOAT3& lastKnownThreat)
    {
        return tactical.role == NpcSquadRole::Suppressor &&
            tactical.squadBuddy != INVALID_ENTITY &&
            tactical.underFireTime <= 0.0f &&
            tactical.injuryCaution < 1.0f &&
            NpcCombatMath::HorizontalDistanceSquared(
                current, tactical.squadBuddyAnchor) > 100.0f &&
            NpcCombatMath::HorizontalDistanceSquared(
                proposedCover, lastKnownThreat) <
                NpcCombatMath::HorizontalDistanceSquared(current, lastKnownThreat) &&
            NpcCombatMath::HorizontalDistanceSquared(
                proposedCover, tactical.squadBuddyAnchor) > 100.0f;
    }

    // Вплотную персонаж замечает противника боковым зрением, по звуку и контакту
    // капсул. Это только обход FOV: препятствия по-прежнему проверяет raycast.
    inline bool HasCloseProximityAwareness(
        float horizontalDistanceSquared,
        float awarenessRange)
    {
        return NpcCombatMath::IsWithinDistanceSquared(
            horizontalDistanceSquared,
            awarenessRange);
    }

    // Длинная перебежка должна смотреть по маршруту. На цель корпус направлен
    // стоя, во время атаки и при коротком боковом шаге к peek-точке.
    inline bool ShouldFaceCombatAttention(
        NpcState state,
        bool isMoving,
        bool movingToPeek)
    {
        return !isMoving ||
            state == NpcState::Attacking ||
            movingToPeek;
    }

    // Полнотелая peek-поза допустима только после прибытия к краю. Один старый
    // runtime-флаг не должен перекрывать Walk/Run во время следующего маршрута.
    inline bool CanUsePeekPose(
        bool isPeeking,
        bool exposed,
        bool isMoving,
        NpcState state)
    {
        return isPeeking && exposed && !isMoving &&
            state == NpcState::Attacking;
    }

    // Фланг считается законченным только когда NPC реально увидел цель, успел
    // выстрелить из этой позиции, сейчас не подавлен огнём и не слипся с союзником.
    inline bool CanFinishFlank(bool visible, bool firedFromHere, bool underFire, bool separated)
    {
        return visible && firedFromHere && !underFire && separated;
    }
    // Проверяем фактический бег и позу оружия. Один запрос wantsRun
    // ещё не означает, что капсула перешла на спринт.
    inline bool IsSprinting(const CharacterMovement& movement)
    {
        return movement.isRunning ||
            movement.locomotionState == PlayerLocomotionState::Run;
    }

    // Короткие очереди разрешены только на шаге по боевому маршруту,
    // пока NPC лично видит цель в текущем кадре.
    inline bool CanUseMovingFire(
        NpcState state, bool visible, const CharacterMovement& movement)
    {
        const bool combatMovement =
            state == NpcState::Chasing ||
            state == NpcState::TakingCover;
        return visible && combatMovement && movement.isMoving &&
            movement.locomotionState == PlayerLocomotionState::Walk &&
            !IsSprinting(movement);
    }
    // Возврат за стену — аварийный рывок. Выход к peekPosition,
    // наоборот, не помечаем бегом: для него будет отдельная lean-анимация.
    // При погоне учитываем оставшийся ход до огневой дистанции. Входящий
    // огонь влияет на решение об укрытии, а короткое сближение остаётся шагом.
    inline bool ShouldRunDuringCombat(
        NpcState state,
        bool movingToPeek,
        float distance,
        float arrivalRange,
        float runDistance)
    {
        if (state == NpcState::TakingCover)
            return !movingToPeek;
        if (state == NpcState::Chasing)
        {
            const float remainingDistance = distance - arrivalRange;
            return remainingDistance > 0.0f &&
                remainingDistance >= (std::max)(0.0f, runDistance);
        }
        return false;
    }

    // Пустой магазин не даёт команду выглянуть. Если есть резерв,
    // NPC ждёт конца перезарядки; если нет — остаётся за защитой.
    inline bool ShouldHoldCoverForWeapon(
        bool reloading,
        int ammoInMagazine,
        int reserveAmmo)
    {
        // Нуль в магазине уже блокирует выход, ещё до того как
        // NpcRangedCombatSystem в конце кадра успеет запустить reloadTimer.
        (void)reserveAmmo;
        return reloading || ammoInMagazine <= 0;
    }

    // Неудачный peek — это попадание, а не просто истёкший таймер.
    inline bool ShouldRelocateAfterFailedPeeks(int failedPeeks, int limit)
    {
        return failedPeeks >= (std::max)(1, limit);
    }

    // Тихая атака не выдаёт направление. Обычное попадание
    // даёт его лишь в пределах локальной слышимости/ощущения выстрела.
    inline bool CanReactToIncomingFireDirection(
        bool silentKill,
        float distanceSquared,
        float awarenessRange)
    {
        const float safeRange = (std::max)(0.0f, awarenessRange);
        return !silentKill &&
            std::isfinite(distanceSquared) &&
            distanceSquared > 0.0001f &&
            distanceSquared <= safeRange * safeRange;
    }
    // Рабочая позиция не меняется просто из-за таймера: новый угол нужен, если
    // враг больше не виден либо текущую позицию накрыли ответным огнём.
    inline bool NeedsNewAngle(bool visible, bool underFire)
    {
        // Сам по себе истёкший таймер не причина покидать рабочую позицию.
        return !visible || underFire;
    }
}
