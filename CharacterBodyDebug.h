#pragma once

#include "CharacterBodyDamage.h"

// Exact rectangular partition used by ClassifyHumanoidBodyHit, clipped to
// the capsule's footprint. These are editor guides, not additional colliders.
struct CharacterBodyZone
{
    CharacterBodyPart part;
    DirectX::XMFLOAT3 minimum, maximum;
    DirectX::XMFLOAT4 color;
};

inline std::array<CharacterBodyZone, 7> CharacterBodyZones(
    const CharacterBodyLayout& layout, float height, float radius)
{
    const float split = (std::min)(height * layout.armWidth, radius);
    const float legs = height * layout.legEnd;
    const float arms = height * layout.armEnd;
    const float head = height * layout.headStart;
    return {{
        {CharacterBodyPart::Head, {-radius, head, -radius}, {radius, height, radius}, {1,0.25f,0.25f,1}},
        {CharacterBodyPart::Torso, {-split, legs, -radius}, {split, arms, radius}, {1,0.7f,0.1f,1}},
        {CharacterBodyPart::Torso, {-radius, arms, -radius}, {radius, head, radius}, {1,0.7f,0.1f,1}},
        {CharacterBodyPart::LeftArm, {split, legs, -radius}, {radius, arms, radius}, {0.25f,0.8f,1,1}},
        {CharacterBodyPart::RightArm, {-radius, legs, -radius}, {-split, arms, radius}, {0.7f,0.3f,1,1}},
        {CharacterBodyPart::LeftLeg, {0, 0, -radius}, {radius, legs, radius}, {0.3f,1,0.45f,1}},
        {CharacterBodyPart::RightLeg, {-radius, 0, -radius}, {0, legs, radius}, {0.1f,0.7f,0.4f,1}}
    }};
}
