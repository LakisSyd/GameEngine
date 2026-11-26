#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <vector>

#include "ECSRegistry.h"
#include "Gameplay/AI/NpcBattleTelemetry.h"
#include "Gameplay/AI/NpcCombatDecisionRules.h"
#include "Gameplay/AI/NpcCombatMath.h"
#include "Gameplay/Combat/WeaponSystem.h"
#include "Json/json.hpp"
#include "NPCComponents.h"

// Read-only observer of the real battle tick. The runner samples after
// movement, physics, animation and weapon firing. Damage queued by the weapon
// is observed when the normal damage system consumes it on the next tick.
class NpcBattleDiagnostics
{
public:
    NpcBattleDiagnostics() = default;
    NpcBattleDiagnostics(const NpcBattleDiagnostics&) = delete;
    NpcBattleDiagnostics& operator=(const NpcBattleDiagnostics&) = delete;
    ~NpcBattleDiagnostics() { Detach(); }

    void Start(ECSRegistry& registry, std::size_t eventLimit = 1024)
    {
        if (NpcBattleTelemetry::active && NpcBattleTelemetry::active != &m_sink)
            throw std::logic_error("An NPC battle observer is already active on this thread");

        m_actors.clear();
        m_reservations.clear();
        m_events = Json::array();
        m_frame = 0;
        m_time = 0.0;
        m_droppedEvents = 0;
        m_eventLimit = eventLimit;
        m_sink = {{}, this, &RecordDecision};
        NpcBattleTelemetry::active = &m_sink;
        Scan(registry, 0.0f);
    }

    void Capture(ECSRegistry& registry, float deltaTime)
    {
        if (NpcBattleTelemetry::active != &m_sink || !std::isfinite(deltaTime) || deltaTime <= 0.0f)
            return;
        ++m_frame;
        m_time += deltaTime;
        Scan(registry, deltaTime);
    }

    nlohmann::json Finish()
    {
        Detach();

        Json actors = Json::array();
        Json totals = Metrics{}.ToJson();
        Json factions = Json::object();
        std::uint64_t alive = 0;
        for (const auto& [entity, actor] : m_actors)
        {
            Json metrics = actor.metrics.ToJson();
            // Each metric is additive across NPCs. JSON conversion is deferred
            // to the end, outside the tick and outside the time measurements.
            for (auto& [key, value] : totals.items())
            {
                const auto& contribution = metrics.at(key);
                if (value.is_number_float())
                    value = value.get<double>() + contribution.get<double>();
                else
                    value = value.get<std::uint64_t>() + contribution.get<std::uint64_t>();
            }
            const auto& last = actor.snapshot;
            alive += last.alive;
            Json& faction = factions[FactionName(last.faction)];
            if (faction.is_null())
                faction = {{"actors", 0u}, {"alive", 0u}, {"shots", 0u}};
            faction["actors"] = faction["actors"].get<std::uint64_t>() + 1;
            faction["alive"] = faction["alive"].get<std::uint64_t>() + last.alive;
            faction["shots"] = faction["shots"].get<std::uint64_t>() + actor.metrics.shots;

            actors.push_back({
                {"entity", entity}, {"faction", FactionName(last.faction)},
                {"initial_health", actor.initialHealth}, {"final_health", last.health},
                {"alive", last.alive}, {"final_state", NpcStateName(last.state)},
                {"final_position", Position(last.position)}, {"metrics", std::move(metrics)},
                {"squad", {{"id", last.squadId}, {"role", NpcSquadRoleName(last.role)}, {"buddy", Ref(last.buddy)},
                    {"hint_source", Ref(last.hintSource)},
                    {"hint_position", last.hintSource == INVALID_ENTITY ? Json(nullptr) : Position(last.hintPosition)},
                    {"hint_seconds_remaining", last.hintTime}}},
                {"personal_contact", {{"target", Ref(last.target)}, {"visible", last.visible},
                    {"has_last_known_position", last.hasPersonalMemory}}},
                {"body_damage", BodyDamageJson(last.body)},
                {"body_effects", {{"movement_scale", last.body.MovementScale(last.maxHealth)},
                    {"aim_delay_scale", last.body.AimDelayScale(last.maxHealth)},
                    {"sprint_allowed", last.body.CanSprint(last.maxHealth)},
                    {"needs_protection", last.body.NeedsProtection(last.maxHealth)}}}
            });
        }
        totals["actors"] = actors.size();
        totals["alive"] = alive;

        const auto& counts = m_sink.counts;
        return {
            {"version", 1}, {"frames", m_frame}, {"simulated_seconds", m_time},
            {"metrics", std::move(totals)}, {"actors", std::move(actors)},
            {"factions", std::move(factions)},
            {"performance", {
                {"perception_rays", counts.perceptionRays},
                {"perception_clear_rays", counts.perceptionClearRays},
                {"perception_candidate_checks", counts.perceptionCandidateChecks},
                {"perception_sort_calls", counts.perceptionSortCalls},
                {"detour_movement_queries", counts.detourMovementQueries},
                {"detour_movement_failures", counts.detourMovementFailures},
                {"detour_reachability_queries", counts.detourReachabilityQueries},
                {"detour_reachability_failures", counts.detourReachabilityFailures}
            }},
            {"timing", {
                {"perception_wall_ms", counts.perceptionNanoseconds / 1'000'000.0},
                {"navigation_wall_ms", counts.navigationNanoseconds / 1'000'000.0}
            }},
            {"events", std::move(m_events)}, {"event_limit", m_eventLimit},
            {"dropped_events", m_droppedEvents}
        };
    }

private:
    using Json = nlohmann::json;
    using Point = DirectX::XMFLOAT3;

