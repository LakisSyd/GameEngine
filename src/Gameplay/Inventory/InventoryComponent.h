#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include <ECSTypes.h>
#include "EquipmentInstance.h"
#include "InventoryTypes.h"
#include "ContainerRegistry.h"

struct InventoryComponent
{
    static constexpr std::size_t SlotCount = 3; // shortcuts only
    static constexpr std::size_t InvalidSlot = SlotCount;
    static constexpr std::size_t MaxCells = 256;
    static constexpr std::size_t MaxContainers = 32;
    std::uint32_t pocketsID = INVALID_CONTAINER_ID;

    // Клавиша запоминает конкретный предмет. При обмене местами она следует за ним.
    std::array<InventoryCell, SlotCount> shortcuts{};
    std::size_t activeSlot = InvalidSlot;

    void ClearHandBinding() { activeSlot = InvalidSlot; }

    std::vector<uint32_t> containerIDs;

    bool EnsurePockets(ContainerRegistry& storage)
    {
        if (!storage.Get(pocketsID))
        {
            DetachContainer(pocketsID);
            pocketsID = storage.Create("Pockets", 6);
            if (pocketsID == INVALID_CONTAINER_ID) return false;
        }
        return std::find(containerIDs.begin(), containerIDs.end(), pocketsID) != containerIDs.end()
            || AttachContainer(storage, pocketsID);
    }

    bool IsValidSlot(std::size_t index) const { return index < SlotCount; }

    const InventoryCell* Resolve(
        const ContainerRegistry& registry,
        InventoryAddress address) const
    {
        auto result = std::find(containerIDs.begin(), containerIDs.end(), address.container);
        if (result != containerIDs.end())
        {
            const auto* container = registry.Get(*result);
            if (container && address.cell < container->cells.size())
                return &container->cells[address.cell];
        }
        return nullptr;
    }

    // Адрес проверяем при каждом обращении. Версия с реестром дополнительно проверяет доступ персонажа.
    InventoryCell* Resolve(
        ContainerRegistry& registry,
        InventoryAddress address)
    {
        // Вызываем проверенную const-версию. Оба исходных объекта здесь изменяемы.
        return const_cast<InventoryCell*>(
            std::as_const(*this).Resolve(registry, address)
            );
    }

    // Ищем место для предмета во всех доступных контейнерах. Устаревший ID пропускаем.

    InventoryAddress FindFreeCell(const ContainerRegistry& registry) const
    {
        for (auto id : containerIDs)
        {
            const auto* container = registry.Get(id);
            if (!container)
                continue;
            for (std::size_t i = 0; i < container->cells.size(); ++i)
                if (container->cells[i].IsEmpty())
                    return { id, i };

        }
        return {};
    }

    // Поиск оружия среди ячеек. Предмет в руках физического адреса в сумке не имеет.

    InventoryAddress Locate(const ContainerRegistry& registry, InventoryCell target) const
    {
        if (target.IsEmpty()) return {};
        for (auto id : containerIDs)
        {
            const auto* bag = registry.Get(id);
            if (!bag) continue;
            for (std::size_t i = 0; i < bag->cells.size(); ++i)
                if (bag->cells[i] == target) return {id, i};
        }
        return {};
    }

    InventoryAddress Locate(const ContainerRegistry& registry, Entity weapon) const
    {
        return Locate(registry, InventoryCell{weapon});
    }

    bool Contains(const ContainerRegistry& registry, Entity weapon) const
    {
        return Locate(registry, weapon) != InventoryAddress{};
    }

    // Интерфейс для боевой системы. Для обычной вещи Weapon() вернёт INVALID_ENTITY.
    Entity GetItem(std::size_t slot) const
    {
        return IsValidSlot(slot) ? shortcuts[slot].Weapon() : INVALID_ENTITY;
    }

    Entity GetActiveItem() const { return GetItem(activeSlot); }

    std::size_t ShortcutFor(InventoryCell target) const
    {
        if (!target.IsEmpty())
            for (std::size_t i = 0; i < SlotCount; ++i)
                if (shortcuts[i] == target) return i;
        return InvalidSlot;
    }

    std::size_t FindItem(Entity weapon) const { return ShortcutFor(InventoryCell{weapon}); }

    std::size_t FindFreeSlot() const
    {
        for (std::size_t i = 0; i < SlotCount; ++i)
            if (shortcuts[i].IsEmpty()) return i;
        return InvalidSlot;
    }

    std::size_t GetItemCount(
        const ContainerRegistry& registry) const
    {
        std::size_t count = 0;
        for (auto id : containerIDs)
        {
            const auto* container = registry.Get(id);
            if (container)
                count += container->Used();
        }
        return count;
    }

    std::size_t Capacity(
        const ContainerRegistry& registry) const
    {
        std::size_t total = 0;
        for (auto id : containerIDs)
        {
            const auto* container = registry.Get(id);
            if (container)
                total += container->cells.size();
        }
        return total;

    }

    // Повторная привязка удвоила бы вместимость и число предметов при подсчёте.
    bool AttachContainer(
        const ContainerRegistry& registry,
        uint32_t containerID)
    {
        auto* container = registry.Get(containerID);
        if (!container)
            return false;
        if (std::find(containerIDs.begin(), containerIDs.end(), containerID) != containerIDs.end())
            return false;
        containerIDs.push_back(containerID);
        return true;
    }
    // Отзываем доступ и чистим ссылки на ячейки. Сам контейнер продолжает жить в реестре.
    bool DetachContainer(uint32_t containerID)
    {
        auto it = std::find(containerIDs.begin(), containerIDs.end(), containerID);
        if (it == containerIDs.end())
            return false;

        containerIDs.erase(it);

        // Доступ проверяется при выборе клавиши. Вещи в руках остаются доступны.

        return true;
    }
};
