#pragma once
#include <Gameplay/Inventory/InventorySystem.h>
#include <SceneManager.h>
#include <Gameplay/Inventory/ItemSpawn.h>


class ItemDropSystem
{
public:
    static bool CalculateDrop(const TransformComponent& transform,
        DirectX::XMFLOAT3& dropPos, DirectX::XMFLOAT3& velocity)
    {
        using namespace DirectX;
        // CharacterFacingSystem and NpcCombatMath use local -Z for the character's front.
        const XMVECTOR forward = XMVectorSet(0.f, 0.f, -1.f, 0.f);
        const XMVECTOR position = XMVectorSetW(XMLoadFloat3(&transform.position), 1.f);
        XMVECTOR worldForward = XMVector3TransformNormal(forward, transform.GetWorldMatrix());
        if (XMVector3Equal(worldForward, XMVectorZero()))
            return false;
        worldForward = XMVector3Normalize(worldForward);

        const XMVECTOR offset = XMVectorScale(worldForward, 0.7f);
        XMVECTOR dropPosition = XMVectorAdd(position, offset);
        dropPosition = XMVectorAdd(dropPosition, XMVectorSet(0.f, 1.2f, 0.f, 0.f));

        XMStoreFloat3(&dropPos, dropPosition);
        XMStoreFloat3(&velocity, worldForward); // 1 m/s
        return true;
    }

    static InventoryOperation DropFromHands(
        SceneManager& sceneManager,
        Entity owner)
    {
        auto& registry = sceneManager.GetECSRegistry();

        if (!registry.IsAlive(owner))
        {
            return { InventoryStatus::InvalidOwner };
        }

        const auto* handsComp = registry.GetComponent<HandsComponent>(owner);
        if (!handsComp)
        {
            return { InventoryStatus::HandsMissing };
        }

        if (handsComp->IsEmpty())
        {
            return { InventoryStatus::EmptySlot };
        }

        const ItemID itemID = handsComp->held.Item();

        if (itemID == INVALID_ITEM_ID)
        {
            return { InventoryStatus::InvalidItem };
        }

        const auto& itemReg = registry.Context<ItemRegistry>();

        const auto* instance = itemReg.Get(itemID);

        if (!instance)
            return { InventoryStatus::InvalidItem };

        const auto& equipReg = registry.Context<EquipmentRegistry>();
        const auto* equipDef = equipReg.Get(instance->definitionID);

        if(!equipDef)
            return { InventoryStatus::InvalidItem };

        const auto* transform =
            registry.GetComponent<TransformComponent>(owner);

        if (!transform)
            return { InventoryStatus::InvalidOwner };

        DirectX::XMFLOAT3 dropPos, velocity;
        if (!CalculateDrop(*transform, dropPos, velocity))
            return { InventoryStatus::InvalidOwner };

        const Entity target = sceneManager.SpawnItemPickup(*equipDef, dropPos, velocity);
        if (target == INVALID_ENTITY)
            return { InventoryStatus::InvalidItem };

        if (!ItemSpawn::MoveToWorld(registry, owner, target))
        {
            sceneManager.RemoveObject(target);
            return { InventoryStatus::InvalidItem };
        }
        return { InventoryStatus::Success, target, InventoryComponent::InvalidSlot, itemID };
    }
};
