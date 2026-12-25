#pragma once
#include "assimpmodelclass.h"
#include <Gameplay/Inventory/ItemRegistry.h>
#include <ECSRegistry.h>
#include <EquipmentVisualComponent.h>
#include <Gameplay/Inventory/EquipmentComponent.h>
#include <Gameplay/Inventory/EquipmentRegistry.h>

class EquipmentVisualSystem
{
public:
	static void Refresh(
		ECSRegistry& registry,
		Entity owner,
		const AssimpModelClass& model)
	{
		auto* visualComp = registry.GetComponent<EquipmentVisualComponent>(owner);
		const auto* equipmentComp = registry.GetComponent<EquipmentComponent>(owner);
		if (!visualComp || !equipmentComp)
			return;

		// Mesh indices belong to a specific model, even for the same outfit.
		if (!visualComp->dirty && visualComp->sourceModel == &model)
			return;

		const auto& equipReg = registry.Context<EquipmentRegistry>();
		const auto& items = registry.Context<ItemRegistry>();
		visualComp->Clear();
		for (const auto& equipment : equipmentComp->equipmentInstances)
		{
			if (equipment.IsEmpty())
				continue;

			const auto item = equipment.Item();

			const auto* instance = items.Get(item);

			if (instance == nullptr)
				continue;

			const auto* definition = equipReg.Get(instance->definitionID);

			if (!definition)
				continue;

			const auto index = model.GetGarmentIndex(definition->meshName);

			if (index != UINT32_MAX)
			{
				visualComp->Show(index);
			}

		}
		visualComp->sourceModel = &model;
		visualComp->dirty = false;
	}

	// Models without equipment keep their original preview visibility.
	static const EquipmentVisualComponent* Prepare(ECSRegistry& registry, Entity owner,
		const AssimpModelClass& model)
	{
		if (!model.HasGarments() || !registry.HasComponent<EquipmentComponent>(owner))
			return nullptr;
		if (!registry.HasComponent<EquipmentVisualComponent>(owner))
			registry.AddComponent<EquipmentVisualComponent>(owner, EquipmentVisualComponent{});
		Refresh(registry, owner, model);
		return registry.GetComponent<EquipmentVisualComponent>(owner);
	}
};
