#pragma once

#include <utility>
#include "ECSRegistry.h"
#include "Gameplay/AI/Components/NPCComponents.h"
#include "Gameplay/AI/Navigation/NpcNavMeshSystem.h"

// Editor и Play используют один ECSRegistry. При новом F5 сбрасываем только
// временные решения NPC: прежняя цель движения не должна пережить перестановку
// бойца в редакторе. Transform и авторские параметры остаются у Entity.
struct NpcPlaySessionReset
{
    static void Run(ECSRegistry& registry)
    {
        registry.ForEach<NPCComponent>([&](Entity npc, NPCComponent&)
        {
            // Сборка из значений по умолчанию надёжнее длинного списка Reset
            // для runtime-полей: новый флаг памяти автоматически начнёт с нуля.
            // Ниже явно переносим только редактируемые настройки каждой системы.
            if (auto* brain = registry.GetComponent<NpcBrainComponent>(npc))
            {
                NpcBrainComponent fresh{};
                fresh.detectionRange = brain->detectionRange;
                fresh.repairDistance = brain->repairDistance;
                fresh.repairDuration = brain->repairDuration;
                fresh.idleScore = brain->idleScore;
                fresh.repathInterval = brain->repathInterval;
                fresh.stuckTimeout = brain->stuckTimeout;
                fresh.wanderRadius = brain->wanderRadius;
                fresh.debugControlEnabled = brain->debugControlEnabled;
                fresh.debugSelectedRoom = brain->debugSelectedRoom;
                fresh.debugTargetEntity = brain->debugTargetEntity;
                fresh.debugWorldTarget = brain->debugWorldTarget;
                *brain = std::move(fresh);
            }
            if (auto* combat = registry.GetComponent<NPCCombatComponent>(npc))
            {
                NPCCombatComponent fresh{};
                fresh.attackRange = combat->attackRange;
                fresh.seeRange = combat->seeRange;
                fresh.closeAwarenessRange = combat->closeAwarenessRange;
                fresh.wanderUntilContact = combat->wanderUntilContact;
                fresh.contactWanderRadius = combat->contactWanderRadius;
                fresh.attackCooldown = combat->attackCooldown;
                fresh.rangedAttackRange = combat->rangedAttackRange;
                fresh.rangedAimDelay = combat->rangedAimDelay;
                fresh.predictionSeconds = combat->predictionSeconds;
                fresh.maxPredictionDistance = combat->maxPredictionDistance;
                fresh.predictionTravelTimeout = combat->predictionTravelTimeout;
                fresh.loseTargetDelay = combat->loseTargetDelay;
                fresh.fieldOfViewDegrees = combat->fieldOfViewDegrees;
                fresh.chaseResumeMargin = combat->chaseResumeMargin;
                fresh.stanceEnterDelay = combat->stanceEnterDelay;
                *combat = std::move(fresh);
            }
            if (auto* tactical = registry.GetComponent<NpcTacticalComponent>(npc))
            {
                NpcTacticalComponent fresh{};
                fresh.selectedStyle = tactical->selectedStyle;
                fresh.tacticalAggression = tactical->tacticalAggression;
                fresh.tacticCommitDuration = tactical->tacticCommitDuration;
                fresh.squadId = tactical->squadId;
                fresh.decisionInterval = tactical->decisionInterval;
                fresh.hideDuration = tactical->hideDuration;
                fresh.exposeDuration = tactical->exposeDuration;
                fresh.peekMoveSpeed = tactical->peekMoveSpeed;
                fresh.movingBurstSize = tactical->movingBurstSize;
                fresh.movingBurstPauseDuration = tactical->movingBurstPauseDuration;
                fresh.failedPeeksBeforeRelocate = tactical->failedPeeksBeforeRelocate;
                fresh.minimumCoverHoldDuration = tactical->minimumCoverHoldDuration;
                fresh.coverValidationGraceDuration = tactical->coverValidationGraceDuration;
                fresh.incomingFireAwarenessRange = tactical->incomingFireAwarenessRange;
                fresh.flankWeight = tactical->flankWeight;
                fresh.preferredRange = tactical->preferredRange;
                fresh.allowDynamicCover = tactical->allowDynamicCover;
                fresh.dynamicCoverSearchRadius = tactical->dynamicCoverSearchRadius;
                fresh.dynamicCoverSamples = tactical->dynamicCoverSamples;
                *tactical = std::move(fresh);
            }
            if (auto* patrol = registry.GetComponent<NpcPatrolComponent>(npc))
            {
                patrol->currentIndex = 0;
                patrol->direction = 1;
                patrol->waitTimer = 0.0f;
                patrol->status = patrol->enabled ? "Patrol ready" : "Patrol disabled";
            }
            NpcNavMeshSystem::InvalidatePath(npc);
        });
    }
};
