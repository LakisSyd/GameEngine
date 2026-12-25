#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_set>
#include <vector>

#include <ECSRegistry.h>
#include <Components.h>

#include "Gameplay/AI/Components/NPCComponents.h"
#include "Gameplay/Power/GeneratorComponent.h"
#include "Gameplay/Power/OxygenGeneratorComponent.h"
#include "Gameplay/Repair/RepairComponent.h"
#include "Gameplay/AI/NpcMedicalRules.h"

// Экипаж существует постоянно, а не только когда игрок смотрит на него.
// Координатор распределяет реальные аварии между свободными мирными NPC.
enum class CrewRole
{
    Generalist, // Универсал: нейтральный коэффициент любой работы.
    Engineer,   // Лучший ремонтник: максимальный бонус к repair score.
    Operations, // Особенно охотно чинит генераторы и кислородное оборудование.
    Security,   // Может чинить, но предпочитается после техников.
    Medic       // Сравнивает помощь раненым с ремонтом; ремонт получает меньший бонус.
};

// Английское имя роли для статуса и инспектора.
inline const char* CrewRoleName(CrewRole role)
{
    switch (role)
    {
    case CrewRole::Engineer: return "Engineer";
    case CrewRole::Operations: return "Operations";
    case CrewRole::Security: return "Security";
    case CrewRole::Medic: return "Medic";
    default: return "Generalist";
    }
}

enum class CrewTaskType
{
    None,            // Назначения нет.
    RepairBreach,    // Заделать HullBreachComponent.
    RepairEquipment,  // Восстановить объект с Damageable + Repairable.
	TreatPatient       // Лечить раненого союзника 

};

// Человекочитаемое имя вида работы.
inline const char* CrewTaskTypeName(CrewTaskType type)
{
    switch (type)
    {
    case CrewTaskType::RepairBreach: return "Seal hull breach";
    case CrewTaskType::RepairEquipment: return "Repair equipment";
	case CrewTaskType::TreatPatient: return "Treat patient";

    default: return "No assignment";
    }
}

struct CrewMemberComponent
{
    // Профессия влияет на вес задач, но не запрещает их полностью.
    CrewRole role = CrewRole::Generalist;
    // false исключает NPC из автоматического распределения работ.
    bool onDuty = true;
    // Множитель скорости и привлекательности ремонта: безопасный диапазон 0.25..2.
    float repairSkill = 1.0f;
    // Отдельный навык медицины: влияет на выбор пациента и позднее на лечение.
    float medicalSkill = 1.0f;

    // Runtime-состояние назначения. В сцену сохраняются role/onDuty/навыки, а
    // активные заявки строятся заново из текущих аварий после запуска Play.
    Entity assignedTask = INVALID_ENTITY;
    // Мировое время выдачи текущей работы — полезно для диагностики очереди.
    double assignedAtSeconds = 0.0;
    // Сколько работ NPC успешно завершил за текущий запуск.
    unsigned int completedTasks = 0;
};

// Метка хранится НА САМОЙ цели задачи. Поэтому любой AI/debug-инструмент видит,
// кто занял работу, а скрытая глобальная таблица назначений не нужна.
struct CrewTaskClaimComponent
{
    // NPC-владелец заявки.
    Entity assignee = INVALID_ENTITY;
    // Что именно он должен сделать.
    CrewTaskType type = CrewTaskType::None;
    // Score на момент назначения: больше = задача была важнее.
    float priority = 0.0f;
    // Когда заявка была создана, в секундах мира.
    double claimedAtSeconds = 0.0;
};

// Короткая телеметрия последнего Update для HUD/отладочной панели.
struct CrewTaskCoordinatorSnapshot
{
    // Мирные активные дежурные NPC без ручной команды.
    int availableCrew = 0;
    // Из них имеют сохранённую или только что выданную работу.
    int busyCrew = 0;
    // Количество незавершённых Repairable-целей.
    int openTasks = 0;
    // Сколько новых назначений произошло именно на этом кадре.
    int assignmentsThisFrame = 0;
};

