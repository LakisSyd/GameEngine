#pragma once
#include <cstdint>
#include <cstddef>
#include <variant>
#include "ItemRegistry.h"
#include <ECSTypes.h>
#include <string>
#include <vector>
#include <algorithm>

// Пара из ID контейнера и номера ячейки. Значение по умолчанию означает отсутствие адреса.
struct InventoryAddress
{
    std::uint32_t container = UINT32_MAX;
    std::size_t cell = 0;
    bool operator==(const InventoryAddress&) const = default;
};

// Ячейка хранит только ссылку. Быстрая клавиша может скопировать её без копирования вещи.
// Явно задаём пустое значение, поскольку Entity{0} может быть живой сущностью.
struct InventoryCell
{
    std::variant<ItemID, Entity> value{INVALID_ITEM_ID};
    bool operator==(const InventoryCell&) const = default;

    Entity Weapon() const
    {
        const auto* id = std::get_if<Entity>(&value);
        return id ? *id : INVALID_ENTITY;
    }

    ItemID Item() const
    {
        const auto* id = std::get_if<ItemID>(&value);
        return id ? *id : INVALID_ITEM_ID;
    }

    // Существование объекта проверяется через реестр при выполнении операции.
    bool IsEmpty() const { return Item() == INVALID_ITEM_ID && Weapon() == INVALID_ENTITY; }
};

struct InventoryContainer
{
    std::uint32_t id;
    std::string name;
    std::vector<InventoryCell> cells;

    std::size_t Used() const
    {
        return std::count_if(cells.begin(), cells.end(),
            [](const auto& cell) { return !cell.IsEmpty(); });
    }
};
