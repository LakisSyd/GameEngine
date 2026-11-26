#pragma once

#include <algorithm>
#include <cmath>
#include <chrono>
#include <limits>
#include <vector>

#include "ECSRegistry.h"
#include "NPCComponents.h"
#include "Gameplay/AI/NpcCombatMath.h"
#include "Gameplay/AI/NpcCombatDecisionRules.h"
#include "Gameplay/AI/NpcCoverProtection.h"
#include "Gameplay/AI/NpcCoverReservations.h"
#include "Gameplay/AI/NpcCoverTransitionDecision.h"
#include "Gameplay/AI/NpcNavMeshSystem.h"
#include "Physics/PhysicsRaycast.h"

// Runtime cover uses NavMesh and live physical geometry.
struct NpcCoverSearchResult
{
    bool found = false;
    bool dynamic = false;
    Entity coverEntity = INVALID_ENTITY;
    DirectX::XMFLOAT3 coverPosition{};
    DirectX::XMFLOAT3 peekPosition{};
    bool crouched = false;
    float score = (std::numeric_limits<float>::max)();
    float rank = (std::numeric_limits<float>::max)();
    float routeLength = 0.0f;
};

struct NpcCoverSeparationStep
{
    bool found = false;
    DirectX::XMFLOAT3 position{};
    float routeLength = 0.0f;
};

// Геометрический модуль поиска укрытия.
//
// ЧТО ОН ЧИТАЕТ:
//   * фактическую позицию NPC и динамические кандидаты;
//   * достижимость NavMesh;
//   * статическую/кинематическую геометрию физического мира;
//   * последнюю подтверждённую позицию угрозы.
//
// ЧТО ОН МЕНЯЕТ:
//   * только диагностические счётчики и линии в tactical.
//
// ЧЕГО ОН НЕ ДЕЛАЕТ:
//   * не меняет NpcState;
//   * не назначает маршрут;
//   * не решает, нужно ли NPC вообще искать укрытие.
class NpcCoverQuery
{
public:
    // Если все защищённые позиции требуют пройти через видимого врага,
    // находим короткий промежуточный шаг в сторону от последнего контакта.
    // Это ещё не укрытие: после прибытия обычный FindBest проверит защиту,
    // обзор и резервирование заново. Истинную скрытую позицию не читаем.
    static NpcCoverSeparationStep FindSafeSeparationStep(
        ECSRegistry& registry, Entity currentRoom,
        const DirectX::XMFLOAT3& position,
        const DirectX::XMFLOAT3& lastKnownThreat)
    {
        NpcCoverSeparationStep best{};
        float bestScore = (std::numeric_limits<float>::max)();
        const float dx = position.x - lastKnownThreat.x;
        const float dz = position.z - lastKnownThreat.z;
        const float distance = std::hypot(dx, dz);
        if (distance < 0.1f || distance > 10.0f)
            return best;
        const float awayX = dx / distance;
        const float awayZ = dz / distance;
        for (const float radius : {3.0f, 4.5f})
        {
            for (const float angle : {0.0f, 0.75f, -0.75f, 1.45f, -1.45f})
            {
                const float x = awayX * std::cos(angle) - awayZ * std::sin(angle);
                const float z = awayX * std::sin(angle) + awayZ * std::cos(angle);
                const DirectX::XMFLOAT3 desired{
                    position.x + x * radius, position.y, position.z + z * radius};
                DirectX::XMFLOAT3 reachable{};
                std::vector<DirectX::XMFLOAT3> route;
                if (!NpcNavMeshSystem::FindReachablePoint(registry, currentRoom,
                        position, desired, reachable, &route) ||
                    NpcCombatMath::HorizontalDistanceSquared(desired, reachable) > 0.64f)
                    continue;
                const float nextDistance = std::sqrt(
                    NpcCombatMath::HorizontalDistanceSquared(reachable, lastKnownThreat));
                const auto travel = AssessNpcCoverRoute(route, &lastKnownThreat);
                if (nextDistance < distance + 0.75f ||
                    travel.crossesContact || travel.length < 1.5f || travel.length > 6.0f)
                    continue;
                const float score = travel.length + std::abs(angle) * 0.6f;
                if (score >= bestScore)
                    continue;
                bestScore = score;
                best = {true, reachable, travel.length};
            }
        }
        return best;
    }

