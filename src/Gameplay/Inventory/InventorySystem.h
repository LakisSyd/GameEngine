#pragma once

// Управляет переносами и владением. Созданием объектов в мире занимается игровая сцена.

#include <cstddef>
#include <limits>
#include <utility>

#include <ECSRegistry.h>

#include "Gameplay/Combat/WeaponComponent.h"
#include "InventoryComponent.h"
#include "HandsComponent.h"
#include "EquipmentComponent.h"
#include "EquipmentRegistry.h"
#include "EquipmentSystem.h"
#include <EquipmentVisualComponent.h>

enum class InventoryStatus
{
    Success,
    InvalidOwner,
    MissingInventory,
    InvalidItem,
    ItemIsNotWeapon,
    OwnedByAnotherEntity,
    InventoryFull,
    AlreadyStored,
    InvalidSlot,
    EmptySlot,
    HandsBusy,
    MissingEquipment,
    SlotOccupied,
    HandsMissing,
    ItemNotStored
};

struct InventoryOperation
{
    InventoryStatus status = InventoryStatus::Success;
    Entity item = INVALID_ENTITY;
    std::size_t slot = InventoryComponent::InvalidSlot;
    ItemID itemID = INVALID_ITEM_ID;

    explicit operator bool() const
    {
        return status == InventoryStatus::Success;
    }
};

class InventorySystem
{
public:
    static constexpr std::size_t AnySlot =
        (std::numeric_limits<std::size_t>::max)();

    // При первом обращении переносим оружие из старой сцены в руки один раз.
    static InventoryComponent* EnsureInventory(
        ECSRegistry& registry,
        Entity owner)
    {
        if (!IsValidOwner(registry, owner))
            return nullptr;

        if (!registry.HasComponent<InventoryComponent>(owner))
        {
            registry.AddComponent<InventoryComponent>(
                owner,
                InventoryComponent{});
        }

        auto* inventory =
            registry.GetComponent<InventoryComponent>(owner);

        if (!inventory || !inventory->EnsurePockets(registry.Context<ContainerRegistry>()))
            return nullptr;

        if (!registry.HasComponent<EquipmentComponent>(owner))
            registry.AddComponent<EquipmentComponent>(owner, EquipmentComponent{});
        if (!registry.HasComponent<HandsComponent>(owner))
            AdoptLegacyEquippedWeapon(registry, owner, *inventory);
        SanitizeSlots(registry, owner, *inventory);
        return inventory;
    }

    // Свободные руки позволяют подобрать оружие даже при заполненных карманах.
    static InventoryOperation PickupWeapon(
        ECSRegistry& registry,
        Entity owner,
        Entity weapon,
        std::size_t preferredSlot = AnySlot,
        bool equipOnPickup = true)
    {
        if (!IsValidOwner(registry, owner))
            return { InventoryStatus::InvalidOwner, weapon };

        if (weapon == INVALID_ENTITY || !registry.IsAlive(weapon))
            return { InventoryStatus::InvalidItem, weapon };

        if (!registry.HasComponent<WeaponComponent>(weapon))
            return { InventoryStatus::ItemIsNotWeapon, weapon };

        if (const auto* ownership =
            registry.GetComponent<WeaponOwnerComponent>(weapon))
        {
            if (ownership->owner != INVALID_ENTITY &&
                ownership->owner != owner)
            {
                return {
                    InventoryStatus::OwnedByAnotherEntity,
                    weapon
                };
            }
        }

        InventoryComponent* inventory =
            EnsureInventory(registry, owner);

        if (!inventory)
            return { InventoryStatus::MissingInventory, weapon };

        if (preferredSlot != AnySlot && !inventory->IsValidSlot(preferredSlot))
            return {InventoryStatus::InvalidSlot, weapon};

        if (inventory->Contains(registry.Context<ContainerRegistry>(), weapon) || EnsureHands(registry, owner).Weapon() == weapon ||
            registry.GetComponent<EquipmentComponent>(owner)->Locate(InventoryCell{weapon}) != EquipmentSlot::Count)
        {
            const auto shortcut = inventory->FindItem(weapon);
            if (equipOnPickup && inventory->IsValidSlot(shortcut))
                SelectSlot(registry, owner, shortcut);
            return {InventoryStatus::AlreadyStored, weapon, shortcut};
        }

        auto& hands = EnsureHands(registry, owner);
        const auto key = preferredSlot == AnySlot ? inventory->FindFreeSlot() : preferredSlot;
        const bool take = equipOnPickup && (hands.IsEmpty() ||
            (hands.allowStow && inventory->IsValidSlot(key)));
        if (take && hands.IsEmpty())
        {
            hands.held.value = weapon;
            if (inventory->IsValidSlot(key))
            {
                inventory->shortcuts[key] = hands.held;
                inventory->activeSlot = key;
            }
            SetOwner(registry, weapon, owner);
            SyncEquippedWeapon(registry, owner);
            return {InventoryStatus::Success, weapon, key};
        }
        const auto address = inventory->FindFreeCell(registry.Context<ContainerRegistry>());
        auto* cell = inventory->Resolve(registry.Context<ContainerRegistry>(), address);
        if (!cell) return {InventoryStatus::InventoryFull, weapon};
        cell->value = weapon;
        SetOwner(registry, weapon, owner);
        if (inventory->IsValidSlot(key))
        {
            if (inventory->activeSlot == key) inventory->ClearHandBinding();
            inventory->shortcuts[key] = *cell;
        }
        if (take) return TakeInHands(registry, owner, address);
        return {InventoryStatus::Success, weapon, key};
    }

