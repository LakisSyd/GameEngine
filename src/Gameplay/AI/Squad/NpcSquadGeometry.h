#pragma once

#include <algorithm>
#include <cmath>
#include <DirectXMath.h>

// Чистая геометрия построения позиции напарника. Здесь нет выбора роли,
// NavMesh и изменения состояния NPC: тактические решения остаются у StateSystem.
namespace NpcSquadGeometry
{
    struct HorizontalBasis
    {
        float towardX = 0.0f;
        float towardZ = 0.0f;
        float sideX = 0.0f;
        float sideZ = 0.0f;
    };

    // У флангера продольная ось идёт от контакта к напарнику; у подавляющего
    // она продолжает линию между бойцами. При совпадении позиций Entity задаёт
    // постоянный знак, чтобы нормализация нулевого вектора не дала NaN.
    inline HorizontalBasis MakeBasis(const DirectX::XMFLOAT3& npc,
        const DirectX::XMFLOAT3& buddy, const DirectX::XMFLOAT3& contact,
        bool isFlanker, bool npcHasLowerId)
    {
        const float npcDx = npc.x - buddy.x;
        const float npcDz = npc.z - buddy.z;
        const float gap = std::hypot(npcDx, npcDz);
        const float contactDx = buddy.x - contact.x;
        const float contactDz = buddy.z - contact.z;
        const float contactGap = std::hypot(contactDx, contactDz);
        const bool hasBuddyDirection = gap > 0.01f;
        const float towardX = hasBuddyDirection
            ? (isFlanker && contactGap > 0.01f
                ? contactDx / contactGap : npcDx / gap)
            : (npcHasLowerId ? 1.0f : -1.0f);
        const float towardZ = hasBuddyDirection
            ? (isFlanker && contactGap > 0.01f
                ? contactDz / contactGap : npcDz / gap)
            : 0.0f;
        return {towardX, towardZ, -towardZ, towardX};
    }

    // Строит мировую точку из продольного и бокового смещения; высота всегда
    // берётся у NPC, чтобы кандидат не наследовал высоту контакта или напарника.
    inline DirectX::XMFLOAT3 Offset(const DirectX::XMFLOAT3& origin,
        const HorizontalBasis& basis, float forward, float lateral, float height)
    {
        return {origin.x + basis.towardX * forward + basis.sideX * lateral,
            height, origin.z + basis.towardZ * forward + basis.sideZ * lateral};
    }

    // Штрафуем позицию, если напарник находится внутри центральной части
    // отрезка от стрелка до контакта и ближе 1,5 м к линии огня.
    inline float BuddyFireLanePenalty(const DirectX::XMFLOAT3& shooter,
        const DirectX::XMFLOAT3& buddy, const DirectX::XMFLOAT3& contact)
    {
        const float fireX = contact.x - shooter.x;
        const float fireZ = contact.z - shooter.z;
        const float fireLengthSquared = fireX * fireX + fireZ * fireZ;
        if (fireLengthSquared <= 0.0001f)
            return 0.0f;
        const float projection = std::clamp(
            ((buddy.x - shooter.x) * fireX +
                (buddy.z - shooter.z) * fireZ) / fireLengthSquared,
            0.0f, 1.0f);
        const float closestX = shooter.x + fireX * projection;
        const float closestZ = shooter.z + fireZ * projection;
        const float dx = buddy.x - closestX;
        const float dz = buddy.z - closestZ;
        return projection > 0.05f && projection < 0.95f &&
            dx * dx + dz * dz < 1.5f * 1.5f ? 30.0f : 0.0f;
    }

}