class CrewTaskCoordinator
{
public:
    // Главный проход распределения задач. Его вызывают после Utility и до
    // StateSystem, чтобы выбранная цель выполнялась в том же кадре.
    // worldTime нужен лишь для временной метки назначения, не для движения.
    static void Update(ECSRegistry& registry, double worldTime)
    {
        s_snapshot = {};
        CleanupInvalidClaims(registry);

        std::vector<Entity> repairCandidates;
        CollectRepairCandidates(registry, repairCandidates);
        s_snapshot.openTasks = static_cast<int>(repairCandidates.size());

        auto claimedTargets = CollectClaimedTargets(registry);
        for (Entity npc : CollectActiveCrew(registry))
        {
            UpdateCrewMember(
                registry, npc, worldTime, repairCandidates, claimedTargets);
        }
    }

    static bool IsTaskTargetValid(
        ECSRegistry& registry,
        Entity assignee,
        Entity target,
        CrewTaskType type)
    {
        switch (type)
        {
        case CrewTaskType::TreatPatient:
        {
            if (!IsTreatablePatient(registry, assignee, target))
                return false;
            const auto* member = registry.GetComponent<CrewMemberComponent>(assignee);
            return member && (member->role == CrewRole::Medic ||
                NeedsFirstAid(registry, target));
        }

        case CrewTaskType::RepairBreach:
        case CrewTaskType::RepairEquipment:
            return IsRepairTargetValid(registry, target);

        default:
            return false;
        }
    }

    // Полная проверка, что цель существует, активна, ещё сломана и допускает
    // ремонт. Используется и при назначении, и при очистке старых заявок.
    static bool IsRepairTargetValid(ECSRegistry& registry, Entity target)
    {
        if (target == INVALID_ENTITY || !registry.IsAlive(target))
            return false;
        if (!registry.HasComponent<ActiveComponent>(target))
            return false;

        const auto* repairable = registry.GetComponent<RepairableComponent>(target);
        if (!repairable || repairable->repaired)
            return false;

        if (const auto* breach = registry.GetComponent<HullBreachComponent>(target))
            return !breach->sealed;

        if (const auto* damageable = registry.GetComponent<DamageableComponent>(target))
            return damageable->health < damageable->maxHealth;

        return false;
    }

    // true, если живой другой NPC уже владеет заявкой на эту цель.
    static bool IsClaimedByOther(
        ECSRegistry& registry,
        Entity target,
        Entity npc)
    {
        const auto* claim = registry.GetComponent<CrewTaskClaimComponent>(target);
        return claim && claim->assignee != INVALID_ENTITY &&
            claim->assignee != npc && registry.IsAlive(claim->assignee);
    }

    // Только чтение телеметрии последнего кадра.
    static const CrewTaskCoordinatorSnapshot& GetSnapshot()
    {
        return s_snapshot;
    }

private:
    // Один вариант назначения. INVALID_ENTITY означает, что задача не найдена;
    // score используется только для сравнения вариантов одного NPC.
    struct TaskChoice
    {
        Entity target = INVALID_ENTITY;
        CrewTaskType type = CrewTaskType::None;
        float score = 0.0f;

        bool IsValid() const { return target != INVALID_ENTITY; }
    };

    // Занятая цель исключается из выбора другими работниками в этом кадре.
    // CleanupInvalidClaims уже удалил невалидные заявки до этого прохода.
    static std::unordered_set<Entity> CollectClaimedTargets(ECSRegistry& registry)
    {
        std::unordered_set<Entity> claimed;
        for (auto& [target, claim] : registry.GetComponents<CrewTaskClaimComponent>())
        {
            if (claim.assignee != INVALID_ENTITY &&
                IsTaskTargetValid(registry, claim.assignee, target, claim.type))
            {
                claimed.insert(target);
            }
        }
        return claimed;
    }

    // Сортировка сохраняет один и тот же порядок назначения при одинаковых
    // условиях, даже если внутренний порядок компонент в ECS изменился.
    static std::vector<Entity> CollectActiveCrew(ECSRegistry& registry)
    {
        std::vector<Entity> crew;
        registry.ForEach<NPCComponent, NpcBrainComponent>(
            [&](Entity entity, NPCComponent&, NpcBrainComponent&)
            {
                if (registry.HasComponent<ActiveComponent>(entity))
                    crew.push_back(entity);
            });
        // Specialists claim patients first. Preserve Entity order within each group.
        const auto medic = [&](Entity e) {
            const auto* member = registry.GetComponent<CrewMemberComponent>(e);
            return member && member->role == CrewRole::Medic;
        };
        std::sort(crew.begin(), crew.end(), [&](Entity a, Entity b) {
            const bool ma = medic(a), mb = medic(b);
            return ma != mb ? ma : a < b;
        });
        return crew;
    }