    static bool AddContainer(InventoryComponent& inventory, ContainerRegistry& storage,
        const std::string& name, std::size_t capacity)
    {
        if (!capacity || capacity > inventory.MaxCells ||
            inventory.containerIDs.size() >= inventory.MaxContainers) return false;
        const auto id = storage.Create(name, static_cast<uint32_t>(capacity));
        if (id == INVALID_CONTAINER_ID) return false;
        if (inventory.AttachContainer(storage, id)) return true;
        storage.Destroy(id);
        return false;
    }

    static bool RemoveContainer(InventoryComponent& inventory, ContainerRegistry& storage, uint32_t id)
    {
        if (id == inventory.pocketsID ||
            std::find(inventory.containerIDs.begin(), inventory.containerIDs.end(), id) == inventory.containerIDs.end())
            return false;
        return storage.Destroy(id) && inventory.DetachContainer(id);
    }

    static bool EquipFromInventory(InventoryComponent& inventory, ContainerRegistry& storage,
        EquipmentComponent& equipment, const EquipmentRegistry& definitions,
        const ItemRegistry& items, InventoryAddress address)
    {
        auto* cell = inventory.Resolve(storage, address);
        if (!cell) return false;
        auto id = cell->Item();
        const auto* item = items.Get(id);
        const auto* def = item ? definitions.Get(item->definitionID) : nullptr;
        if (!def || def->slot == EquipmentSlot::Backpack) return false;
        if (!EquipmentSystem::Equip(equipment, definitions, items, id)) return false;
        cell->value = id;
        return true;
    }

    static bool UnequipToInventory(InventoryComponent& inventory, ContainerRegistry& storage,
        EquipmentComponent& equipment, EquipmentSlot slot)
    {
        if (slot == EquipmentSlot::Backpack) return false;
        auto* cell = inventory.Resolve(storage, inventory.FindFreeCell(storage));
        ItemID id = INVALID_ITEM_ID;
        if (!cell || !EquipmentSystem::Unequip(equipment, slot, id)) return false;
        cell->value = id;
        return true;
    }

    static EquipmentInstance* GetInstance(const InventoryComponent& inventory, const ContainerRegistry& storage,
        ItemRegistry& items, InventoryAddress address)
    {
        const auto* cell = inventory.Resolve(storage, address);
        return cell ? items.Get(cell->Item()) : nullptr;
    }

    // Внешний владелец передаёт ID по ссылке. Взамен он получает ID прежнего предмета.
    static bool ExchangeItem(InventoryComponent& inventory, ContainerRegistry& storage,
        const ItemRegistry& items, InventoryAddress address, ItemID& item)
    {
        auto* cell = inventory.Resolve(storage, address);
        if (!cell || cell->Weapon() != INVALID_ENTITY) return false;
        if (item != INVALID_ITEM_ID)
        {
            const auto* data = items.Get(item);
            if (!data || data->containerID != INVALID_CONTAINER_ID ||
                inventory.Locate(storage, InventoryCell{item}) != InventoryAddress{}) return false;
        }
        const auto previous = cell->Item();
        cell->value = item;
        item = previous;
        return true;
    }

    static bool Move(InventoryComponent& inventory, ContainerRegistry& storage, InventoryAddress from, InventoryAddress to)
    {
        auto* source = inventory.Resolve(storage, from);
        auto* target = inventory.Resolve(storage, to);
        if (!source || !target || source->IsEmpty()) return false;
        // Клавиши уже указывают на ID. Переписывать адреса при обмене больше не нужно.
        if (from != to) std::swap(*source, *target);
        return true;
    }