    struct Metrics
    {
        std::uint64_t deaths = 0;
        std::uint64_t shots = 0;
        std::uint64_t sprintShots = 0;
        std::uint64_t movingFireShots = 0;
        std::uint64_t suppressionShots = 0;
        std::uint64_t shotsWithoutConfirmedContact = 0;
        std::uint64_t contactAcquisitions = 0;
        std::uint64_t contactLosses = 0;
        std::uint64_t contactReacquisitions = 0;
        std::uint64_t targetSwitches = 0;
        std::uint64_t reloadObservations = 0;
        std::uint64_t coverAssignments = 0;
        std::uint64_t coverSwitches = 0;
        std::uint64_t coverABA = 0;
        std::uint64_t coverArrivals = 0;
        std::uint64_t coverAborted = 0;
        std::uint64_t localRepositions = 0;
        std::uint64_t coverNearContactFrames = 0;
        std::uint64_t peekAttempts = 0;
        std::uint64_t rapidPeeks = 0;
        std::uint64_t peeksWithoutShot = 0;
        std::uint64_t stuckEpisodes = 0;
        double damageTaken = 0.0;
        double underFireSeconds = 0.0;
        double movementUnderFireSeconds = 0.0;
        double exposedSeconds = 0.0;
        double runningSeconds = 0.0;
        double contactRecheckSeconds = 0.0;
        double duplicateCoverActorSeconds = 0.0;
        double distanceTravelled = 0.0;

        Json ToJson() const
        {
            return {
                {"deaths", deaths}, {"shots", shots}, {"sprint_shots", sprintShots},
                {"moving_fire_shots", movingFireShots},
                {"suppression_shots", suppressionShots},
                {"shots_without_confirmed_contact", shotsWithoutConfirmedContact},
                {"contact_acquisitions", contactAcquisitions}, {"contact_losses", contactLosses},
                {"contact_reacquisitions", contactReacquisitions}, {"target_switches", targetSwitches},
                {"reload_observations", reloadObservations},
                {"cover_assignments", coverAssignments}, {"cover_switches", coverSwitches},
                {"cover_a_b_a", coverABA}, {"cover_arrivals", coverArrivals},
                {"cover_aborted", coverAborted}, {"local_repositions", localRepositions},
                {"cover_near_contact_frames", coverNearContactFrames}, {"peek_attempts", peekAttempts},
                {"rapid_peeks", rapidPeeks}, {"peeks_without_shot", peeksWithoutShot},
                {"stuck_episodes", stuckEpisodes}, {"damage_taken", damageTaken},
                {"under_fire_seconds", underFireSeconds},
                {"movement_under_fire_seconds", movementUnderFireSeconds},
                {"exposed_seconds", exposedSeconds}, {"running_seconds", runningSeconds},
                {"contact_recheck_seconds", contactRecheckSeconds},
                {"duplicate_cover_actor_seconds", duplicateCoverActorSeconds},
                {"distance_travelled", distanceTravelled}
            };
        }
    };

    struct Cover
    {
        Entity marker;
        Point position;
    };

