#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "ECSRegistry.h"
#include "Gameplay/AI/Components/NPCComponents.h"
#include "Gameplay/AI/Cover/NpcCoverProtection.h"
#include "Gameplay/AI/Navigation/NpcNavMeshSystem.h"
#include "Gameplay/AI/Navigation/NpcRouteGeometry.h"

struct NpcMedicalEvacuationPlan
{
    bool found = false;
    DirectX::XMFLOAT3 destination{};
    float routeLength = 0.0f;
};

// Ищет укрытие именно для пациента: ему не нужны огневой угол и peek-точка.
// Используем те же проверки NavMesh и физической защиты, что боевой cover AI.
class NpcMedicalEvacuation
{
public:
    static bool TryKnownThreat(ECSRegistry& registry, Entity patient,
        DirectX::XMFLOAT3& threat)
    {
        if (const auto* combat = registry.GetComponent<NPCCombatComponent>(patient);
            combat && combat->hasLastKnownPosition &&
            (combat->targetVisible || combat->targetRecheckTime > 0.0f))
        {
            threat = combat->lastKnownPosition;
            return true;
        }
        if (const auto* tactical = registry.GetComponent<NpcTacticalComponent>(patient))
        {
            if (tactical->squadHintTime > 0.0f)
            {
                threat = tactical->squadHintPosition;
                return true;
            }
            if (tactical->hasIncomingFireDirection &&
                tactical->incomingFireTurnTimer > 0.0f)
            {
                const auto* position = registry.GetComponent<TransformComponent>(patient);
                if (!position)
                    return false;
                // Попадание сообщает направление, а не точную позицию врага.
                // Условная точка нужна лишь для поиска стены между ними.
                threat = {
                    position->position.x + tactical->incomingFireDirection.x * 6.0f,
                    position->position.y,
                    position->position.z + tactical->incomingFireDirection.z * 6.0f
                };
                return true;
            }
        }
        return false;
    }

    static NpcMedicalEvacuationPlan FindProtectedDestination(
        ECSRegistry& registry, Entity patient, Entity currentRoom,
        btDynamicsWorld* world)
    {
        NpcMedicalEvacuationPlan best;
        if (!world)
            return best;
        const auto* position = registry.GetComponent<TransformComponent>(patient);
        const auto* vitals = registry.GetComponent<CharacterVitalsComponent>(patient);
        DirectX::XMFLOAT3 threat{};
        if (!position || !vitals || !TryKnownThreat(registry, patient, threat))
            return best;

        const float dx = position->position.x - threat.x;
        const float dz = position->position.z - threat.z;
        const float initialDistance = std::hypot(dx, dz);
        if (initialDistance < 0.5f)
            return best;

        const float awayX = dx / initialDistance;
        const float awayZ = dz / initialDistance;
        float bestCost = (std::numeric_limits<float>::max)();
        for (const float radius : {3.0f, 5.0f})
        {
            for (const float angle : {0.0f, -0.75f, 0.75f})
            {
                const float dirX = awayX * std::cos(angle) - awayZ * std::sin(angle);
                const float dirZ = awayX * std::sin(angle) + awayZ * std::cos(angle);
                const DirectX::XMFLOAT3 desired{
                    position->position.x + dirX * radius,
                    position->position.y,
                    position->position.z + dirZ * radius };
                DirectX::XMFLOAT3 reachable{};
                std::vector<DirectX::XMFLOAT3> route;
                if (!NpcNavMeshSystem::FindReachablePoint(registry, currentRoom,
                        position->position, desired, reachable, &route) ||
                    std::hypot(reachable.x - desired.x, reachable.z - desired.z) > 0.8f)
                    continue;

                const float threatDistance = std::hypot(
                    reachable.x - threat.x, reachable.z - threat.z);
                if (threatDistance < initialDistance + 1.5f ||
                    !NpcCoverProtection::IsProtected(
                        *world, threat, reachable, 1.6f, 0.4f, false))
                    continue;

                // Навигационный путь не должен срезать маршрут через точку
                // контакта, даже если его конечная точка защищена стеной.
                std::vector<DirectX::XMFLOAT3> fullRoute;
                fullRoute.reserve(route.size() + 2);
                fullRoute.push_back(position->position);
                fullRoute.insert(fullRoute.end(), route.begin(), route.end());
                fullRoute.push_back(reachable);
                const auto assessment = NpcRouteGeometry::Assess(
                    fullRoute, &threat);
                if (assessment.crossesContact)
                    continue;
                const float travel = assessment.length;

                // Не начинаем вынос, если кровопотеря вероятнее убьёт пациента
                // по дороге. В таком случае медик перевязывает его на месте.
                const float safeTime = vitals->bleedingRate > 0.0f
                    ? vitals->health / vitals->bleedingRate * 0.45f : 12.0f;
                if (travel > 8.0f || travel / 1.2f > safeTime)
                    continue;

                const float cost = travel - (threatDistance - initialDistance) * 0.3f;
                if (cost < bestCost)
                {
                    bestCost = cost;
                    best = {true, reachable, travel};
                }
            }
        }
        return best;
    }
};