    static InventoryOperation TakeInHands(ECSRegistry& registry, Entity owner, InventoryAddress source)
    {
        auto* inv = registry.GetComponent<InventoryComponent>(owner);
        if (!inv) return {InventoryStatus::MissingInventory};
        auto* cell = inv->Resolve(registry.Context<ContainerRegistry>(), source);
        if (!cell) return {InventoryStatus::InvalidSlot};
        if (cell->IsEmpty()) return {InventoryStatus::EmptySlot};
        const auto weapon = cell->Weapon();
        const auto* item = registry.Context<ItemRegistry>().Get(cell->Item());
        if (!item && !CanHoldWeapon(registry, owner, weapon)) return {InventoryStatus::InvalidItem};
        auto& hands = EnsureHands(registry, owner);
        if (!hands.IsEmpty() && !hands.allowStow) return {InventoryStatus::HandsBusy};
        std::swap(hands.held, *cell);
        hands.grip = HandGrip::Both;
        hands.allowStow = !item || item->containerID == INVALID_CONTAINER_ID;
        if (weapon != INVALID_ENTITY) SetOwner(registry, weapon, owner);
        SyncEquippedWeapon(registry, owner);
        return {InventoryStatus::Success, weapon, inv->activeSlot, hands.held.Item()};
    }

    static InventoryOperation StowHands(ECSRegistry& registry, Entity owner)
    {
        auto* inv = registry.GetComponent<InventoryComponent>(owner);
        if (!inv) return {InventoryStatus::MissingInventory};
        auto* hands = registry.GetComponent<HandsComponent>(owner);
        if (!hands || hands->IsEmpty()) return {InventoryStatus::EmptySlot};
        if (!hands->allowStow) return {InventoryStatus::HandsBusy};
        auto& storage = registry.Context<ContainerRegistry>();
        auto* cell = inv->Resolve(storage, inv->FindFreeCell(storage));
        if (!cell) return {InventoryStatus::InventoryFull};
        const auto key = inv->activeSlot;
        *cell = hands->held;
        *hands = {};
        SyncEquippedWeapon(registry, owner);
        return {InventoryStatus::Success, cell->Weapon(), key, cell->Item()};
    }

    static bool HoldItem(ECSRegistry& registry, Entity owner, ItemID& item,
        HandGrip grip = HandGrip::Both, bool allowStow = false)
    {
        const auto* data = registry.Context<ItemRegistry>().Get(item);
        if (!data) return false;
        const auto* inv = EnsureInventory(registry, owner);
        if (!inv || inv->Locate(registry.Context<ContainerRegistry>(), InventoryCell{item}) != InventoryAddress{} ||
            registry.GetComponent<EquipmentComponent>(owner)->Locate(InventoryCell{item}) != EquipmentSlot::Count)
            return false;
        auto& hands = EnsureHands(registry, owner);
        if (!hands.IsEmpty()) return false;
        hands.held.value = std::exchange(item, INVALID_ITEM_ID);
        hands.grip = grip;
        hands.allowStow = allowStow && data->containerID == INVALID_CONTAINER_ID;
        SyncEquippedWeapon(registry, owner);
        return true;
    }

    static bool ReleaseItem(ECSRegistry& registry, Entity owner, ItemID& destination)
    {
        auto* hands = registry.GetComponent<HandsComponent>(owner);
        if (!hands || destination != INVALID_ITEM_ID ||
            !registry.Context<ItemRegistry>().Get(hands->held.Item())) return false;
        destination = hands->held.Item();
        *hands = {};
        SyncEquippedWeapon(registry, owner);
        return true;
    }

    static InventoryOperation BindShortcut(ECSRegistry& registry, Entity owner,
        std::size_t key, InventoryAddress address)
    {
        auto* inv = registry.GetComponent<InventoryComponent>(owner);
        if (!inv) return {InventoryStatus::MissingInventory};
        const auto* cell = inv->Resolve(registry.Context<ContainerRegistry>(), address);
        if (address != InventoryAddress{} && !cell) return {InventoryStatus::InvalidItem};
        return BindTarget(registry, owner, key, cell ? *cell : InventoryCell{});
    }

    // Проверяем доступ именно этого персонажа. Живой ID чужой вещи недостаточен.
    static InventoryOperation BindTarget(ECSRegistry& registry, Entity owner,
        std::size_t key, InventoryCell target)
    {
        if (!IsValidOwner(registry, owner)) return {InventoryStatus::InvalidOwner};
        auto* inv = registry.GetComponent<InventoryComponent>(owner);
        if (!inv) return {InventoryStatus::MissingInventory};
        if (!inv->IsValidSlot(key)) return {InventoryStatus::InvalidSlot};
        if (!target.IsEmpty())
        {
            if (!Accessible(registry, owner, *inv, target)) return {InventoryStatus::InvalidItem};
            const auto previous = inv->ShortcutFor(target);
            if (inv->IsValidSlot(previous)) return SwapSlots(registry, owner, previous, key);
        }
        inv->shortcuts[key] = target;
        SyncEquippedWeapon(registry, owner);
        return {InventoryStatus::Success, target.Weapon(), key, target.Item()};
    }