    struct Snapshot
    {
        FactionId faction = FactionId::Neutral;
        NpcState state = NpcState::Idle;
        Entity target = INVALID_ENTITY;
        int squadId = 0;
        NpcSquadRole role = NpcSquadRole::None;
        Entity buddy = INVALID_ENTITY;
        Entity hintSource = INVALID_ENTITY;
        Point hintPosition{};
        float hintTime = 0.0f;
        bool hasPersonalMemory = false;
        Entity weapon = INVALID_ENTITY;
        unsigned int shots = 0;
        Point position{};
        std::optional<Cover> cover;
        float coverRouteLength = 0.0f;
        std::optional<float> coverContactDistance;
        int coverRoutesRejectedForContact = 0;
        int coverRoutesRejectedForLength = 0;
        float health = 0.0f;
        float maxHealth = 100.0f;
        CharacterBodyDamage body;
        int localRepositions = 0;
        bool alive = false;
        bool visible = false;
        bool rechecking = false;
        bool seesReload = false;
        bool running = false;
        bool movingFireStance = false;
        bool suppressionShot = false;
        bool underFire = false;
        bool exposed = false;
        bool peeking = false;
        bool stuck = false;
    };

    struct Actor
    {
        Snapshot snapshot;
        Metrics metrics;
        float initialHealth = 0.0f;
        Entity lastVisibleTarget = INVALID_ENTITY;
        std::optional<Cover> pendingCover;
        std::optional<Cover> lastReservation;
        std::optional<Cover> previousReservation;
        double reservationAt = 0.0;
        double lastPeekAt = -(std::numeric_limits<double>::infinity)();
        std::uint64_t shotsAtPeekStart = 0;
        std::uint64_t seenFrame = 0;
    };

    struct Reservation
    {
        Actor* actor;
        Cover cover;
        bool shared = false;
    };

    static const char* FactionName(FactionId faction)
    {
        switch (faction)
        {
        case FactionId::Iridian: return "iridian";
        case FactionId::Sirius: return "sirius";
        case FactionId::Trade: return "trade";
        default: return "neutral";
        }
    }

    static Json Position(const Point& p) { return Json::array({p.x, p.y, p.z}); }
    static Json BodyDamageJson(const CharacterBodyDamage& body)
    {
        Json result = Json::object();
        for (std::size_t i = 0; i < CharacterBodyDamage::PartCount; ++i)
            result[CharacterBodyPartName(static_cast<CharacterBodyPart>(i + 1))] = body.damage[i];
        return result;
    }

    static Json Ref(Entity entity) { return entity == INVALID_ENTITY ? Json(nullptr) : Json(entity); }

    // Same ID is exact for authored markers. Proximity also catches separate
    // dynamic samples or two markers effectively occupying the same spot.
    static bool SameCover(const Cover& a, const Cover& b)
    {
        return (a.marker != INVALID_ENTITY && a.marker == b.marker) ||
            (std::abs(a.position.y - b.position.y) <= 1.2f &&
                NpcCombatMath::HorizontalDistanceSquared(a.position, b.position) <= 0.55f * 0.55f);
    }

    // QA samples the actual ghost centers after the physics tick. Count one
    // actor-frame within capsule clearance, including a small sampling margin.
    static std::optional<float> NearCoverContact(ECSRegistry& registry,
        Entity observer, Entity target)
    {
        const auto* a = registry.GetComponent<CharacterController>(observer);
        const auto* b = registry.GetComponent<CharacterController>(target);
        if (!a || !b || !a->ghostObj || !b->ghostObj)
            return std::nullopt;

        const auto& start = a->ghostObj->getWorldTransform().getOrigin();
        const auto& end = b->ghostObj->getWorldTransform().getOrigin();
        const float distance = std::hypot(start.x() - end.x(), start.z() - end.z());
        return std::abs(start.y() - end.y()) < 0.8f &&
            distance <= a->capsuleRadius + b->capsuleRadius + 0.05f
            ? std::optional<float>{distance} : std::nullopt;
    }

