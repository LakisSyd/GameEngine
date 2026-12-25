#pragma once
#include "InventorySystem.h"

// A world entity holds the same live ID as a hand or an inventory cell.
struct ItemPickupComponent
{
    ItemID itemID = INVALID_ITEM_ID;
};

namespace ItemSpawn
{
    // These values are only used when creating a brand new item in the editor.
    struct Request
    {
        uint32_t definitionID = INVALID_EQUIPMENT_ID;
        float durability = 1.f;
    };

    enum class Destination { Cargo, Hands, Worn };

    // Commit the handoff only after the scene has a working model and rigid body.
    inline bool MoveToWorld(ECSRegistry& registry, Entity owner, Entity target)
    {
        auto* pickup = registry.GetComponent<ItemPickupComponent>(target);
        if (!pickup || !InventorySystem::ReleaseItem(registry, owner, pickup->itemID))
            return false;
        if (auto* inventory = registry.GetComponent<InventoryComponent>(owner))
            for (auto& key : inventory->shortcuts)
                if (key.Item() == pickup->itemID) key = {};
        const auto* item = registry.Context<ItemRegistry>().Get(pickup->itemID);
        if (const auto* bag = registry.Context<ContainerRegistry>().Get(item->containerID))
            for (const auto& cell : bag->cells)
                if (cell.Weapon() != INVALID_ENTITY)
                    registry.RemoveComponent<WeaponOwnerComponent>(cell.Weapon());
        return true;
    }

    inline bool Give(ECSRegistry& registry, Entity owner, Request pickup, Destination where)
    {
        const auto* def = registry.Context<EquipmentRegistry>().Get(pickup.definitionID);
        if (!def || EquipmentSystem::IsWeaponSlot(def->slot) || pickup.durability < 0.f ||
            pickup.durability > 1.f || !registry.IsAlive(owner)) return false;
        if (where == Destination::Cargo && (def->slot == EquipmentSlot::Backpack || def->storageCapacity))
            return false;
        auto* inventory = InventorySystem::EnsureInventory(registry, owner);
        if (!inventory) return false;
        auto& items = registry.Context<ItemRegistry>();
        auto& bags = registry.Context<ContainerRegistry>();
        EquipmentInstance instance{};
        instance.definitionID = def->id;
        instance.durability = pickup.durability;

        if (where == Destination::Cargo)
        {
            auto* cell = inventory->Resolve(bags, inventory->FindFreeCell(bags));
            if (!cell || !cell->IsEmpty()) return false;
            const auto id = items.Create(instance);
            if (id == INVALID_ITEM_ID) return false;
            cell->value = id;
            return true;
        }

        if (where == Destination::Hands)
        {
            auto id = items.Create(instance);
            if (id == INVALID_ITEM_ID) return false;
            if (InventorySystem::HoldItem(registry, owner, id, HandGrip::Both,
                !def->storageCapacity && def->slot != EquipmentSlot::Backpack)) return true;
            items.Destroy(id);
            return false;
        }

        // Equipping in the editor must not displace whatever the character holds.
        auto& slot = registry.GetComponent<EquipmentComponent>(owner)->GetSlot(def->slot);
        if (!slot.IsEmpty() || (def->slot == EquipmentSlot::Backpack && pickup.durability <= 0.f))
            return false;
        if (def->storageCapacity)
        {
            if (def->storageCapacity > InventoryComponent::MaxCells) return false;
            instance.containerID = bags.Create(def->name, def->storageCapacity);
            if (instance.containerID == INVALID_CONTAINER_ID) return false;
        }
        const auto id = items.Create(instance);
        if (id == INVALID_ITEM_ID || (def->storageCapacity && !inventory->AttachContainer(bags, instance.containerID)))
        {
            if (id != INVALID_ITEM_ID) items.Destroy(id);
            if (def->storageCapacity) bags.Destroy(instance.containerID);
            return false;
        }
        slot.value = id;
        if (auto* visual = registry.GetComponent<EquipmentVisualComponent>(owner)) visual->dirty = true;
        return true;
    }
}
