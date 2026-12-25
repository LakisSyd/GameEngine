#pragma once
#include "EquipmentComponent.h"
#include "EquipmentRegistry.h"
#include <utility>
class EquipmentSystem
{
public:
    // При замене прежняя вещь возвращается вызывающему через item.
    static bool Equip(EquipmentComponent& equipment, const EquipmentRegistry& definitions,
        const ItemRegistry& items, ItemID& item)
    {
        const auto* instance = items.Get(item);
        if (!instance) return false;
        const auto* definition = definitions.Get(instance->definitionID);
        if (!definition || definition->slot >= EquipmentSlot::Count || IsWeaponSlot(definition->slot))
            return false;
        auto& slot = equipment.GetSlot(definition->slot);
        if (slot.Weapon() != INVALID_ENTITY || slot.Item() == item) return false;
        const auto previous = slot.Item();
        slot.value = item;
        item = previous;
        return true;
    }

    static bool Unequip(EquipmentComponent& equipment, EquipmentSlot slot, ItemID& outItem)
    {
        if (slot >= EquipmentSlot::Count || IsWeaponSlot(slot) || outItem != INVALID_ITEM_ID)
            return false;
        auto& cell = equipment.GetSlot(slot);
        if (cell.Item() == INVALID_ITEM_ID) return false;
        outItem = cell.Item();
        cell = {};
        return true;
    }

    // Сначала проверяем границы. Count нужен для размера массива и не является слотом.
    static bool IsEquipped(
        const EquipmentComponent& equipment,
        EquipmentSlot slot)
    {
        return slot < EquipmentSlot::Count && !equipment.GetSlot(slot).IsEmpty();
    }


    static bool IsWeaponSlot(EquipmentSlot slot)
    {
		return slot == EquipmentSlot::PrimaryWeapon || slot == EquipmentSlot::SecondaryWeapon ||
			slot == EquipmentSlot::Holster;
    }

    static bool EquipWeapon(
        EquipmentComponent& equipment,
        EquipmentSlot slot,
        Entity& weapon)
    {
        if(!IsWeaponSlot(slot))
			return false;
		if (weapon == INVALID_ENTITY)
			return false;

        auto& cell = equipment.GetSlot(slot);

        if (cell.Item() != INVALID_ITEM_ID)
            return false;

        const Entity lastWeapon = cell.Weapon();

        cell.value = weapon;
        weapon = lastWeapon;

        return true;

    }

    static bool UnequipWeapon(
        EquipmentComponent& equipment,
        EquipmentSlot slot,
        Entity& outWeapon)
    {
        if(!IsWeaponSlot(slot))
            return false;
        if (outWeapon != INVALID_ENTITY)
            return false;
        auto& cell = equipment.GetSlot(slot);

		const Entity lastWeapon = cell.Weapon();

		if (lastWeapon == INVALID_ENTITY)
			return false;
        cell = {};
		outWeapon = lastWeapon;
		return true;



    }
};