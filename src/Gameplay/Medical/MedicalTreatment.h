#pragma once

#include <algorithm>
#include <cmath>

#include "ECSRegistry.h"
#include "Gameplay/AI/NpcMedicalRules.h"

// Общие действия лечения. Их вызывают NPC, а первую помощь также может
// вызвать управление игрока. Здесь нет выбора цели и навигации.
class MedicalTreatment
{
public:
    // Проверка дистанции находится здесь, чтобы вызов из UI или другой системы
    // не позволил лечить союзника через стену или с другого этажа.
    static bool ClearPath(ECSRegistry& registry, Entity caregiver, Entity patient)
    {
        const auto* a = registry.GetComponent<TransformComponent>(caregiver);
        const auto* b = registry.GetComponent<TransformComponent>(patient);
        if (!a || !b) return false;
        auto* world = PhysicsWorld::Get().GetWorld();
        if (!world || caregiver == patient) return true;
        const btVector3 start(a->position.x, a->position.y + 0.9f, a->position.z);
        const btVector3 end(b->position.x, b->position.y + 0.9f, b->position.z);
        if ((end - start).length2() < 1e-6f) return true;
        struct ObstacleRay final : btCollisionWorld::ClosestRayResultCallback
        {
            using ClosestRayResultCallback::ClosestRayResultCallback;
            Entity from = INVALID_ENTITY, to = INVALID_ENTITY;
            bool needsCollision(btBroadphaseProxy* proxy) const override
            {
                if (!ClosestRayResultCallback::needsCollision(proxy)) return false;
                const auto* object = static_cast<const btCollisionObject*>(proxy->m_clientObject);
                const auto id = static_cast<Entity>(object->getUserIndex());
                return id != from && id != to && object->hasContactResponse() &&
                    object->getActivationState() != DISABLE_SIMULATION;
            }
        } ray(start, end);
        ray.from = caregiver;
        ray.to = patient;
        ray.m_collisionFilterMask = btBroadphaseProxy::StaticFilter |
            btBroadphaseProxy::KinematicFilter | btBroadphaseProxy::DefaultFilter;
        world->rayTest(start, end, ray);
        return !ray.hasHit();
    }

    static bool IsInReach(ECSRegistry& registry, Entity caregiver, Entity patient)
    {
        const auto* from = registry.GetComponent<TransformComponent>(caregiver);
        const auto* to = registry.GetComponent<TransformComponent>(patient);
        if (!from || !to || std::abs(from->position.y - to->position.y) > 1.5f)
            return false;
        const float dx = from->position.x - to->position.x;
        const float dz = from->position.z - to->position.z;
        return dx * dx + dz * dz <= 4.0f && ClearPath(registry, caregiver, patient);
    }

    // Повязка: любой живой союзник, включая игрока, может остановить кровь.
    // Она не восстанавливает HP и не меняет повреждения частей тела.
    static bool ApplyFirstAid(
        ECSRegistry& registry, Entity caregiver, Entity patient,
        float deltaTime, float skill = 1.0f)
    {
        if (!CanCareFor(registry, caregiver, patient) ||
            !IsInReach(registry, caregiver, patient) ||
            !NeedsFirstAid(registry, patient) ||
            !std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return false;
        }

        auto* vitals = registry.GetComponent<CharacterVitalsComponent>(patient);
        vitals->firstAidProgress += deltaTime * std::clamp(skill, 0.25f, 2.0f);
        if (vitals->firstAidProgress < 2.0f)
            return false;

        vitals->bleedingRate = 0.0f;
        vitals->firstAidProgress = 0.0f;
        return true;
    }

    // Медик сначала останавливает кровотечение, затем лечит общий HP и самую
    // тяжёлую локальную травму. У обычной первой помощи этого этапа нет.
    static bool ApplyMedicTreatment(
        ECSRegistry& registry, Entity medic, Entity patient,
        float deltaTime, float medicalSkill)
    {
        if (!IsTreatablePatient(registry, medic, patient) ||
            !IsInReach(registry, medic, patient) ||
            !std::isfinite(deltaTime) || deltaTime <= 0.0f)
        {
            return false;
        }

        const float skill = std::clamp(medicalSkill, 0.25f, 2.0f);
        if (NeedsFirstAid(registry, patient))
        {
            ApplyFirstAid(registry, medic, patient, deltaTime, skill);
            return !IsCharacterWounded(registry, patient);
        }

        auto* vitals = registry.GetComponent<CharacterVitalsComponent>(patient);
        vitals->health = (std::min)(vitals->maxHealth,
            vitals->health + 8.0f * skill * deltaTime);
        vitals->body.TreatWorstInjury(3.0f * skill * deltaTime,
            vitals->maxHealth);

        // Старые NPC могут одновременно иметь DamageableComponent. Их HP
        // поддерживается равным каноническому CharacterVitalsComponent.
        if (auto* damageable = registry.GetComponent<DamageableComponent>(patient))
        {
            damageable->maxHealth = vitals->maxHealth;
            damageable->health = vitals->health;
            damageable->Normalize();
        }
        return !IsCharacterWounded(registry, patient);
    }

private:
    static bool CanCareFor(ECSRegistry& registry, Entity caregiver, Entity patient)
    {
        if (caregiver != patient)
            return IsTreatablePatient(registry, caregiver, patient);

        // Самостоятельная перевязка игрока не требует отдельной фракции.
        const auto* vitals = registry.GetComponent<CharacterVitalsComponent>(patient);
        return registry.IsAlive(patient) &&
            registry.HasComponent<ActiveComponent>(patient) &&
            vitals && vitals->health > 0.0f;
    }
};
