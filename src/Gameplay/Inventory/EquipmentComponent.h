#pragma once
#include <array>
#include <cassert>
#include "InventoryTypes.h"
#include "EquipmentSlot.h"

struct EquipmentComponent
{
    
    std::array<InventoryCell,
        static_cast<std::size_t>(EquipmentSlot::Count)>
        equipmentInstances{};


    EquipmentSlot Locate(InventoryCell target) const
    {
        if (!target.IsEmpty())
            for (std::size_t i = 0; i < equipmentInstances.size(); ++i)
                if (equipmentInstances[i] == target) return static_cast<EquipmentSlot>(i);
        return EquipmentSlot::Count;
    }

    // Ссылка позволяет изменить сам слот. Для чтения у константного компонента есть const-перегрузка.
    InventoryCell& GetSlot(EquipmentSlot slot)
    {
        assert(slot < EquipmentSlot::Count);
        return equipmentInstances[static_cast<std::size_t>(slot)];

    }
    const InventoryCell& GetSlot(EquipmentSlot slot) const
    {
        assert(slot < EquipmentSlot::Count);
        return equipmentInstances[static_cast<std::size_t>(slot)];
    }
};