    static InventoryOperation SelectSlot(ECSRegistry& registry, Entity owner, std::size_t slot)
    {
        if (!IsValidOwner(registry, owner)) return {InventoryStatus::InvalidOwner};
        auto* inv = registry.GetComponent<InventoryComponent>(owner);
        if (!inv) return {InventoryStatus::MissingInventory};
        if (!inv->IsValidSlot(slot)) return {InventoryStatus::InvalidSlot};
        const auto target = inv->shortcuts[slot];
        SanitizeSlots(registry, owner, *inv);
        // Устаревший ярлык не должен убирать из рук другой предмет.
        if (target != inv->shortcuts[slot]) return {InventoryStatus::ItemNotStored};
        if (target.IsEmpty())
        {
            auto result = StowHands(registry, owner);
            if (result) result = {InventoryStatus::EmptySlot, INVALID_ENTITY, slot};
            return result;
        }
        if (slot == inv->activeSlot) return {InventoryStatus::Success, target.Weapon(), slot, target.Item()};
        if (auto* equipment = registry.GetComponent<EquipmentComponent>(owner))
        {
            const auto location = equipment->Locate(target);
            if (EquipmentSystem::IsWeaponSlot(location))
                return TakeFromEquipment(registry, owner, location);
            if (location != EquipmentSlot::Count)
            {
                auto& hands = EnsureHands(registry, owner);
                if (!hands.IsEmpty()) return {InventoryStatus::HandsBusy};
                const auto* data = registry.Context<ItemRegistry>().Get(target.Item());
                if (!data) return {InventoryStatus::InvalidItem};
                if (data->containerID != INVALID_CONTAINER_ID) inv->DetachContainer(data->containerID);
                std::swap(hands.held, equipment->GetSlot(location));
                hands.allowStow = location != EquipmentSlot::Backpack && data->containerID == INVALID_CONTAINER_ID;
                SyncEquippedWeapon(registry, owner);
                return {InventoryStatus::Success, INVALID_ENTITY, slot, target.Item()};
            }
        }
        return TakeInHands(registry, owner, inv->Locate(registry.Context<ContainerRegistry>(), target));
    }

    static InventoryOperation SelectNext(
        ECSRegistry& registry,
        Entity owner,
        bool skipEmptySlots = true)
    {
        return SelectRelative(
            registry,
            owner,
            1,
            skipEmptySlots);
    }

    static InventoryOperation SelectPrevious(
        ECSRegistry& registry,
        Entity owner,
        bool skipEmptySlots = true)
    {
        return SelectRelative(
            registry,
            owner,
            -1,
            skipEmptySlots);
    }

    // Возвращаем ту же сущность для размещения в мире с сохранением боезапаса.
    static InventoryOperation DropSlot(
        ECSRegistry& registry,
        Entity owner,
        std::size_t slot)
    {
        if (!IsValidOwner(registry, owner))
            return { InventoryStatus::InvalidOwner };

        auto* inventory =
            registry.GetComponent<InventoryComponent>(owner);

        if (!inventory)
            return { InventoryStatus::MissingInventory };

        if (!inventory->IsValidSlot(slot))
            return { InventoryStatus::InvalidSlot, INVALID_ENTITY, slot };

        const Entity item = inventory->GetItem(slot);
        if (item == INVALID_ENTITY)
            return { InventoryStatus::EmptySlot, INVALID_ENTITY, slot };
        return DropItem(registry, owner, item);
    }

    // Выбрасываем оружие из рук, даже если у него нет быстрой клавиши.
    static InventoryOperation DropActive(ECSRegistry& registry, Entity owner)
    {
        const auto* hands = registry.GetComponent<HandsComponent>(owner);
        if (!hands || hands->Weapon() == INVALID_ENTITY) return {InventoryStatus::EmptySlot};
        return DropItem(registry, owner, hands->Weapon());
    }