    // Evaluate the actual position first, then bounded dynamic candidates.
    static NpcCoverSearchResult FindBest(
        ECSRegistry& registry,
        Entity npcEntity,
        Entity targetEntity,
        Entity currentRoom,
        const DirectX::XMFLOAT3& npcPosition,
        const DirectX::XMFLOAT3& threatPosition,
        NpcTacticalComponent& tactical,
        btDynamicsWorld* world,
        bool allowDynamicProvider = true,
        const DirectX::XMFLOAT3* excludedPosition = nullptr,
        float exclusionRadius = 1.5f,
        const DirectX::XMFLOAT3* routeContact = nullptr,
        float routeLimit = (std::numeric_limits<float>::infinity)())
    {
        NpcCoverSearchResult result{};

        // Диагностика относится только к последнему полному поиску.
        tactical.coverRejectedProtection = 0;
        tactical.coverRejectedSight = 0;
        tactical.coverRejectedPath = 0;
        tactical.coverRejectedContactRoute = 0;
        tactical.coverRejectedLongRoute = 0;
        tactical.dynamicCoverRejectedRays.clear();
        tactical.dynamicCoverPeekRays.clear();
        tactical.dynamicCoverAcceptedRays.clear();
        if (!world)
            return result;

        SearchMetrics metrics(tactical);
        tactical.coverSelectionReason = "No viable dynamic position";
        const ReservationSnapshot reservations = GatherReservations(registry, npcEntity);
        if (allowDynamicProvider)
        {
            FindBestDynamic(
                registry,
                npcEntity,
                targetEntity,
                currentRoom,
                npcPosition,
                threatPosition,
                tactical,
                world,
                excludedPosition,
                exclusionRadius,
                reservations,
                result,
                routeContact,
                routeLimit);
        }

        return result;
    }

    // A local retry retains the wall that already protects the NPC. The
    // blocking collider is queried from known contact information, never from
    // an unseen actor's Transform. The bounded samples cover the other side
    // short shifts along the current wall.
    static NpcCoverSearchResult FindLocalAlternative(
        ECSRegistry& registry, Entity npcEntity, Entity targetEntity, Entity currentRoom,
        const DirectX::XMFLOAT3& npcPosition, const DirectX::XMFLOAT3& threatPosition,
        NpcTacticalComponent& tactical, btDynamicsWorld* world,
        const DirectX::XMFLOAT3* routeContact = nullptr,
        float routeLimit = (std::numeric_limits<float>::infinity)(),
        bool allowDynamicProvider = true)
    {
        NpcCoverSearchResult result{};
        SearchMetrics metrics(tactical);
        if (!world)
            return result;
        const auto* wall = BlockingWall(*world, threatPosition, tactical.coverPosition,
            tactical.coverUsesCrouch);
        if (!wall)
            return result;

        const auto reservations = GatherReservations(registry, npcEntity);
        std::vector<DirectX::XMFLOAT3> route;
        const auto tryPosition = [&](Entity marker, bool dynamic,
            const DirectX::XMFLOAT3& desired, const DirectX::XMFLOAT3& desiredPeek,
            float protectionHeight, bool crouched)
        {
            ++tactical.coverCandidatesChecked;
            if (BlockedPeek(tactical, desiredPeek) || reservations.BlocksSpace(desired))
                return;
            DirectX::XMFLOAT3 waiting{}, peek{};
            if (!NpcNavMeshSystem::FindReachablePoint(registry, currentRoom,
                    npcPosition, desired, waiting, &route) ||
                NpcCombatMath::HorizontalDistanceSquared(waiting, desired) > 0.36f ||
                BlockingWall(*world, threatPosition, waiting, crouched) != wall)
                return;
            const auto travel = AssessNpcCoverRoute(route, routeContact);
            if (RejectRoute(tactical, travel, (std::min)(6.0f, routeLimit)) ||
                !ProtectedLocalRoute(*world, route, threatPosition,
                    protectionHeight, reservations.body.radius, crouched))
                return;
            if (!FindReachablePeek(registry, currentRoom, waiting, desiredPeek, peek,
                    tactical, routeContact, route, 4.5f) ||
                BlockedPeek(tactical, peek) || reservations.BlocksSpace(peek) ||
                reservations.BlocksSpace(waiting) ||
                !CanSeeTargetFromPeek(targetEntity, peek, threatPosition, world, npcEntity))
                return;

            // A different opening can justify retaining the exact waiting
            // point. Purely repeating the current opening never qualifies.
            if (NpcCombatMath::HorizontalDistanceSquared(peek, tactical.peekPosition) < 0.64f)
                return;
            const float score = travel.length * travel.length +
                NpcCombatMath::HorizontalDistanceSquared(waiting, peek);
            if (score >= result.rank)
                return;
            result.found = true;
            result.dynamic = dynamic;
            result.coverEntity = marker;
            result.coverPosition = waiting;
            result.peekPosition = peek;
            result.crouched = crouched;
            result.routeLength = travel.length;
            result.score = result.rank = score;
        };

        if (allowDynamicProvider)
        {
            const float dx = tactical.coverPosition.x - threatPosition.x;
            const float dz = tactical.coverPosition.z - threatPosition.z;
            const float distance = std::hypot(dx, dz);
            if (distance > 0.01f)
            {
                const float sideX = -dz / distance, sideZ = dx / distance;
                for (const float offset : {0.0f, -0.8f, 0.8f, -1.6f, 1.6f, -2.4f, 2.4f})
                {
                    const DirectX::XMFLOAT3 waiting{tactical.coverPosition.x + sideX * offset,
                        tactical.coverPosition.y, tactical.coverPosition.z + sideZ * offset};
                    for (const float opening : {-0.35f, 0.35f, -0.7f, 0.7f, -1.1f, 1.1f, -1.6f, 1.6f, -2.2f, 2.2f})
                        tryPosition(INVALID_ENTITY, true, waiting,
                            {waiting.x + sideX * opening, waiting.y, waiting.z + sideZ * opening},
                            tactical.coverUsesCrouch ? 1.10f : 1.25f, tactical.coverUsesCrouch);
                }
            }
        }
        return result;
    }

