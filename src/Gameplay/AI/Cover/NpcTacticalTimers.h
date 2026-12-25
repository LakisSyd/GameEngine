#pragma once

#include <algorithm>
#include "Gameplay/AI/Components/NPCComponents.h"

// Время тактических состояний обновляет один владелец — NpcCoverSystem.
// Помощник только уменьшает таймеры и отдаёт события текущего кадра; решение
// менять стиль, маршрут или укрытие остаётся у вызывающей системы.
namespace NpcTacticalTimers
{
    struct ThreatSignal
    {
        bool received = false;
        bool wasHit = false;
    };

    inline float Decrease(float value, float deltaTime)
    {
        return (std::max)(0.0f, value - deltaTime);
    }

    inline ThreatSignal Advance(NpcTacticalComponent& tactical,
        NpcState brainState, float deltaTime)
    {
        tactical.underFireTime = Decrease(tactical.underFireTime, deltaTime);
        tactical.decisionTimer = Decrease(tactical.decisionTimer, deltaTime);
        tactical.squadFlankRetryTimer =
            Decrease(tactical.squadFlankRetryTimer, deltaTime);
        tactical.recentConfirmedShotTime =
            Decrease(tactical.recentConfirmedShotTime, deltaTime);
        tactical.coverSeparationCooldown =
            Decrease(tactical.coverSeparationCooldown, deltaTime);
        tactical.blockedPeekTime = Decrease(tactical.blockedPeekTime, deltaTime);
        tactical.localRepositionCooldown =
            Decrease(tactical.localRepositionCooldown, deltaTime);
        tactical.localRepositionWindow =
            Decrease(tactical.localRepositionWindow, deltaTime);
        if (tactical.localRepositionWindow <= 0.0f)
            tactical.localRepositionAttempts = 0;

        tactical.rejectedCoverTimer = Decrease(tactical.rejectedCoverTimer, deltaTime);
        tactical.damageReactionCooldown =
            Decrease(tactical.damageReactionCooldown, deltaTime);
        tactical.incomingFireTurnTimer =
            Decrease(tactical.incomingFireTurnTimer, deltaTime);
        if (tactical.incomingFireTurnTimer <= 0.0f)
            tactical.hasIncomingFireDirection = false;

        tactical.phaseTimer = Decrease(tactical.phaseTimer, deltaTime);
        // Отсчёт осмотра за стеной начинается только в соответствующей фазе.
        if (tactical.contactPhase ==
            NpcTacticalComponent::ContactPhase::ObserveFromCover)
            tactical.contactPhaseTimer =
                Decrease(tactical.contactPhaseTimer, deltaTime);

        // MovingFire работает и при выключенном выборе укрытия. Поэтому паузу
        // между очередями обновляем до проверки флага coverSelection.
        tactical.movingBurstPauseTimer =
            Decrease(tactical.movingBurstPauseTimer, deltaTime);
        tactical.recentDamageWindow =
            Decrease(tactical.recentDamageWindow, deltaTime);
        // Разнесённые во времени одиночные попадания не составляют серию.
        if (tactical.recentDamageWindow <= 0.0f)
            tactical.recentDamageHits = 0;

        // tacticCommitTimer удерживает стиль, coverHoldTimer — занятую точку.
        // Время до прибытия к новому укрытию не расходует срок удержания.
        // coverValidationFailureTime здесь не уменьшается: ниже его наращивают
        // только при непрерывной неудачной проверке физической защиты.
        tactical.tacticCommitTimer =
            Decrease(tactical.tacticCommitTimer, deltaTime);
        const bool travellingToNewCover = brainState == NpcState::TakingCover &&
            !tactical.movingToPeek && !tactical.exposed;
        if (!travellingToNewCover)
            tactical.coverHoldTimer = Decrease(tactical.coverHoldTimer, deltaTime);

        const ThreatSignal signal{
            tactical.damageReactionPending,
            tactical.damageReactionPending && tactical.damageReactionWasHit};
        // Событие расходуется ровно раз и будит решение. Координаты стрелка
        // при этом не добавляются в память NPC.
        if (signal.received)
        {
            tactical.damageReactionPending = false;
            tactical.damageReactionWasHit = false;
            tactical.damageReactionCooldown = 2.0f;
            tactical.decisionTimer = 0.0f;
        }
        return signal;
    }
}
