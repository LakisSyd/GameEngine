#pragma once

#include <algorithm>
#include <cmath>
#include <tuple>
#include <vector>

#include "ECSRegistry.h"
#include "NPCComponents.h"
#include "Gameplay/AI/NpcBattleTelemetry.h"
#include "Gameplay/Combat/WeaponSystem.h"

// Координатор читает результат личного зрения этого тика. Он владеет только
// полями отряда в NpcTacticalComponent. Состояния, маршруты, таймеры укрытия
// и стрельба по-прежнему принадлежат их обычным системам.
class NpcSquadCombatSystem
{
    struct Member
    {
        Entity entity;
        FactionId faction;
        const NPCCombatComponent* combat;
        const TransformComponent* transform;
        NpcState state;
        NpcTacticalComponent* tactical;
        bool radioEnabled;
    };

    static void ChangeRole(Entity npc, NpcState state, NpcTacticalComponent& tactical,
        NpcSquadRole next, const char* reason)
    {
        if (next == tactical.role)
            return;
        tactical.role = next;
        if (NpcBattleTelemetry::active)
            NpcBattleTelemetry::RecordDecision({npc, state, "squad_role", NpcSquadRoleName(next),
                reason, "Use the assigned preference on the next valid cover query",
                "role_changed", "ordered_rules",
                {{"none", next == NpcSquadRole::None}, {"suppressor", next != NpcSquadRole::None},
                    {"flanker", next != NpcSquadRole::None}}});
    }

    static void ForgetHint(NpcTacticalComponent& tactical)
    {
        tactical.squadHintSource = INVALID_ENTITY;
        tactical.squadHintPosition = {};
        tactical.squadHintTime = 0.0f;
    }

    static void LeaveGroup(Entity npc, NpcState state, NpcTacticalComponent& tactical)
    {
        if (tactical.squadActiveId == 0 && tactical.role == NpcSquadRole::None)
            return;
        ChangeRole(npc, state, tactical, NpcSquadRole::None, "No eligible partner in this group");
        tactical.squadActiveId = 0;
        tactical.squadActiveFaction = FactionId::Neutral;
        tactical.squadBuddy = INVALID_ENTITY;
        tactical.radio = {};
        tactical.squadBuddyAnchor = {};
        tactical.squadHintCooldown = 0.0f;
        ForgetHint(tactical);
    }

    // Получатель помнит источник и срок действия сообщения. Переслать чужое
    // сообщение нельзя: источник ниже выбирается лишь среди видящих лично.
    static void Say(const Member& member, NpcSquadRadio::Line line, Entity peer)
    {
        auto& radio = member.tactical->radio;
        radio.line = line;
        radio.peer = peer;
        radio.remaining = 2.5f;
        radio.cooldown = 6.0f;
        if (NpcBattleTelemetry::active)
            NpcBattleTelemetry::RecordDecision({member.entity, member.state, "squad_radio",
                line == NpcSquadRadio::Line::Acknowledge ? "acknowledge" : "visual_contact",
                "Caption follows the receiver's actual observation state",
                "Show the exchange to the arena observer", "caption_published", "event", {}});
    }