    // Возвращает ту же базовую цену, которую используют поставщики авторских
    // и динамических укрытий. Публичный фасад нужен координатору перехода:
    // перед сменой он обязан сравнить найденное B с уже занятым A, а не просто
    // принять «лучший из оставшихся» вариант после преждевременного отказа от A.
    static float ScorePosition(
        const NpcTacticalComponent& tactical,
        const DirectX::XMFLOAT3& npcPosition,
        const DirectX::XMFLOAT3& threatPosition,
        const DirectX::XMFLOAT3& candidate)
    {
        return ScoreCandidate(
            tactical,
            npcPosition,
            threatPosition,
            candidate,
            NpcCombatMath::HorizontalDistanceSquared(npcPosition, candidate));
    }

private:
    struct SearchMetrics
    {
        NpcTacticalComponent& tactical;
        std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        std::uint64_t rays = NpcCoverProtection::raycastCount;
        explicit SearchMetrics(NpcTacticalComponent& value) : tactical(value)
        { tactical.coverCandidatesChecked = 0; }
        ~SearchMetrics()
        {
            tactical.coverSearchMilliseconds = std::chrono::duration<float, std::milli>(
                std::chrono::steady_clock::now() - start).count();
            tactical.coverSearchRaycasts = NpcCoverProtection::raycastCount - rays;
        }
    };
    static bool BlockedPeek(const NpcTacticalComponent& tactical,
        const DirectX::XMFLOAT3& position)
    {
        return tactical.blockedPeekTime > 0.0f &&
            NpcCombatMath::HorizontalDistanceSquared(position, tactical.blockedPeekPosition) < 0.64f;
    }

    static const btCollisionObject* BlockingWall(btDynamicsWorld& world,
        const DirectX::XMFLOAT3& threat, const DirectX::XMFLOAT3& waiting, bool crouched)
    {
        const btVector3 from(threat.x, threat.y + 1.45f, threat.z);
        const btVector3 to(waiting.x, waiting.y + (crouched ? 0.75f : 1.15f), waiting.z);
        NpcCoverProtection::GeometryRay ray(from, to);
        world.rayTest(from, to, ray);
        return ray.m_collisionObject;
    }

