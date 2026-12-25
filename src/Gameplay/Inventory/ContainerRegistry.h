#pragma once

#include "InventoryTypes.h"
#include "Registry.h"

// Здесь остаются правила инвентаря. Выдачей ID и поколениями занимается Registry.
class ContainerRegistry
{
    using Storage = Registry<InventoryContainer>;
    Storage storage;
    static_assert(Storage::InvalidID == INVALID_CONTAINER_ID);

public:
    // Сохраняем прежний интерфейс для кода, который разбирает ID контейнеров.
    static constexpr auto MakeID(std::uint16_t index, std::uint16_t generation)
    {
        return Storage::MakeID(index, generation);
    }

    static constexpr auto GetIndex(std::uint32_t id) { return Storage::GetIndex(id); }
    static constexpr auto GetGeneration(std::uint32_t id) { return Storage::GetGeneration(id); }

    InventoryContainer* Get(std::uint32_t id) { return storage.Get(id); }
    const InventoryContainer* Get(std::uint32_t id) const { return storage.Get(id); }

    std::uint32_t Create(const std::string& name, std::uint32_t capacity)
    {
        if (name.empty() || capacity == 0) return INVALID_CONTAINER_ID;

        InventoryContainer bag{};
        bag.name = name;
        bag.cells.resize(capacity);
        const auto id = storage.Create(std::move(bag));
        // HUD и сохранения используют ID из самого контейнера.
        if (auto* stored = storage.Get(id)) stored->id = id;
        return id;
    }

    bool Destroy(std::uint32_t id)
    {
        // Снятие рюкзака лишь отключает доступ к нему через DetachContainer.
        // Удалить сам контейнер можно только после освобождения всех ячеек.
        const auto* bag = Get(id);
        return bag && bag->Used() == 0 && storage.Destroy(id);
    }
};
