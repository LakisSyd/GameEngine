#pragma once

#include <algorithm>
#include <cmath>
#include <tuple>
#include <vector>

#include "ECSRegistry.h"
#include "Gameplay/AI/Components/NPCComponents.h"
#include "Gameplay/AI/Debug/NpcBattleTelemetry.h"
#include "Gameplay/Combat/WeaponSystem.h"

// Координатор читает результат личного зрения этого тика. Он владеет только
// полями отряда в NpcTacticalComponent. Состояния, маршруты, таймеры укрытия
// и стрельба по-прежнему принадлежат их обычным системам.
class NpcSquadCombatSystem
{
    struct Member
    {
        Entity entity; // NPC, представленный этой временной записью кадра.
        FactionId faction; // Фракция для безопасной группировки союзников.
        const NPCCombatComponent* combat; // Личная видимость и личная память контакта.
        const TransformComponent* transform; // Положение бойца на начало координации.
        NpcState state; // Снимок крупного состояния для телеметрии и правил роли.
        NpcTacticalComponent* tactical; // Единственный изменяемый набор отрядных полей.
        bool radioEnabled; // Разрешено ли показывать визуальные радиореплики.
    };

    // Меняет роль только при реальном отличии и записывает причину в телеметрию.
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

    // Удаляет просроченное знание, полученное от союзника, но не личную память combat.
    static void ForgetHint(NpcTacticalComponent& tactical)
    {
        tactical.squadHintSource = INVALID_ENTITY;
        tactical.squadHintPosition = {};
        tactical.squadHintAimPoint = {};
        tactical.squadHintTime = 0.0f;
        tactical.squadHintTarget = INVALID_ENTITY;
    }

    // Выводит NPC из боевой пары и очищает все связи с прежним напарником.
    static void LeaveGroup(Entity npc, NpcState state, NpcTacticalComponent& tactical)
    {
        if (tactical.squadActiveId == 0 && tactical.role == NpcSquadRole::None)
            return;
        ChangeRole(npc, state, tactical, NpcSquadRole::None, "No eligible partner in this group");
        tactical.squadActiveId = 0;
        tactical.squadActiveFaction = FactionId::Neutral;
        tactical.squadBuddy = INVALID_ENTITY;
        tactical.squadRoleTarget = INVALID_ENTITY;
        tactical.radio = {};
        tactical.squadBuddyAnchor = {};
        tactical.squadBuddyFiringPoint = {};
        tactical.squadHintCooldown = 0.0f;
        tactical.squadCoveringFireReady = false;
        tactical.squadCoveringFireTime = 0.0f;
        tactical.squadFlankOrder = false;
        tactical.squadFlankRetryTimer = 0.0f;
        tactical.squadFlankContact = INVALID_ENTITY;
        tactical.friendlyFireBlocked = false;
        tactical.friendlyFireBlocker = INVALID_ENTITY;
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

    // Обновляет срок сообщения и копирует только лично подтверждённый контакт witness.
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
            tactical.squadHintAimPoint = witness->combat->visibleAimPoint;
            tactical.squadHintSource = witness->entity;
            tactical.squadHintTime = 3.0f;
            tactical.squadHintCooldown = 1.0f;
            tactical.squadHintTarget = witness->combat->targetEntity;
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
    // Формирует пары внутри одной фракции и squadId, назначает подавляющего и
    // флангера, передаёт свежий контакт и рассчитывает устойчивое окно прикрытия.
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
            const Member* lockedSupport = nullptr;
            auto end = first;
            for (; end != members.end() && end->faction == first->faction &&
                end->tactical->squadId == first->tactical->squadId; ++end)
            {
                if (end->tactical->role == NpcSquadRole::Suppressor)
                {
                    support = &*end;
                    if (end->tactical->squadRoleTarget != INVALID_ENTITY)
                        lockedSupport = &*end;
                }
                if (!witness && end->combat->targetVisible && end->combat->hasLastKnownPosition &&
                    end->combat->targetEntity != INVALID_ENTITY)
                    witness = &*end;
            }
            // Первое личное наблюдение определяет подавляющего. Удерживаем
            // назначение при кратком исчезновении цели, чтобы роли не мигали.
            if (lockedSupport && witness &&
                lockedSupport->tactical->squadRoleTarget == witness->combat->targetEntity)
                support = lockedSupport;
            else if (witness)
                support = witness;
            if (witness && support == witness)
                support->tactical->squadRoleTarget = witness->combat->targetEntity;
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
                    if (!isSupport)
                        tactical.squadRoleTarget = INVALID_ENTITY;
                    const Member& buddy = isSupport ? supportBuddy : *support;
                    tactical.squadBuddy = buddy.entity;
                    // Read the partner's last committed reservation before anyone runs a
                    // cover query this tick. Both actors therefore see the same snapshot.
                    const bool buddyHasCover = buddy.tactical->reservedCover != INVALID_ENTITY ||
                        buddy.tactical->dynamicCoverActive;
                    tactical.squadBuddyAnchor = buddyHasCover ? buddy.tactical->coverPosition :
                        buddy.transform->position;
                    tactical.squadBuddyFiringPoint = buddyHasCover
                        ? buddy.tactical->peekPosition : buddy.transform->position;
                    ChangeRole(it->entity, it->state, tactical,
                        isSupport ? NpcSquadRole::Suppressor : NpcSquadRole::Flanker,
                        isSupport ? "Fill the available support role" : "Support role already occupied");
                    const bool directReport = (witness == support && it->entity == supportBuddy.entity) ||
                        (witness == &supportBuddy && isSupport);

                    if (isSupport)
                    {
                        tactical.squadCoveringFireReady = false;
                        tactical.squadCoveringFireTime = 0.0f;
                    }
                    else
                    {
                        const Entity supportWeaponEntity =
                            WeaponSystem::GetEquippedWeaponEntity(
                                registry,
                                buddy.entity);

                        const auto* supportWeapon =
                            supportWeaponEntity != INVALID_ENTITY
                            ? registry.GetComponent<WeaponComponent>(
                                supportWeaponEntity)
                            : nullptr;

                        const bool sameTarget =
                            it->combat->targetEntity != INVALID_ENTITY &&
                            buddy.combat->targetEntity != INVALID_ENTITY &&
                            it->combat->targetEntity ==
                            buddy.combat->targetEntity;

                        const bool supportCanFireNow =
                            sameTarget &&
                            buddy.combat->targetVisible &&
                            buddy.state == NpcState::Attacking &&
                            buddy.tactical->recentConfirmedShotTime > 0.0f &&
                            supportWeapon &&
                            !supportWeapon->isReloading &&
                            supportWeapon->ammoInMagazine > 0;

                        // Смерть цели, смена цели или пустое оружие отменяют
                        // разрешение сразу. Обычная смена фазы peek/reload
                        // получает короткий grace-период, чтобы флангер не
                        // дёргался между «иду» и «стою» каждый кадр.
                        const bool supportCanResumeFire =
                            sameTarget && supportWeapon &&
                            supportWeapon->ammoInMagazine > 0;
                        if (supportCanFireNow)
                            tactical.squadCoveringFireTime = 1.25f;
                        else if (supportCanResumeFire)
                            tactical.squadCoveringFireTime = (std::max)(
                                0.0f,
                                tactical.squadCoveringFireTime - dt);
                        else
                            tactical.squadCoveringFireTime = 0.0f;
                        tactical.squadCoveringFireReady =
                            tactical.squadCoveringFireTime > 0.0f;
                    }

                    UpdateHint(*it, witness, directReport, dt);
                }
            }
            first = end;
        }
    }
};
