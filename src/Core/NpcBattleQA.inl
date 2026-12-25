#include <fstream>
#include <thread>
#include <psapi.h>
#include <Json/json.hpp>
#include "Animation/AnimationProfile.h"
#include "Gameplay/AI/Decisions/NpcCommandSystem.h"

#pragma comment(lib, "Psapi.lib")

namespace
{
    std::uint64_t ProcessCpu100ns()
    {
        FILETIME creation{}, exit{}, kernel{}, user{};
        if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user))
            return 0;
        const auto toTicks = [](FILETIME time) {
            return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) |
                time.dwLowDateTime;
        };
        return toTicks(kernel) + toTicks(user);
    }

    struct BattleActor
    {
        Entity entity;
        FactionId faction;
    };

    DirectX::XMFLOAT3 BattleSpawnPosition(bool iridian, unsigned int index, bool occluded)
    {
        const float side = iridian ? 1.0f : -1.0f;
        const auto column = static_cast<int>(index % 10u);
        const float lane = static_cast<float>((column + 1) / 2) *
            (column % 2 == 0 ? 1.0f : -1.0f);
        const float row = static_cast<float>(index / 10u);
        // Arena fixture grids use clear lanes in the south bay, and opposing
        // approaches to the center divider for the first occluded actors.
        if (!occluded)
            return { -side * (4.0f + row * 1.9f), 3.05f, -15.0f + lane * 1.45f };
        return { lane * 1.4f, 3.05f, side * (3.8f + row * 1.45f) };
    }
}