    // Снимаем владение. Размещение в мире выполняет WeaponPickupSystem.
    static InventoryOperation DropItem(ECSRegistry& registry, Entity owner, Entity item)
    {
        if (!IsValidOwner(registry, owner)) return {InventoryStatus::InvalidOwner};
        auto* inventory = registry.GetComponent<InventoryComponent>(owner);
        if (!inventory) return {InventoryStatus::MissingInventory, item};
        if (item == INVALID_ENTITY) return {InventoryStatus::InvalidItem};
        SanitizeSlots(registry, owner, *inventory);
        auto& hands = EnsureHands(registry, owner);
        const auto key = inventory->FindItem(item);
        if (hands.Weapon() == item)
        {
            hands = {};
            inventory->ClearHandBinding();
        }
        else
        {
            auto* cell = inventory->Resolve(registry.Context<ContainerRegistry>(), inventory->Locate(registry.Context<ContainerRegistry>(), item));
            if (!cell)
                if (auto* equipment = registry.GetComponent<EquipmentComponent>(owner))
                {
                    const auto slot = equipment->Locate(InventoryCell{item});
                    if (EquipmentSystem::IsWeaponSlot(slot)) cell = &equipment->GetSlot(slot);
                }
            if (!cell) return {InventoryStatus::ItemNotStored, item};
            *cell = {};
        }
        if (inventory->IsValidSlot(key)) inventory->shortcuts[key] = {};
        registry.RemoveComponent<WeaponOwnerComponent>(item);
        SyncEquippedWeapon(registry, owner);
        return {InventoryStatus::Success, item, key};
    }

    // Обмениваем клавиши, сохраняя связь с предметом в руках.
    static InventoryOperation SwapSlots(
        ECSRegistry& registry,
        Entity owner,
        std::size_t first,
        std::size_t second)
    {
        if (!IsValidOwner(registry, owner))
            return { InventoryStatus::InvalidOwner };

        auto* inventory =
            registry.GetComponent<InventoryComponent>(owner);

        if (!inventory)
            return { InventoryStatus::MissingInventory };

        if (!inventory->IsValidSlot(first) ||
            !inventory->IsValidSlot(second))
        {
            return { InventoryStatus::InvalidSlot };
        }

        std::swap(inventory->shortcuts[first], inventory->shortcuts[second]);

        if (inventory->activeSlot == first)
            inventory->activeSlot = second;
        else if (inventory->activeSlot == second)
            inventory->activeSlot = first;

        SyncEquippedWeapon(registry, owner);
        return {
            InventoryStatus::Success,
            inventory->GetActiveItem(),
            inventory->activeSlot
        };
    }

    // После удаления сущностей убираем устаревшие ссылки и дубликаты.
    static void Sanitize(
        ECSRegistry& registry,
        Entity owner)
    {
        if (!IsValidOwner(registry, owner))
            return;

        auto* inventory =
            registry.GetComponent<InventoryComponent>(owner);

        if (!inventory)
            return;

        SanitizeSlots(registry, owner, *inventory);
    }

    // Одно и то же описание источника и назначения для кликов, перетаскивания и горячих клавиш.
    struct Location
    {
        enum class Kind { None, Cargo, Worn, Held };
        Kind kind = Kind::None;
        InventoryAddress address{};
        EquipmentSlot slot = EquipmentSlot::Count;
        static Location Cargo(InventoryAddress a) { return {Kind::Cargo, a}; }
        static Location Worn(EquipmentSlot s) { return {Kind::Worn, {}, s}; }
        static Location Held() { return {Kind::Held}; }
        bool operator==(const Location&) const = default;
    };

    static InventoryCell* ResolveLocation(ECSRegistry& registry, Entity owner, Location where)
    {
        if (where.kind == Location::Kind::Held)
        {
            auto* hands = registry.GetComponent<HandsComponent>(owner);
            return hands ? &hands->held : nullptr;
        }
        if (where.kind == Location::Kind::Worn && where.slot < EquipmentSlot::Count)
        {
            auto* gear = registry.GetComponent<EquipmentComponent>(owner);
            return gear ? &gear->GetSlot(where.slot) : nullptr;
        }
        if (where.kind != Location::Kind::Cargo) return nullptr;
        auto* inv = registry.GetComponent<InventoryComponent>(owner);
        return inv ? inv->Resolve(registry.Context<ContainerRegistry>(), where.address) : nullptr;
    }

    static bool FitsSlot(ECSRegistry& registry, InventoryCell cell, EquipmentSlot slot)
    {
        if (slot >= EquipmentSlot::Count) return false;
        if (cell.IsEmpty()) return true;
        if (EquipmentSystem::IsWeaponSlot(slot))
        {
            const auto* weapon = registry.GetComponent<WeaponComponent>(cell.Weapon());
            // Пока отдельного класса переноски нет, используем пистолетную стойку из профиля.
            return weapon && weapon->type == WeaponType::Handheld &&
                (slot == EquipmentSlot::Holster) == weapon->pistolPose;
        }
        const auto* item = registry.Context<ItemRegistry>().Get(cell.Item());
        const auto* def = item ? registry.Context<EquipmentRegistry>().Get(item->definitionID) : nullptr;
        return def && def->slot == slot && (slot != EquipmentSlot::Backpack || item->durability > 0.f);
    }

