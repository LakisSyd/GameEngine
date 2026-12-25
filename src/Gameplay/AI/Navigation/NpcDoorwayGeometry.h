#pragma once

#include <algorithm>
#include <cmath>
#include <DirectXMath.h>

// Геометрия прохода через дверной проём. Здесь нет смены NpcState, открытия
// двери или физического движения: StateSystem использует готовые точки и меры.
namespace NpcDoorwayGeometry
{
    struct Approach
    {
        DirectX::XMFLOAT3 position{};
        float exitLength = 0.0f;
    };

    // NavMesh исходной комнаты не может построить путь до точки в соседней.
    // Поэтому перед пересечением проёма нужен промежуточный waypoint со
    // стороны исходной комнаты. При нулевой оси оставляем центр двери.
    inline Approach MakeApproach(const DirectX::XMFLOAT3& door,
        const DirectX::XMFLOAT3& exit, float waitDistance)
    {
        Approach result{door, 0.0f};
        const float dx = exit.x - door.x;
        const float dz = exit.z - door.z;
        result.exitLength = std::sqrt(dx * dx + dz * dz);
        if (result.exitLength <= 0.0001f)
            return result;
        const float approachDistance = std::clamp(
            waitDistance * 0.65f, 0.55f, 1.00f);
        result.position = {
            door.x - dx / result.exitLength * approachDistance,
            door.y,
            door.z - dz / result.exitLength * approachDistance};
        return result;
    }

    // Подписанная проекция положения на ось от двери к точке выхода.
    // Отрицательное значение означает сторону исходной комнаты. Сравнение
    // проекций удерживает NPC от возврата к waypoint уже внутри проёма.
    inline float ProgressAlongExitAxis(const DirectX::XMFLOAT3& point,
        const DirectX::XMFLOAT3& door, const DirectX::XMFLOAT3& exit,
        float exitLength)
    {
        if (exitLength <= 0.0001f)
            return 0.0f;
        return ((point.x - door.x) * (exit.x - door.x) +
            (point.z - door.z) * (exit.z - door.z)) / exitLength;
    }
}
