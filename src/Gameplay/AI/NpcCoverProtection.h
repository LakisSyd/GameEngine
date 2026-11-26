#pragma once

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <vector>
#include <cstdint>
#include <DirectXMath.h>
#include <btBulletDynamicsCommon.h>

namespace NpcCoverProtection
{
    inline thread_local std::uint64_t raycastCount = 0;
    struct Assessment
    {
        int blocked[3]{};
        int tested[3]{};
        std::vector<DirectX::XMFLOAT3> rays;
    };
    // Проверяем коллайдеры уровня. Капсула другого персонажа, триггер или
    // предмет без физического контакта не превращают открытую точку в укрытие.
    class GeometryRay final : public btCollisionWorld::ClosestRayResultCallback
    {
    public:
        GeometryRay(const btVector3& from, const btVector3& to)
            : ClosestRayResultCallback(from, to) { ++raycastCount; }

        bool needsCollision(btBroadphaseProxy* proxy) const override
        {
            if (!ClosestRayResultCallback::needsCollision(proxy))
                return false;
            const auto* body = static_cast<const btCollisionObject*>(proxy->m_clientObject);
            // CharacterSpawnSystem добавляет CF_CHARACTER_OBJECT к исходным
            // флагам ghost. У Bullet среди них остаётся CF_STATIC_OBJECT, так
            // что проверка одной статичности принимает даже собственное тело
            // в конце луча за стену. Исключаем персонажей явно.
            return body &&
                (body->getCollisionFlags() & btCollisionObject::CF_CHARACTER_OBJECT) == 0 &&
                body->isStaticOrKinematicObject() && body->hasContactResponse() &&
                body->getActivationState() != DISABLE_SIMULATION;
        }
    };

    inline bool IsProtected(btDynamicsWorld& world, const DirectX::XMFLOAT3& lastKnownThreat,
        const DirectX::XMFLOAT3& waitingPosition, float protectionHeight, float capsuleRadius,
        bool crouched, Assessment* assessment = nullptr)
    {
        if (assessment) *assessment = {};
        const float dx = waitingPosition.x - lastKnownThreat.x;
        const float dz = waitingPosition.z - lastKnownThreat.z;
        const float distance = std::hypot(dx, dz);
        if (!std::isfinite(distance) || distance <= 0.01f)
            return false;

        const float sideX = dz / distance;
        const float sideZ = -dx / distance;
        const float shoulder = std::clamp(capsuleRadius * 0.65f, 0.12f, 0.35f);
        const float upper = (std::max)(protectionHeight, crouched ? 1.10f : 1.60f);
        if (!std::isfinite(lastKnownThreat.y) || !std::isfinite(waitingPosition.y) ||
            !std::isfinite(upper) || !std::isfinite(shoulder))
            return false;
        const float torso = upper * 0.70f;

        // Воспроизводимый запас на выглядывание вокруг последней известной
        // точки. Реальная позиция скрытой цели для этих проб не нужна.
        // Три положения наблюдения проверяют, остаётся ли поза закрытой
        // при небольшом смещении относительно подтверждённой точки контакта.
        bool protectedPose = true;
        for (const float viewpoint : {0.0f, -0.65f, 0.65f})
        {
            const btVector3 from(lastKnownThreat.x + sideX * viewpoint,
                lastKnownThreat.y + 1.45f, lastKnownThreat.z + sideZ * viewpoint);
            const auto blocked = [&](float height, float across, int zone)
            {
                const btVector3 to(waitingPosition.x + sideX * across,
                    waitingPosition.y + height, waitingPosition.z + sideZ * across);
                GeometryRay ray(from, to);
                world.rayTest(from, to, ray);
                if (assessment)
                {
                    ++assessment->tested[zone];
                    assessment->blocked[zone] += ray.hasHit() ? 1 : 0;
                    assessment->rays.push_back({from.x(), from.y(), from.z()});
                    assessment->rays.push_back({to.x(), to.y(), to.z()});
                }
                return ray.hasHit();
            };

            // Центр корпуса и верх позы должны быть закрыты с каждого угла.
            // Один край плеча может быть виден, если второе плечо закрыто.
            const bool lower = blocked(crouched ? 0.35f : 0.5f, 0.0f, 0);
            const bool center = blocked(torso, 0.0f, 1);
            const bool head = blocked(upper, 0.0f, 2);
            const bool left = blocked(torso, -shoulder, 1);
            const bool right = blocked(torso, shoulder, 1);
            protectedPose = protectedPose && lower && center && head && (left || right);
        }
        return protectedPose;
    }
}
