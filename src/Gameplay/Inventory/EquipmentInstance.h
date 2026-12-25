#pragma once

// Состояние конкретной вещи. У двух одинаковых рюкзаков разные контейнеры и износ.
#include <cstdint>
constexpr uint32_t INVALID_CONTAINER_ID = UINT32_MAX;
constexpr uint32_t INVALID_DAMAGE_ID = UINT32_MAX;
constexpr uint32_t INVALID_EQUIPMENT_ID = UINT32_MAX;

struct EquipmentInstance
{
    uint32_t definitionID = INVALID_EQUIPMENT_ID; // ID определения предмета

    float durability = 1.0f; // Прочность предмета (0.0 - 1.0)

    float dirt = 0.0f; // Грязь на предмете (0.0 - 1.0)

    float wetness = 0.0f; // Влажность предмета (0.0 - 1.0)

    uint32_t damageID = INVALID_DAMAGE_ID; // ID повреждения предмета (если есть)

    uint32_t containerID = INVALID_CONTAINER_ID;

    bool IsEmpty() const
    {
        return definitionID == INVALID_EQUIPMENT_ID;
    }

};