#pragma once
#include <cstdint>
class AssimpModelClass;
struct EquipmentVisualComponent
{
	void Show(uint32_t index)
	{
		if (index <= 31)
		{
			const uint32_t mask = 1u << index;
			visibleMask |= mask;

		}
	}
	void Hide(uint32_t index)
	{
		if (index <= 31)
		{
			const uint32_t mask = 1u << index;
			
			visibleMask &= ~mask;

		}
	}
	bool IsVisible(uint32_t index) const
	{
		if (index >= 32)
			return false;
		

		const uint32_t mask = 1u << index;

		return (visibleMask & mask) != 0;

	}

	void Clear()
	{
		// Твой код
		visibleMask = 0;
	}


	uint32_t visibleMask = 0;
	bool dirty = true;
	const AssimpModelClass* sourceModel = nullptr;

};