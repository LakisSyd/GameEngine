#pragma once

#include <algorithm>
#include "CharacterBodyDamage.h"

// Общие изменяемые характеристики персонажа. Значения измеряются в очках,
// скорости изменения — в очках в секунду.
struct CharacterVitalsComponent
{
    float health = 100.0f;
    float maxHealth = 100.0f;

    enum class LifeState : uint8_t //состояния
    {
        Conscious,
        Unconscious,
        Dead
    };

    // Потеря HP в секунду после ранения. Повязка обнуляет скорость кровотечения,
    // но не восстанавливает HP и не лечит повреждения зон тела.
    float bleedingRate = 0.0f;
    // Общий прогресс перевязки в секундах; новый удар сбрасывает его.
    float firstAidProgress = 0.0f;

    LifeState state = LifeState::Conscious;

    // Per-region impairment persists with the character independently of HP.
    CharacterBodyDamage body;

    float oxygen = 100.0f;
    float maxOxygen = 100.0f;
    float oxygenChangePerSecond = 25.0f;
    float suffocationDamagePerSecond = 10.0f;

    float stamina = 100.0f;
    float maxStamina = 100.0f;
    float staminaDrainPerSecond = 20.0f;
    float staminaRecoveryPerSecond = 10.0f;
    float sprintStartThreshold = 5.0f;
    // Runtime-состояние: после полного истощения бег возобновляется только
    // после восстановления до sprintStartThreshold.
    bool staminaExhausted = false;

	bool takesSuffocationDamage = true;

    void Normalize()
    {
        maxHealth = std::isfinite(maxHealth) ? (std::max)(0.0f, maxHealth) : 0.0f;
        body.Normalize(maxHealth);
        maxOxygen = (std::max)(0.0f, maxOxygen);
        maxStamina = (std::max)(0.0f, maxStamina);

        health = std::clamp(health, 0.0f, maxHealth);
        bleedingRate = std::isfinite(bleedingRate)
            ? std::clamp(bleedingRate, 0.0f, 5.0f) : 0.0f;
        firstAidProgress = std::isfinite(firstAidProgress)
            ? std::clamp(firstAidProgress, 0.0f, 3.0f) : 0.0f;
        oxygen = std::clamp(oxygen, 0.0f, maxOxygen);
        stamina = std::clamp(stamina, 0.0f, maxStamina);
        if (stamina <= 0.0f)
            staminaExhausted = true;

        oxygenChangePerSecond = (std::max)(0.0f, oxygenChangePerSecond);
        suffocationDamagePerSecond = (std::max)(0.0f, suffocationDamagePerSecond);
        staminaDrainPerSecond = (std::max)(0.0f, staminaDrainPerSecond);
        staminaRecoveryPerSecond = (std::max)(0.0f, staminaRecoveryPerSecond);
        sprintStartThreshold = std::clamp(sprintStartThreshold, 0.0f, maxStamina);
    }
};