    static Snapshot Read(ECSRegistry& registry, Entity entity,
        const NPCCombatComponent& combat, const NpcBrainComponent& brain,
        const TransformComponent& transform, const CharacterVitalsComponent& vitals)
    {
        Snapshot state;
        state.state = brain.state;
        state.health = vitals.health;
        state.maxHealth = vitals.maxHealth;
        state.body = vitals.body;
        state.alive = vitals.health > 0.0f && registry.HasComponent<ActiveComponent>(entity);
        state.position = transform.position;
        state.target = combat.targetEntity;
        state.hasPersonalMemory = combat.hasLastKnownPosition;
        state.visible = combat.targetVisible;
        state.rechecking = combat.IsRecheckingContact();
        state.seesReload = combat.observedReloadTime > 0.0f;
        if (const auto* faction = registry.GetComponent<FactionComponent>(entity))
            state.faction = faction->faction;
        if (const auto* movement = registry.GetComponent<CharacterMovement>(entity))
        {
            state.running = NpcCombatDecisionRules::IsSprinting(*movement);
            state.movingFireStance = NpcCombatDecisionRules::CanUseMovingFire(brain.state, state.visible, *movement);
        }
        if (const auto* tactical = registry.GetComponent<NpcTacticalComponent>(entity))
        {
            // Keep an ally's report separate from first-hand perception in
            // the replay, just as the game does when deciding whether to fire.
            state.squadId = tactical->squadId;
            state.role = tactical->role;
            state.buddy = tactical->squadBuddy;
            state.suppressionShot = tactical->lastShotWasSuppression;
            state.hintSource = tactical->squadHintSource;
            state.hintPosition = tactical->squadHintPosition;
            state.hintTime = tactical->squadHintTime;
            if (tactical->dynamicCoverActive || tactical->reservedCover != INVALID_ENTITY)
                state.cover = Cover{tactical->reservedCover, tactical->coverPosition};
            state.localRepositions = tactical->localRepositions;
            state.coverRouteLength = tactical->lastCoverRouteLength;
            state.coverRoutesRejectedForContact = tactical->coverRejectedContactRoute;
            state.coverRoutesRejectedForLength = tactical->coverRejectedLongRoute;
            state.underFire = tactical->underFireTime > 0.0f;
            state.exposed = tactical->exposed;
            state.peeking = tactical->movingToPeek || tactical->isPeeking || tactical->exposed;
            state.stuck = tactical->noProgressTime >= 1.0f;
            if (state.alive && state.visible && tactical->travellingToAssignedCover &&
                brain.state == NpcState::TakingCover)
                state.coverContactDistance = NearCoverContact(registry, entity, state.target);
        }
        state.stuck |= brain.state == NpcState::Blocked || brain.stuckTimer >= 1.0f;
        state.weapon = WeaponSystem::GetEquippedWeaponEntity(registry, entity);
        if (const auto* weapon = registry.GetComponent<WeaponComponent>(state.weapon))
            state.shots = weapon->shotsFired;
        return state;
    }

    void Scan(ECSRegistry& registry, float dt)
    {
        m_reservations.clear();
        registry.ForEach<NPCCombatComponent, NpcBrainComponent>(
            [&](Entity entity, NPCCombatComponent& combat, NpcBrainComponent& brain)
        {
            const auto* transform = registry.GetComponent<TransformComponent>(entity);
            const auto* vitals = registry.GetComponent<CharacterVitalsComponent>(entity);
            if (!transform || !vitals)
                return;
            const Snapshot current = Read(registry, entity, combat, brain, *transform, *vitals);
            auto [entry, inserted] = m_actors.try_emplace(entity);
            auto& actor = entry->second;
            actor.seenFrame = m_frame;
            if (inserted)
            {
                actor.initialHealth = current.health;
                actor.lastVisibleTarget = current.visible ? current.target : INVALID_ENTITY;
                actor.lastReservation = current.cover;
            }
            else
            {
                Observe(entity, actor, current, combat, brain, dt);
            }
            actor.snapshot = current;
            if (current.alive && current.cover)
                m_reservations.push_back({&actor, *current.cover});
        });

        for (auto& [entity, actor] : m_actors)
        {
            if (actor.seenFrame != m_frame && actor.snapshot.alive)
            {
                actor.snapshot.alive = false;
                SampleEvent(entity, "removed", {{"health", actor.snapshot.health}});
            }
        }

        // Count occupied time once per active NPC even if three agents share
        // a position. The baseline metric intentionally ignores team identity.
        for (std::size_t i = 0; i < m_reservations.size(); ++i)
            for (std::size_t j = i + 1; j < m_reservations.size(); ++j)
                if (SameCover(m_reservations[i].cover, m_reservations[j].cover))
                    m_reservations[i].shared = m_reservations[j].shared = true;
        for (auto& reservation : m_reservations)
            if (reservation.shared)
                reservation.actor->metrics.duplicateCoverActorSeconds += dt;
    }

