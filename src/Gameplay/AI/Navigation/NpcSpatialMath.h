#pragma once

#include <algorithm>
#include <cmath>
#include <DirectXMath.h>

// Общая математика наземного NPC. Она не читает ECS, не строит маршрут и не
// меняет состояние: движение, поиск, отряд и будущая помощь раненому могут
// использовать одни и те же правила координат и поворота.
namespace NpcSpatialMath
{
    // Расстояние на плоскости пола XZ. Высота палубы не меняет требуемый шаг.
    inline float HorizontalDistance(const DirectX::XMFLOAT3& a,
        const DirectX::XMFLOAT3& b)
    {
        const float dx = a.x - b.x;
        const float dz = a.z - b.z;
        return std::sqrt(dx * dx + dz * dz);
    }

    // Поворачиваем корпус к точке по кратчайшей дуге не быстрее maxStep за
    // кадр. Совпадающие XZ не задают направления и оставляют yaw прежним.
    inline void TurnToward(float& yaw, const DirectX::XMFLOAT3& from,
        const DirectX::XMFLOAT3& point, float maxStep)
    {
        const float dx = point.x - from.x;
        const float dz = point.z - from.z;
        if (dx * dx + dz * dz <= 0.001f)
            return;
        const float targetYaw = std::atan2(dx, dz) + DirectX::XM_PI;
        const float difference = std::atan2(
            std::sin(targetYaw - yaw), std::cos(targetYaw - yaw));
        yaw += std::clamp(difference, -maxStep, maxStep);
    }
}