bool ApplicationClass::PrepareBattleQa()
{
    const auto& options = *m_battleOptions;
    auto* device = m_direct3D->GetDevice();
    auto* context = m_direct3D->GetDeviceContext();
    NpcNavMeshSystem::SetBattleClock(0.0);
    if (!m_sceneManager.LoadScene(options.scene, device, context))
    {
        std::fprintf(stderr, "NPC battle: failed to load scene %s\n", options.scene.c_str());
        return false;
    }

    auto& registry = m_sceneManager.GetECSRegistry();
    const bool authored = options.layout == "authored";
    std::unordered_set<Entity> oldActors;
    DirectX::XMFLOAT3 playerStart{};
    bool hasPlayerStart = false;
    FactionId playerFaction = FactionId::Trade;
    registry.ForEach<PlayerGameTag>([&](Entity entity, const PlayerGameTag&) {
        oldActors.insert(entity);
        if (const auto* transform = registry.GetComponent<TransformComponent>(entity))
        {
            playerStart = transform->position;
            hasPlayerStart = true;
        }
        if (const auto* faction = registry.GetComponent<FactionComponent>(entity))
            playerFaction = faction->faction;
    });
    if (!authored)
        registry.ForEach<NPCComponent>([&](Entity entity, const NPCComponent&) {
            oldActors.insert(entity);
        });

    // The bundled baseline contains a dead player and invulnerable demo
    // duelists. The batch world owns its actors and weapon attachments.
    // Sort IDs before removal so Bullet observes the same teardown order.
    auto remove = oldActors;
    registry.ForEach<WeaponOwnerComponent>([&](Entity entity, const WeaponOwnerComponent& owner) {
        if (oldActors.contains(owner.owner))
            remove.insert(entity);
    });
    registry.ForEach<FirstPersonViewComponent>([&](Entity entity, const FirstPersonViewComponent& view) {
        if (oldActors.contains(view.owner))
            remove.insert(entity);
    });
    std::vector<Entity> removeInOrder(remove.begin(), remove.end());
    std::sort(removeInOrder.begin(), removeInOrder.end());
    for (const Entity entity : removeInOrder)
        m_sceneManager.RemoveObject(entity);

    Entity playerTarget = INVALID_ENTITY;
    if (options.playerTarget)
    {
        if (!hasPlayerStart)
        {
            std::fputs("NPC battle: player fixture has no starting position.\n", stderr);
            return false;
        }
        std::string status;
        playerTarget = m_sceneManager.SpawnArenaCharacter(
            SceneManager::ArenaCharacter::Player, device, context, status, &playerStart);
        if (playerTarget == INVALID_ENTITY)
        {
            std::fprintf(stderr, "NPC battle: player spawn failed: %s\n", status.c_str());
            return false;
        }
        // A persistent target lets us observe the whole tactical route.
        // This only affects Battle QA; editor spawns retain normal health.
        registry.AddComponent<InvulnerableComponent>(playerTarget, {});
        if (auto* faction = registry.GetComponent<FactionComponent>(playerTarget))
            faction->faction = playerFaction;
    }

    std::vector<BattleActor> actors;
    if (authored)
    {
        registry.ForEach<NPCCombatComponent, FactionComponent>(
            [&](Entity entity, const NPCCombatComponent&, const FactionComponent& faction) {
                if (registry.HasComponent<ActiveComponent>(entity) &&
                    registry.HasComponent<NpcBrainComponent>(entity))
                    actors.push_back({entity, faction.faction});
            });
        std::sort(actors.begin(), actors.end(), [](const auto& a, const auto& b) {
            return a.entity < b.entity;
        });
    }
    else
    {
        using Kind = SceneManager::ArenaCharacter;
        const bool occluded = options.layout == "occluded";
        const auto spawn = [&](FactionId faction, Kind kind, unsigned int count) {
            const bool iridian = faction == FactionId::Iridian;
            for (unsigned int i = 0; i < count; ++i)
            {
                auto position = BattleSpawnPosition(iridian, i, occluded);
                std::string status;
                const Entity entity = m_sceneManager.SpawnArenaCharacter(kind, device, context, status, &position);
                if (entity == INVALID_ENTITY)
                {
                    std::fprintf(stderr, "NPC battle: %s\n", status.c_str());
                    return false;
                }
                auto* transform = registry.GetComponent<TransformComponent>(entity);
                transform->rotation.y = occluded
                    ? (iridian ? 0.0f : DirectX::XM_PI)
                    : (iridian ? -DirectX::XM_PIDIV2 : DirectX::XM_PIDIV2);
                actors.push_back({entity, faction});
            }
            return true;
        };
        if (!spawn(FactionId::Iridian, Kind::Iridian, options.iridian) ||
            !spawn(FactionId::Sirius, Kind::Sirius, options.sirius))
            return false;
    }

    const auto countFaction = [&](FactionId faction) {
        return std::count_if(actors.begin(), actors.end(), [faction](const BattleActor& actor) {
            return actor.faction == faction;
        });
    };
    const auto iridian = countFaction(FactionId::Iridian);
    const auto sirius = countFaction(FactionId::Sirius);
    if (iridian == 0 || (!options.playerTarget && sirius == 0) ||
        iridian > 50 || sirius > 50 || actors.size() > 100)
    {
        std::fputs("NPC battle: fixture NPC roster does not match the selected target mode.\n", stderr);
        return false;
    }

    std::vector<Entity> iridianActors;
    std::vector<Entity> siriusActors;
    for (const auto& actor : actors)
    {
        if (actor.faction == FactionId::Iridian)
            iridianActors.push_back(actor.entity);
        else if (actor.faction == FactionId::Sirius)
            siriusActors.push_back(actor.entity);
    }
    if (!LoadBattleQaScript(iridianActors, siriusActors,
            playerTarget == INVALID_ENTITY ? std::vector<Entity>{}
                : std::vector<Entity>{playerTarget}))
        return false;

    const bool useContact = options.knowledge == "contact";
    for (const auto& actor : actors)
    {
        auto* brain = registry.GetComponent<NpcBrainComponent>(actor.entity);
        auto* combat = registry.GetComponent<NPCCombatComponent>(actor.entity);
        auto* vital = registry.GetComponent<CharacterVitalsComponent>(actor.entity);
        const auto* self = registry.GetComponent<TransformComponent>(actor.entity);
        auto* weapon = registry.GetComponent<WeaponComponent>(
            WeaponSystem::GetEquippedWeaponEntity(registry, actor.entity));
        if (!brain || !combat || !vital || vital->health <= 0.0f || !self || !weapon ||
            !registry.HasComponent<CharacterController>(actor.entity))
        {
            std::fprintf(stderr, "NPC battle: actor %u lacks controller, health or weapon.\n", actor.entity);
            return false;
        }
        registry.RemoveComponent<InvulnerableComponent>(actor.entity);
        brain->randomState = options.seed ^ (actor.entity * 747796405u + 2891336453u);
        combat->ForgetTarget();
        if (options.profile != "authored")
        {
            auto* modules = registry.GetComponent<NpcCombatModulesComponent>(actor.entity);
            if (!modules)
            {
                registry.AddComponent<NpcCombatModulesComponent>(actor.entity, {});
                modules = registry.GetComponent<NpcCombatModulesComponent>(actor.entity);
            }
            auto preset = NpcCombatModulePreset::FullIndividual;
            if (options.profile == "minimal") preset = NpcCombatModulePreset::MinimalDuel;
            if (options.profile == "squad") preset = NpcCombatModulePreset::Squad;
            modules->ApplyPreset(preset);
        }

        if (!useContact)
            continue;
        // Give the fixture one old observation only. Normal perception must
        // re-confirm the target, and never tracks coordinates behind cover.
        const BattleActor* closest = nullptr;
        float nearest = (std::numeric_limits<float>::max)();
        for (const auto& enemy : actors)
        {
            if (!AreEnemies(actor.faction, enemy.faction))
                continue;
            const auto* other = registry.GetComponent<TransformComponent>(enemy.entity);
            if (!other)
                continue;
            const float distance = NpcCombatMath::DistanceSquared(self->position, other->position);
            if (distance < nearest)
            {
                nearest = distance;
                closest = &enemy;
            }
        }
        if (closest)
        {
            const auto& observed = registry.GetComponent<TransformComponent>(closest->entity)->position;
            combat->targetEntity = closest->entity;
            combat->ObserveVisibleTarget(observed, 0.0f, false);
            brain->state = NpcState::Chasing;
        }
    }

    // Shared shot RNG stays on the main thread, just as in regular Play.
    WeaponSystem::SetTestSeed(options.seed);
    m_battleFrame = 0;
    m_battleStepTotalMs = m_battleStepPeakMs = 0.0;
    m_battleSteadyStepPeakMs = 0.0;
    m_battleSteadyStepPeakFrame = 0;
    m_battleBeforePhysicsMs = m_battlePhysicsMs =
        m_battleSceneMs = m_battleAfterSceneMs = 0.0;
    m_battleCurrentTiming = {};
    m_battleSlowFrames.clear();
    m_battleLastAnimationNs = m_battleLastNpcPoseNs =
        m_battleLastWeaponIkNs = 0;
    m_battleLastNpcUtilityNs = m_battleLastNpcCrewNs =
        m_battleLastNpcPerceptionNs = m_battleLastNpcSquadNs =
        m_battleLastNpcCoverNs = m_battleLastNpcStateNs = 0;
    m_battleLastStateSpawnNs = m_battleLastStateRoomNs =
        m_battleLastStateUpdateNpcNs = m_battleLastNavBuildNs =
        m_battleLastNavFingerprintNs = 0;
    AnimationProfile::Reset();
    m_battleQaSucceeded = false;
    m_battleDiagnostics = std::make_unique<NpcBattleDiagnostics>();
    m_battleDiagnostics->Start(registry, 8192);
    m_startArenaPlay = true;
    return true;
}