    void Observe(Entity entity, Actor& actor, const Snapshot& current,
        const NPCCombatComponent& combat, const NpcBrainComponent& brain, float dt)
    {
        const auto& before = actor.snapshot;
        auto& m = actor.metrics;
        const float damage = (std::max)(0.0f, before.health - current.health);
        m.damageTaken += damage;
        m.deaths += before.health > 0.0f && current.health <= 0.0f;

        if (current.alive)
        {
            const float distance = std::sqrt(
                NpcCombatMath::HorizontalDistanceSquared(before.position, current.position));
            if (std::isfinite(distance))
            {
                m.distanceTravelled += distance;
                if (current.underFire && distance > 0.001f)
                    m.movementUnderFireSeconds += dt;
            }
            m.underFireSeconds += current.underFire ? dt : 0.0f;
            m.exposedSeconds += current.exposed ? dt : 0.0f;
            m.runningSeconds += current.running ? dt : 0.0f;
            m.contactRecheckSeconds += current.rechecking ? dt : 0.0f;
        }

        // A weapon swap may reset its cumulative counter. Only compare
        // consecutive observations of the same equipped weapon.
        if (current.weapon != INVALID_ENTITY && before.weapon == current.weapon &&
            current.shots > before.shots)
        {
            const auto fired = current.shots - before.shots;
            m.shots += fired;
            m.sprintShots += current.running ? fired : 0;
            m.movingFireShots += current.movingFireStance ? fired : 0;
            m.suppressionShots += current.suppressionShot ? fired : 0;
            m.shotsWithoutConfirmedContact += current.visible || current.suppressionShot ? 0 : fired;
        }

        if (before.state != current.state)
        {
            SampleEvent(entity, "state_changed", {
                {"from", NpcStateName(before.state)}, {"to", NpcStateName(current.state)},
                {"reason", brain.status}
            });
        }
        if (before.target != current.target && before.target != INVALID_ENTITY &&
            current.target != INVALID_ENTITY)
            ++m.targetSwitches;
        if (before.visible != current.visible || before.target != current.target)
        {
            m.contactLosses += before.visible && (!current.visible || before.target != current.target);
            if (current.visible)
            {
                if (actor.lastVisibleTarget == current.target)
                    ++m.contactReacquisitions;
                else
                    ++m.contactAcquisitions;
                actor.lastVisibleTarget = current.target;
            }
            SampleEvent(entity, "contact_changed", {
                {"target", Ref(current.target)}, {"visible", current.visible},
                {"rechecking", current.rechecking},
                {"last_known_position", combat.hasLastKnownPosition ? Position(combat.lastKnownPosition) : Json(nullptr)}
            });
        }
        if (current.seesReload && (!before.seesReload || before.target != current.target))
        {
            ++m.reloadObservations;
            SampleEvent(entity, "reload_observed", {{"target", Ref(current.target)}});
        }
        if (current.stuck && !before.stuck)
        {
            ++m.stuckEpisodes;
            SampleEvent(entity, "blocked", {{"reason", brain.blockedReason}});
        }
        if (damage > 0.0f)
            SampleEvent(entity, "damage", {{"amount", damage}, {"health", current.health},
                {"body_damage", BodyDamageJson(current.body)}});
        if (current.localRepositions > before.localRepositions)
        {
            m.localRepositions += current.localRepositions - before.localRepositions;
            SampleEvent(entity, "local_cover_reposition", {
                {"position", Position(current.position)},
                {"destination", current.cover ? Position(current.cover->position) : Json(nullptr)}
            });
        }
        ObserveCover(entity, actor, current);
        ObservePeek(entity, actor, current);
    }

