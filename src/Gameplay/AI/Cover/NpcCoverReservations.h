#pragma once

#include "ECSTypes.h"
#include <DirectXMath.h>
#include <algorithm>

namespace NpcCoverReservations
{
    struct Capsule
    {
        float radius;
        float cylinderHeight;
    };

    // A disabled or dead actor keeps its ECS components for inspection, but
    // that runtime state no longer grants exclusive use of a cover point.
    inline bool IsLiveClaim(bool active, float health, Entity marker, bool dynamic)
    {
        return active && health > 0.0f && (marker != INVALID_ENTITY || dynamic);
    }

    // NavMesh positions are capsule feet. Compare the distance between the
    // two vertical capsule axes, including both spherical ends. A single XZ
    // reservation would incorrectly block walkable positions on other decks.
    inline bool Overlaps(
        const DirectX::XMFLOAT3& first, Capsule firstBody,
        const DirectX::XMFLOAT3& second, Capsule secondBody)
    {
        const float firstStart = first.y + firstBody.radius;
        const float secondStart = second.y + secondBody.radius;
        const float vertical = (std::max)({0.0f,
            secondStart - firstStart - firstBody.cylinderHeight,
            firstStart - secondStart - secondBody.cylinderHeight});
        const float dx = first.x - second.x;
        const float dz = first.z - second.z;
        const float clearance = firstBody.radius + secondBody.radius;
        return dx * dx + dz * dz + vertical * vertical < clearance * clearance;
    }
}