    static InventoryOperation Transfer(ECSRegistry& registry, Entity owner, Location from, Location to)
    {
        if (!IsValidOwner(registry, owner)) return {InventoryStatus::InvalidOwner};
        auto* inv = registry.GetComponent<InventoryComponent>(owner);
        if (!inv) return {InventoryStatus::MissingInventory};
        auto* source = ResolveLocation(registry, owner, from);
        auto* target = ResolveLocation(registry, owner, to);
        if (!source || !target || source == target) return {InventoryStatus::InvalidSlot};
        if (source->IsEmpty()) return {InventoryStatus::EmptySlot};
        const auto incoming = *source;
        const auto outgoing = *target;
        auto& items = registry.Context<ItemRegistry>();
        auto& bags = registry.Context<ContainerRegistry>();
        auto& hands = EnsureHands(registry, owner);
        auto canMove = [&](InventoryCell cell, Location origin, Location destination)
        {
            if (cell.IsEmpty()) return true;
            if (cell.Weapon() != INVALID_ENTITY)
            {
                if (!CanHoldWeapon(registry, owner, cell.Weapon())) return false;
            }
            else if (!items.Get(cell.Item())) return false;
            if (destination.kind == Location::Kind::Worn)
                return FitsSlot(registry, cell, destination.slot);
            if (destination.kind == Location::Kind::Cargo)
            {
                if (origin.kind == Location::Kind::Held && !hands.allowStow) return false;
                const auto* item = items.Get(cell.Item());
                const auto* def = item ? registry.Context<EquipmentRegistry>().Get(item->definitionID) : nullptr;
                if (origin.slot == EquipmentSlot::Backpack || (def && def->slot == EquipmentSlot::Backpack) ||
                    (item && item->containerID != INVALID_CONTAINER_ID)) return false;
            }
            return true;
        };
        // Не меняем ни одну ячейку, пока не проверили и обратный перенос.
        if (!canMove(incoming, from, to) || !canMove(outgoing, to, from))
            return {InventoryStatus::InvalidItem};

        if (from.kind == Location::Kind::Worn || to.kind == Location::Kind::Worn)
        {
            const bool puttingOn = to.kind == Location::Kind::Worn;
            auto* oldItem = items.Get((puttingOn ? outgoing : incoming).Item());
            auto* newItem = items.Get((puttingOn ? incoming : outgoing).Item());
            const auto* def = newItem ? registry.Context<EquipmentRegistry>().Get(newItem->definitionID) : nullptr;
            if (from.kind != to.kind)
            {
                const auto oldID = oldItem ? oldItem->containerID : INVALID_CONTAINER_ID;
                if (oldID != INVALID_CONTAINER_ID && (from.address.container == oldID || to.address.container == oldID ||
                    oldID == inv->pocketsID)) return {InventoryStatus::InvalidItem};
                if (def && def->storageCapacity && newItem->containerID == INVALID_CONTAINER_ID)
                {
                    if (def->storageCapacity > inv->MaxCells || from.kind == Location::Kind::Cargo)
                        return {InventoryStatus::InvalidItem};
                    newItem->containerID = bags.Create(def->name, def->storageCapacity);
                    if (newItem->containerID == INVALID_CONTAINER_ID) return {InventoryStatus::InventoryFull};
                }
                if (newItem && newItem->containerID != INVALID_CONTAINER_ID)
                {
                    if (newItem->containerID == oldID || !inv->AttachContainer(bags, newItem->containerID))
                        return {InventoryStatus::InvalidItem};
                }
                if (oldID != INVALID_CONTAINER_ID) inv->DetachContainer(oldID);
            }
        }
        // Create может переместить хранилище. Ссылки получаем заново по адресу.
        source = ResolveLocation(registry, owner, from);
        target = ResolveLocation(registry, owner, to);
        if (!source || !target) return {InventoryStatus::InvalidSlot};
        std::swap(*source, *target);
        if (from.kind == Location::Kind::Worn || to.kind == Location::Kind::Worn)
            if (auto* visual = registry.GetComponent<EquipmentVisualComponent>(owner)) visual->dirty = true;
        if (from.kind == Location::Kind::Held || to.kind == Location::Kind::Held)
        {
            if (hands.IsEmpty()) hands = {};
            else
            {
                const auto* item = items.Get(hands.held.Item());
                hands.grip = HandGrip::Both;
                hands.allowStow = (!item || item->containerID == INVALID_CONTAINER_ID) &&
                    (from.kind == Location::Kind::Held ? to.slot : from.slot) != EquipmentSlot::Backpack;
            }
        }
        for (auto cell : {incoming, outgoing})
            if (cell.Weapon() != INVALID_ENTITY) SetOwner(registry, cell.Weapon(), owner);
        SyncEquippedWeapon(registry, owner);
        return {InventoryStatus::Success, incoming.Weapon(), inv->ShortcutFor(incoming), incoming.Item()};
    }