    void ObserveCover(Entity entity, Actor& actor, const Snapshot& current)
    {
        const auto& before = actor.snapshot;
        auto& m = actor.metrics;
        if (current.coverContactDistance)
        {
            ++m.coverNearContactFrames;
            if (!before.coverContactDistance)
                SampleEvent(entity, "cover_route_near_contact", {
                    {"target", Ref(current.target)}, {"distance", *current.coverContactDistance}
                });
        }
        if (actor.pendingCover)
        {
            if (!current.alive || !current.cover || !SameCover(*actor.pendingCover, *current.cover))
            {
                ++m.coverAborted;
                SampleEvent(entity, "cover_route_outcome", {{"outcome", "aborted"}});
                actor.pendingCover.reset();
            }
            else if (current.state == NpcState::InCover)
            {
                ++m.coverArrivals;
                SampleEvent(entity, "cover_route_outcome", {{"outcome", "arrived"}});
                actor.pendingCover.reset();
            }
        }
        if (!current.alive || !current.cover ||
            (before.cover && SameCover(*before.cover, *current.cover)))
            return;

        ++m.coverAssignments;
        if (actor.lastReservation && !SameCover(*actor.lastReservation, *current.cover))
        {
            ++m.coverSwitches;
            // An A -> B -> A return within eight seconds is a review signal.
            // Losing cover or a new threat can legitimately explain a return.
            if (actor.previousReservation && SameCover(*actor.previousReservation, *current.cover) &&
                m_time - actor.reservationAt <= 8.0)
                ++m.coverABA;
            actor.previousReservation = actor.lastReservation;
        }
        actor.lastReservation = current.cover;
        actor.reservationAt = m_time;
        actor.pendingCover = current.cover;
        SampleEvent(entity, "cover_assigned", {
            {"marker", Ref(current.cover->marker)}, {"position", Position(current.cover->position)},
            {"route_length", current.coverRouteLength},
            {"routes_rejected_for_contact", current.coverRoutesRejectedForContact},
            {"routes_rejected_for_length", current.coverRoutesRejectedForLength}
        });
    }

    void ObservePeek(Entity entity, Actor& actor, const Snapshot& current)
    {
        if (current.alive && current.peeking && !actor.snapshot.peeking)
        {
            ++actor.metrics.peekAttempts;
            actor.metrics.rapidPeeks += m_time - actor.lastPeekAt <= 1.0;
            actor.lastPeekAt = m_time;
            actor.shotsAtPeekStart = actor.metrics.shots;
            SampleEvent(entity, "peek_started", {{"exposed", current.exposed}});
        }
        if (actor.snapshot.alive && actor.snapshot.peeking && (!current.peeking || !current.alive))
        {
            const auto shots = actor.metrics.shots - actor.shotsAtPeekStart;
            actor.metrics.peeksWithoutShot += shots == 0;
            SampleEvent(entity, "peek_outcome", {{"shots", shots}, {"alive", current.alive}});
        }
    }

    void SampleEvent(Entity entity, const char* kind, Json event)
    {
        if (!CanAppendEvent())
            return;
        AppendEvent(entity, kind, std::move(event), m_frame, m_time);
    }

    bool CanAppendEvent()
    {
        if (m_events.size() < m_eventLimit)
            return true;
        ++m_droppedEvents;
        return false;
    }

    void AppendEvent(Entity entity, const char* kind, Json event, std::uint64_t frame, double time)
    {
        event["kind"] = kind;
        event["npc"] = entity;
        event["frame"] = frame;
        event["time_seconds"] = time;
        m_events.push_back(std::move(event));
    }

    static void RecordDecision(void* context, const NpcBattleTelemetry::Decision& decision)
    {
        auto& observer = *static_cast<NpcBattleDiagnostics*>(context);
        if (!observer.CanAppendEvent())
            return;
        Json options = Json::array();
        for (const auto& option : decision.options)
        {
            options.push_back({
                {"action", option.action}, {"available", option.available},
                {"score", option.score ? Json(*option.score) : Json(nullptr)}
            });
        }
        observer.AppendEvent(decision.npc, "decision", {
            {"state", NpcStateName(decision.state)}, {"decision", decision.decision},
            {"chosen", decision.chosen}, {"reason", decision.reason},
            {"expected", decision.expected}, {"outcome", decision.currentOutcome},
            {"score_kind", decision.scoreKind}, {"options", std::move(options)}
        }, observer.m_frame + 1, observer.m_time);
    }

    void Detach()
    {
        if (NpcBattleTelemetry::active == &m_sink)
            NpcBattleTelemetry::active = nullptr;
    }

    std::map<Entity, Actor> m_actors;
    std::vector<Reservation> m_reservations;
    NpcBattleTelemetry::Sink m_sink{};
    Json m_events = Json::array();
    std::uint64_t m_frame = 0;
    double m_time = 0.0;
    std::size_t m_eventLimit = 0;
    std::uint64_t m_droppedEvents = 0;
};