    // Медик лечит любую травму. Остальные получают только пациента с текущим
    // кровотечением: они могут перевязать его, но не восстановить HP или кость.
    // Список пациентов отсортирован, поэтому равенство score стабильно.
    static TaskChoice FindMedicalChoice(
        ECSRegistry& registry, Entity npc, const CrewMemberComponent& member,
        const NpcBrainComponent& brain,
        const std::unordered_set<Entity>& claimedTargets)
    {
        TaskChoice best;
        for (Entity patient : GetTreatablePatients(registry, npc))
        {
            if (claimedTargets.contains(patient) ||
                (member.role != CrewRole::Medic &&
                    !NeedsFirstAid(registry, patient)))
                continue;

            const float medicalScore = CalculateMedicalAssignmentScore(
                registry, npc, patient, member.medicalSkill,
                brain.detectionRange);
            // Первая помощь уступает полноценному лечению и обычной работе,
            // но свободный член экипажа всё равно заметит кровотечение.
            const float score = member.role == CrewRole::Medic
                ? medicalScore : medicalScore * 0.45f + 0.15f;
            const bool emergency = NeedsEmergencyCare(registry, patient);
            const bool bestEmergency = best.IsValid() && NeedsEmergencyCare(registry, best.target);
            if (emergency != bestEmergency ? emergency : score > best.score)
                best = { patient, CrewTaskType::TreatPatient, score };
        }
        return best;
    }

    // Ремонт конкурирует с медициной по score. При равном score выбирается
    // меньший Entity; порог idleScore не даёт брать бесполезную работу.
    static TaskChoice FindRepairChoice(
        ECSRegistry& registry, Entity npc, const CrewMemberComponent& member,
        const NpcBrainComponent& brain, const std::vector<Entity>& candidates,
        const std::unordered_set<Entity>& claimedTargets)
    {
        TaskChoice best;
        best.score = brain.idleScore;
        for (Entity target : candidates)
        {
            if (claimedTargets.contains(target))
                continue;

            const float score = CalculateAssignmentScore(
                registry, npc, target, member, brain);
            if (score > best.score ||
                (score == best.score && target < best.target))
            {
                best = {
                    target,
                    registry.HasComponent<HullBreachComponent>(target)
                        ? CrewTaskType::RepairBreach
                        : CrewTaskType::RepairEquipment,
                    score
                };
            }
        }
        return best;
    }

    // Серьёзное ранение может прервать ремонт. Небольшой запас по score
    // удерживает медика на текущей работе при близких оценках.
    static void PreemptRepairForMedicalTask(
        ECSRegistry& registry, Entity npc, CrewMemberComponent& member,
        const NpcBrainComponent& brain, const TaskChoice& medical,
        std::unordered_set<Entity>& claimedTargets)
    {
        if (!medical.IsValid())
            return;

        const auto* claim = registry.GetComponent<CrewTaskClaimComponent>(
            member.assignedTask);
        if (!claim || claim->assignee != npc ||
            claim->type == CrewTaskType::TreatPatient)
        {
            return;
        }

        const float repairScore = CalculateAssignmentScore(
            registry, npc, member.assignedTask, member, brain);
        constexpr float switchMargin = 0.15f;
        if (medical.score <= repairScore + switchMargin)
            return;

        // Освободившаяся цель доступна следующим членам экипажа в этом кадре.
        const Entity oldTarget = member.assignedTask;
        ReleaseAssignment(registry, npc, member);
        claimedTargets.erase(oldTarget);
    }

    // Одинаково восстанавливает состояние мозга для новой и сохранённой задачи.
    // Уже начатый ремонт или лечение не превращается обратно в движение.
    static void ApplyTaskToBrain(
        NpcBrainComponent& brain, Entity target, CrewTaskType type)
    {
        if (type == CrewTaskType::TreatPatient)
        {
            if (brain.patientTarget != target)
            {
                brain.state = NpcState::MoveToPatient;
                brain.patientTarget = target;
                brain.routeDirty = true;
                brain.medicalEvacuationActive = false;
                brain.medicalEvacuationSearchCooldown = 0.0f;
            }
            brain.repairTarget = INVALID_ENTITY;
            if (brain.state != NpcState::Treating &&
                brain.state != NpcState::EvacuatingPatient)
                brain.state = NpcState::MoveToPatient;
        }
        else
        {
            if (brain.repairTarget != target)
            {
                brain.repairTarget = target;
                brain.routeDirty = true;
            }
            brain.patientTarget = INVALID_ENTITY;
            brain.medicalEvacuationActive = false;
            if (brain.state != NpcState::Repairing)
                brain.state = NpcState::MoveToRepair;
        }
        brain.status = std::string("Crew assignment: ") +
            CrewTaskTypeName(type);
    }