    static InventoryOperation TakeFromEquipment(ECSRegistry& registry, Entity owner, EquipmentSlot slot)
    {
        if (!IsValidOwner(registry, owner)) return {InventoryStatus::InvalidOwner};
        if (!EquipmentSystem::IsWeaponSlot(slot)) return {InventoryStatus::InvalidSlot};
        if (!registry.HasComponent<EquipmentComponent>(owner)) return {InventoryStatus::MissingEquipment};
        auto& hands = EnsureHands(registry, owner);
        if (!hands.IsEmpty() && (!hands.allowStow || hands.Weapon() == INVALID_ENTITY))
            return {InventoryStatus::HandsBusy};
        return Transfer(registry, owner, Location::Worn(slot), Location::Held());
    }

    static InventoryOperation StowToEquipment(ECSRegistry& registry, Entity owner, EquipmentSlot slot)
    {
        if (!IsValidOwner(registry, owner)) return {InventoryStatus::InvalidOwner};
        if (!EquipmentSystem::IsWeaponSlot(slot)) return {InventoryStatus::InvalidSlot};
        const auto* gear = registry.GetComponent<EquipmentComponent>(owner);
        if (!gear) return {InventoryStatus::MissingEquipment};
        const auto* hands = registry.GetComponent<HandsComponent>(owner);
        if (!hands || hands->Weapon() == INVALID_ENTITY) return {InventoryStatus::EmptySlot};
        if (!gear->GetSlot(slot).IsEmpty()) return {InventoryStatus::SlotOccupied};
        return Transfer(registry, owner, Location::Held(), Location::Worn(slot));
    }
private:
    static bool IsValidOwner(
        const ECSRegistry& registry,
        Entity owner)
    {
        return owner != INVALID_ENTITY && registry.IsAlive(owner);
    }

    static void SetOwner(
        ECSRegistry& registry,
        Entity item,
        Entity owner)
    {
        if (auto* ownership =
            registry.GetComponent<WeaponOwnerComponent>(item))
        {
            ownership->owner = owner;
            return;
        }

        registry.AddComponent<WeaponOwnerComponent>(
            item,
            WeaponOwnerComponent{ owner });
    }

    static HandsComponent& EnsureHands(ECSRegistry& registry, Entity owner)
    {
        if (!registry.HasComponent<HandsComponent>(owner))
            registry.AddComponent<HandsComponent>(owner, HandsComponent{});
        return *registry.GetComponent<HandsComponent>(owner);
    }

    static bool CanHoldWeapon(ECSRegistry& registry, Entity owner, Entity weapon)
    {
        if (weapon == INVALID_ENTITY || !registry.IsAlive(weapon) ||
            !registry.HasComponent<WeaponComponent>(weapon)) return false;
        const auto* link = registry.GetComponent<WeaponOwnerComponent>(weapon);
        return !link || link->owner == INVALID_ENTITY || link->owner == owner;
    }

    // Старая сцена могла одновременно указывать на оружие в сумке и в боевом компоненте.
    static void AdoptLegacyEquippedWeapon(ECSRegistry& registry, Entity owner, InventoryComponent& inv)
    {
        const auto* equipped = registry.GetComponent<EquippedWeaponComponent>(owner);
        const auto weapon = equipped ? equipped->weapon : inv.GetActiveItem();
        auto& hands = EnsureHands(registry, owner);
        inv.ClearHandBinding();
        if (!CanHoldWeapon(registry, owner, weapon)) return;
        const auto address = inv.Locate(registry.Context<ContainerRegistry>(), weapon);
        auto key = inv.FindItem(weapon);
        if (auto* cell = inv.Resolve(registry.Context<ContainerRegistry>(), address)) *cell = {};
        if (!inv.IsValidSlot(key)) key = inv.FindFreeSlot();
        hands.held.value = weapon;
        if (inv.IsValidSlot(key))
        {
            inv.shortcuts[key] = hands.held;
            inv.activeSlot = key;
        }
    }

