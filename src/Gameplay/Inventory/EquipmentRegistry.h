#pragma once
#include <vector>
#include "EquipmentDefinition.h"

class EquipmentRegistry
{
public:

    // ID совпадает с индексом. Не меняем порядок зарегистрированных описаний.
    uint32_t Register(EquipmentDefinition definition)
    {
        if (definition.name.empty())
            return INVALID_EQUIPMENT_ID;

        if (definition.slot >= EquipmentSlot::Count)
            return INVALID_EQUIPMENT_ID;

        if (definition.maxDurability <= 0.0f)
            return INVALID_EQUIPMENT_ID;

        const auto id = static_cast<uint32_t>(definitions.size());
        definition.id = id;

        if(definitions.size() >= INVALID_EQUIPMENT_ID)
            return INVALID_EQUIPMENT_ID;

        definitions.push_back(std::move(definition));
        return id;
    }

    // Вектор может переехать при регистрации. Храним ID и получаем указатель заново.
    const EquipmentDefinition* Get(uint32_t id) const
    {
        if (id >= definitions.size())
            return nullptr;
        return &definitions[id];
    }

    size_t Count() const { return definitions.size(); }

private:
    std::vector<EquipmentDefinition> definitions;
};