    // Записывает заявку на цель и активное назначение на NPC. Этот метод —
    // единственное место создания заявок как на ремонт, так и на лечение.
    static void AssignTask(
        ECSRegistry& registry, Entity npc, CrewMemberComponent& member,
        NpcBrainComponent& brain, const TaskChoice& choice, double worldTime,
        std::unordered_set<Entity>& claimedTargets)
    {
        CrewTaskClaimComponent claim;
        claim.assignee = npc;
        claim.type = choice.type;
        claim.priority = choice.score;
        claim.claimedAtSeconds = worldTime;
        registry.AddComponent<CrewTaskClaimComponent>(choice.target, claim);

        member.assignedTask = choice.target;
        member.assignedAtSeconds = worldTime;
        brain.routeDirty = true;
        ApplyTaskToBrain(brain, choice.target, choice.type);

        claimedTargets.insert(choice.target);
        ++s_snapshot.busyCrew;
        ++s_snapshot.assignmentsThisFrame;
    }

    // Вся последовательность для одного NPC: доступность, возможное
    // переключение с ремонта, удержание старой работы и новое назначение.
    static void UpdateCrewMember(
        ECSRegistry& registry, Entity npc, double worldTime,
        const std::vector<Entity>& repairCandidates,
        std::unordered_set<Entity>& claimedTargets)
    {
        auto* npcData = registry.GetComponent<NPCComponent>(npc);
        auto* brain = registry.GetComponent<NpcBrainComponent>(npc);
        if (!npcData || !brain)
            return;

        auto* member = registry.GetComponent<CrewMemberComponent>(npc);
        if (!member)
        {
            // Боевой NPC без явно заданной профессии не становится внезапно
            // ремонтником. Роль Medic/Security автор назначает в инспекторе.
            const auto* combat = registry.GetComponent<NPCCombatComponent>(npc);
            const auto* faction = registry.GetComponent<FactionComponent>(npc);
            if (npcData->isHostile ||
                (combat && faction && faction->faction != FactionId::Neutral))
                return;
            registry.AddComponent<CrewMemberComponent>(npc, CrewMemberComponent{});
            member = registry.GetComponent<CrewMemberComponent>(npc);
        }
        if (!member)
            return;

        brain->medicalScore = 0.0f;
        const auto* combat = registry.GetComponent<NPCCombatComponent>(npc);
        const auto* tactical = registry.GetComponent<NpcTacticalComponent>(npc);
        const bool immediateThreat =
            (combat && combat->targetVisible) ||
            (tactical && tactical->underFireTime > 0.0f);
        if ((npcData->isHostile && member->role == CrewRole::Generalist) ||
            !member->onDuty || brain->command.IsActive() ||
            brain->draggedBy != INVALID_ENTITY || immediateThreat)
        {
            const bool manualCommandActive = brain->command.IsActive();
            const Entity previous = member->assignedTask;
            ReleaseAssignment(registry, npc, *member);
            if (!registry.HasComponent<CrewTaskClaimComponent>(previous))
                claimedTargets.erase(previous);
            if (!manualCommandActive)
                ClearAutomaticTaskState(*member, *brain);
            return;
        }
        ++s_snapshot.availableCrew;

        const TaskChoice medical = FindMedicalChoice(
            registry, npc, *member, *brain, claimedTargets);
        brain->medicalScore = medical.score;
        if (member->role == CrewRole::Medic)
        {
            // Do not break an evacuation or leave a bandage half applied.
            if (medical.IsValid() && NeedsEmergencyCare(registry, medical.target))
            {
                const Entity old = member->assignedTask;
                const auto* current = registry.GetComponent<CharacterVitalsComponent>(old);
                const bool bandaging = current && current->bleedingRate > 0.0f &&
                    current->firstAidProgress > 0.0f && brain->state == NpcState::Treating;
                if (!brain->medicalEvacuationActive && !bandaging &&
                    !NeedsEmergencyCare(registry, old))
                {
                    ReleaseAssignment(registry, npc, *member);
                    if (!registry.HasComponent<CrewTaskClaimComponent>(old))
                        claimedTargets.erase(old);
                    AssignTask(registry, npc, *member, *brain, medical, worldTime, claimedTargets);
                    return;
                }
            }
            PreemptRepairForMedicalTask(
                registry, npc, *member, *brain, medical, claimedTargets);
        }

        if (KeepExistingAssignment(registry, npc, *member, *brain))
        {
            if (member->role == CrewRole::Medic &&
                brain->patientTarget != INVALID_ENTITY)
            {
                brain->medicalScore = CalculateMedicalAssignmentScore(
                    registry, npc, brain->patientTarget,
                    member->medicalSkill, brain->detectionRange);
            }
            ++s_snapshot.busyCrew;
            return;
        }

        const TaskChoice repair = FindRepairChoice(
            registry, npc, *member, *brain, repairCandidates, claimedTargets);
        // У свободного медика лечение и ремонт конкурируют по одной шкале.
        // При равенстве оценок остаётся ремонт.
        const TaskChoice& chosen =
            medical.IsValid() && medical.score > repair.score ? medical : repair;
        if (!chosen.IsValid())
        {
            ClearAutomaticTaskState(*member, *brain);
            return;
        }
        AssignTask(registry, npc, *member, *brain, chosen,
            worldTime, claimedTargets);
    }

