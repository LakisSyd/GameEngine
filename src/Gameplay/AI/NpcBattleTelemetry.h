#pragma once

#include <chrono>
#include <cstdint>
#include <initializer_list>
#include <optional>

#include "ECSTypes.h"

enum class NpcState;

// The battle runner registers a sink on the simulation thread for one run.
// Without a sink, ordinary play allocates no logs and never reads a clock.
class NpcBattleTelemetry
{
public:
    struct Option
    {
        const char* action;
        bool available;
        std::optional<float> score = std::nullopt;
    };

    struct Decision
    {
        Entity npc;
        NpcState state;
        const char* decision;
        const char* chosen;
        const char* reason;
        const char* expected;
        const char* currentOutcome;
        const char* scoreKind;
        std::initializer_list<Option> options;
    };

    struct Counters
    {
        std::uint64_t perceptionRays = 0;
        std::uint64_t perceptionClearRays = 0;
        std::uint64_t perceptionCandidateChecks = 0;
        std::uint64_t perceptionSortCalls = 0;
        std::uint64_t detourMovementQueries = 0;
        std::uint64_t detourMovementFailures = 0;
        std::uint64_t detourReachabilityQueries = 0;
        std::uint64_t detourReachabilityFailures = 0;
        std::uint64_t perceptionNanoseconds = 0;
        std::uint64_t navigationNanoseconds = 0;
    };

    using DecisionSink = void (*)(void* context, const Decision&);

    struct Sink
    {
        Counters counts;
        void* context;
        DecisionSink decision;
    };

    // All observed systems execute their gameplay queries on the game thread.
    // A worker must never access this sink or game objects through telemetry.
    inline static thread_local Sink* active = nullptr;

    enum class TimedSection { Perception, Navigation };
    class Scope
    {
    public:
        explicit Scope(TimedSection section)
            : m_counts(active ? &active->counts : nullptr), m_section(section)
        {
            if (m_counts)
                m_start = Clock::now();
        }

        ~Scope()
        {
            if (!m_counts)
                return;
            auto& total = m_section == TimedSection::Perception
                ? m_counts->perceptionNanoseconds : m_counts->navigationNanoseconds;
            total += std::chrono::duration_cast<std::chrono::nanoseconds>(
                Clock::now() - m_start).count();
        }

        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;

    private:
        using Clock = std::chrono::steady_clock;
        Counters* m_counts;
        TimedSection m_section;
        Clock::time_point m_start{};
    };

    static void PerceptionCandidate()
    {
        if (active)
            ++active->counts.perceptionCandidateChecks;
    }

    static void PerceptionSort()
    {
        if (active)
            ++active->counts.perceptionSortCalls;
    }

    static void PerceptionRay(bool clear)
    {
        if (!active)
            return;
        ++active->counts.perceptionRays;
        active->counts.perceptionClearRays += clear;
    }

    static void PathQuery(bool reachability, bool succeeded)
    {
        if (!active)
            return;
        auto& counts = active->counts;
        if (reachability)
        {
            ++counts.detourReachabilityQueries;
            counts.detourReachabilityFailures += !succeeded;
        }
        else
        {
            ++counts.detourMovementQueries;
            counts.detourMovementFailures += !succeeded;
        }
    }

    static void RecordDecision(const Decision& decision)
    {
        if (active)
            active->decision(active->context, decision);
    }
};