bool ApplicationClass::MoveDebugCharacter(ECSRegistry& registry, Entity entity, const DirectX::XMFLOAT3& position)
{
    auto* transform = registry.GetComponent<TransformComponent>(entity);
    if (!transform)
        return false;
    transform->position = position;

    if (auto* controller = registry.GetComponent<CharacterController>(entity);
        controller && controller->controller)
    {
        controller->controller->warp(btVector3(position.x,
            position.y + controller->capsuleCenterOffsetY, position.z));
        // Leave lastSyncedPosition at the old location. PhysicsSystem then
        // resets the existing render/idle interpolation for this teleport.
        if (auto* ghost = controller->ghostObj)
        {
            ghost->setInterpolationWorldTransform(ghost->getWorldTransform());
            // Perception runs before the Bullet step. Refresh the proxy now,
            // so a scripted move affects the real sight rays this same tick.
            if (auto* world = PhysicsWorld::Get().GetWorld(); world && ghost->getBroadphaseHandle())
                world->updateSingleAabb(ghost);
        }
    }
    return true;
}

bool ApplicationClass::LoadBattleQaScript(const std::vector<Entity>& iridian,
    const std::vector<Entity>& sirius, const std::vector<Entity>& player)
{
    const auto& options = *m_battleOptions;
    m_battleScript.clear();
    m_nextBattleAction = 0;
    if (options.script.empty())
        return true;

    try
    {
        std::ifstream file(options.script, std::ios::binary);
        const auto entries = nlohmann::json::parse(file);
        if (!entries.is_array() || entries.size() > 10000)
            throw std::runtime_error("Expected an array with at most 10000 actions");

        using Type = BattleScriptAction::Type;
        for (const auto& entry : entries)
        {
            BattleScriptAction action;
            const auto& tick = entry.at("tick");
            const auto& index = entry.at("actor");
            if (!tick.is_number_integer() || !index.is_number_integer())
                throw std::runtime_error("tick and actor must be integers");
            const auto requestedTick = tick.get<std::int64_t>();
            const auto actorIndex = index.get<std::int64_t>();
            const auto faction = entry.at("faction").get<std::string>();
            const auto* actors = faction == "iridian" ? &iridian
                : faction == "sirius" ? &sirius : faction == "player" ? &player : nullptr;
            if (requestedTick < 1 || requestedTick > options.ticks ||
                !actors || actorIndex < 0 || static_cast<std::size_t>(actorIndex) >= actors->size())
                throw std::runtime_error("Tick or actor does not exist in this run");
            action.tick = static_cast<unsigned int>(requestedTick);
            action.entity = (*actors)[static_cast<std::size_t>(actorIndex)];

            const auto name = entry.at("action").get<std::string>();
            if (name == "move" || name == "walk_to" || name == "fire")
            {
                action.type = name == "move" ? Type::Move
                    : name == "fire" ? Type::Fire : Type::WalkTo;
                if (action.type == Type::Fire && faction != "player")
                    throw std::runtime_error("Fire action needs the player actor");
                const auto& position = entry.at("position");
                if (!position.is_array() || position.size() != 3)
                    throw std::runtime_error("Move/fire requires position [x,y,z]");
                action.position = {position.at(0).get<float>(), position.at(1).get<float>(),
                    position.at(2).get<float>()};
                if (!std::isfinite(action.position.x) || !std::isfinite(action.position.y) ||
                    !std::isfinite(action.position.z))
                    throw std::runtime_error("Move coordinates must be finite");
            }
            else if (name == "damage")
            {
                action.damage = entry.at("amount").get<float>();
                if (!std::isfinite(action.damage) || action.damage <= 0.0f || action.damage > 10000.0f)
                    throw std::runtime_error("Damage amount must be finite, positive and at most 10000");
                const auto name = entry.value("body_part", std::string("unspecified"));
                bool found = false;
                for (int i = 0; i < static_cast<int>(CharacterBodyPart::Count); ++i)
                {
                    if (name != CharacterBodyPartName(static_cast<CharacterBodyPart>(i)))
                        continue;
                    action.bodyPart = static_cast<std::uint8_t>(i);
                    found = true;
                    break;
                }
                if (!found)
                    throw std::runtime_error("Unknown body part");
                action.type = Type::Damage;
            }
            else if (name == "reload") action.type = Type::Reload;
            else if (name == "hold") action.type = Type::Hold;
            else if (name == "resume") action.type = Type::Resume;
            else if (name == "magazine")
            {
                const auto& rounds = entry.at("rounds");
                if (requestedTick != 1 || !rounds.is_number_integer())
                    throw std::runtime_error("Initial magazine requires an integer rounds value at tick 1");
                const auto requestedRounds = rounds.get<std::int64_t>();
                if (requestedRounds < 0 || requestedRounds > (std::numeric_limits<int>::max)())
                    throw std::runtime_error("Invalid initial magazine count");
                action.rounds = static_cast<int>(requestedRounds);
                action.type = Type::Magazine;
            }
            else throw std::runtime_error("Unknown action");
            m_battleScript.push_back(action);
        }

        std::stable_sort(m_battleScript.begin(), m_battleScript.end(),
            [](const auto& lhs, const auto& rhs) { return lhs.tick < rhs.tick; });
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "NPC battle script: %s\n", error.what());
        return false;
    }
    return true;
}

