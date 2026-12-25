#pragma once

#include <algorithm>
#include <cmath>

#include "Gameplay/AI/Components/NPCComponents.h"

// Небольшой модуль жизненного цикла индивидуальной огневой позиции.
//
// Он намеренно ничего не знает о зрении, оружии, NavMesh и конечной машине
// состояний. Внешние системы сообщают ему только подтверждённые события:
//   * Tick    — прошёл ещё один кадр;
//   * Refresh — NPC видит цель и уже занял рабочую дистанцию;
//   * Release — принято решение покинуть позицию;
//   * ShouldHoldAfterSightLoss — можно ли переждать короткую потерю контакта.
//
// Благодаря этому NpcCombatSystem больше не меняет таймеры вручную, а
// StateSystem не обязан знать, какие именно поля образуют фиксацию позиции.
class NpcEngagementPosition
{
public:
    // Уменьшает оставшееся время фиксации. Некорректный deltaTime игнорируется:
    // один повреждённый кадр не должен превращать конечный таймер в NaN.
    static void Tick(NpcTacticalComponent* tactical, float deltaTime)
    {
        if (!tactical || !std::isfinite(deltaTime) || deltaTime <= 0.0f)
            return;

        tactical->positionCommitTimer = (std::max)(
            0.0f,
            tactical->positionCommitTimer - deltaTime);
    }

    // Фиксирует собственную позицию NPC при первом входе в огневую стойку.
    // Координата не перезаписывается каждый кадр, иначе «якорь» двигался бы
    // вместе с персонажем и перестал бы обозначать конкретное место в мире.
    // Таймер, напротив, обновляется на каждом подтверждённом видимом кадре:
    // отсчёт начинается именно после последней потери визуального контакта.
    static void Refresh(
        NpcTacticalComponent* tactical,
        const DirectX::XMFLOAT3& currentPosition)
    {
        if (!tactical)
            return;

        if (!tactical->hasEngagementAnchor)
        {
            tactical->engagementAnchor = currentPosition;
            tactical->hasEngagementAnchor = true;
        }

        tactical->positionCommitTimer = (std::max)(
            0.0f,
            tactical->positionCommitDuration);
    }

    // Полностью освобождает старую позицию перед погоней, поиском или Idle.
    // Следующая подходящая огневая стойка после этого получит новый якорь.
    static void Release(NpcTacticalComponent* tactical)
    {
        if (!tactical)
            return;

        tactical->hasEngagementAnchor = false;
        tactical->positionCommitTimer = 0.0f;
    }

    // Возвращает true только для краткой потери зрения на уже занятой позиции.
    // Функция не проверяет targetVisible: вызывающая система уже находится в
    // соответствующей ветке и передаёт сюда только состояние тактической памяти.
    static bool ShouldHoldAfterSightLoss(
        const NpcTacticalComponent* tactical)
    {
        return tactical &&
            tactical->hasEngagementAnchor &&
            tactical->positionCommitTimer > 0.0f;
    }
};
