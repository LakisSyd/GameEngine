#pragma once

#include <cmath>
#include <limits>
#include <vector>

#include "Gameplay/AI/Components/NPCComponents.h"
#include "Gameplay/AI/Combat/NpcCombatMath.h"
#include "Gameplay/AI/Cover/NpcCoverProtection.h"
#include "Gameplay/AI/Decisions/NpcCombatDecisionRules.h"
#include "Gameplay/AI/Navigation/NpcNavMeshSystem.h"
#include "Gameplay/AI/Navigation/NpcRouteGeometry.h"
#include "Gameplay/AI/Navigation/NpcSpatialMath.h"
#include "Gameplay/AI/Squad/NpcSquadGeometry.h"
#include "PhysicsWorld.h"
#include "Physics/PhysicsRaycast.h"

// Ищет точку поддержки по известному контакту. Сообщение от напарника
// разрешает выбор позиции, но не делает врага видимым и не разрешает выстрел.
namespace NpcSquadSupportPlanner
{
    struct Context
    {
        // Только входные данные одного поиска. Планировщик не меняет brain и
        // не отдаёт приказ двигаться: StateSystem фиксирует результат сам.
        ECSRegistry& registry;
        Entity npc;
        const NpcBrainComponent& brain;
        const NpcTacticalComponent& tactical;
        DirectX::XMFLOAT3 position;
        DirectX::XMFLOAT3 buddyPosition;
        DirectX::XMFLOAT3 contact;
        DirectX::XMFLOAT3 aimPoint;
        NpcSquadGeometry::HorizontalBasis basis;
        float buddyGap;
        bool isFlanker;
    };

    struct Result
    {
        // priority 0 — огневая точка; 2 — защищённое сближение; 3 — короткое
        // возвращение к напарнику, если защищённая точка недоступна.
        bool found = false;
        DirectX::XMFLOAT3 position{};
        int priority = 4;
        float score = (std::numeric_limits<float>::max)();
    };

    // Проверяем только геометрический луч от предполагаемых глаз к последней
    // сообщённой точке прицеливания. Личное зрение проверяет NpcCombatSystem.
    inline bool HasClearView(const Context& context,
        const DirectX::XMFLOAT3& point)
    {
        auto* world = PhysicsWorld::Get().GetWorld();
        if (!world || context.brain.squadAssistTarget == INVALID_ENTITY)
            return false;
        DirectX::XMFLOAT3 eye = point;
        eye.y += 1.45f;
        const DirectX::XMFLOAT3 direction{
            context.aimPoint.x - eye.x, context.aimPoint.y - eye.y,
            context.aimPoint.z - eye.z};
        const float distance = std::hypot(direction.x, direction.y, direction.z);
        if (distance <= 0.01f)
            return false;
        PhysicsRaycastHit hit{};
        PhysicsRaycast::CastRay(eye, direction, world, distance,
            context.npc, nullptr, hit);
        return !hit.collisionObject || hit.entity == context.brain.squadAssistTarget;
    }

    struct ReachablePosition
    {
        bool found = false;
        DirectX::XMFLOAT3 point{};
        float routeLength = 0.0f;
    };

    // И широкий обход, и сближение с напарником используют один контракт
    // маршрута. Проекция должна остаться возле желаемой точки, путь не должен
    // пересечь известный контакт, а шаг должен быть заметным. Сама тактика
    // (угол фланга либо открытый луч возле напарника) проверяется вызывающим.
    inline ReachablePosition FindReachableSupportPosition(
        const Context& context, const DirectX::XMFLOAT3& candidate)
    {
        DirectX::XMFLOAT3 reachable{};
        std::vector<DirectX::XMFLOAT3> route;
        if (!NpcNavMeshSystem::FindReachablePoint(context.registry,
                context.brain.currentRoom, context.position, candidate,
                reachable, &route) ||
            NpcSpatialMath::HorizontalDistance(candidate, reachable) > 1.0f ||
            NpcSpatialMath::HorizontalDistance(reachable, context.position) < 1.5f ||
            NpcCombatDecisionRules::CrowdsAlly(reachable, context.buddyPosition))
            return {};
        const auto travel = NpcRouteGeometry::Assess(route, &context.contact);
        if (travel.crossesContact)
            return {};
        return {true, reachable, travel.length};
    }