    // Собирает все валидные цели ремонта и сортирует Entity для стабильного,
    // воспроизводимого выбора при одинаковых score.
    static void CollectRepairCandidates(
        ECSRegistry& registry,
        std::vector<Entity>& result)
    {
        result.clear();
        for (auto& [entity, repairable] : registry.GetComponents<RepairableComponent>())
        {
            (void)repairable;
            if (IsRepairTargetValid(registry, entity))
                result.push_back(entity);
        }
        std::sort(result.begin(), result.end());
    }

    // Удаляет заявки, если цель уже починена либо исполнитель умер, выключен,
    // снят с дежурства или получил ручной приказ.
    static void CleanupInvalidClaims(ECSRegistry& registry)
    {
        std::vector<Entity> remove;
        for (auto& [target, claim] : registry.GetComponents<CrewTaskClaimComponent>())
        {
            const auto* brain = registry.GetComponent<NpcBrainComponent>(claim.assignee);
            auto* member = registry.GetComponent<CrewMemberComponent>(claim.assignee);
            const bool ownerCanContinue =
                claim.assignee != INVALID_ENTITY &&
                registry.IsAlive(claim.assignee) && brain && member &&
                registry.HasComponent<ActiveComponent>(claim.assignee) &&
                member->onDuty && !brain->command.IsActive();

            const bool targetValid = IsTaskTargetValid(
                registry, claim.assignee, target, claim.type);

            if (!targetValid || !ownerCanContinue)
            {
                if (member && member->assignedTask == target)
                {
                    if (!targetValid && claim.type != CrewTaskType::TreatPatient)
                        ++member->completedTasks;

                    member->assignedTask = INVALID_ENTITY;
                }

                remove.push_back(target);
            }
        }

        for (Entity target : remove)
            registry.RemoveComponent<CrewTaskClaimComponent>(target);
    }

    // Освобождает занятую NPC цель, но не принимает новую задачу.
    static void ReleaseAssignment(
        ECSRegistry& registry,
        Entity npc,
        CrewMemberComponent& member)
    {
        if (member.assignedTask != INVALID_ENTITY)
        {
            if (auto* claim = registry.GetComponent<CrewTaskClaimComponent>(member.assignedTask);
                claim && claim->assignee == npc)
            {
                registry.RemoveComponent<CrewTaskClaimComponent>(member.assignedTask);
            }
        }
        member.assignedTask = INVALID_ENTITY;
    }

