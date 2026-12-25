#pragma once

#include "EquipmentInstance.h"
#include "Registry.h"

// Отдельный тип, чтобы компилятор отличал ссылку на вещь от Entity оружия.
// Значение по умолчанию задавай явно через INVALID_ITEM_ID.
enum class ItemID : std::uint32_t { Invalid = UINT32_MAX };
inline constexpr ItemID INVALID_ITEM_ID = ItemID::Invalid;

// definitionID описывает модель вещи, а ItemID указывает на конкретный экземпляр.
// Две аптечки с одинаковым definitionID получают разные ItemID.
class ItemRegistry
{
    Registry<EquipmentInstance> storage;

public:
    ItemID Create(EquipmentInstance item)
    {
        if (item.IsEmpty()) return INVALID_ITEM_ID;
        return static_cast<ItemID>(storage.Create(std::move(item)));
    }

    EquipmentInstance* Get(ItemID id)
    {
        return storage.Get(static_cast<std::uint32_t>(id));
    }

    const EquipmentInstance* Get(ItemID id) const
    {
        return storage.Get(static_cast<std::uint32_t>(id));
    }

    // Перекладывание вещи меняет место хранения ID. Destroy нужен только
    // при окончательном удалении, после обработки связанных данных.
    bool Destroy(ItemID id)
    {
        return storage.Destroy(static_cast<std::uint32_t>(id));
    }
};
