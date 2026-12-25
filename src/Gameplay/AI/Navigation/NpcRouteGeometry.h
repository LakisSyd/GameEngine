#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>
#include <DirectXMath.h>

// Измеряет уже построенный маршрут NavMesh в игровых координатах. Не ищет
// путь и не принимает тактическое решение: укрытие, отряд и будущие действия
// NPC могут применить к одной оценке собственные ограничения.
namespace NpcRouteGeometry
{
    struct Assessment
    {
        float length = 0.0f;
        bool crossesContact = false;
    };

    // Суммируем длину ломаной по полу. Контакт считается пересечённым, если
    // участок проходит ближе 1,8 м к нему на том же уровне. NPC может уйти
    // от близкого врага, но маршрут не должен срезать путь через его позицию.
    inline Assessment Assess(std::span<const DirectX::XMFLOAT3> route,
        const DirectX::XMFLOAT3* contact)
    {
        Assessment result;
        constexpr float clearance = 1.8f;
        for (std::size_t i = 1; i < route.size(); ++i)
        {
            const auto& from = route[i - 1];
            const auto& to = route[i];
            const float x = to.x - from.x;
            const float z = to.z - from.z;
            const float squared = x * x + z * z;
            result.length += std::sqrt(squared);
            if (!contact || squared < 0.000001f)
                continue;

            const float offsetX = contact->x - from.x;
            const float offsetZ = contact->z - from.z;
            const float along = std::clamp((offsetX * x + offsetZ * z) / squared, 0.0f, 1.0f);
            const float height = from.y + (to.y - from.y) * along;
            const float dx = offsetX - x * along;
            const float dz = offsetZ - z * along;
            if (along > 0.0f && std::abs(contact->y - height) < 1.4f &&
                dx * dx + dz * dz < clearance * clearance)
                result.crossesContact = true;
        }
        return result;
    }
}