    // A local shift must remain protected throughout the Detour polyline.
    // This prevents selecting the far face of the same collider through a
    // path that would walk around its exposed front.
    static bool ProtectedLocalRoute(btDynamicsWorld& world,
        const std::vector<DirectX::XMFLOAT3>& route,
        const DirectX::XMFLOAT3& threat, float height, float radius, bool crouched)
    {
        if (route.empty())
            return false;
        for (std::size_t i = 0; i < route.size(); ++i)
        {
            const auto& start = route[i ? i - 1 : 0];
            const auto& end = route[i];
            const int steps = (std::max)(1, static_cast<int>(std::ceil(
                std::hypot(end.x - start.x, end.z - start.z) / 0.6f)));
            for (int step = 0; step <= steps; ++step)
            {
                const float t = static_cast<float>(step) / steps;
                const DirectX::XMFLOAT3 point{start.x + (end.x - start.x) * t,
                    start.y + (end.y - start.y) * t, start.z + (end.z - start.z) * t};
                if (!NpcCoverProtection::IsProtected(world, threat, point, height, radius, crouched))
                    return false;
            }
        }
        return true;
    }

    struct Reservation
    {
        Entity marker;
        DirectX::XMFLOAT3 cover, peek;
        NpcCoverReservations::Capsule body;
        bool ally;
    };

    struct ReservationSnapshot
    {
        NpcCoverReservations::Capsule body;
        std::vector<Reservation> claims;

        bool ClaimsMarker(Entity marker) const
        {
            return std::any_of(claims.begin(), claims.end(),
                [marker](const Reservation& claim) { return claim.marker == marker; });
        }

        bool BlocksSpace(const DirectX::XMFLOAT3& position) const
        {
            return std::any_of(claims.begin(), claims.end(), [&](const Reservation& claim)
            {
                // Allies can share their orders. An unseen hostile's position
                // cannot reject an otherwise valid point through this board.
                return claim.ally &&
                    (NpcCoverReservations::Overlaps(position, body, claim.cover, claim.body) ||
                     NpcCoverReservations::Overlaps(position, body, claim.peek, claim.body));
            });
        }
    };

    static ReservationSnapshot GatherReservations(ECSRegistry& registry, Entity npc)
    {
        const auto capsule = [&](Entity entity) -> NpcCoverReservations::Capsule {
            const auto* controller = registry.GetComponent<CharacterController>(entity);
            return controller ? NpcCoverReservations::Capsule{
                controller->capsuleRadius, controller->capsuleHeight}
                : NpcCoverReservations::Capsule{0.4f, 1.4f};
        };
        ReservationSnapshot result{capsule(npc), {}};
        const auto* faction = registry.GetComponent<FactionComponent>(npc);
        registry.ForEach<NpcTacticalComponent, CharacterVitalsComponent>(
            [&](Entity entity, const NpcTacticalComponent& tactical, const CharacterVitalsComponent& vitals)
            {
                if (entity == npc || !NpcCoverReservations::IsLiveClaim(
                    registry.HasComponent<ActiveComponent>(entity), vitals.health,
                    tactical.reservedCover, tactical.dynamicCoverActive))
                    return;
                const auto* otherFaction = registry.GetComponent<FactionComponent>(entity);
                result.claims.push_back({tactical.reservedCover, tactical.coverPosition,
                    tactical.peekPosition, capsule(entity), faction && otherFaction &&
                        faction->faction == otherFaction->faction});
            });
        return result;
    }

