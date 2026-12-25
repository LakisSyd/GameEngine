#pragma once
#include "ECSRegistry.h"
#include "CharacterVitalsComponent.h"
#include "Gameplay/AI/Components/NPCComponents.h"

inline bool IsCharacterWounded(ECSRegistry& registry, Entity entity)
{
	auto* vitals = registry.GetComponent<CharacterVitalsComponent>(entity);
	
	if (vitals == nullptr)
		return false;

	if(vitals->maxHealth > 0 && vitals->health < vitals->maxHealth && vitals->health > 0.0f)
		return true;

	return false;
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
		[&](Entity entity, CharacterVitalsComponent& vitals, FactionComponent& faction)
		{
			if (IsTreatablePatient(registry, medic, entity))
			{
				treatablePatients.push_back(entity);
			}
		});
    std::sort(treatablePatients.begin(), treatablePatients.end());
	return treatablePatients;
}

inline float CalculatePatientUrgency(ECSRegistry& registry, Entity patient)
{
    auto* vitals = registry.GetComponent<CharacterVitalsComponent>(patient);
	if (!vitals || vitals->maxHealth <= 0.0f || vitals->health <= 0.0f)
		return 0.0f;

	return std::clamp(1.0f - vitals->health / vitals->maxHealth, 0.0f, 1.0f);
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