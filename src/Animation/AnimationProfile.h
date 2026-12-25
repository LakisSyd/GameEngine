#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <initializer_list>

// Battle QA counters. Disabled in normal Play; workers publish one sample per
// character instead of contending on an atomic counter for every bone.
struct AnimationProfile
{
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    inline static std::atomic<bool> enabled{false};
    inline static std::atomic<uint64_t> animationWallNs{0};
    inline static std::atomic<uint64_t> weaponIkWallNs{0};
    inline static std::atomic<uint64_t> punchIkWallNs{0};
    inline static std::atomic<uint64_t> attachmentWallNs{0};
    inline static std::atomic<uint64_t> npcBatchWallNs{0};
    inline static std::atomic<uint64_t> modelTotalCpuNs{0};
    inline static std::atomic<uint64_t> hierarchyCpuNs{0};
    inline static std::atomic<uint64_t> channelLookupCpuNs{0};
    inline static std::atomic<uint64_t> interpolationCpuNs{0};
    inline static std::atomic<uint64_t> fistCpuNs{0};
    inline static std::atomic<uint64_t> poseKeysCpuNs{0};
    inline static std::atomic<uint64_t> modelIkCpuNs{0};
    inline static std::atomic<uint64_t> npcUtilityNs{0};
    inline static std::atomic<uint64_t> npcCrewNs{0};
    inline static std::atomic<uint64_t> npcPerceptionNs{0};
    inline static std::atomic<uint64_t> npcSquadNs{0};
    inline static std::atomic<uint64_t> npcCoverNs{0};
    inline static std::atomic<uint64_t> npcStateNs{0};
    inline static std::atomic<uint64_t> stateSpawnNs{0};
    inline static std::atomic<uint64_t> stateRoomNs{0};
    inline static std::atomic<uint64_t> stateUpdateNpcNs{0};
    inline static std::atomic<uint64_t> navBuildNs{0};
    inline static std::atomic<uint64_t> navFingerprintNs{0};

    struct Sample
    {
        uint64_t channelLookupNs = 0;
        uint64_t interpolationNs = 0;
        uint64_t fistNs = 0;
        uint64_t poseKeysNs = 0;
    };

    static uint64_t Elapsed(TimePoint start)
    {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                Clock::now() - start).count());
    }

    static void Add(std::atomic<uint64_t>& counter, uint64_t value)
    {
        counter.fetch_add(value, std::memory_order_relaxed);
    }

    template <class Action>
    static void Measure(std::atomic<uint64_t>& counter, Action&& action)
    {
        if (!enabled.load(std::memory_order_relaxed))
        {
            action();
            return;
        }
        const auto start = Clock::now();
        action();
        Add(counter, Elapsed(start));
    }

    struct Scope
    {
        explicit Scope(std::atomic<uint64_t>& destination)
            : counter(destination), active(enabled.load(std::memory_order_relaxed)),
              start(active ? Clock::now() : TimePoint{}) {}
        ~Scope() { if (active) Add(counter, Elapsed(start)); }
        std::atomic<uint64_t>& counter;
        bool active;
        TimePoint start;
    };

    static void Reset()
    {
        enabled.store(false, std::memory_order_relaxed);
        for (auto* counter : {&animationWallNs, &weaponIkWallNs,
                &punchIkWallNs, &attachmentWallNs, &npcBatchWallNs,
                &modelTotalCpuNs, &hierarchyCpuNs, &channelLookupCpuNs,
                &interpolationCpuNs, &fistCpuNs, &poseKeysCpuNs,
                &modelIkCpuNs, &npcUtilityNs, &npcCrewNs,
                &npcPerceptionNs, &npcSquadNs, &npcCoverNs, &npcStateNs,
                &stateSpawnNs, &stateRoomNs, &stateUpdateNpcNs,
                &navBuildNs, &navFingerprintNs})
            counter->store(0, std::memory_order_relaxed);
        enabled.store(true, std::memory_order_relaxed);
    }
};