    // Current position, short shifts and bounded radial NavMesh samples.
    static void FindBestDynamic(
        ECSRegistry& registry,
        Entity npcEntity,
        Entity targetEntity,
        Entity currentRoom,
        const DirectX::XMFLOAT3& npcPosition,
        const DirectX::XMFLOAT3& threatPosition,
        NpcTacticalComponent& tactical,
        btDynamicsWorld* world,
        const DirectX::XMFLOAT3* excludedPosition,
        float exclusionRadius,
        const ReservationSnapshot& reservations,
        NpcCoverSearchResult& best,
        const DirectX::XMFLOAT3* routeContact,
        float routeLimit)
    {
        std::vector<DirectX::XMFLOAT3> route;
        const int sampleCount =
            std::clamp(tactical.dynamicCoverSamples, 8, 96);
        const float searchRadius =
            (std::max)(3.0f, tactical.dynamicCoverSearchRadius);

        for (int sample = -1; sample < sampleCount; ++sample)
        {
            ++tactical.coverCandidatesChecked;
            const bool current = sample == -1;
            const float normalized =
                static_cast<float>(sample) / static_cast<float>(sampleCount);
            const float angle = normalized * DirectX::XM_2PI;

            // Три чередующихся кольца позволяют увидеть и ближайшие стены, и
            // более дальние позиции, не создавая отдельную сетку кандидатов.
            const int ring = sample % 3;
            const float radius = current ? 0.0f : (ring == 0 ? 1.5f : searchRadius * (ring == 1 ? 0.55f : 1.0f));
            const DirectX::XMFLOAT3 desired{
                npcPosition.x + std::cos(angle) * radius,
                npcPosition.y,
                npcPosition.z + std::sin(angle) * radius
            };

            DirectX::XMFLOAT3 reachable{};
            if (!NpcNavMeshSystem::FindReachablePoint(
                    registry,
                    currentRoom,
                    npcPosition,
                    desired,
                    reachable,
                    &route))
            {
                ++tactical.coverRejectedPath;
                continue;
            }

            const float projectionDx = reachable.x - desired.x;
            const float projectionDz = reachable.z - desired.z;
            if (projectionDx * projectionDx + projectionDz * projectionDz >
                2.25f)
            {
                ++tactical.coverRejectedPath;
                AddDebugRay(tactical.dynamicCoverRejectedRays,
                    desired, reachable);
                continue;
            }

            if (current) reachable = npcPosition;
            const auto travel = AssessNpcCoverRoute(route, routeContact);
            if (RejectRoute(tactical, travel, routeLimit) || reservations.BlocksSpace(reachable))
                continue;

            if (excludedPosition)
            {
                const float excludedDx = reachable.x - excludedPosition->x;
                const float excludedDz = reachable.z - excludedPosition->z;
                const float safeRadius = (std::max)(0.0f, exclusionRadius);
                if (excludedDx * excludedDx + excludedDz * excludedDz <=
                    safeRadius * safeRadius)
                {
                    continue;
                }
            }

            const float threatDx = reachable.x - threatPosition.x;
            const float threatDz = reachable.z - threatPosition.z;
            const float threatDistanceSquared =
                threatDx * threatDx + threatDz * threatDz;

            NpcCoverProtection::Assessment assessment;
            bool crouched = false;
            bool protectedPose = NpcCoverProtection::IsProtected(*world, threatPosition,
                reachable, 1.25f, reservations.body.radius, false, current ? &assessment : nullptr);
            if (!protectedPose)
            {
                crouched = true;
                protectedPose = NpcCoverProtection::IsProtected(*world, threatPosition,
                    reachable, 1.10f, reservations.body.radius, true, current ? &assessment : nullptr);
            }
            if (current)
            {
                tactical.currentProtectionRays = assessment.rays;
                for (int zone = 0; zone < 3; ++zone)
                    tactical.currentBodyProtection[zone] = assessment.tested[zone]
                        ? float(assessment.blocked[zone]) / assessment.tested[zone] : 0.0f;
                tactical.currentPositionScore = ScorePosition(tactical, npcPosition, threatPosition, npcPosition);
                tactical.coverDepartureReason = protectedPose
                    ? "Current position protected; checking a usable firing opening"
                    : "Current position exposed even when crouched";
            }
            if (threatDistanceSquared < 9.0f || !protectedPose)
            {
                ++tactical.coverRejectedProtection;
                AddDebugRay(tactical.dynamicCoverRejectedRays, threatPosition, reachable);
                continue;
            }
            if (!NpcCombatDecisionRules::AllowsSquadDestination(
                    tactical, npcPosition, reachable, threatPosition))
                continue;

            float exposedTravel = 0.0f;
            for (std::size_t i = 1; i < route.size(); ++i)
            {
                const auto& start = route[i - 1];
                const auto& end = route[i];
                const float length = std::hypot(end.x - start.x, end.z - start.z);
                const int steps = std::clamp(static_cast<int>(std::ceil(length / 2.0f)), 1, 8);
                for (int step = 0; step < steps; ++step)
                {
                    const float t = (step + 0.5f) / steps;
                    const btVector3 from(threatPosition.x, threatPosition.y + 1.45f, threatPosition.z);
                    const btVector3 to(start.x + (end.x - start.x) * t,
                        start.y + (end.y - start.y) * t + 1.15f, start.z + (end.z - start.z) * t);
                    NpcCoverProtection::GeometryRay ray(from, to);
                    world->rayTest(from, to, ray);
                    if (!ray.hasHit()) exposedTravel += length / steps;
                }
            }
            const float threatDistance = std::sqrt(threatDistanceSquared);
            const float sideX = -threatDz / threatDistance;
            const float sideZ = threatDx / threatDistance;
            bool peekFound = false;
            DirectX::XMFLOAT3 selectedPeek{};

            // Проверяем обе стороны препятствия. Первая реально доступная и
            // открытая сторона становится peekPosition этого кандидата.
            for (const float sideSign : { 0.0f, -0.35f, 0.35f, -0.7f, 0.7f, -1.1f, 1.1f, -1.6f, 1.6f, -2.2f, 2.2f })
            {
                const DirectX::XMFLOAT3 desiredPeek{
                    reachable.x + sideX * sideSign,
                    reachable.y,
                    reachable.z + sideZ * sideSign
                };
                DirectX::XMFLOAT3 reachablePeek{};

                if (!FindReachablePeek(registry, currentRoom, reachable, desiredPeek,
                        reachablePeek, tactical, routeContact, route, 3.0f))
                    continue;
                if (reservations.BlocksSpace(reachablePeek) || BlockedPeek(tactical, reachablePeek))
                    continue;

                AddDebugRay(tactical.dynamicCoverPeekRays,
                    reachablePeek, threatPosition);

                if (CanSeeTargetFromPeek(
                        targetEntity,
                        reachablePeek,
                        threatPosition,
                        world, npcEntity))
                {
                    selectedPeek = reachablePeek;
                    peekFound = true;
                    break;
                }
            }

            if (!peekFound)
            {
                if (current) tactical.coverDepartureReason = "Protected position has no reachable firing opening within 2.2m";
                ++tactical.coverRejectedSight;
                continue;
            }

            const float score = ScoreCandidate(tactical, npcPosition,
                threatPosition, reachable, travel.length * travel.length) +
                exposedTravel * (tactical.underFireTime > 0.0f ? 8.0f : 3.0f);
            const float rank = score + NpcCoverTransitionDecision::TravelRisk(
                travel.length * travel.length, tactical.underFireTime > 0.0f);
            if (rank >= best.rank)
                continue;

            best.found = true;
            best.dynamic = true;
            best.coverEntity = INVALID_ENTITY;
            best.coverPosition = reachable;
            best.peekPosition = selectedPeek;
            best.crouched = crouched;
            best.routeLength = travel.length;
            best.score = score;
            best.rank = rank;
            tactical.selectedPositionScore = rank;
            tactical.coverSelectionReason = current ? "Retain current geometry protection and short firing opening"
                : "Reachable dynamic protection with a verified firing opening";
            if (current)
            {
                tactical.coverDepartureReason = "Stay: current position already protects and supports combat";
                break;
            }
        }

        if (best.found && best.dynamic)
        {
            AddDebugRay(tactical.dynamicCoverAcceptedRays,
                npcPosition, best.coverPosition);
        }
    }

