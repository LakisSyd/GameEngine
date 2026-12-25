#pragma once

#include <cmath>

#include <ECSRegistry.h>
#include "CharacterVitalsComponent.h"
#include "Components.h"
#include "PlayerComponents.h"
#include "Physics/CharacterRagdoll.h"
#include "Gameplay/AI/Components/NPCComponents.h"

class PlayerVitalsSystem
{
public:
    static void Update(ECSRegistry& registry, float deltaTime)
    {
        if (!std::isfinite(deltaTime) || deltaTime <= 0.0f)
            return;

        registry.ForEach<CharacterVitalsComponent>(
            [&](Entity entity, CharacterVitalsComponent& vitals)
            {
                UpdateEntity(registry, entity, vitals, deltaTime);
            });
    }

private:
    static void UpdateEntity(
        ECSRegistry& registry,
        Entity entity,
        CharacterVitalsComponent& vitals,
        float deltaTime)
    {
        if (!registry.HasComponent<ActiveComponent>(entity))
            return;

        RoomComponent* currentRoom = nullptr;
        auto& rooms = registry.GetComponents<RoomComponent>();

        for (auto& [roomEntity, room] : rooms)
        {
            for (Entity object : room.objectsInRoom)
            {
                if (object == entity)
                {
                    currentRoom = &room;
                    break;
                }
            }

            if (currentRoom)
                break;
        }

        float targetOxygen = vitals.maxOxygen;
        if (currentRoom)
            targetOxygen = currentRoom->oxygen * vitals.maxOxygen;

        if (vitals.oxygen < targetOxygen)
        {
            vitals.oxygen += vitals.oxygenChangePerSecond * deltaTime;
            if (vitals.oxygen > targetOxygen)
                vitals.oxygen = targetOxygen;
        }
        else if (vitals.oxygen > targetOxygen)
        {
            vitals.oxygen -= vitals.oxygenChangePerSecond * deltaTime;
            if (vitals.oxygen < targetOxygen)
                vitals.oxygen = targetOxygen;
        }

        if (vitals.oxygen <= 0.0f &&
            vitals.takesSuffocationDamage &&
            !registry.HasComponent<InvulnerableComponent>(entity))
        {
            vitals.health -= vitals.suffocationDamagePerSecond * deltaTime;
        }

        // Кровопотеря идёт у игрока и NPC через один и тот же компонент.
        // Повязка обнулит bleedingRate, но уже потерянное HP не вернёт.
        if (vitals.bleedingRate > 0.0f &&
            !registry.HasComponent<InvulnerableComponent>(entity))
        {
            vitals.health -= vitals.bleedingRate * deltaTime;
        }

        StaminaUpdate(registry, entity, vitals, deltaTime);
        vitals.Normalize();
        if (registry.HasComponent<NPCComponent>(entity))
        {
            if (auto* legacy = registry.GetComponent<DamageableComponent>(entity))
            {
                legacy->maxHealth = vitals.maxHealth;
                legacy->health = vitals.health;
                legacy->Normalize();
            }
        }
        if (vitals.health <= 0.0f && (registry.HasComponent<NPCComponent>(entity) ||
            registry.HasComponent<PlayerComponent>(entity)))
            FallenCharacter::Begin(registry, entity);
    }

    static void StaminaUpdate(
        ECSRegistry& registry,
        Entity entity,
        CharacterVitalsComponent& vitals,
        float deltaTime)
    {
        const auto* movement = registry.GetComponent<CharacterMovement>(entity);
        if (!movement)
            return;

        if (movement->isRunning)
            vitals.stamina -= vitals.staminaDrainPerSecond * deltaTime;
        else
            vitals.stamina += vitals.staminaRecoveryPerSecond * deltaTime;
    }
};