    static void UpdateHint(const Member& member, const Member* witness, bool directReport, float dt)
    {
        auto& tactical = *member.tactical;
        auto& radio = tactical.radio;
        if (!member.radioEnabled || (radio.peer != INVALID_ENTITY && radio.peer != tactical.squadBuddy))
            radio = {};
        radio.cooldown = (std::max)(0.0f, radio.cooldown - dt);
        radio.remaining = (std::max)(0.0f, radio.remaining - dt);
        tactical.squadHintCooldown = (std::max)(0.0f, tactical.squadHintCooldown - dt);
        if (member.combat->targetVisible)
        {
            if (member.radioEnabled && radio.line == NpcSquadRadio::Line::Acknowledge &&
                radio.remaining > 0.0f && tactical.squadHintTime > 0.0f &&
                radio.peer == tactical.squadHintSource)
                Say(member, NpcSquadRadio::Line::VisualContact, radio.peer);
            ForgetHint(tactical);
            return;
        }
        if (witness && tactical.squadHintCooldown <= 0.0f)
        {
            // One designated receiver acknowledges a fresh report. Regular radio
            // refreshes keep their original cadence without producing duplicate captions.
            if (member.radioEnabled && directReport && radio.cooldown <= 0.0f &&
                tactical.squadHintTime <= 0.0f)
                Say(member, NpcSquadRadio::Line::Acknowledge, witness->entity);
            tactical.squadHintPosition = witness->combat->lastKnownPosition;
            tactical.squadHintSource = witness->entity;
            tactical.squadHintTime = 3.0f;
            tactical.squadHintCooldown = 1.0f;
            if (NpcBattleTelemetry::active)
                NpcBattleTelemetry::RecordDecision({member.entity, member.state, "squad_hint",
                    "received", "A teammate personally confirmed this position",
                    "Allow an unengaged NPC to look toward the report", "hint_available",
                    "ordered_rules", {{"received", true}}});
            return;
        }
        if (tactical.squadHintTime <= 0.0f)
            return;
        tactical.squadHintTime = (std::max)(0.0f, tactical.squadHintTime - dt);
        if (tactical.squadHintTime <= 0.0f)
        {
            ForgetHint(tactical);
            if (NpcBattleTelemetry::active)
                NpcBattleTelemetry::RecordDecision({member.entity, member.state, "squad_hint",
                    "expired", "The last teammate observation has aged out",
                    "Resume personal attention", "hint_cleared", "ordered_rules", {{"expired", true}}});
        }
    }

public:
    static void Update(ECSRegistry& registry, float dt)
    {
        if (!std::isfinite(dt) || dt <= 0.0f)
            return;

        // Только ссылки на существующие компоненты, действительные до конца
        // этого вызова игрового потока. При выключенном модуле список остаётся пуст.
        std::vector<Member> members;
        registry.ForEach<NpcTacticalComponent>([&](Entity npc, NpcTacticalComponent& tactical)
        {
            const auto* modules = registry.GetComponent<NpcCombatModulesComponent>(npc);
            if ((!modules || !modules->squadTactics || tactical.squadId <= 0) &&
                tactical.squadActiveId == 0)
                return;
            const auto* brain = registry.GetComponent<NpcBrainComponent>(npc);
            const auto* faction = registry.GetComponent<FactionComponent>(npc);
            const auto* vitals = registry.GetComponent<CharacterVitalsComponent>(npc);
            const auto* transform = registry.GetComponent<TransformComponent>(npc);
            const auto* combat = registry.GetComponent<NPCCombatComponent>(npc);
            const NpcState state = brain ? brain->state : NpcState::Idle;
            if (!modules || !modules->squadTactics || tactical.squadId <= 0 ||
                !faction || faction->faction == FactionId::Neutral || !brain ||
                brain->command.IsActive() || tactical.debugForcedCoverAction ||
                !vitals || vitals->health <= 0.0f || !transform || !combat ||
                !registry.HasComponent<NPCComponent>(npc) ||
                !registry.HasComponent<ActiveComponent>(npc) ||
                WeaponSystem::GetEquippedWeaponEntity(registry, npc) == INVALID_ENTITY)
            {
                LeaveGroup(npc, state, tactical);
                return;
            }
            if (tactical.squadActiveId != tactical.squadId ||
                tactical.squadActiveFaction != faction->faction)
                LeaveGroup(npc, state, tactical);
            members.push_back({npc, faction->faction, combat, transform, state, &tactical, modules->squadRadio});
        });

        // Сортировка делает выбор воспроизводимым для ECS с неупорядоченным
        // обходом. Затем на отряд нужны два линейных прохода вместо обхода всех пар.
        std::sort(members.begin(), members.end(), [](const Member& a, const Member& b)
        {
            return std::tie(a.faction, a.tactical->squadId, a.entity) <
                std::tie(b.faction, b.tactical->squadId, b.entity);
        });
        for (auto first = members.begin(); first != members.end(); )
        {
            const Member* support = &*first;
            const Member* witness = nullptr;
            auto end = first;
            for (; end != members.end() && end->faction == first->faction &&
                end->tactical->squadId == first->tactical->squadId; ++end)
            {
                if (end->tactical->role == NpcSquadRole::Suppressor)
                    support = &*end;
                if (!witness && end->combat->targetVisible && end->combat->hasLastKnownPosition &&
                    end->combat->targetEntity != INVALID_ENTITY)
                    witness = &*end;
            }
            if (end - first == 1)
                LeaveGroup(first->entity, first->state, *first->tactical);
            else
            {
                const Member& supportBuddy = support == &*first ? *(first + 1) : *first;
                for (auto it = first; it != end; ++it)
                {
                    auto& tactical = *it->tactical;
                    tactical.squadActiveId = tactical.squadId;
                    tactical.squadActiveFaction = it->faction;
                    const bool isSupport = it->entity == support->entity;
                    const Member& buddy = isSupport ? supportBuddy : *support;
                    tactical.squadBuddy = buddy.entity;
                    // Read the partner's last committed reservation before anyone runs a
                    // cover query this tick. Both actors therefore see the same snapshot.
                    const bool buddyHasCover = buddy.tactical->reservedCover != INVALID_ENTITY ||
                        buddy.tactical->dynamicCoverActive;
                    tactical.squadBuddyAnchor = buddyHasCover ? buddy.tactical->coverPosition :
                        buddy.transform->position;
                    ChangeRole(it->entity, it->state, tactical,
                        isSupport ? NpcSquadRole::Suppressor : NpcSquadRole::Flanker,
                        isSupport ? "Fill the available support role" : "Support role already occupied");
                    const bool directReport = (witness == support && it->entity == supportBuddy.entity) ||
                        (witness == &supportBuddy && isSupport);
                    UpdateHint(*it, witness, directReport, dt);
                }
            }
            first = end;
        }
    }
};