    // A cover reservation includes two legs. The opening can be next to the
    // opponent even when the waiting point is well clear. Assess the actual
    // walk from that waiting point, using the same contact and escape rules.
    static bool FindReachablePeek(ECSRegistry& registry, Entity room,
        const DirectX::XMFLOAT3& wait, const DirectX::XMFLOAT3& desired,
        DirectX::XMFLOAT3& peek, NpcTacticalComponent& tactical,
        const DirectX::XMFLOAT3* routeContact, std::vector<DirectX::XMFLOAT3>& route,
        float routeLimit = (std::numeric_limits<float>::infinity)())
    {
        const bool assess = routeContact || std::isfinite(routeLimit);
        if (!NpcNavMeshSystem::FindReachablePoint(registry, room, wait, desired, peek,
                assess ? &route : nullptr) ||
            NpcCombatMath::HorizontalDistanceSquared(peek, desired) > 0.64f)
            return false;
        return !assess || !RejectRoute(tactical, AssessNpcCoverRoute(route, routeContact), routeLimit);
    }

    static bool RejectRoute(NpcTacticalComponent& tactical,
        const NpcCoverRouteAssessment& travel, float routeLimit)
    {
        if (travel.crossesContact)
        {
            ++tactical.coverRejectedContactRoute;
            return true;
        }
        if (travel.length > routeLimit)
        {
            ++tactical.coverRejectedLongRoute;
            return true;
        }
        return false;
    }