void ApplicationClass::ApplyBattleQaScript(unsigned int tick)
{
    auto& registry = m_sceneManager.GetECSRegistry();
    using Type = BattleScriptAction::Type;
    while (m_nextBattleAction < m_battleScript.size() && m_battleScript[m_nextBattleAction].tick == tick)
    {
        auto& action = m_battleScript[m_nextBattleAction++];
        auto* brain = registry.GetComponent<NpcBrainComponent>(action.entity);
        const auto* vitals = registry.GetComponent<CharacterVitalsComponent>(action.entity);
        if ((!brain && action.type != Type::Move && action.type != Type::Fire) ||
            !vitals || vitals->health <= 0.0f ||
            !registry.HasComponent<ActiveComponent>(action.entity))
            continue;

        // Use the same command, movement, and reload APIs as the interactive
        // scene. The script never asserts what observers see or remember.
        switch (action.type)
        {
        case Type::Fire:
        {
            const auto* transform = registry.GetComponent<TransformComponent>(action.entity);
            if (!transform)
                break;
            const DirectX::XMFLOAT3 origin{transform->position.x,
                transform->position.y + 1.45f, transform->position.z};
            const DirectX::XMFLOAT3 direction{action.position.x - origin.x,
                action.position.y - origin.y, action.position.z - origin.z};
            action.accepted = WeaponSystem::TryFire(registry, action.entity,
                origin, direction, PhysicsWorld::Get().GetWorld(), m_damageSystem,
                m_physicsDebugRenderer, m_physicsDebugSettings,
                m_direct3D->GetDevice(), m_jobSystem);
            break;
        }
        case Type::Damage:
        {
            DamageEvent event;
            event.target = action.entity;
            event.damageAmount = action.damage;
            event.bodyPart = static_cast<CharacterBodyPart>(action.bodyPart);
            m_damageSystem.AddDamageEvent(event);
            action.accepted = true;
            break;
        }
        case Type::WalkTo:
            NpcCommandSystem::MoveToPosition(*brain, action.position);
            action.accepted = true;
            break;
        case Type::Move:
            action.accepted = MoveDebugCharacter(registry, action.entity, action.position);
            if (action.accepted)
                NpcNavMeshSystem::InvalidatePath(action.entity);
            break;
        case Type::Reload:
            action.accepted = WeaponSystem::RequestReload(registry, action.entity);
            break;
        case Type::Hold:
            NpcCommandSystem::Stop(*brain);
            action.accepted = true;
            break;
        case Type::Resume:
            NpcCommandSystem::ResumeAutomatic(*brain);
            action.accepted = true;
            break;
        case Type::Magazine:
            // Starting conditions only. Later changes must come from shots
            // and the normal reload API.
            if (auto* weapon = registry.GetComponent<WeaponComponent>(
                WeaponSystem::GetEquippedWeaponEntity(registry, action.entity));
                weapon && action.rounds <= weapon->magazineSize)
            {
                weapon->ammoInMagazine = action.rounds;
                action.accepted = true;
            }
            break;
        }
    }
}