    // Боевой компонент отражает содержимое рук. У прежнего оружия отпускаем спуск.
    static void SyncEquippedWeapon(ECSRegistry& registry, Entity owner)
    {
        const auto* hands = registry.GetComponent<HandsComponent>(owner);
        if (auto* inv = registry.GetComponent<InventoryComponent>(owner))
            inv->activeSlot = hands ? inv->ShortcutFor(hands->held) : inv->InvalidSlot;
        const Entity activeItem = hands ? hands->Weapon() : INVALID_ENTITY;
        auto* equipped = registry.GetComponent<EquippedWeaponComponent>(owner);
        if (!equipped)
        {
            if (activeItem != INVALID_ENTITY)
                registry.AddComponent<EquippedWeaponComponent>(owner, EquippedWeaponComponent{activeItem});
            return;
        }
        if (equipped->weapon != activeItem)
            if (auto* previous = registry.GetComponent<WeaponComponent>(equipped->weapon))
                previous->triggerHeld = false;
        equipped->weapon = activeItem;
    }

    static bool Accessible(ECSRegistry& registry, Entity owner, const InventoryComponent& inv,
        InventoryCell target)
    {
        if (target.IsEmpty()) return false;
        if (target.Weapon() != INVALID_ENTITY)
        {
            if (!CanHoldWeapon(registry, owner, target.Weapon())) return false;
        }
        else if (!registry.Context<ItemRegistry>().Get(target.Item())) return false;

        const auto* hands = registry.GetComponent<HandsComponent>(owner);
        if (hands && hands->held == target) return true;
        const auto* equipment = registry.GetComponent<EquipmentComponent>(owner);
        if (equipment && equipment->Locate(target) != EquipmentSlot::Count) return true;
        return inv.Locate(registry.Context<ContainerRegistry>(), target) != InventoryAddress{};
    }

    static void SanitizeSlots(ECSRegistry& registry, Entity owner, InventoryComponent& inventory)
    {
        auto& hands = EnsureHands(registry, owner);
        auto& items = registry.Context<ItemRegistry>();
        auto& storage = registry.Context<ContainerRegistry>();
        std::vector<Entity> seen;
        auto validate = [&](InventoryCell& cell)
        {
            if (cell.IsEmpty()) return;
            const auto weapon = cell.Weapon();
            if (weapon == INVALID_ENTITY)
            {
                if (!items.Get(cell.Item())) cell = {};
                return;
            }
            if (!CanHoldWeapon(registry, owner, weapon) ||
                std::find(seen.begin(), seen.end(), weapon) != seen.end())
            {
                cell = {};
                return;
            }
            seen.push_back(weapon);
            SetOwner(registry, weapon, owner);
        };

        // Руки имеют приоритет, если в старой сцене оружие попало сразу в два места.
        validate(hands.held);
        if (hands.IsEmpty()) hands = {};
        if (auto* equipment = registry.GetComponent<EquipmentComponent>(owner))
            for (auto& cell : equipment->equipmentInstances) validate(cell);
        for (auto id : inventory.containerIDs)
            if (auto* bag = storage.Get(id))
                for (auto& cell : bag->cells) validate(cell);

        for (std::size_t i = 0; i < inventory.SlotCount; ++i)
        {
            auto& target = inventory.shortcuts[i];
            if (inventory.ShortcutFor(target) != i || !Accessible(registry, owner, inventory, target))
                target = {};
        }
        SyncEquippedWeapon(registry, owner);
    }

    static InventoryOperation SelectRelative(
        ECSRegistry& registry,
        Entity owner,
        int direction,
        bool skipEmptySlots)
    {
        if (!IsValidOwner(registry, owner))
            return { InventoryStatus::InvalidOwner };

        auto* inventory =
            registry.GetComponent<InventoryComponent>(owner);

        if (!inventory)
            return { InventoryStatus::MissingInventory };

        SanitizeSlots(registry, owner, *inventory);

        const std::size_t count = InventoryComponent::SlotCount;
        const std::size_t current =
            inventory->IsValidSlot(inventory->activeSlot)
            ? inventory->activeSlot
            : (direction >= 0 ? count - 1 : 0);

        for (std::size_t offset = 1; offset <= count; ++offset)
        {
            const std::size_t candidate = direction >= 0
                ? (current + offset) % count
                : (current + count - (offset % count)) % count;

            if (!skipEmptySlots ||
                !inventory->shortcuts[candidate].IsEmpty())
            {
                return SelectSlot(registry, owner, candidate);
            }
        }

        SyncEquippedWeapon(registry, owner);
        return {
            InventoryStatus::EmptySlot,
            inventory->GetActiveItem(),
            inventory->activeSlot
        };
    }
};