    static float ScoreCandidate(
        const NpcTacticalComponent& tactical,
        const DirectX::XMFLOAT3& npcPosition,
        const DirectX::XMFLOAT3& threatPosition,
        const DirectX::XMFLOAT3& candidate,
        float travelSquared)
    {

        const float candidateDx = candidate.x - threatPosition.x;
        const float candidateDz = candidate.z - threatPosition.z;
        const float candidateDistance = std::sqrt(
            candidateDx * candidateDx + candidateDz * candidateDz);

        const float currentDx = npcPosition.x - threatPosition.x;
        const float currentDz = npcPosition.z - threatPosition.z;
        const float currentDistance = std::sqrt(
            currentDx * currentDx + currentDz * currentDz);

        float desiredRange = (std::max)(3.0f, tactical.preferredRange);
        float rangeWeight = 0.45f;

        if (tactical.activeStyle == NpcTacticalStyle::Assault)
        {
            desiredRange *= 0.80f;
            rangeWeight = 0.20f;
        }
        else if (tactical.activeStyle == NpcTacticalStyle::Defensive)
        {
            desiredRange *= 1.20f;
            rangeWeight = 1.40f;
        }

        // Injured NPCs pay more for travel and prefer a little more space.
        // This modifies the existing score for all providers and keep/switch.
        const float caution = std::clamp(tactical.injuryCaution, 0.0f, 1.0f);
        desiredRange *= 1.0f + caution * 0.25f;
        rangeWeight = (std::max)(rangeWeight, caution * 1.4f);
        const float rangeError = candidateDistance - desiredRange;
        float score = travelSquared * (1.0f + caution * 2.0f) +
            rangeError * rangeError * rangeWeight;

        // Роль разрешает выбрать между уже проверенными точками. Небольшой
        // ограниченный штраф действует и при честном сравнении с текущим укрытием.
        if (tactical.role == NpcSquadRole::Suppressor)
            score += 0.35f * (std::min)(travelSquared, 16.0f);
        if (tactical.role != NpcSquadRole::None && tactical.squadBuddy != INVALID_ENTITY)
        {
            const float gap = std::sqrt(NpcCombatMath::HorizontalDistanceSquared(
                candidate, tactical.squadBuddyAnchor));
            if (tactical.role == NpcSquadRole::Flanker)
            {
                const float crowding = (std::max)(0.0f, 4.0f - gap);
                score += crowding * crowding * (1.0f - caution);
            }

            // За пределами 8 м учитываем, сближает ли точка уже разошедшуюся
            // пару или разрывает её дальше. Ограничиваем вклад относительно
            // нынешнего положения: одинокая доступная точка остаётся допустимой.
            const bool escapingContact = currentDistance < 4.0f && candidateDistance > currentDistance;
            if (tactical.underFireTime <= 0.0f && !escapingContact && caution < 1.0f)
            {
                constexpr float comfortableGap = 8.0f;
                const float currentGap = std::sqrt(NpcCombatMath::HorizontalDistanceSquared(
                    npcPosition, tactical.squadBuddyAnchor));
                const float excessChange = std::clamp(
                    (std::max)(0.0f, gap - comfortableGap) -
                    (std::max)(0.0f, currentGap - comfortableGap), -6.0f, 6.0f);
                score += excessChange * std::abs(excessChange) * (1.0f - caution);
            }
        }

        // Defensive почти всегда предпочитает точку, которая не приближает его
        // к пушащему противнику. Это штраф, а не жёсткий запрет: при отсутствии
        // других вариантов NPC всё ещё способен выбрать единственную защиту.
        if (tactical.activeStyle == NpcTacticalStyle::Defensive &&
            candidateDistance < currentDistance)
        {
            const float unwantedAdvance = currentDistance - candidateDistance;
            score += 25.0f + unwantedAdvance * unwantedAdvance * 8.0f;
        }

        // Для наступательных стилей новая точка должна менять линию огня, а
        // не быть соседним маркером на той же прямой. Максимальную награду
        // получает боковой угол; Defensive сохраняет приоритет безопасности.
        if (tactical.activeStyle != NpcTacticalStyle::Defensive &&
            currentDistance > 0.1f && candidateDistance > 0.1f)
        {
            const float alignment = std::clamp(
                (currentDx * candidateDx + currentDz * candidateDz) /
                    (currentDistance * candidateDistance),
                -1.0f,
                1.0f);
            const float lateralAngle = 1.0f - std::abs(alignment);
            const float angleWeight =
                tactical.activeStyle == NpcTacticalStyle::Assault
                    ? 18.0f
                    : 8.0f;
            score -= lateralAngle * tactical.flankWeight * angleWeight * (1.0f - caution);
        }

        return score;
    }