    // Очищает автоматические цели ремонта и лечения. Ручная команда при этом
    // не меняется: её жизненным циклом управляет система команд.
    static void ClearAutomaticTaskState(
        CrewMemberComponent& member,
        NpcBrainComponent& brain)
    {
        member.assignedTask = INVALID_ENTITY;
        brain.repairTarget = INVALID_ENTITY;
        brain.patientTarget = INVALID_ENTITY;
        brain.medicalEvacuationActive = false;

        if (brain.state == NpcState::MoveToRepair ||
            brain.state == NpcState::Repairing ||
            brain.state == NpcState::MoveToPatient ||
            brain.state == NpcState::Treating ||
            brain.state == NpcState::EvacuatingPatient ||
            brain.state == NpcState::WaitingForDoor)
        {
            brain.state = NpcState::Idle;
            brain.routeDirty = true;
            brain.status = "Automatic task: waiting for crew assignment";
        }
    }

    // Удерживает ранее выданную задачу, пока её цель и заявка действительны.
    // Здесь не выбирается новая цель: ремонт и лечение лишь восстанавливают
    // нужное состояние brain, если другая система изменила его за кадр.
    static bool KeepExistingAssignment(
        ECSRegistry& registry,
        Entity npc,
        CrewMemberComponent& member,
        NpcBrainComponent& brain)
    {
        // Тип задачи лежит в заявке на цели. Сначала получаем её: пациента
        // нельзя проверять правилом ремонта.
        const auto* claim =
            registry.GetComponent<CrewTaskClaimComponent>(member.assignedTask);
        if (!claim || claim->assignee != npc)
        {
            member.assignedTask = INVALID_ENTITY;
            return false;
        }

        if (!IsTaskTargetValid(registry, npc, member.assignedTask, claim->type))
        {
            member.assignedTask = INVALID_ENTITY;
            return false;
        }

        // Одна функция восстанавливает состояние и для сохранённой, и для
        // только что выданной заявки; правила маршрута не дублируются.
        ApplyTaskToBrain(brain, member.assignedTask, claim->type);
        return true;
    }

    // Оценка пары «этот NPC -> эта задача». Учитывает серьёзность аварии,
    // расстояние, профессию и repairSkill. Ноль означает недоступную задачу.
    static float CalculateAssignmentScore(
        ECSRegistry& registry,
        Entity npc,
        Entity target,
        const CrewMemberComponent& member,
        const NpcBrainComponent& brain)
    {
        const auto* npcTransform = registry.GetComponent<TransformComponent>(npc);
        if (!npcTransform)
            return 0.0f;

        DirectX::XMFLOAT3 targetPosition{};
        float severity = 0.5f;
        if (const auto* breach = registry.GetComponent<HullBreachComponent>(target))
        {
            targetPosition = breach->worldPosition;
            severity = std::clamp(breach->leakRate / 0.15f, 0.2f, 1.0f);
        }
        else
        {
            const auto* transform = registry.GetComponent<TransformComponent>(target);
            const auto* damageable = registry.GetComponent<DamageableComponent>(target);
            if (!transform || !damageable)
                return 0.0f;
            targetPosition = transform->position;
            severity = damageable->maxHealth > 0.0f
                ? 1.0f - std::clamp(
                    damageable->health / damageable->maxHealth, 0.0f, 1.0f)
                : 1.0f;
        }

        const float dx = targetPosition.x - npcTransform->position.x;
        const float dy = targetPosition.y - npcTransform->position.y;
        const float dz = targetPosition.z - npcTransform->position.z;
        const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (brain.detectionRange > 0.0f && distance > brain.detectionRange)
            return 0.0f;

        const float distanceScore = brain.detectionRange > 0.0f
            ? 1.0f - std::clamp(distance / brain.detectionRange, 0.0f, 1.0f)
            : 1.0f;

        float roleAffinity = 0.90f;
        switch (member.role)
        {
        case CrewRole::Engineer: roleAffinity = 1.25f; break;
        case CrewRole::Operations: roleAffinity = 1.05f; break;
        case CrewRole::Security: roleAffinity = 0.72f; break;
        case CrewRole::Medic: roleAffinity = 0.62f; break;
        default: break;
        }

        if (member.role == CrewRole::Operations &&
            (registry.HasComponent<GeneratorComponent>(target) ||
                registry.HasComponent<OxygenGeneratorComponent>(target)))
        {
            roleAffinity += 0.15f;
        }

        const float skill = std::clamp(member.repairSkill, 0.25f, 2.0f);
        return std::clamp(
            (severity * 0.65f + distanceScore * 0.35f) * roleAffinity * skill,
            0.0f,
            2.0f);
    }

    // Общий снимок только последнего Update; на каждом кадре обнуляется.
    inline static CrewTaskCoordinatorSnapshot s_snapshot{};
};