    // Основная сетка: разные дистанции и смещения дают широкий угол на арене,
    // но каждая точка обязана иметь путь, не пересекающий контакт противника.
    inline Result FindPrimaryPosition(const Context& context)
    {
        Result best;
        if (context.isFlanker && context.brain.squadAssistFailedAttempts >= 2)
            return best;
        for (const float standoff : {4.0f, 6.0f, 8.0f})
        {
            for (const float lateral : {0.0f, -3.0f, 3.0f, -5.0f, 5.0f})
            {
                const DirectX::XMFLOAT3 candidate = NpcSquadGeometry::Offset(
                    context.isFlanker ? context.contact : context.buddyPosition,
                    context.basis, standoff, lateral, context.position.y);
                if (NpcCombatMath::HorizontalDistanceSquared(candidate,
                        context.contact) < 5.5f * 5.5f)
                    continue;
                const auto reachable = FindReachableSupportPosition(context, candidate);
                if (!reachable.found ||
                    (context.isFlanker && context.brain.squadAssistHasFailedTarget &&
                        NpcSpatialMath::HorizontalDistance(reachable.point,
                            context.brain.squadAssistFailedTarget) < 2.0f))
                    continue;
                const bool hasView = HasClearView(context, reachable.point);
                const bool wideAngle = context.isFlanker &&
                    NpcCombatDecisionRules::HasUsefulSquadCrossfire(
                        context.tactical, reachable.point, context.contact);
                // Дальний обход имеет смысл лишь с готовым отдельным лучом.
                // Точка без луча не содержит следующего этапа маршрута и
                // оставляла флангера стоять впереди подавляющего.
                if (context.isFlanker && (!hasView || !wideAngle))
                    continue;
                const float nextGap = NpcSpatialMath::HorizontalDistance(
                    reachable.point, context.buddyPosition);
                if (!context.isFlanker && nextGap > context.buddyGap - 1.5f &&
                    !(context.buddyGap <= 8.0f && nextGap <= 8.0f && hasView))
                    continue;

                // Открытый луч может быть закрыт самим напарником при выстреле.
                // Такой маршрут остаётся запасным, но получает большой штраф.
                const float lanePenalty = NpcSquadGeometry::BuddyFireLanePenalty(
                    reachable.point, context.buddyPosition, context.contact);
                // Луч важнее длины маршрута. Бонус широкого угла мал, чтобы
                // флангер не уходил к периметру ради одной лишь геометрии.
                const float score = reachable.routeLength +
                    (hasView ? -20.0f : 20.0f) +
                    (wideAngle ? -2.0f : 0.0f) + lanePenalty +
                    standoff * 0.2f + std::abs(lateral) * 0.1f;
                const int priority = 0;
                if (priority > best.priority ||
                    (priority == best.priority && score >= best.score))
                    continue;
                best = {true, reachable.point, priority, score};
            }
        }
        return best;
    }

    // Когда отдельного угла нет, ищем короткий путь к напарнику с открытым
    // лучом. Это позволяет двум бойцам действовать вместе в узком коридоре.
    inline Result FindNearbyFallback(const Context& context)
    {
        Result firing, protectedRegroup, nearbyRegroup;
        auto* world = PhysicsWorld::Get().GetWorld();
        for (const float forward : {0.0f, 1.5f, -1.5f})
        {
            for (const float lateral : {-2.0f, 2.0f, 0.0f})
            {
                const DirectX::XMFLOAT3 candidate = NpcSquadGeometry::Offset(
                    context.buddyPosition, context.basis, forward, lateral,
                    context.position.y);
                const auto reachable = FindReachableSupportPosition(context, candidate);
                if (!reachable.found ||
                    (context.brain.squadAssistHasFailedTarget &&
                        NpcSpatialMath::HorizontalDistance(reachable.point,
                            context.brain.squadAssistFailedTarget) < 2.0f))
                    continue;
                // Запасной рубеж не должен совпадать с капсулой напарника.
                // Шаг вперёд допустим лишь сбоку от общего луча врага.
                if (forward < 0.0f && NpcCombatDecisionRules::SharesEnemyShotLane(
                        context.contact, reachable.point, context.buddyPosition))
                    continue;
                if (HasClearView(context, reachable.point))
                {
                    const float score = reachable.routeLength +
                        NpcSquadGeometry::BuddyFireLanePenalty(reachable.point,
                            context.buddyPosition, context.contact);
                    if (score < firing.score)
                        firing = {true, reachable.point, 0, score};
                }
                else if (forward >= 0.0f)
                {
                    // При отсутствии луча отступаем к напарнику. Защищённая
                    // точка предпочтительнее, но даже простой отход назад
                    // лучше ожидания на переднем рубеже без личного контакта.
                    const float score = reachable.routeLength;
                    if (world && NpcCoverProtection::IsProtected(*world,
                            context.contact, reachable.point, 1.25f, 0.4f, false))
                    {
                        if (score < protectedRegroup.score)
                            protectedRegroup = {true, reachable.point, 2, score};
                    }
                    else if (score < nearbyRegroup.score)
                        nearbyRegroup = {true, reachable.point, 3, score};
                }
            }
        }
        return firing.found ? firing
            : protectedRegroup.found ? protectedRegroup : nearbyRegroup;
    }

    inline Result FindPosition(const Context& context)
    {
        Result best = FindPrimaryPosition(context);
        // В коридоре отдельного угла может не быть. Тогда короткая огневая
        // точка у напарника предпочтительнее защищённого ожидания без луча.
        if (context.isFlanker && !best.found)
            best = FindNearbyFallback(context);
        return best;
    }
}
