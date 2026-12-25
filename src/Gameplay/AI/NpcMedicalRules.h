#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
#include "ECSRegistry.h"
#include "CharacterVitalsComponent.h"
#include "Gameplay/AI/Components/NPCComponents.h"

inline bool IsCharacterWounded(ECSRegistry& registry, Entity entity)
{
	auto* vitals = registry.GetComponent<CharacterVitalsComponent>(entity);
	if (vitals == nullptr || vitals->maxHealth <= 0.0f ||
        vitals->health <= 0.0f)
		return false;

	return vitals->health < vitals->maxHealth ||
        vitals->bleedingRate > 0.0f || vitals->body.HasInjury();
}

// Обычный член экипажа и игрок могут только перевязать живого пациента.
inline bool NeedsFirstAid(ECSRegistry& registry, Entity patient)
{
    const auto* vitals = registry.GetComponent<CharacterVitalsComponent>(patient);
    return vitals && vitals->health > 0.0f &&
        vitals->bleedingRate > 0.0f;
}

inline bool IsTreatablePatient(ECSRegistry& registry, Entity medic, Entity patient)
{
    if (medic == patient ||
        !registry.IsAlive(medic) ||
        !registry.IsAlive(patient))
        return false;

    // Выключенные и погибшие персонажи не участвуют в лечении.
    if (!registry.HasComponent<ActiveComponent>(medic) ||
        !registry.HasComponent<ActiveComponent>(patient))
        return false;

    // Без мировых позиций невозможно ни построить путь, ни проверить
    // дистанцию лечения. Такую задачу координатор не должен удерживать.
    if (!registry.HasComponent<TransformComponent>(medic) ||
        !registry.HasComponent<TransformComponent>(patient))
        return false;

    const auto* medicVitals = registry.GetComponent<CharacterVitalsComponent>(medic);
    if (medicVitals == nullptr || medicVitals->health <= 0.0f)
        return false;

    const auto* medicFaction = registry.GetComponent<FactionComponent>(medic);
    const auto* patientFaction = registry.GetComponent<FactionComponent>(patient);
    if (medicFaction == nullptr || patientFaction == nullptr)
        return false;

    if (GetFactionRelation(medicFaction->faction, patientFaction->faction) !=
        FactionRelation::Friendly)
        return false;

    return IsCharacterWounded(registry, patient);
}

inline std::vector<Entity> GetTreatablePatients(ECSRegistry& registry, Entity medic)
{
	std::vector<Entity> treatablePatients;
	registry.ForEach<CharacterVitalsComponent, FactionComponent>(
		[&](Entity entity, CharacterVitalsComponent&, FactionComponent&)
		{
			if (IsTreatablePatient(registry, medic, entity))
			{
				treatablePatients.push_back(entity);
			}
		});
    std::sort(treatablePatients.begin(), treatablePatients.end());
	return treatablePatients;
}

// Estimate remaining game time with the same HP/s rate as PlayerVitalsSystem.
inline bool NeedsEmergencyCare(ECSRegistry& registry, Entity patient)
{
    const auto* v = registry.GetComponent<CharacterVitalsComponent>(patient);
    return v && v->health > 0.0f && v->maxHealth > 0.0f &&
        (v->health <= 0.25f * v->maxHealth || v->health <= 12.0f * v->bleedingRate);
}

inline float CalculatePatientUrgency(ECSRegistry& registry, Entity patient)
{
    auto* vitals = registry.GetComponent<CharacterVitalsComponent>(patient);
	if (!vitals || vitals->maxHealth <= 0.0f || vitals->health <= 0.0f)
		return 0.0f;

	float urgency = std::clamp(
        1.0f - vitals->health / vitals->maxHealth, 0.0f, 1.0f);
    urgency = (std::max)(urgency,
        std::clamp(vitals->bleedingRate / 2.0f, 0.0f, 1.0f) * 0.75f);
    for (std::size_t i = 0; i < CharacterBodyDamage::PartCount; ++i)
    {
        const auto part = static_cast<CharacterBodyPart>(i + 1);
        urgency = (std::max)(urgency,
            vitals->body.Severity(part, vitals->maxHealth) * 0.6f);
    }
    if (NeedsEmergencyCare(registry, patient))
        urgency = (std::max)(urgency, 0.95f);
    return urgency;
}

// Оценка медицинской задачи для конкретного медика. Срочность важнее
// расстояния; навык медика масштабирует результат в том же диапазоне 0..2,
// который использует координатор ремонта. Проверка пациента остаётся общей
// для поиска, удержания назначения и расчёта этой оценки.
inline float CalculateMedicalAssignmentScore(
    ECSRegistry& registry, Entity medic, Entity patient,
    float medicalSkill, float distanceScale)
{
    if (!IsTreatablePatient(registry, medic, patient))
        return 0.0f;

    const auto* medicTransform = registry.GetComponent<TransformComponent>(medic);
    const auto* patientTransform = registry.GetComponent<TransformComponent>(patient);
    if (!medicTransform || !patientTransform)
        return 0.0f;

    const float dx = patientTransform->position.x - medicTransform->position.x;
    const float dy = patientTransform->position.y - medicTransform->position.y;
    const float dz = patientTransform->position.z - medicTransform->position.z;
    const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    const float proximity = 1.0f - std::clamp(
        distance / (std::max)(distanceScale, 1.0f), 0.0f, 1.0f);
    const float urgency = CalculatePatientUrgency(registry, patient);
    const float skill = std::clamp(medicalSkill, 0.25f, 2.0f);

    return std::clamp(
        (urgency * 0.85f + proximity * 0.15f) * 1.25f * skill,
        0.0f, 2.0f);
}

inline Entity FindMostUrgentPatient(ECSRegistry& registry, Entity medic)
{
	std::vector<Entity> treatablePatients = GetTreatablePatients(registry, medic);
	Entity bestPatient = INVALID_ENTITY;
	float bestUrgency = 0.0f;


	for (Entity patient : treatablePatients)
	{
		float urgency = CalculatePatientUrgency(registry, patient);
		if (urgency > bestUrgency)
		{
			bestUrgency = urgency;
			bestPatient = patient;
		}
	}
	return bestPatient;

}
