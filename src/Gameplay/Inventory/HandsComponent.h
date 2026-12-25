#pragma once

// Один предмет занимает одну или обе руки. Хват не создаёт вторую копию вещи.
#include "InventoryTypes.h"

enum class HandGrip : std::uint8_t { One = 1, Both = 2 };

struct HandsComponent
{
    InventoryCell held{};
    HandGrip grip = HandGrip::Both;
    bool allowStow = true; // Для переносимого рюкзака разрешена только явная передача.

    bool IsEmpty() const { return held.IsEmpty(); }
    Entity Weapon() const { return held.Weapon(); }
    unsigned OccupiedHands() const { return IsEmpty() ? 0u : static_cast<unsigned>(grip); }
};
