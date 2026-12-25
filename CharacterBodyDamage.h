#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

#include <DirectXMath.h>

// The six pools describe game impairment. Global vitality still controls death,
// so adding a local injury never subtracts the same hit from vitality twice.
enum class CharacterBodyPart
{
    Unspecified,
    Head,
    Torso,
    LeftArm,
    RightArm,
    LeftLeg,
    RightLeg,
    Count
};
inline const char* CharacterBodyPartName(CharacterBodyPart part)
{
    switch (part)
    {
    case CharacterBodyPart::Head: return "head";
    case CharacterBodyPart::Torso: return "torso";
    case CharacterBodyPart::LeftArm: return "left_arm";
    case CharacterBodyPart::RightArm: return "right_arm";
    case CharacterBodyPart::LeftLeg: return "left_leg";
    case CharacterBodyPart::RightLeg: return "right_leg";
    default: return "unspecified";
    }
}

// Ratios define the same local-space partition for damage and editor colors.
// Heights are in world units above Transform.position, ignoring visual scale.
struct CharacterBodyLayout
{
    float standingHeight = 1.8f;
    float crouchedHeight = 1.2f;
    float headStart = 0.82f;
    float legEnd = 0.43f;
    float armEnd = 0.78f;
    float armWidth = 0.14f;

    void Normalize()
    {
        const auto bounded = [](float value, float fallback, float lo, float hi) {
            return std::isfinite(value) ? std::clamp(value, lo, hi) : fallback;
        };
        standingHeight = bounded(standingHeight, 1.8f, 0.5f, 4.0f);
        crouchedHeight = bounded(crouchedHeight, 1.2f, 0.4f, standingHeight);
        headStart = bounded(headStart, 0.82f, 0.6f, 0.95f);
        legEnd = bounded(legEnd, 0.43f, 0.1f, headStart - 0.1f);
        armEnd = bounded(armEnd, 0.78f, legEnd + 0.05f, headStart);
        armWidth = bounded(armWidth, 0.14f, 0.03f, 0.20f);
    }
};

// Physical capsule hits have no triangle or skeletal hit ID. This fallback
// classifies a hit in the character's unscaled, rotation-local frame. Kevin faces
// local -Z, making local -X the right side. Explicit DamageEvent parts can
// provide exact regions from a future skeletal hit detector.
inline CharacterBodyPart ClassifyHumanoidBodyHit(
    const DirectX::XMFLOAT3& localHit, float poseHeight,
    const CharacterBodyLayout& layout = {})
{
    if (!std::isfinite(localHit.x) || !std::isfinite(localHit.y) ||
        !std::isfinite(localHit.z) || !std::isfinite(poseHeight) || poseHeight <= 0.0f)
        return CharacterBodyPart::Torso;

    const float height = localHit.y / poseHeight;
    if (height >= layout.headStart)
        return CharacterBodyPart::Head;
    if (height < layout.legEnd)
        return localHit.x >= 0.0f ? CharacterBodyPart::LeftLeg : CharacterBodyPart::RightLeg;
    if (height < layout.armEnd && std::abs(localHit.x) > poseHeight * layout.armWidth)
        return localHit.x >= 0.0f ? CharacterBodyPart::LeftArm : CharacterBodyPart::RightArm;
    return CharacterBodyPart::Torso;
}

struct CharacterBodyDamage
{
    static constexpr std::size_t PartCount = 6;
    // Capacity fractions are game tuning data relative to maxHealth.
    inline static constexpr std::array<float, PartCount> CapacityFraction{
        0.35f, 0.80f, 0.45f, 0.45f, 0.55f, 0.55f
    };
    std::array<float, PartCount> damage{};
    CharacterBodyLayout layout;

    static bool IsLocalized(CharacterBodyPart part)
    {
        return part >= CharacterBodyPart::Head && part < CharacterBodyPart::Count;
    }

    static std::size_t Index(CharacterBodyPart part)
    {
        return static_cast<std::size_t>(part) - 1;
    }

    float Capacity(CharacterBodyPart part, float maxHealth) const
    {
        if (!IsLocalized(part) || !std::isfinite(maxHealth) || maxHealth <= 0.0f)
            return 0.0f;
        return maxHealth * CapacityFraction[Index(part)];
    }

    void Normalize(float maxHealth)
    {
        layout.Normalize();
        for (std::size_t i = 0; i < PartCount; ++i)
        {
            const auto part = static_cast<CharacterBodyPart>(i + 1);
            damage[i] = std::isfinite(damage[i])
                ? std::clamp(damage[i], 0.0f, Capacity(part, maxHealth)) : 0.0f;
        }
    }

    void ApplyDamage(CharacterBodyPart part, float amount, float maxHealth)
    {
        if (!IsLocalized(part) || !std::isfinite(amount) || amount <= 0.0f)
            return;
        Normalize(maxHealth);
        const auto i = Index(part);
        damage[i] = (std::min)(Capacity(part, maxHealth), damage[i] + amount);
    }

    float Damage(CharacterBodyPart part) const
    {
        return IsLocalized(part) && std::isfinite(damage[Index(part)])
            ? (std::max)(0.0f, damage[Index(part)]) : 0.0f;
    }

    // Медицинское лечение снимает локальные травмы отдельно от общего HP.
    // Каждый шаг работает с самой тяжёлой зоной; обычная перевязка этот метод
    // не вызывает. Так сломанная нога не исчезает от одного восстановления HP.
    void TreatWorstInjury(float amount, float maxHealth)
    {
        if (!std::isfinite(amount) || amount <= 0.0f)
            return;
        std::size_t worst = PartCount;
        float worstSeverity = 0.0f;
        for (std::size_t i = 0; i < PartCount; ++i)
        {
            const auto part = static_cast<CharacterBodyPart>(i + 1);
            const float severity = Severity(part, maxHealth);
            if (severity > worstSeverity)
            {
                worstSeverity = severity;
                worst = i;
            }
        }
        if (worst != PartCount)
            damage[worst] = (std::max)(0.0f, damage[worst] - amount);
    }

    bool HasInjury() const
    {
        return std::any_of(damage.begin(), damage.end(),
            [](float value) { return std::isfinite(value) && value > 0.0f; });
    }

    float Severity(CharacterBodyPart part, float maxHealth) const
    {
        const float capacity = Capacity(part, maxHealth);
        if (capacity <= 0.0f || !std::isfinite(damage[Index(part)]))
            return 0.0f;
        return std::clamp(damage[Index(part)] / capacity, 0.0f, 1.0f);
    }

    float LegSeverity(float maxHealth) const
    {
        return (std::max)(Severity(CharacterBodyPart::LeftLeg, maxHealth),
            Severity(CharacterBodyPart::RightLeg, maxHealth));
    }

    float MovementScale(float maxHealth) const
    {
        return 1.0f - LegSeverity(maxHealth) * 0.55f;
    }

    bool CanSprint(float maxHealth) const
    {
        return LegSeverity(maxHealth) < 0.55f;
    }

    float AimDelayScale(float maxHealth) const
    {
        const float arms = (std::max)(Severity(CharacterBodyPart::LeftArm, maxHealth),
            Severity(CharacterBodyPart::RightArm, maxHealth));
        return 1.0f + arms * 0.90f + Severity(CharacterBodyPart::Head, maxHealth) * 0.35f;
    }

    bool NeedsProtection(float maxHealth) const
    {
        return Severity(CharacterBodyPart::Torso, maxHealth) >= 0.35f ||
            Severity(CharacterBodyPart::Head, maxHealth) >= 0.35f ||
            LegSeverity(maxHealth) >= 0.55f;
    }
};