    // Превращает локальное смещение авторского маркера в мировую позицию.
    static DirectX::XMFLOAT3 LocalOffset(
        const TransformComponent& transform,
        const DirectX::XMFLOAT3& offset)
    {
        DirectX::XMFLOAT3 result{};
        DirectX::XMStoreFloat3(
            &result,
            DirectX::XMVector3TransformCoord(
                DirectX::XMLoadFloat3(&offset),
                transform.GetWorldMatrix()));
        return result;
    }

    // Проверяет возможность стрельбы из peekPosition, не изменяя targetVisible.
    static bool CanSeeTargetFromPeek(
        Entity targetEntity,
        DirectX::XMFLOAT3 peekPosition,
        const DirectX::XMFLOAT3& targetPosition,
        btDynamicsWorld* world, Entity ignoredEntity = INVALID_ENTITY)
    {
        peekPosition.y += 1.45f;

        for (const float targetHeight : { 1.0f, 1.6f, 0.55f })
        {
            DirectX::XMFLOAT3 aimPoint = targetPosition;
            aimPoint.y += targetHeight;
            const DirectX::XMFLOAT3 direction{
                aimPoint.x - peekPosition.x,
                aimPoint.y - peekPosition.y,
                aimPoint.z - peekPosition.z
            };
            const float distance = DirectX::XMVectorGetX(
                DirectX::XMVector3Length(DirectX::XMLoadFloat3(&direction)));

            if (distance <= 0.01f)
                continue;

            PhysicsRaycastHit hit{};
            ++NpcCoverProtection::raycastCount;
            PhysicsRaycast::CastRay(
                peekPosition,
                direction,
                world,
                distance,
                ignoredEntity,
                nullptr,
                hit);

            if (!hit.collisionObject || hit.entity == targetEntity)
            {
                // The query needs both an eye line and approximate weapon clearance.
                // The ranged executor still validates the actual animated muzzle.
                auto muzzle = peekPosition;
                muzzle.y -= 0.30f;
                const DirectX::XMFLOAT3 muzzleDirection{
                    aimPoint.x - muzzle.x, aimPoint.y - muzzle.y, aimPoint.z - muzzle.z};
                const float muzzleDistance = std::hypot(muzzleDirection.x,
                    muzzleDirection.y, muzzleDirection.z);
                PhysicsRaycastHit muzzleHit{};
                ++NpcCoverProtection::raycastCount;
                PhysicsRaycast::CastRay(muzzle, muzzleDirection, world, muzzleDistance,
                    ignoredEntity, nullptr, muzzleHit);
                if (!muzzleHit.collisionObject || muzzleHit.entity == targetEntity)
                    return true;
            }
        }

        return false;
    }

    // Debug renderer ожидает пары точек: начало и конец каждого отрезка.
    static void AddDebugRay(
        std::vector<DirectX::XMFLOAT3>& rays,
        const DirectX::XMFLOAT3& from,
        const DirectX::XMFLOAT3& to)
    {
        rays.push_back(from);
        rays.push_back(to);
    }
};