bool ApplicationClass::FinishBattleQaTick()
{
    using Clock = std::chrono::steady_clock;
    const auto& options = *m_battleOptions;
    const double elapsedMs = std::chrono::duration<double, std::milli>(
        Clock::now() - m_battleTickStart).count();
    m_battleStepTotalMs += elapsedMs;
    m_battleStepPeakMs = (std::max)(m_battleStepPeakMs, elapsedMs);
    if (m_battleFrame >= 2 && elapsedMs > m_battleSteadyStepPeakMs)
    {
        m_battleSteadyStepPeakMs = elapsedMs;
        m_battleSteadyStepPeakFrame = m_battleFrame + 1;
    }
    const auto frameCounterMs = [](const std::atomic<uint64_t>& counter,
        std::uint64_t& previous) {
        const auto now = counter.load(std::memory_order_relaxed);
        const double elapsed = static_cast<double>(now - previous) / 1000000.0;
        previous = now;
        return elapsed;
    };
    m_battleCurrentTiming.frame = m_battleFrame + 1;
    m_battleCurrentTiming.stepMs = elapsedMs;
    m_battleCurrentTiming.animationMs = frameCounterMs(
        AnimationProfile::animationWallNs, m_battleLastAnimationNs);
    m_battleCurrentTiming.npcPoseMs = frameCounterMs(
        AnimationProfile::npcBatchWallNs, m_battleLastNpcPoseNs);
    m_battleCurrentTiming.weaponIkMs = frameCounterMs(
        AnimationProfile::weaponIkWallNs, m_battleLastWeaponIkNs);
    m_battleCurrentTiming.npcUtilityMs = frameCounterMs(
        AnimationProfile::npcUtilityNs, m_battleLastNpcUtilityNs);
    m_battleCurrentTiming.npcCrewMs = frameCounterMs(
        AnimationProfile::npcCrewNs, m_battleLastNpcCrewNs);
    m_battleCurrentTiming.npcPerceptionMs = frameCounterMs(
        AnimationProfile::npcPerceptionNs, m_battleLastNpcPerceptionNs);
    m_battleCurrentTiming.npcSquadMs = frameCounterMs(
        AnimationProfile::npcSquadNs, m_battleLastNpcSquadNs);
    m_battleCurrentTiming.npcCoverMs = frameCounterMs(
        AnimationProfile::npcCoverNs, m_battleLastNpcCoverNs);
    m_battleCurrentTiming.npcStateMs = frameCounterMs(
        AnimationProfile::npcStateNs, m_battleLastNpcStateNs);
    m_battleCurrentTiming.stateSpawnMs = frameCounterMs(
        AnimationProfile::stateSpawnNs, m_battleLastStateSpawnNs);
    m_battleCurrentTiming.stateRoomMs = frameCounterMs(
        AnimationProfile::stateRoomNs, m_battleLastStateRoomNs);
    m_battleCurrentTiming.stateUpdateNpcMs = frameCounterMs(
        AnimationProfile::stateUpdateNpcNs, m_battleLastStateUpdateNpcNs);
    m_battleCurrentTiming.navBuildMs = frameCounterMs(
        AnimationProfile::navBuildNs, m_battleLastNavBuildNs);
    m_battleCurrentTiming.navFingerprintMs = frameCounterMs(
        AnimationProfile::navFingerprintNs, m_battleLastNavFingerprintNs);
    m_battleSlowFrames.push_back(m_battleCurrentTiming);
    std::sort(m_battleSlowFrames.begin(), m_battleSlowFrames.end(),
        [](const BattleFrameTiming& a, const BattleFrameTiming& b) {
            return a.stepMs > b.stepMs;
        });
    if (m_battleSlowFrames.size() > 12)
        m_battleSlowFrames.resize(12);
    m_battleDiagnostics->Capture(m_sceneManager.GetECSRegistry(),
        1.0f / static_cast<float>(options.hz));
    if (++m_battleFrame < options.ticks)
        return true;

    auto report = m_battleDiagnostics->Finish();
    // Read back the skinned head, independently of the Bullet bounds. This
    // catches regressions where physics falls but the renderer keeps a live pose.
    auto& sceneRegistry = m_sceneManager.GetECSRegistry();
    for (auto& actor : report["actors"])
    {
        const Entity id = actor.at("entity").get<Entity>();
        const auto* state = sceneRegistry.GetComponent<RagdollComponent>(id);
        const auto* mesh = sceneRegistry.GetComponent<MeshRendererComponent>(id);
        const auto* animation = sceneRegistry.GetComponent<AnimationComponent>(id);
        const auto* transform = sceneRegistry.GetComponent<TransformComponent>(id);
        if (!state || !mesh || !mesh->model || !animation || !transform) continue;
        auto& fall = actor["ragdoll"];
        fall["min_y"] = state->doll->boundsMin.y;
        fall["max_y"] = state->doll->boundsMax.y;
        XMMATRIX head;
        if (mesh->model->TryGetBoneModelTransform(*animation, "mixamorig:Head", head))
            fall["head_y"] = XMVectorGetY((head * transform->GetWorldMatrix()).r[3]);
    }
    auto actions = nlohmann::json::array();
    using Type = BattleScriptAction::Type;
    for (const auto& action : m_battleScript)
    {
        const char* label = action.type == Type::WalkTo ? "walk_to"
            : action.type == Type::Move ? "move"
            : action.type == Type::Fire ? "fire"
            : action.type == Type::Reload ? "reload"
            : action.type == Type::Hold ? "hold"
            : action.type == Type::Resume ? "resume"
            : action.type == Type::Damage ? "damage" : "magazine";
        nlohmann::json value{{"tick", action.tick}, {"entity", action.entity},
            {"action", label}, {"accepted", action.accepted}};
        if (action.type == Type::Move || action.type == Type::WalkTo ||
            action.type == Type::Fire)
            value["position"] = {action.position.x, action.position.y, action.position.z};
        if (action.type == Type::Magazine)
            value["rounds"] = action.rounds;
        if (action.type == Type::Damage)
        {
            value["amount"] = action.damage;
            value["body_part"] = CharacterBodyPartName(static_cast<CharacterBodyPart>(action.bodyPart));
        }
        actions.push_back(std::move(value));
    }
    report["script_actions"] = std::move(actions);
    if (options.playerTarget)
    {
        auto& registry = m_sceneManager.GetECSRegistry();
        registry.ForEach<PlayerGameTag>([&](Entity player, const PlayerGameTag&)
        {
            const auto* vitals = registry.GetComponent<CharacterVitalsComponent>(player);
            const auto* transform = registry.GetComponent<TransformComponent>(player);
            const auto* weapon = registry.GetComponent<WeaponComponent>(
                WeaponSystem::GetEquippedWeaponEntity(registry, player));
            if (vitals && transform)
                report["player_target"] = {
                    {"entity", player}, {"health", vitals->health},
                    {"position", {transform->position.x,
                        transform->position.y, transform->position.z}},
                    {"shots", weapon ? weapon->shotsFired : 0u}
                };
        });
    }
    report["scenario"] = {
        {"scene", options.scene},
        {"seed", options.seed},
        {"ticks", options.ticks},
        {"hz", options.hz},
        {"layout", options.layout},
        {"knowledge", options.knowledge},
        {"profile", options.profile},
        {"player_target", options.playerTarget},
        {"requested_iridian", options.iridian},
        {"requested_sirius", options.sirius}
    };
    const auto cpuEnd = ProcessCpu100ns();
    PROCESS_MEMORY_COUNTERS memory{};
    report["runtime"] = {
        {"rendering", false},
        {"realtime", options.realtime},
        {"wall_ms", std::chrono::duration<double, std::milli>(Clock::now() - m_battleBegin).count()},
        {"mean_step_ms", m_battleStepTotalMs / m_battleFrame},
        {"max_step_ms", m_battleStepPeakMs},
        {"max_step_after_first_two_ms", m_battleSteadyStepPeakMs},
        {"max_step_after_first_two_frame", m_battleSteadyStepPeakFrame},
        {"before_physics_ms", m_battleBeforePhysicsMs / m_battleFrame},
        {"physics_ms", m_battlePhysicsMs / m_battleFrame},
        {"scene_ms", m_battleSceneMs / m_battleFrame},
        {"after_scene_ms", m_battleAfterSceneMs / m_battleFrame},
        {"process_cpu_ms", static_cast<double>(cpuEnd - (std::min)(cpuEnd, m_battleCpuBegin100ns)) / 10000.0}
    };
    const auto averageMs = [&](const std::atomic<uint64_t>& counter) {
        return static_cast<double>(counter.load(std::memory_order_relaxed)) /
            (1000000.0 * m_battleFrame);
    };
    report["runtime"]["animation_profile"] = {
        {"animation_wall_ms", averageMs(AnimationProfile::animationWallNs)},
        {"npc_batch_wall_ms", averageMs(AnimationProfile::npcBatchWallNs)},
        {"weapon_ik_wall_ms", averageMs(AnimationProfile::weaponIkWallNs)},
        {"punch_ik_wall_ms", averageMs(AnimationProfile::punchIkWallNs)},
        {"attachments_wall_ms", averageMs(AnimationProfile::attachmentWallNs)},
        {"model_cpu_ms", averageMs(AnimationProfile::modelTotalCpuNs)},
        {"hierarchy_cpu_ms", averageMs(AnimationProfile::hierarchyCpuNs)},
        {"channel_lookup_cpu_ms", averageMs(AnimationProfile::channelLookupCpuNs)},
        {"interpolation_cpu_ms", averageMs(AnimationProfile::interpolationCpuNs)},
        {"fist_cpu_ms", averageMs(AnimationProfile::fistCpuNs)},
        {"pose_keys_cpu_ms", averageMs(AnimationProfile::poseKeysCpuNs)},
        {"model_ik_cpu_ms", averageMs(AnimationProfile::modelIkCpuNs)}
    };
    report["runtime"]["slow_frames"] = nlohmann::json::array();
    for (const auto& frame : m_battleSlowFrames)
        report["runtime"]["slow_frames"].push_back({
            {"frame", frame.frame},
            {"step_ms", frame.stepMs},
            {"before_physics_ms", frame.beforePhysicsMs},
            {"physics_ms", frame.physicsMs},
            {"scene_ms", frame.sceneMs},
            {"after_scene_ms", frame.afterSceneMs},
            {"asset_jobs_ms", frame.assetJobsMs},
            {"npc_logic_ms", frame.npcLogicMs},
            {"controller_ms", frame.controllerMs},
            {"animation_controller_ms", frame.animationControllerMs},
            {"npc_utility_ms", frame.npcUtilityMs},
            {"npc_crew_ms", frame.npcCrewMs},
            {"npc_perception_ms", frame.npcPerceptionMs},
            {"npc_squad_ms", frame.npcSquadMs},
            {"npc_cover_ms", frame.npcCoverMs},
            {"npc_state_ms", frame.npcStateMs},
            {"state_spawn_ms", frame.stateSpawnMs},
            {"state_room_ms", frame.stateRoomMs},
            {"state_update_npc_ms", frame.stateUpdateNpcMs},
            {"nav_build_ms", frame.navBuildMs},
            {"nav_fingerprint_ms", frame.navFingerprintMs},
            {"animation_ms", frame.animationMs},
            {"npc_pose_ms", frame.npcPoseMs},
            {"weapon_ik_ms", frame.weaponIkMs}
        });
    if (GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)))
        report["runtime"]["peak_working_set_bytes"] = memory.PeakWorkingSetSize;

    try
    {
        if (options.report.has_parent_path())
            fs::create_directories(options.report.parent_path());
        auto temporaryPath = options.report;
        temporaryPath += L".tmp";
        std::ofstream stream(temporaryPath, std::ios::binary | std::ios::trunc);
        stream << report.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
        stream.close();
        m_battleQaSucceeded = stream.good() &&
            MoveFileExW(temporaryPath.c_str(), options.report.c_str(),
                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "NPC battle report: %s\n", error.what());
    }
    if (!m_battleQaSucceeded)
        std::fputs("NPC battle: could not write the report.\n", stderr);
    AnimationProfile::enabled.store(false, std::memory_order_relaxed);
    return false;
}

float ApplicationClass::BeginBattleQaTick()
{
    using Clock = std::chrono::steady_clock;
    const auto& options = *m_battleOptions;
    if (m_battleFrame == 0)
    {
        m_battleBegin = Clock::now();
        m_battleCpuBegin100ns = ProcessCpu100ns();
    }
    const double seconds = static_cast<double>(m_battleFrame) / options.hz;
    if (options.realtime)
        std::this_thread::sleep_until(m_battleBegin +
            std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds)));
    m_battleTickStart = Clock::now();
    m_battleCurrentTiming = {};
    NpcNavMeshSystem::SetBattleClock(seconds);
    if (m_nextBattleAction < m_battleScript.size())
        ApplyBattleQaScript(m_battleFrame + 1);
    return 1.0f / static_cast<float>(options.hz);
}
