#pragma once

#include "ECSRegistry.h"
#include "Gameplay/AI/Decisions/NpcUtilitySystem.h"
#include "Gameplay/AI/Crew/CrewTaskCoordinator.h"
#include "Gameplay/AI/Decisions/NpcCombatModuleSystem.h"
#include "Gameplay/AI/Combat/NpcCombatSystem.h"
#include "Gameplay/AI/Squad/NpcSquadCombatSystem.h"
#include "Gameplay/AI/Cover/NpcCoverSystem.h"
#include "Gameplay/AI/Debug/NpcCombatDebugCommandSystem.h"
#include "Gameplay/AI/Navigation/StateSystem.h"
#include "Gameplay/Player/CharacterFacingSystem.h"
#include "Gameplay/Combat/NpcRangedCombatSystem.h"
#include "Animation/AnimationProfile.h"

// Одна точка чтения боевого кадра NPC. Здесь лежит ПОРЯДОК решений, а не
// математика лучей, NavMesh или Bullet: соответствующие системы можно открыть
// только тогда, когда нужно изучить конкретный расчёт. Порядок вызовов ниже
// является частью поведения и не должен меняться при обычной уборке кода.
//
// Кадр разделён на две части, поскольку поза и физика обновляются между ними:
//   UpdateBeforeController -> player facing -> Bullet controller -> animation
//   -> player weapon -> FireAfterPose -> damage queue on the next update.
// Общие таймеры оружия обновляет ApplicationClass перед первой частью.
class NpcLogicFlow
{
public:
    // Решение и приказ на движение в текущем Play-кадре. Ни одна из первых
    // шести систем не двигает капсулу: они записывают память, роль и приказ.
    static void UpdateBeforeController(
        ECSRegistry& registry, float deltaTime, double timeSeconds,
        NpcUtilitySystem& utility, JobSystem& jobs, btDynamicsWorld* world,
        PhysicsDebugRenderer* debugRenderer,
        const PhysicsDebugSettings& debugSettings)
    {
        // 1. Индивидуальные потребности: ремонт, бой и ручная команда
        // сравниваются до выбора отрядной роли. Utility не отменяет активную
        // команду Combat Lab, но обновляет оценки для инспектора.
        AnimationProfile::Measure(AnimationProfile::npcUtilityNs, [&] {
            utility.Update(registry, deltaTime);
        });

        // 2. Задачи экипажа получают владельцев до StateSystem, иначе
        // несколько NPC побежали бы к одной пробоине в одном кадре.
        AnimationProfile::Measure(AnimationProfile::npcCrewNs, [&] {
            CrewTaskCoordinator::Update(registry, timeSeconds);
        });

        // 3. Отключение модуля убирает его старые runtime-флаги до нового
        // восприятия: выключенный Peek не оставляет NPC открытым у стены.
        NpcCombatModuleSystem::Update(registry, deltaTime);

        // 4. Личное зрение выбирает врага и записывает lastKnownPosition.
        // Скрытый Transform цели не используется как знание NPC; пули нет.
        AnimationProfile::Measure(AnimationProfile::npcPerceptionNs, [&] {
            NpcCombatSystem::Update(registry, deltaTime, world,
                debugRenderer, debugSettings);
        });

        // 5. Отряд читает уже подтверждённое наблюдение. Здесь назначаются
        // подавляющий/флангер, передаётся контакт и снимается снимок позиции
        // напарника. Следующий выбор укрытия увидит роль в этом же кадре.
        AnimationProfile::Measure(AnimationProfile::npcSquadNs, [&] {
            NpcSquadCombatSystem::Update(registry, deltaTime);
        });

        // 6. Укрытие выбирает защищённую coverPosition и доступную
        // peekPosition, либо сохраняет текущую точку. Короткий сдвиг пары,
        // проверка общего прострела и запасной совместный огонь живут здесь.
        AnimationProfile::Measure(AnimationProfile::npcCoverNs, [&] {
            NpcCoverSystem::Update(registry, deltaTime, world);
        });

        // 7. Combat Lab может заменить автоматическое РЕШЕНИЕ, но выполняет
        // приказ штатным путём через StateSystem и Bullet controller.
        NpcCombatDebugCommandSystem::ProcessPending(registry, world, timeSeconds);

        // 8. StateSystem превращает выбранное действие в маршрут и вектор
        // CharacterMovement. Facing ориентирует корпус по этому вектору либо
        // по подтверждённому контакту. Общий Facing также обрабатывает игрока;
        // его поворот камерой ApplicationClass при необходимости уточнит ниже.
        AnimationProfile::Measure(AnimationProfile::npcStateNs, [&] {
            StateSystem::Update(registry, deltaTime, jobs);
            CharacterFacingSystem::Update(registry, deltaTime);
        });

        // 9. Ручной короткий уклон меняет только итоговое намерение движения.
        // Физическое перемещение после этого по-прежнему делает controller.
        NpcCombatDebugCommandSystem::ApplyMovementOverrides(registry, deltaTime);
    }

    // Выстрел после обновления капсулы, анимации, кисти и оружия. Именно здесь
    // проверяются дуло, патроны, прицеливание, союзник на луче и Bullet-hit.
    // Результат записывается в общую очередь DamageSystem, которую исполняет
    // следующий игровой шаг. Вызов обязан оставаться после WeaponSystem::Update.
    static void FireAfterPose(
        ECSRegistry& registry, btDynamicsWorld* world,
        DamageSystem& damageSystem, ID3D11Device* device, JobSystem& jobs,
        PhysicsDebugRenderer* debugRenderer,
        const PhysicsDebugSettings& debugSettings)
    {
        NpcRangedCombatSystem::Update(registry, world, damageSystem, device,
            jobs, debugRenderer, debugSettings);
    }
};
