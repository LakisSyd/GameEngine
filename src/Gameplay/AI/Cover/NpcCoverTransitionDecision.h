#pragma once

#include <cmath>
#include <limits>

// A route taken under fire needs a bounded length from the outset. Waiting
// until the second injury to impose the limit cancels an already committed
// distant cover route and starts the same search again.
inline float NpcCoverRouteLengthLimit(bool underFire, float health, float maxHealth)
{
    const bool badlyWounded = maxHealth > 0.0f &&
        health <= maxHealth * 0.35f;
    return underFire || badlyWounded
        ? 8.0f : (std::numeric_limits<float>::infinity)();
}

// Результат чистого решения о переходе между двумя укрытиями.
// Структура не содержит Entity и не обращается к ECS, поэтому правило можно
// проверять контрактными тестами без запуска сцены и физического мира.
struct NpcCoverTransitionResult
{
    // true означает, что альтернативная позиция оправдывает отказ от текущей.
    bool shouldSwitch = false;

    // Итоговая цена альтернативы после добавления риска открытой перебежки.
    float adjustedCandidateScore = 0.0f;

    // Короткое объяснение сохраняется в тактический статус и помогает понять,
    // почему NPC остался за стеной либо действительно начал переход.
    const char* reason = "Альтернатива ещё не оценена";
};

// Чистый модуль сравнения текущего укрытия с найденной альтернативой.
//
// Меньший score считается лучшим. NpcCoverQuery отвечает только за геометрию
// и базовую оценку позиции, а этот модуль добавляет цену самого ПЕРЕХОДА:
// под входящим огнём длинная перебежка значительно опаснее, чем в тишине.
class NpcCoverTransitionDecision
{
public:
    // Shared by candidate ranking and by the final decision to leave cover.
    // Distance squared comes from the evaluated route. Final comparison
    // receives the base score, so risk is added
    // once even when it was used to rank candidates during the search.
    static float TravelRisk(float travelDistanceSquared, bool underFire)
    {
        return travelDistanceSquared * (underFire ? 2.0f : 0.20f);
    }

    static NpcCoverTransitionResult Evaluate(
        float currentScore,
        float candidateScore,
        float travelDistanceSquared,
        bool underFire,
        bool currentCoverStillValid)
    {
        NpcCoverTransitionResult result{};

        // Неопределённые числа нельзя пропускать в сравнение: NaN сделал бы
        // результат зависимым от порядка условий и породил случайные перебежки.
        if (!std::isfinite(candidateScore) ||
            !std::isfinite(travelDistanceSquared) ||
            travelDistanceSquared < 0.0f)
        {
            result.reason = "Альтернатива отклонена: некорректная оценка";
            return result;
        }

        // Если старая позиция физически больше не защищает, сравнивать удобство
        // бессмысленно: любая подтверждённая защищённая альтернатива полезнее.
        if (!currentCoverStillValid || !std::isfinite(currentScore))
        {
            result.shouldSwitch = true;
            result.adjustedCandidateScore = candidateScore;
            result.reason = "Текущее укрытие потеряло защиту";
            return result;
        }

        // Базовый score уже содержит длину пути. Здесь добавляется только
        // дополнительный риск оказаться на открытом участке под огнём.
        result.adjustedCandidateScore =
            candidateScore + TravelRisk(travelDistanceSquared, underFire);

        // Гистерезис не позволяет менять хорошее A на почти такое же B из-за
        // малой погрешности raycast или NavMesh. Под огнём требуем существенно
        // большего выигрыша, потому что сам переход является опасным действием.
        const float requiredImprovement = underFire ? 10.0f : 3.0f;
        result.shouldSwitch =
            result.adjustedCandidateScore + requiredImprovement < currentScore;
        result.reason = result.shouldSwitch
            ? "Альтернатива заметно лучше с учётом риска перебежки"
            : underFire
                ? "Текущее укрытие безопаснее перебежки под огнём"
                : "Альтернатива недостаточно лучше текущего укрытия";
        return result;
    }
};
