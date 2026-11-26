#include "FileSystem.h"
#include "JobSystem.h"
#include "../GameTimer.h"
#pragma warning(push)
#pragma warning(disable: 4100 4456)
#include "../src/Gameplay/Inventory/InventorySystem.h"
#include "../src/Gameplay/Power/GeneratorSystem.h"
#include "../src/Gameplay/Power/OxygenGeneratorSystem.h"
#include "../src/Gameplay/Power/ShipPowerGridSystem.h"
#include "../src/Gameplay/Player/PlayerVitalsSystem.h"
#pragma warning(pop)

// Engine rendering/physics headers include Win32, whose legacy macros collide
// with the intentionally platform-neutral FileSystem member names used below.
#ifdef CreateDirectory
#undef CreateDirectory
#endif
#ifdef DeleteFile
#undef DeleteFile
#endif

#include "../src/Animation/MeleeActionJson.h"
#include "../src/Animation/TwoBoneIK.h"
#include "../NPCComponents.h"
#include "../NpcCoverQuery.h"
#include "../NpcTacticalDecisionSystem.h"
#include "../CharacterBodyDebug.h"
#include "../src/Gameplay/AI/NpcCrowdSpacing.h"
#include "../src/Gameplay/AI/NpcCombatDecisionRules.h"
#include "../src/Gameplay/AI/NpcEngagementPosition.h"
#include "../src/Gameplay/AI/NpcCombatMath.h"
#include "../src/Gameplay/AI/NpcCombatModules.h"
#include "../src/Gameplay/AI/NpcCoverLifecycle.h"
#include "../src/Gameplay/AI/NpcCoverProtection.h"
#include "../src/Gameplay/AI/NpcCoverReservations.h"
#include "../src/Gameplay/AI/NpcCoverTransitionDecision.h"
#include "../src/Gameplay/AI/NpcSimulationStudio.h"
#include "../src/Gameplay/Combat/WeaponFiringRules.h"
#include "../src/Physics/PhysicsRaycast.h"
#include <BulletCollision/CollisionDispatch/btGhostObject.h>

#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace
{
    namespace fs = std::filesystem;

    class TemporaryDirectory
    {
    public:
        TemporaryDirectory()
        {
            const auto id = std::chrono::steady_clock::now()
                .time_since_epoch().count();
            m_path = fs::temp_directory_path()
                / ("dx_framework_contracts_" + std::to_string(id));
            if (!fs::create_directories(m_path))
                throw std::runtime_error("Could not create temporary test directory");
        }

        ~TemporaryDirectory()
        {
            std::error_code ignored;
            fs::remove_all(m_path, ignored);
        }

        const fs::path& Path() const { return m_path; }

    private:
        fs::path m_path;
    };

    class ScopedCurrentDirectory
    {
    public:
        explicit ScopedCurrentDirectory(const fs::path& path)
            : m_previous(fs::current_path())
        {
            fs::current_path(path);
        }

        ~ScopedCurrentDirectory()
        {
            std::error_code ignored;
            fs::current_path(m_previous, ignored);
        }

    private:
        fs::path m_previous;
    };

    int failures = 0;

    void Expect(bool condition, const char* message)
    {
        if (condition)
        {
            std::cout << "[PASS] " << message << '\n';
            return;
        }

        ++failures;
        std::cerr << "[FAIL] " << message << '\n';
    }

    void WriteTextFile(const fs::path& path, const std::string& text)
    {
        std::ofstream output(path, std::ios::binary);
        if (!output)
            throw std::runtime_error("Could not create test file");
        output << text;
    }
}

int main()
{
    try
    {
        TemporaryDirectory temporaryDirectory;
        const fs::path sandbox = temporaryDirectory.Path();
        const fs::path root = sandbox / "root";
        const fs::path outside = sandbox / "outside";
        fs::create_directories(outside);

        NPCCombatComponent meleeRange;
        {
            WeaponComponent standing, moving;
            WeaponFiringRules::CommitShot(standing, WeaponFiringRules::MotionMultiplier(standing, false));
            WeaponFiringRules::CommitShot(moving, WeaponFiringRules::MotionMultiplier(moving, true));
            Expect(standing.currentRecoilDegrees < moving.currentRecoilDegrees,
                "standing produces less recoil than moving");
            for (int i = 0; i < 100; ++i) WeaponFiringRules::CommitShot(moving, 2.5f);
            Expect(moving.currentRecoilDegrees == moving.maxRecoilDegrees, "recoil is bounded during sustained fire");
            WeaponFiringRules::AdvanceTimers(moving, 10.0f);
            Expect(moving.currentRecoilDegrees == 0.0f, "recoil recovers after firing stops");
            for (const DirectX::XMFLOAT3 axis : { DirectX::XMFLOAT3{0,0,1},
                DirectX::XMFLOAT3{0,1,0}, DirectX::XMFLOAT3{0,-1,0} })
            {
                bool bounded = true;
                float meanX = 0.0f, meanY = 0.0f, meanZ = 0.0f;
                for (int i = 0; i < 256; ++i)
                {
                    const auto ray = WeaponFiringRules::ConeDirection(axis, 5.0f,
                        (i + 0.5f) / 256.0f, i * 0.6180339887f);
                    const float length = ray.x*ray.x + ray.y*ray.y + ray.z*ray.z;
                    const float dot = ray.x*axis.x + ray.y*axis.y + ray.z*axis.z;
                    bounded &= std::abs(length-1.0f) < 0.0001f && dot >= std::cos(DirectX::XMConvertToRadians(5.0f))-0.00001f;
                    meanX += ray.x; meanY += ray.y; meanZ += ray.z;
                }
                Expect(bounded, "spread directions are unit length and stay within the configured cone including vertical aim");
                Expect(std::abs(meanX/256.0f-axis.x) < 0.01f &&
                    std::abs(meanY/256.0f-axis.y) < 0.01f && std::abs(meanZ/256.0f-axis.z) < 0.01f,
                    "spread does not bias the center of aim");
                const auto exact = WeaponFiringRules::ConeDirection(axis, 0.0f, 0.8f, 0.4f);
                Expect(std::abs(exact.x-axis.x)+std::abs(exact.y-axis.y)+std::abs(exact.z-axis.z) < 0.0001f,
                    "zero spread preserves original aim");
            }
        }
        WeaponComponent firingWeapon;
        firingWeapon.fireRate = 2.0f;
        Expect(WeaponFiringRules::CanFire(firingWeapon), "ready weapon accepts a shot");
        WeaponFiringRules::CommitShot(firingWeapon);
        Expect(firingWeapon.shotsFired == 1 && firingWeapon.currentCooldown == 0.5f &&
            !WeaponFiringRules::CanFire(firingWeapon),
            "a shot including a miss consumes cooldown and advances the animation counter");
        WeaponFiringRules::AdvanceTimers(firingWeapon, 0.25f);
        Expect(!WeaponFiringRules::CanFire(firingWeapon), "weapon cannot fire before its cooldown expires");
        WeaponFiringRules::AdvanceTimers(firingWeapon, 0.25f);
        Expect(WeaponFiringRules::CanFire(firingWeapon) && firingWeapon.shotFlashTime == 0.0f,
            "shared timer stepping makes an NPC weapon ready for its next shot");
        firingWeapon.fireRate = 0.0f;
        Expect(!WeaponFiringRules::CanFire(firingWeapon), "zero fire rate cannot divide by zero");
        Expect(!WeaponFiringRules::ValidRay({}, {}) &&
            WeaponFiringRules::ValidRay({}, { 0.0f, 0.0f, 1.0f }),
            "a zero direction is rejected before spending a shot");
        {
            btDefaultCollisionConfiguration configuration;
            btCollisionDispatcher dispatcher(&configuration);
            btDbvtBroadphase broadphase;
            btSequentialImpulseConstraintSolver solver;
            btDiscreteDynamicsWorld world(&dispatcher, &broadphase, &solver, &configuration);
            btBoxShape shape(btVector3(0.5f, 0.5f, 0.5f));
            btCollisionObject shooterBody, wall, targetBody;
            shooterBody.setCollisionShape(&shape);
            wall.setCollisionShape(&shape);
            targetBody.setCollisionShape(&shape);
            shooterBody.setUserIndex(22); wall.setUserIndex(33); targetBody.setUserIndex(44);
            btTransform pose; pose.setIdentity();
            shooterBody.setWorldTransform(pose);
            pose.setOrigin(btVector3(0,0,3)); wall.setWorldTransform(pose);
            pose.setOrigin(btVector3(0,0,6)); targetBody.setWorldTransform(pose);
            world.addCollisionObject(&shooterBody);
            world.addCollisionObject(&wall);
            world.addCollisionObject(&targetBody);
            PhysicsRaycastHit hit{};
            PhysicsRaycast::CastRay({}, {0,0,1}, &world, 10.0f, 22, &shooterBody, hit);
            Expect(hit.entity == 33, "a muzzle ray ignores the shooter and stops at cover before the target");
            world.removeCollisionObject(&wall);
            PhysicsRaycast::CastRay({}, {0,0,1}, &world, 10.0f, 22, &shooterBody, hit);
            Expect(hit.entity == 44, "the same shot ray reaches the target when cover is removed");
            const auto scattered = WeaponFiringRules::ConeDirection({0,0,1}, 10.0f, 1.0f, 0.0f);
            PhysicsRaycast::CastRay({}, scattered, &world, 10.0f, 22, &shooterBody, hit);
            Expect(hit.collisionObject == nullptr,
                "spread changes the physical ray and can miss a target that centered aim would hit");
            world.removeCollisionObject(&targetBody);
            world.removeCollisionObject(&shooterBody);
        }
        {
            btDefaultCollisionConfiguration configuration;
            btCollisionDispatcher dispatcher(&configuration);
            btDbvtBroadphase broadphase;
            btSequentialImpulseConstraintSolver solver;
            btDiscreteDynamicsWorld world(&dispatcher, &broadphase, &solver, &configuration);
            btBoxShape wallShape(btVector3(1.0f, 2.0f, 0.1f));
            btCollisionObject wall;
            wall.setCollisionShape(&wallShape);
            wall.setCollisionFlags(btCollisionObject::CF_STATIC_OBJECT);
            wall.setUserIndex(1);
            btTransform pose;
            pose.setIdentity();
            pose.setOrigin(btVector3(0, 1.5f, 0));
            wall.setWorldTransform(pose);
            world.addCollisionObject(&wall);

            const DirectX::XMFLOAT3 threat{1.25f, 0.0f, 3.0f};
            const DirectX::XMFLOAT3 edge{0.60f, 0.0f, -2.0f};
            const DirectX::XMFLOAT3 inset{0.0f, 0.0f, -2.0f};
            const DirectX::XMFLOAT3 legacyRay{edge.x - threat.x, 0.65f, edge.z - threat.z};
            PhysicsRaycastHit hit{};
            PhysicsRaycast::CastRay({threat.x, 1.0f, threat.z}, legacyRay, &world,
                std::hypot(legacyRay.x, legacyRay.y, legacyRay.z), INVALID_ENTITY, nullptr, hit);
            Expect(hit.collisionObject == &wall &&
                !NpcCoverProtection::IsProtected(world, threat, edge, 1.65f, 0.4f, false),
                "a covered marker center fails when an opponent can expose it with a short peek");
            Expect(NpcCoverProtection::IsProtected(world, threat, inset, 1.65f, 0.4f, false),
                "a deeper position remains protected against the same three viewing angles");
            NpcCoverProtection::Assessment remoteAssessment;
            const auto beforeRays = NpcCoverProtection::raycastCount;
            Expect(NpcCoverProtection::IsProtected(world, {0, 0, 3}, {0, 0, -5},
                1.60f, 0.4f, false, &remoteAssessment),
                "a wall protects an NPC five metres away without touching it");
            Expect(remoteAssessment.tested[0] == 3 && remoteAssessment.blocked[0] == 3 &&
                remoteAssessment.blocked[2] == 3 && remoteAssessment.rays.size() == 30 &&
                NpcCoverProtection::raycastCount - beforeRays == 15,
                "assessment reports lower body, torso, head and every protection ray");
            wall.setCollisionFlags(0);
            Expect(!NpcCoverProtection::IsProtected(world, {0, 0, 3}, {0, 0, -5},
                1.60f, 0.4f, false), "a movable prop is not reliable cover");
            wall.setCollisionFlags(btCollisionObject::CF_STATIC_OBJECT);
            world.removeCollisionObject(&wall);
            Expect(!NpcCoverProtection::IsProtected(world, {0, 0, 3}, {0, 0, -5},
                1.60f, 0.4f, false), "removing geometry immediately removes protection");

            btBoxShape lowWallShape(btVector3(2.0f, 0.65f, 0.1f));
            wall.setCollisionShape(&lowWallShape);
            pose.setOrigin(btVector3(0, 0.65f, 0));
            wall.setWorldTransform(pose);
            world.addCollisionObject(&wall);
            Expect(NpcCoverProtection::IsProtected(world, threat, inset, 1.10f, 0.4f, true) &&
                !NpcCoverProtection::IsProtected(world, threat, inset, 1.10f, 0.4f, false),
                "a low wall may protect the crouched pose while exposing a standing NPC");
            world.removeCollisionObject(&wall);

            // Match CharacterSpawnSystem, including Bullet's retained static
            // flag and real broadphase filters. A ray ends inside the waiting
            // NPC's capsule, so it must never count that body as protection.
            btCapsuleShape characterShape(0.4f, 1.4f);
            btPairCachingGhostObject characterBody;
            characterBody.setCollisionShape(&characterShape);
            characterBody.setCollisionFlags(characterBody.getCollisionFlags() |
                btCollisionObject::CF_CHARACTER_OBJECT);
            pose.setOrigin(btVector3(0.0f, 1.1f, 0.0f));
            characterBody.setWorldTransform(pose);
            world.addCollisionObject(&characterBody, btBroadphaseProxy::CharacterFilter,
                btBroadphaseProxy::DefaultFilter | btBroadphaseProxy::StaticFilter |
                btBroadphaseProxy::KinematicFilter);
            const DirectX::XMFLOAT3 openThreat{0.0f, 0.0f, 4.0f};
            const DirectX::XMFLOAT3 openPosition{0.0f, 0.0f, 0.0f};
            Expect(!NpcCoverProtection::IsProtected(
                world, openThreat, openPosition, 1.65f, 0.4f, false),
                "the waiting NPC's own ghost capsule does not protect an open position");

            pose.setOrigin(btVector3(0.0f, 1.1f, 1.0f));
            characterBody.setWorldTransform(pose);
            world.updateSingleAabb(&characterBody);
            Expect(!NpcCoverProtection::IsProtected(
                world, openThreat, openPosition, 1.65f, 0.4f, false),
                "another character's ghost capsule cannot substitute for a cover wall");

            wall.setCollisionShape(&wallShape);
            pose.setOrigin(btVector3(0.0f, 1.5f, 2.0f));
            wall.setWorldTransform(pose);
            world.addCollisionObject(&wall);
            Expect(NpcCoverProtection::IsProtected(
                world, openThreat, openPosition, 1.65f, 0.4f, false),
                "real static geometry still protects a position when a character is in the ray path");
            world.removeCollisionObject(&wall);
            world.removeCollisionObject(&characterBody);
        }
        NPCCombatComponent searchMemory;
        {
            NPCCombatComponent looking;
            looking.BeginSearchTurn();
            const float firstYaw = looking.AdvanceSearchTurn(0.0f, 2.0f, 0.1f);
            Expect(std::abs(firstYaw - 0.2f) < 0.0001f,
                "a stationary searching NPC turns without needing a displacement to the target");
            float yaw = firstYaw;
            float totalTurn = 0.2f;
            for (int i = 0; i < 100; ++i)
            {
                const float before = looking.searchTurnRemaining;
                yaw = looking.AdvanceSearchTurn(yaw, 2.0f, 0.1f);
                totalTurn += before - looking.searchTurnRemaining;
            }
            Expect(looking.searchTurnRemaining == 0.0f &&
                std::abs(totalTurn - DirectX::XM_2PI) < 0.001f && std::abs(yaw) < 0.001f,
                "search scans the rear and completes exactly one bounded full turn");
            Expect(looking.AdvanceSearchTurn(yaw, 2.0f, 0.1f) == yaw,
                "completed search does not spin indefinitely");
            looking.BeginSearchTurn();
            Expect(looking.AdvanceSearchTurn(0.0f, 2.0f, 0.0f) == 0.0f &&
                looking.searchTurnRemaining == DirectX::XM_2PI,
                "paused simulation does not consume the search turn");
            looking.ObserveVisibleTarget({0,0,1}, 0.1f, false);
            Expect(looking.searchTurnRemaining == 0.0f,
                "reacquiring the target immediately cancels the search turn");
        }
        searchMemory.ObserveVisibleTarget({ 0.0f, 2.0f, 0.0f }, 0.1f, false);
        searchMemory.ObserveVisibleTarget({ 0.5f, 2.0f, 0.0f }, 0.1f, true);
        const auto predictedEscape = searchMemory.EstimateSearchPosition();
        Expect(std::abs(predictedEscape.x - 3.5f) < 0.001f && predictedEscape.y == 2.0f,
            "search extrapolates visible velocity with a bounded horizontal distance");
        Expect(searchMemory.lastKnownPosition.x == 0.5f &&
            searchMemory.EstimateSearchPosition().x == predictedEscape.x,
            "prediction stays fixed and does not overwrite the last observed position");
        searchMemory.ObserveVisibleTarget({ 20.0f, 2.0f, 0.0f }, 0.1f, false);
        Expect(searchMemory.EstimateSearchPosition().x == 20.0f,
            "reacquiring a target does not infer its unseen travel velocity");
        searchMemory.ObserveVisibleTarget({ 20.0f, 2.0f, 0.0f }, 0.1f, true);
        Expect(searchMemory.EstimateSearchPosition().x == 20.0f,
            "a stationary observed target does not produce a false escape path");
        NPCCombatComponent cornerContact;
        cornerContact.ObserveVisibleTarget({ 3.0f, 0.0f, 5.0f }, 0.1f, false, true);
        cornerContact.targetVisible = true;
        cornerContact.ObserveReload(true);
        Expect(!cornerContact.IsRecheckingContact() &&
            cornerContact.HasObservedReloadWindow(0.2f, 0.35f) &&
            !cornerContact.HasObservedReloadWindow(0.65f, 0.35f),
            "an observed reload permits only a short peek including aim time");
        cornerContact.targetVisible = false;
        cornerContact.TickTargetObservation(0.95f);
        Expect(cornerContact.IsRecheckingContact() &&
            !cornerContact.HasObservedReloadWindow(0.0f, 0.0f) &&
            cornerContact.lastKnownPosition.x == 3.0f,
            "brief occlusion keeps the last sighting while reload memory expires");
        cornerContact.TickTargetObservation(0.4f);
        Expect(!cornerContact.IsRecheckingContact() && cornerContact.hasLastKnownPosition,
            "expired contact recheck enables normal search at the last known point");
        cornerContact.ObserveReload(true);
        cornerContact.ObserveReload(false);
        Expect(cornerContact.observedReloadTime == 0.0f,
            "a visible end of reload clears the observed opportunity immediately");
        cornerContact.SelectVisibleTarget(7);
        cornerContact.rangedAimTime = 0.3f;
        cornerContact.ObserveReload(true);
        cornerContact.SelectVisibleTarget(7);
        Expect(cornerContact.rangedAimTime > 0.0f && cornerContact.observedReloadTime > 0.0f,
            "continuous focus retains target-specific aim and reload observation");
        cornerContact.SelectVisibleTarget(8);
        Expect(cornerContact.rangedAimTime == 0.0f && cornerContact.observedReloadTime == 0.0f,
            "switching to a different visible target starts aim from zero");

        NpcTacticalComponent style;
        style.tacticalAggression = 0.60f;
        NPCCombatComponent styleContact;
        styleContact.targetVisible = true;
        styleContact.ObserveVisibleTarget({ 20.0f, 0.0f, 0.0f }, 0.1f, false);
        NpcTacticalDecisionSystem::UpdateStyle(style, {}, styleContact, 1, NpcState::Chasing);
        style.tacticCommitTimer = 0.0f;
        NpcTacticalDecisionSystem::UpdateStyle(style, { 4.0f, 0.0f, 0.0f },
            styleContact, 1, NpcState::Chasing);
        Expect(style.enemyClosingSpeed == 0.0f && style.activeStyle == NpcTacticalStyle::Balanced,
            "the observer moving closer does not count as a stationary enemy pushing");
        styleContact.ObserveVisibleTarget({ 19.8f, 0.0f, 0.0f }, 0.1f, true);
        style.tacticCommitTimer = 0.0f;
        NpcTacticalDecisionSystem::UpdateStyle(style, {}, styleContact, 1, NpcState::Chasing);
        Expect(style.enemyClosingSpeed > 1.0f && style.activeStyle == NpcTacticalStyle::Defensive,
            "a directly observed approaching enemy can change automatic style");
        styleContact.targetVisible = false;
        style.tacticCommitTimer = 0.0f;
        NpcTacticalDecisionSystem::UpdateStyle(style, {}, styleContact, 1, NpcState::Chasing);
        Expect(style.enemyClosingSpeed == 0.0f,
            "last observed velocity is not treated as current pressure behind cover");
        Expect(meleeRange.ShouldHoldMeleeStance(1.49f * 1.49f, false),
            "melee pursuit enters stance at striking distance");
        meleeRange.EnterMeleeStance();
        Expect(meleeRange.ShouldHoldMeleeStance(4.0f, true) &&
            meleeRange.attackTimer >= 0.30f,
            "entering melee guard holds the pose and delays the first punch");
        meleeRange.stanceTimeRemaining = 0.0f;
        Expect(meleeRange.ShouldHoldMeleeStance(1.65f * 1.65f, true) &&
            !meleeRange.ShouldHoldMeleeStance(1.65f * 1.65f, false),
            "small target movements do not flip stance back to pursuit");
        Expect(!meleeRange.ShouldHoldMeleeStance(1.90f * 1.90f, true),
            "pursuit resumes once the target leaves the stance exit range");

        GameTimer gameTimer;
        Expect(gameTimer.Update(0.5f) == 0.5f &&
            gameTimer.GetTotalSeconds() == 0.5,
            "game clock advances by the scaled simulation delta");
        gameTimer.SetTimeScale(2.0f);
        Expect(gameTimer.Update(0.25f) == 0.5f &&
            gameTimer.GetTotalSeconds() == 1.0,
            "game clock time scale changes both delta and total time");
        gameTimer.SetPaused(true);
        Expect(gameTimer.Update(1.0f) == 0.0f &&
            gameTimer.GetTotalSeconds() == 1.0,
            "paused game clock freezes simulation time");
        gameTimer.Reset(3.0);
        Expect(!gameTimer.IsPaused() && gameTimer.GetTimeScale() == 1.0f &&
            gameTimer.GetTotalSeconds() == 3.0,
            "game clock reset starts a clean deterministic play session");
        gameTimer.SetTimeScale(-5.0f);
        Expect(gameTimer.GetTimeScale() == 0.0f,
            "game clock rejects a negative time scale");
        gameTimer.SetTimeScale((std::numeric_limits<float>::quiet_NaN)());
        Expect(gameTimer.GetTimeScale() == 1.0f &&
            gameTimer.Update((std::numeric_limits<float>::infinity)()) == 0.0f,
            "game clock contains non-finite timing input");
        gameTimer.Reset((std::numeric_limits<double>::quiet_NaN)());
        Expect(gameTimer.GetTotalSeconds() == 0.0,
            "game clock rejects a non-finite reset time");

        const MeleeActionJson::json poseProfile = {
            { "pose_keys", MeleeActionJson::json::array({
                {
                    { "clip", "Kevin_Walk" },
                    { "bone", "mixamorig:Spine" },
                    { "variant", -1 },
                    { "time", 0.25f },
                    { "position", { 1.0f, 2.0f, 3.0f } },
                    { "rotation", { 10.0f, 20.0f, 30.0f } }
                },
                {
                    { "clip", "Kevin_Walk" },
                    { "bone", "mixamorig:Head" },
                    { "time", (std::numeric_limits<float>::quiet_NaN)() }
                },
                {
                    { "clip", "Kevin_Walk" },
                    { "bone", "mixamorig:LeftHand" },
                    { "time", 0.5f },
                    { "position", {
                        (std::numeric_limits<float>::infinity)(), 0.0f, 0.0f } }
                },
                {
                    { "clip", "Kevin_Walk" },
                    { "bone", "mixamorig:RightHand" },
                    { "time", 0.75f },
                    { "rotation", { 0.0f,
                        (std::numeric_limits<float>::quiet_NaN)(), 0.0f } }
                },
                {
                    { "clip", "Kevin_Walk" },
                    { "bone", "mixamorig:LeftArm" },
                    { "variant", "bad" },
                    { "time", 0.2f }
                },
                {
                    { "clip", "Kevin_Walk" },
                    { "bone", "mixamorig:RightArm" },
                    { "time", "bad" }
                }
            }) },
            { "first_person_pose_keys", MeleeActionJson::json::array({
                {
                    { "clip", "Kevin_Melee_Jab_L" },
                    { "bone", "mixamorig:LeftHand" },
                    { "variant", 2 },
                    { "time", 0.4f },
                    { "position", { -0.1f, 0.2f, 0.3f } },
                    { "rotation", { -5.0f, 15.0f, 25.0f } }
                }
            }) },
            { "fist_keys", MeleeActionJson::json::array({
                {
                    { "clip", "Kevin_Walk" }, { "variant", -1 },
                    { "time", 0.3f }, { "right_hand", true },
                    { "amount", 1.5f }
                },
                {
                    { "clip", "Kevin_Walk" }, { "time", 0.4f },
                    { "right_hand", "bad" }, { "amount", 0.5f }
                },
                {
                    { "clip", "Kevin_Walk" }, { "time", 0.5f },
                    { "amount", (std::numeric_limits<float>::quiet_NaN)() }
                }
            }) },
            { "first_person_fist_keys", MeleeActionJson::json::array({
                {
                    { "clip", "Kevin_Melee_Jab_L" }, { "variant", 2 },
                    { "time", 0.4f }, { "right_hand", false },
                    { "amount", -0.75f }
                }
            }) }
        };

        const fs::path animationConfigDirectory =
            sandbox / "assets" / "config" / "animations";
        fs::create_directories(animationConfigDirectory);
        const MeleeActionJson::json diskPoseProfile = {
            { "pose_keys", MeleeActionJson::json::array({
                poseProfile["pose_keys"].front() }) },
            { "first_person_pose_keys", MeleeActionJson::json::array({
                poseProfile["first_person_pose_keys"].front() }) },
            { "fist_keys", poseProfile["fist_keys"] },
            { "first_person_fist_keys", poseProfile["first_person_fist_keys"] }
        };
        WriteTextFile(animationConfigDirectory / "pose_contract.json",
            diskPoseProfile.dump(2));

        AnimationComponent filteredPoseAnimation;
        Expect(MeleeActionJson::ReadPoseKeys(
                poseProfile, filteredPoseAnimation, "pose_keys") &&
            filteredPoseAnimation.poseKeys.size() == 1 &&
            filteredPoseAnimation.poseKeys.front().bone == "mixamorig:Spine",
            "pose key parsing rejects malformed and non-finite transforms");
        Expect(MeleeActionJson::ReadFistKeys(
                poseProfile, filteredPoseAnimation, "fist_keys") &&
            filteredPoseAnimation.fistKeys.size() == 1 &&
            filteredPoseAnimation.fistKeys.front().rightHand &&
            filteredPoseAnimation.fistKeys.front().amount == 1.0f,
            "fist key parsing rejects malformed values and clamps the controller");

        const MeleeActionJson::json punchIKProfile = {
            { "upper_body_root", "mixamorig:Spine1" },
            { "actions", MeleeActionJson::json::array({
                {
                    { "id", "unarmed_punch" },
                    { "type", "weighted_punch" },
                    { "requires_guard", true },
                    { "base_world_clip", "Kevin_Melee_Guard" }
                }
            }) },
            { "punch_variants", MeleeActionJson::json::array({
                {
                    { "name", "NPC Jab" },
                    { "world_clip", "Kevin_Melee_Jab_L" },
                    { "right_hand", false },
                    { "ik_strength", 1.25f },
                    { "fist_offset", { 0.01f, -0.02f, 0.03f } },
                    { "hand_rotation", { 15.0f, -25.0f, 35.0f } },
                    { "aim_offset", { -0.04f, 0.05f, 0.06f } },
                    { "elbow_pole_offset", { 0.2f, -0.1f, 0.3f } },
                    { "arm_extension", 1.5f },
                    { "ik_start_phase", 0.2f },
                    { "ik_end_phase", 0.8f }
                }
            }) }
        };
        AnimationComponent punchIKAnimation;
        MeleeActionJson::Read(punchIKProfile, punchIKAnimation,
            "punch_variants");
        Expect(punchIKAnimation.punchVariants.size() == 1 &&
            punchIKAnimation.upperBodyRoot == "mixamorig:Spine1" &&
            punchIKAnimation.punchVariants.front().ikStrength == 1.0f &&
            punchIKAnimation.punchVariants.front().fistOffset.y == -0.02f &&
            punchIKAnimation.punchVariants.front().handRotation.z == 35.0f &&
            punchIKAnimation.punchVariants.front().aimOffset.x == -0.04f &&
            punchIKAnimation.punchVariants.front().elbowPoleOffset.z == 0.3f &&
            punchIKAnimation.punchVariants.front().armExtension == 0.99f &&
            punchIKAnimation.punchVariants.front().ikStartPhase == 0.2f &&
            punchIKAnimation.punchVariants.front().ikEndPhase == 0.8f,
            "punch aim, wrist, and elbow IK tuning load per variant");
        Expect(punchIKAnimation.meleeActions.attackBaseWorldClip ==
                "Kevin_Melee_Guard",
            "combat profile loads the full-body base clip under attacks");
        MeleeActionJson::json savedPunchIKProfile;
        MeleeActionJson::Write(savedPunchIKProfile, punchIKAnimation,
            "punch_variants");
        Expect(savedPunchIKProfile["punch_variants"][0]["ik_strength"] == 1.0f &&
            savedPunchIKProfile["upper_body_root"] == "mixamorig:Spine1" &&
            savedPunchIKProfile["punch_variants"][0]["fist_offset"][0] == 0.01f &&
            savedPunchIKProfile["punch_variants"][0]["hand_rotation"][1] == -25.0f &&
            savedPunchIKProfile["punch_variants"][0]["aim_offset"][2] == 0.06f &&
            savedPunchIKProfile["punch_variants"][0]["elbow_pole_offset"][0] == 0.2f &&
            savedPunchIKProfile["punch_variants"][0]["arm_extension"] == 0.99f &&
            savedPunchIKProfile["punch_variants"][0]["ik_start_phase"] == 0.2f &&
            savedPunchIKProfile["punch_variants"][0]["ik_end_phase"] == 0.8f,
            "punch IK tuning survives profile serialization");
        Expect(savedPunchIKProfile["actions"][1]["base_world_clip"] ==
                "Kevin_Melee_Guard",
            "combat profile saves the full-body base clip under attacks");

        {
            using namespace DirectX;
            const XMVECTOR shoulder = XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f);
            const XMVECTOR elbow = XMVectorSet(0.0f, -0.5f, 0.25f, 1.0f);
            const XMVECTOR wrist = XMVectorSet(0.0f, 0.0f, 1.0f, 1.0f);
            const XMVECTOR target = XMVectorSet(0.0f, 0.0f, 0.9f, 1.0f);
            const XMVECTOR poleDown = XMVectorSet(0.0f, -1.0f, 0.0f, 1.0f);
            const XMVECTOR poleUp = XMVectorSet(0.0f, 1.0f, 0.0f, 1.0f);
            XMVECTOR elbowDown{};
            XMVECTOR wristDown{};
            XMVECTOR elbowUp{};
            XMVECTOR wristUp{};
            const bool solvedDown = TwoBoneIK::Solve(shoulder, elbow, wrist,
                target, elbowDown, wristDown, &poleDown);
            const bool solvedUp = TwoBoneIK::Solve(shoulder, elbow, wrist,
                target, elbowUp, wristUp, &poleUp);
            Expect(solvedDown && solvedUp &&
                XMVectorGetY(elbowDown) < -0.01f &&
                XMVectorGetY(elbowUp) > 0.01f,
                "two-bone IK pole direction rotates the elbow bend plane");
        }

        AnimationComponent worldPoseAnimation;
        AnimationComponent firstPersonPoseAnimation;
        bool loadedWorldProfile = false;
        bool loadedFirstPersonProfile = false;
        {
            ScopedCurrentDirectory profileRoot(sandbox);
            loadedWorldProfile = MeleeActionJson::LoadProfile(
                "pose_contract", worldPoseAnimation, false);
            loadedFirstPersonProfile = MeleeActionJson::LoadProfile(
                "pose_contract", firstPersonPoseAnimation, true);
        }
        Expect(loadedWorldProfile && worldPoseAnimation.poseKeys.size() == 1 &&
            worldPoseAnimation.poseKeys.front().clip == "Kevin_Walk" &&
            worldPoseAnimation.poseKeys.front().bone == "mixamorig:Spine" &&
            worldPoseAnimation.poseKeys.front().position.y == 2.0f,
            "world profile loading selects third-person pose keys");
        Expect(worldPoseAnimation.fistKeys.size() == 1 &&
            worldPoseAnimation.fistKeys.front().clip == "Kevin_Walk" &&
            worldPoseAnimation.fistKeys.front().rightHand,
            "world profile loading selects third-person fist keys");
        Expect(loadedFirstPersonProfile &&
            firstPersonPoseAnimation.poseKeys.size() == 1 &&
            firstPersonPoseAnimation.poseKeys.front().clip ==
                "Kevin_Melee_Jab_L" &&
            firstPersonPoseAnimation.poseKeys.front().variant == 2 &&
            worldPoseAnimation.poseKeys.front().clip !=
                firstPersonPoseAnimation.poseKeys.front().clip,
            "first-person pose keys load from their own profile section");
        Expect(firstPersonPoseAnimation.fistKeys.size() == 1 &&
            firstPersonPoseAnimation.fistKeys.front().clip ==
                "Kevin_Melee_Jab_L" &&
            !firstPersonPoseAnimation.fistKeys.front().rightHand &&
            firstPersonPoseAnimation.fistKeys.front().amount == -0.75f,
            "first-person fist keys load from their own profile section");

        AnimationComponent unchangedPoseAnimation;
        unchangedPoseAnimation.poseKeys.push_back(
            { "Existing", "ExistingBone", -1, 0.1f, {}, {} });
        Expect(!MeleeActionJson::ReadPoseKeys(
                poseProfile, unchangedPoseAnimation, "missing_pose_keys") &&
            unchangedPoseAnimation.poseKeys.size() == 1 &&
            unchangedPoseAnimation.poseKeys.front().clip == "Existing",
            "a missing pose section does not erase scene-authored keys");

        ECSRegistry inventoryRegistry;
        const Entity inventoryOwner = inventoryRegistry.CreateEntity();
        std::array<Entity, 4> testWeapons{};
        for (Entity& weapon : testWeapons)
        {
            weapon = inventoryRegistry.CreateEntity();
            inventoryRegistry.AddComponent<WeaponComponent>(
                weapon, WeaponComponent{});
        }

        Expect(InventorySystem::EnsureInventory(
            inventoryRegistry, inventoryOwner) != nullptr,
            "inventory creates a fixed three-slot container for a valid owner");
        for (std::size_t slot = 0; slot < InventoryComponent::SlotCount; ++slot)
        {
            const InventoryOperation pickup = InventorySystem::PickupWeapon(
                inventoryRegistry, inventoryOwner, testWeapons[slot]);
            Expect(pickup && pickup.slot == slot,
                "inventory stores a weapon in the next available slot");
        }
        Expect(
            InventorySystem::PickupWeapon(
                inventoryRegistry,
                inventoryOwner,
                testWeapons.back()).status == InventoryStatus::InventoryFull,
            "inventory refuses a fourth weapon without losing the world item");

        const InventoryOperation selected = InventorySystem::SelectSlot(
            inventoryRegistry, inventoryOwner, 1);
        const auto* equippedAfterSelection =
            inventoryRegistry.GetComponent<EquippedWeaponComponent>(inventoryOwner);
        Expect(selected && equippedAfterSelection &&
            equippedAfterSelection->weapon == testWeapons[1],
            "inventory selection synchronizes the equipped weapon link");

        const InventoryOperation dropped = InventorySystem::DropActive(
            inventoryRegistry, inventoryOwner);
        const auto* inventoryAfterDrop =
            inventoryRegistry.GetComponent<InventoryComponent>(inventoryOwner);
        const auto* equippedAfterDrop =
            inventoryRegistry.GetComponent<EquippedWeaponComponent>(inventoryOwner);
        Expect(dropped && inventoryAfterDrop &&
            inventoryAfterDrop->GetItem(1) == INVALID_ENTITY &&
            equippedAfterDrop && equippedAfterDrop->weapon == testWeapons[0] &&
            !inventoryRegistry.HasComponent<WeaponOwnerComponent>(testWeapons[1]),
            "dropping a weapon clears ownership and selects the next stored rifle");

        ECSRegistry powerRegistry;
        const Entity generatorEntity = powerRegistry.CreateEntity();
        GeneratorComponent generator{};
        generator.isOnline = true;
        generator.currentOutputMw = 20.0f;
        generator.targetOutputMw = 20.0f;
        generator.deuteriumKg = 10.0f;
        generator.tritiumKg = 10.0f;
        powerRegistry.AddComponent<GeneratorComponent>(
            generatorEntity, generator);
        powerRegistry.AddComponent<ActiveComponent>(
            generatorEntity, ActiveComponent{});

        const Entity consumerEntity = powerRegistry.CreateEntity();
        PowerConsumerComponent consumer{};
        consumer.requiredMw = 5.0f;
        powerRegistry.AddComponent<PowerConsumerComponent>(
            consumerEntity, consumer);
        powerRegistry.AddComponent<ActiveComponent>(
            consumerEntity, ActiveComponent{});

        ShipPowerGridSystem::Update(powerRegistry, 0.1f);
        Expect(powerRegistry.GetComponent<PowerConsumerComponent>(consumerEntity)
            ->hasPower,
            "an active generator supplies an active power consumer");

        const float fuelBeforeDisable =
            powerRegistry.GetComponent<GeneratorComponent>(generatorEntity)
            ->deuteriumKg;
        powerRegistry.RemoveComponent<ActiveComponent>(generatorEntity);
        GeneratorSystem::Update(powerRegistry, 1.0f);
        ShipPowerGridSystem::Update(powerRegistry, 1.0f);
        const auto* disabledGenerator =
            powerRegistry.GetComponent<GeneratorComponent>(generatorEntity);
        const auto* unpoweredConsumer =
            powerRegistry.GetComponent<PowerConsumerComponent>(consumerEntity);
        Expect(disabledGenerator && unpoweredConsumer &&
            disabledGenerator->currentOutputMw == 0.0f &&
            disabledGenerator->deuteriumKg == fuelBeforeDisable &&
            !unpoweredConsumer->hasPower,
            "an inactive generator neither burns fuel nor supplies power");

        powerRegistry.RemoveComponent<ActiveComponent>(consumerEntity);
        ShipPowerGridSystem::Update(powerRegistry, 0.1f);
        Expect(!powerRegistry.GetComponent<PowerConsumerComponent>(consumerEntity)
            ->hasPower,
            "an inactive consumer is excluded and its runtime power state is reset");

        ECSRegistry oxygenRegistry;
        const Entity oxygenGeneratorEntity = oxygenRegistry.CreateEntity();
        OxygenGeneratorComponent oxygenGenerator{};
        oxygenGenerator.enabled = true;
        oxygenGenerator.hasPower = true;
        oxygenGenerator.oxygenPerSecond = 0.25f;
        oxygenRegistry.AddComponent<OxygenGeneratorComponent>(
            oxygenGeneratorEntity, oxygenGenerator);
        oxygenRegistry.AddComponent<ActiveComponent>(
            oxygenGeneratorEntity, ActiveComponent{});

        const Entity roomEntity = oxygenRegistry.CreateEntity();
        RoomComponent room{};
        room.isActive = true;
        room.oxygen = 0.0f;
        room.pressure = 1.0f;
        oxygenRegistry.AddComponent<RoomComponent>(roomEntity, room);
        oxygenRegistry.AddComponent<ActiveComponent>(roomEntity, ActiveComponent{});
        OxygenGeneratorSystem::Update(oxygenRegistry, 1.0f);
        const float oxygenAfterActiveUpdate =
            oxygenRegistry.GetComponent<RoomComponent>(roomEntity)->oxygen;
        Expect(oxygenAfterActiveUpdate > 0.0f,
            "an active oxygen generator restores an active room");

        oxygenRegistry.RemoveComponent<ActiveComponent>(oxygenGeneratorEntity);
        OxygenGeneratorSystem::Update(oxygenRegistry, 1.0f);
        Expect(oxygenRegistry.GetComponent<RoomComponent>(roomEntity)->oxygen ==
            oxygenAfterActiveUpdate,
            "an inactive oxygen generator produces no atmosphere");

        ECSRegistry staminaRegistry;
        const Entity staminaEntity = staminaRegistry.CreateEntity();
        CharacterVitalsComponent staminaVitals{};
        staminaVitals.stamina = 1.0f;
        staminaVitals.staminaRecoveryPerSecond = 10.0f;
        staminaVitals.staminaDrainPerSecond = 20.0f;
        CharacterMovement staminaMovement{};
        staminaMovement.wantsRun = true;
        staminaMovement.isRunning = false;
        staminaRegistry.AddComponent<CharacterVitalsComponent>(
            staminaEntity, staminaVitals);
        staminaRegistry.AddComponent<CharacterMovement>(
            staminaEntity, staminaMovement);
        staminaRegistry.AddComponent<ActiveComponent>(
            staminaEntity, ActiveComponent{});

        PlayerVitalsSystem::Update(staminaRegistry, 0.5f);
        Expect(staminaRegistry.GetComponent<CharacterVitalsComponent>(
            staminaEntity)->stamina == 6.0f,
            "stamina recovers when sprint is requested but cannot run");

        staminaRegistry.GetComponent<CharacterMovement>(staminaEntity)
            ->isRunning = true;
        PlayerVitalsSystem::Update(staminaRegistry, 0.25f);
        Expect(staminaRegistry.GetComponent<CharacterVitalsComponent>(
            staminaEntity)->stamina == 1.0f,
            "stamina drains while the character is actually running");

        FileSystem invalidFileSystem(fs::path{});
        Expect(invalidFileSystem.GetRootPath().empty(),
            "an empty root is rejected instead of resolving to the working directory");
        Expect(!invalidFileSystem.CreateDirectory("unexpected"),
            "operations fail when the root is invalid");

        FileSystem fileSystem(root);
        Expect(fs::is_directory(fileSystem.GetRootPath()),
            "constructor creates and canonicalizes the root directory");

        Expect(fileSystem.CreateDirectory("textures/ui"),
            "directory creation works inside the root");
        Expect(fs::is_directory(root / "textures" / "ui"),
            "created directory stays inside the root");

        WriteTextFile(root / "textures" / "ui" / "Button.TXT", "button");
        WriteTextFile(outside / "keep.txt", "outside");
        fileSystem.ScanFileSystem();

        Expect(fileSystem.GetFilesByExtension("txt").size() == 1,
            "extension lookup is case-insensitive");
        Expect(fileSystem.GetEntriesInDirectory("textures/ui").size() == 1,
            "directory listing returns direct children only");

        Expect(!fileSystem.CreateDirectory("../escaped"),
            "parent traversal is rejected for directory creation");
        Expect(!fileSystem.CreateDirectory(outside / "absolute"),
            "absolute paths are rejected for directory creation");
        Expect(!fileSystem.DeleteFile("../outside/keep.txt"),
            "parent traversal is rejected for file deletion");
        Expect(!fileSystem.DeleteFile(outside / "keep.txt"),
            "absolute paths are rejected for file deletion");
        Expect(!fileSystem.DeleteDirectory(outside),
            "absolute paths are rejected for recursive deletion");
        Expect(!fileSystem.DeleteDirectory("."),
            "the project root itself cannot be deleted");
        Expect(fs::exists(outside / "keep.txt"),
            "rejected operations leave outside data untouched");

        std::error_code symlinkError;
        fs::create_directory_symlink(outside, root / "outside_link", symlinkError);
        if (!symlinkError)
        {
            Expect(!fileSystem.DeleteFile("outside_link/keep.txt"),
                "a symlink cannot escape the project root");
            Expect(!fileSystem.DeleteDirectory("outside_link"),
                "an outside directory symlink cannot be recursively deleted");
            Expect(!fileSystem.CreateDirectory("outside_link/escaped"),
                "directory creation cannot escape through a symlink");
            Expect(fs::exists(outside / "keep.txt"),
                "symlink escape rejection preserves the target");
        }
        else
        {
            std::cout << "[SKIP] symlink escape test (OS privilege unavailable)\n";
        }

        Expect(fileSystem.DeleteFile("textures/ui/Button.TXT"),
            "file deletion works inside the root");
        Expect(fileSystem.DeleteDirectory("textures"),
            "recursive directory deletion works inside the root");
        Expect(!fs::exists(root / "textures"),
            "deleted in-root directory is gone");

        JobSystem jobSystem;
        std::atomic<int> completedJobs = 0;
        Expect(!jobSystem.SubmitJob([&completedJobs] { ++completedJobs; }),
            "a job system rejects work before initialization");
        Expect(!jobSystem.Initialize(0),
            "a job system rejects a non-positive worker count");
        Expect(jobSystem.Initialize(2),
            "a job system starts worker threads");

        bool acceptedAllJobs = true;
        for (int jobIndex = 0; jobIndex < 8; ++jobIndex)
        {
            acceptedAllJobs = jobSystem.SubmitJob(
                [&completedJobs] { ++completedJobs; }) && acceptedAllJobs;
        }
        Expect(acceptedAllJobs,
            "a running job system accepts work");
        jobSystem.Wait();
        Expect(completedJobs.load() == 8,
            "worker threads complete all queued work");

        jobSystem.Shutdown();
        Expect(!jobSystem.SubmitJob([&completedJobs] { ++completedJobs; }),
            "a shut-down job system rejects new work");
        Expect(jobSystem.Initialize(2),
            "a job system can be initialized again after shutdown");
        Expect(jobSystem.SubmitJob([&completedJobs] { ++completedJobs; }),
            "a reinitialized job system accepts work");
        jobSystem.Wait();
        Expect(completedJobs.load() == 9,
            "a reinitialized job system executes work");
        jobSystem.Shutdown();
    }
    catch (const std::exception& exception)
    {
        std::cerr << "[FATAL] " << exception.what() << '\n';
        return 2;
    }

    // Регрессия: NPC должны расходиться даже при полностью совпавших центрах.
    const auto overlapA = NpcPairSeparation(1, 2, 0.0f, 0.0f, 1.4f);
    const auto overlapB = NpcPairSeparation(2, 1, 0.0f, 0.0f, 1.4f);
    Expect(overlapA.x < 0.0f && overlapB.x > 0.0f && overlapA.x == -overlapB.x,
        "overlapping NPCs choose opposite finite separation directions");
    const auto distant = NpcPairSeparation(1, 2, 3.0f, 0.0f, 1.4f);
    Expect(distant.x == 0.0f && distant.z == 0.0f, "distant NPCs do not alter each other's route");
    const auto close = NpcPairSeparation(1, 2, 0.5f, -0.2f, 1.4f);
    Expect(close.x > 0.0f && close.z < 0.0f, "crowd correction points away from the neighbor");
    Expect(!NpcCombatDecisionRules::NeedsNewAngle(true, false),
        "clear firing position is held instead of periodic unnecessary flanking");
    Expect(NpcCombatDecisionRules::NeedsNewAngle(false, false),
        "lost personal sight permits a new firing angle");
    Expect(NpcCombatDecisionRules::NeedsNewAngle(true, true),
        "incoming damage permits repositioning despite visible target");
    CharacterMovement combatMovement{};
    combatMovement.isMoving = true;
    combatMovement.locomotionState = PlayerLocomotionState::Walk;
    Expect(NpcCombatDecisionRules::CanUseMovingFire(
            NpcState::Chasing, true, combatMovement),
        "visible target can be fired on while walking along a chase route");
    Expect(!NpcCombatDecisionRules::CanUseMovingFire(
            NpcState::Chasing, false, combatMovement),
        "radio contact alone does not permit moving fire");
    Expect(NpcCombatDecisionRules::CanUseMovingFire(
            NpcState::TakingCover, true, combatMovement),
        "visible target can be fired on during a short cover walk");
    Expect(!NpcCombatDecisionRules::CanUseMovingFire(
            NpcState::Searching, true, combatMovement),
        "ordinary search movement does not permit speculative fire");
    combatMovement.locomotionState = PlayerLocomotionState::Run;
    Expect(NpcCombatDecisionRules::IsSprinting(combatMovement) &&
        !NpcCombatDecisionRules::CanUseMovingFire(
            NpcState::TakingCover, true, combatMovement),
        "sprint locomotion precludes shooting toward a visible target");
    combatMovement.locomotionState = PlayerLocomotionState::Walk;
    combatMovement.isRunning = true;
    Expect(!NpcCombatDecisionRules::CanUseMovingFire(
            NpcState::Chasing, true, combatMovement),
        "a stale walk pose does not allow a shot while the movement is running");

    NpcCombatModulesComponent minimalModules;
    Expect(minimalModules.perception && minimalModules.engagement &&
        minimalModules.pursuit && minimalModules.stationaryFire,
        "new NPC combat modules start with the complete minimal duel");
    Expect(!minimalModules.search && !minimalModules.coverSelection &&
        !minimalModules.peekCycle && !minimalModules.movingFire,
        "advanced combat modules start disabled for isolated testing");

    minimalModules.ApplyPreset(NpcCombatModulePreset::CoverAndPeek);
    Expect(minimalModules.coverSelection && minimalModules.peekCycle &&
        minimalModules.incomingFireReaction,
        "cover preset enables the complete protected peek dependency chain");
    Expect(!minimalModules.coverReposition && minimalModules.dynamicCover &&
        !minimalModules.movingFire,
        "cover preset enables dynamic geometry while keeping unrelated advanced modules disabled");

    minimalModules.ApplyPreset(NpcCombatModulePreset::FullIndividual);
    Expect(minimalModules.search && minimalModules.automaticTactics &&
        minimalModules.coverReposition && minimalModules.dynamicCover &&
        minimalModules.movingFire,
        "full individual preset enables every individual combat layer");
    Expect(!minimalModules.squadTactics,
        "full individual preset keeps squad coordination disabled");
    const auto individualMask = minimalModules.EnabledMask();
    minimalModules.ApplyPreset(NpcCombatModulePreset::Squad);
    Expect(minimalModules.EnabledMask() ==
        (individualMask | NpcCombatModuleBit(NpcCombatModule::SquadTactics)),
        "squad and full individual presets differ only in coordination");
    Expect(!minimalModules.pairWander && minimalModules.squadRadio,
        "the squad preset keeps experimental joint roaming opt-in while enabling radio captions");
    minimalModules.pairWander = true;
    minimalModules.ApplyPreset(NpcCombatModulePreset::FullIndividual);
    Expect(!minimalModules.pairWander && !minimalModules.squadRadio,
        "switching back to individual clears both squad experiments");

    minimalModules.ApplyPreset(NpcCombatModulePreset::ManualSandbox);
    Expect(minimalModules.EnabledMask() == 0,
        "manual sandbox disables all autonomous combat modules");

    minimalModules.ApplyPreset(NpcCombatModulePreset::Legacy);
    Expect(minimalModules.squadTactics && minimalModules.search &&
        minimalModules.coverSelection && minimalModules.movingFire,
        "legacy preset preserves all previously available combat layers");

    NpcCombatModulesComponent debugOverrideModules;
    debugOverrideModules.ApplyPreset(NpcCombatModulePreset::ManualSandbox);
    Expect(!debugOverrideModules.IsEnabled(NpcCombatModule::PeekCycle) &&
        !debugOverrideModules.IsOperational(NpcCombatModule::PeekCycle),
        "a disabled combat module is not operational without a debug override");

    const std::uint32_t forcedCoverMask =
        NpcCombatModuleBit(NpcCombatModule::CoverSelection) |
        NpcCombatModuleBit(NpcCombatModule::PeekCycle);
    debugOverrideModules.ForceForDebug(forcedCoverMask, 1.5f);
    Expect(!debugOverrideModules.IsEnabled(NpcCombatModule::CoverSelection) &&
        !debugOverrideModules.IsEnabled(NpcCombatModule::PeekCycle),
        "a debug override does not mutate the saved automatic module settings");
    Expect(debugOverrideModules.IsOperational(
            NpcCombatModule::CoverSelection) &&
        debugOverrideModules.IsOperational(NpcCombatModule::PeekCycle),
        "a debug override makes every requested module temporarily operational");
    Expect(!debugOverrideModules.IsOperational(NpcCombatModule::Search) &&
        !debugOverrideModules.IsOperational(NpcCombatModule::MovingFire),
        "a debug override does not enable unrelated combat modules");
    Expect(debugOverrideModules.runtimeForcedMask == forcedCoverMask &&
        std::fabs(debugOverrideModules.runtimeForcedTime - 1.5f) < 0.0001f,
        "a debug override records the requested mask and finite duration");

    debugOverrideModules.ClearDebugOverride();
    Expect(debugOverrideModules.runtimeForcedMask == 0 &&
        debugOverrideModules.runtimeForcedTime == 0.0f &&
        !debugOverrideModules.IsOperational(NpcCombatModule::PeekCycle),
        "clearing a debug override immediately restores the disabled state");

    NpcCombatModulesComponent invalidDebugDurationModules;
    invalidDebugDurationModules.ApplyPreset(
        NpcCombatModulePreset::ManualSandbox);
    invalidDebugDurationModules.ForceForDebug(
        NpcCombatModuleBit(NpcCombatModule::Search), -1.0f);
    Expect(invalidDebugDurationModules.runtimeForcedMask == 0 &&
        invalidDebugDurationModules.runtimeForcedTime == 0.0f &&
        !invalidDebugDurationModules.IsOperational(NpcCombatModule::Search),
        "a negative debug duration leaves no dormant forced-module bits");
    invalidDebugDurationModules.ForceForDebug(
        NpcCombatModuleBit(NpcCombatModule::MovingFire),
        (std::numeric_limits<float>::infinity)());
    Expect(invalidDebugDurationModules.runtimeForcedMask == 0 &&
        invalidDebugDurationModules.runtimeForcedTime == 0.0f &&
        !invalidDebugDurationModules.IsOperational(NpcCombatModule::MovingFire),
        "a non-finite debug duration is rejected without a latent override");

    NpcCombatModulesComponent presetDuringDebugOverride;
    presetDuringDebugOverride.ApplyPreset(
        NpcCombatModulePreset::ManualSandbox);
    presetDuringDebugOverride.ForceForDebug(
        NpcCombatModuleBit(NpcCombatModule::PeekCycle), 2.0f);
    presetDuringDebugOverride.ApplyPreset(
        NpcCombatModulePreset::MinimalDuel);
    Expect(!presetDuringDebugOverride.IsEnabled(NpcCombatModule::PeekCycle) &&
        !presetDuringDebugOverride.IsOperational(NpcCombatModule::PeekCycle) &&
        presetDuringDebugOverride.runtimeForcedMask == 0 &&
        presetDuringDebugOverride.IsOperational(NpcCombatModule::Perception),
        "applying a preset clears temporary overrides and restores a clean baseline");

    NpcCombatModulesComponent expiringDebugOverride;
    expiringDebugOverride.ApplyPreset(NpcCombatModulePreset::ManualSandbox);
    expiringDebugOverride.ForceForDebug(
        NpcCombatModuleBit(NpcCombatModule::Pursuit), 1.0f);
    expiringDebugOverride.TickDebugOverride(0.4f);
    Expect(expiringDebugOverride.IsOperational(NpcCombatModule::Pursuit) &&
        std::fabs(expiringDebugOverride.runtimeForcedTime - 0.6f) < 0.0001f,
        "a forced module remains operational until its debug duration expires");
    expiringDebugOverride.TickDebugOverride(0.6f);
    Expect(!expiringDebugOverride.IsOperational(NpcCombatModule::Pursuit) &&
        expiringDebugOverride.runtimeForcedMask == 0,
        "an expired debug override clears its mask instead of leaving latent state");

    Expect(NpcCombatModuleOperational(
            static_cast<const NpcCombatModulesComponent*>(nullptr),
            NpcCombatModule::SquadTactics),
        "an NPC without the modular component retains legacy operational behavior");

    NPCCombatComponent forgottenCombatMemory;
    forgottenCombatMemory.targetEntity = 77;
    forgottenCombatMemory.targetVisible = true;
    forgottenCombatMemory.hasLastKnownPosition = true;
    forgottenCombatMemory.searchPlanReady = true;
    forgottenCombatMemory.investigatingPrediction = true;
    forgottenCombatMemory.rangedAimTime = 3.0f;
    forgottenCombatMemory.ForgetTarget();
    Expect(forgottenCombatMemory.targetEntity == INVALID_ENTITY &&
        !forgottenCombatMemory.targetVisible &&
        !forgottenCombatMemory.hasLastKnownPosition &&
        !forgottenCombatMemory.searchPlanReady &&
        !forgottenCombatMemory.investigatingPrediction &&
        forgottenCombatMemory.rangedAimTime == 0.0f,
        "forgetting a combat target clears vision, search and aiming memory together");

    NpcTacticalComponent coverLifecycle;
    coverLifecycle.failedPeekCount = 4;
    coverLifecycle.completedPeekCount = 3;
    coverLifecycle.phaseTimer = 9.0f;
    NpcCoverLifecycle::Assign(
        coverLifecycle,
        91,
        false,
        { 1.0f, 2.0f, 3.0f },
        { 2.0f, 2.0f, 3.0f },
        true,
        { 0.0f, 2.0f, 0.0f },
        true);
    Expect(coverLifecycle.reservedCover == 91 &&
        coverLifecycle.debugForcedCover &&
        coverLifecycle.debugForcedCoverAction &&
        coverLifecycle.failedPeekCount == 0 &&
        coverLifecycle.completedPeekCount == 0 &&
        coverLifecycle.phaseTimer == 0.0f,
        "automatic and debug cover assignment share one clean lifecycle reset");
    NpcCoverLifecycle::Clear(coverLifecycle);
    Expect(coverLifecycle.reservedCover == INVALID_ENTITY &&
        !coverLifecycle.dynamicCoverActive &&
        !coverLifecycle.debugForcedCover &&
        !coverLifecycle.debugForcedCoverAction,
        "clearing a forced cover removes both ownership and action markers");

    Expect(NpcCoverReservations::IsLiveClaim(true, 100.0f, 100, false) &&
        NpcCoverReservations::IsLiveClaim(true, 100.0f, INVALID_ENTITY, true),
        "living NPCs can reserve both authored and dynamic cover");
    Expect(!NpcCoverReservations::IsLiveClaim(false, 100.0f, 100, false) &&
        !NpcCoverReservations::IsLiveClaim(true, 0.0f, 100, false) &&
        !NpcCoverReservations::IsLiveClaim(true, 100.0f, INVALID_ENTITY, false),
        "inactive, dead and unassigned NPCs do not reserve cover");
    constexpr NpcCoverReservations::Capsule arenaCapsule{0.4f, 1.4f};
    const DirectX::XMFLOAT3 centralCover{-2.6f, 3.0f, -1.3f};
    Expect(NpcCoverReservations::Overlaps(
        centralCover, arenaCapsule, {-2.0f, 3.0f, -1.3f}, arenaCapsule) &&
        !NpcCoverReservations::Overlaps(
            centralCover, arenaCapsule, {-1.6f, 3.0f, -1.3f}, arenaCapsule),
        "cover and peek positions prevent overlapping capsules while allowing adjacent positions");
    Expect(!NpcCoverReservations::Overlaps(
        centralCover, arenaCapsule, {-2.6f, 5.5f, -1.3f}, arenaCapsule),
        "cover reservations do not block a separate floor above");

    // Контракт огневой позиции: координата фиксируется один раз, таймер
    // обновляется видимым контактом и полностью очищается перед погоней.
    NpcTacticalComponent engagementPosition;
    engagementPosition.positionCommitDuration = 4.0f;
    NpcEngagementPosition::Refresh(
        &engagementPosition,
        { 1.0f, 0.0f, 2.0f });
    NpcEngagementPosition::Refresh(
        &engagementPosition,
        { 9.0f, 0.0f, 9.0f });
    Expect(engagementPosition.hasEngagementAnchor &&
        engagementPosition.engagementAnchor.x == 1.0f &&
        engagementPosition.engagementAnchor.z == 2.0f &&
        engagementPosition.positionCommitTimer == 4.0f,
        "engagement refresh preserves the original anchor and renews its timer");
    NpcEngagementPosition::Tick(&engagementPosition, 1.5f);
    Expect(NpcEngagementPosition::ShouldHoldAfterSightLoss(
            &engagementPosition) &&
        std::fabs(engagementPosition.positionCommitTimer - 2.5f) < 0.0001f,
        "engagement position survives a short loss of sight");
    NpcEngagementPosition::Release(&engagementPosition);
    Expect(!engagementPosition.hasEngagementAnchor &&
        engagementPosition.positionCommitTimer == 0.0f,
        "leaving the firing position clears its complete lifecycle");

    {
        using DirectX::XMFLOAT3;
        const XMFLOAT3 contact{0.0f, 0.0f, 0.0f};
        const XMFLOAT3 crossing[]{{-4.0f, 0.0f, 0.0f}, {4.0f, 0.0f, 0.0f}};
        const XMFLOAT3 detour[]{{-4.0f, 0.0f, 0.0f}, {-4.0f, 0.0f, 3.0f},
            {4.0f, 0.0f, 3.0f}, {4.0f, 0.0f, 0.0f}};
        const XMFLOAT3 escape[]{{0.9f, 0.0f, 0.0f}, {2.0f, 0.0f, 0.0f}, {4.0f, 0.0f, 0.0f}};
        const XMFLOAT3 otherFloor[]{{-4.0f, 3.0f, 0.0f}, {4.0f, 3.0f, 0.0f}};
        Expect(AssessNpcCoverRoute(crossing, &contact).crossesContact &&
            !AssessNpcCoverRoute(crossing, nullptr).crossesContact,
            "cover route rejects a visible crossing without exposing hidden targets");
        const auto walked = AssessNpcCoverRoute(detour, &contact);
        Expect(!walked.crossesContact && std::abs(walked.length - 14.0f) < 0.001f,
            "cover route follows Detour corners and measures the entire detour");
        Expect(!AssessNpcCoverRoute(escape, &contact).crossesContact &&
            !AssessNpcCoverRoute(otherFloor, &contact).crossesContact,
            "cover route permits escape from a nearby opponent and movement on another floor");
        NPCCombatComponent observer;
        Expect(!observer.RecentRouteContact(),
            "an unobserved corner supplies no enemy position to a cover query");
        observer.ObserveVisibleTarget(contact, 0.0f, false, true);
        observer.targetVisible = true;
        const XMFLOAT3 walkToOpening[]{{-3.5f, 0.0f, 1.0f}, {-0.7f, 0.0f, 1.0f}};
        Expect(AssessNpcCoverRoute(walkToOpening, observer.RecentRouteContact()).crossesContact,
            "a safe waiting position does not legalize an opening beside a seen opponent");
        observer.targetVisible = false;
        observer.TickTargetObservation(1.0f);
        Expect(AssessNpcCoverRoute(walkToOpening, observer.RecentRouteContact()).crossesContact &&
            !AssessNpcCoverRoute(escape, observer.RecentRouteContact()).crossesContact,
            "a brief occlusion retains the old corner but still permits an outward escape");
        observer.TickTargetObservation(0.30f);
        Expect(observer.hasLastKnownPosition && !observer.RecentRouteContact() &&
            !AssessNpcCoverRoute(walkToOpening, observer.RecentRouteContact()).crossesContact,
            "an expired personal sighting cannot keep an opening blocked during search");
        Expect(NpcCoverRouteLengthLimit(true, 28.0f, 100.0f) == 8.0f &&
            NpcCoverRouteLengthLimit(false, 28.0f, 100.0f) == 8.0f &&
            NpcCoverRouteLengthLimit(true, 90.0f, 100.0f) == 8.0f,
            "cover route length cap applies only to wounded NPCs under fire");
    }

    {
        CharacterBodyLayout custom;
        custom.headStart = 0.7f;
        custom.armEnd = 0.9f;
        custom.Normalize();
        Expect(custom.armEnd <= custom.headStart &&
            ClassifyHumanoidBodyHit({0.0f, 1.4f, 0.0f}, 1.8f, custom) == CharacterBodyPart::Head,
            "editable body layout keeps boundaries ordered and changes hit classification");
        bool zonesMatch = true;
        for (const auto& zone : CharacterBodyZones(custom, 1.8f, 0.4f))
        {
            if (zone.maximum.y - zone.minimum.y < 0.001f)
                continue;
            const DirectX::XMFLOAT3 center{(zone.minimum.x + zone.maximum.x) * 0.5f,
                (zone.minimum.y + zone.maximum.y) * 0.5f, 0.0f};
            zonesMatch &= ClassifyHumanoidBodyHit(center, 1.8f, custom) == zone.part;
        }
        Expect(zonesMatch, "editor zone boxes match the damage classifier");
        CharacterBodyDamage body;
        body.ApplyDamage(CharacterBodyPart::LeftArm, 30.0f, 100.0f);
        Expect(body.Damage(CharacterBodyPart::LeftArm) == 30.0f &&
            body.Damage(CharacterBodyPart::RightArm) == 0.0f &&
            body.AimDelayScale(100.0f) > 1.0f && body.MovementScale(100.0f) == 1.0f,
            "localized arm injury changes aiming independently of movement");
        body.ApplyDamage(CharacterBodyPart::RightLeg, 31.0f, 100.0f);
        Expect(!body.CanSprint(100.0f) && body.MovementScale(100.0f) < 1.0f &&
            body.NeedsProtection(100.0f),
            "localized leg injury slows movement and changes protection needs");
        body.ApplyDamage(CharacterBodyPart::RightLeg, 10000.0f, 100.0f);
        Expect(body.Damage(CharacterBodyPart::RightLeg) == 55.0f &&
            body.Severity(CharacterBodyPart::RightLeg, 100.0f) == 1.0f,
            "body injury accumulation saturates at the per-region capacity");
        body.ApplyDamage(CharacterBodyPart::Head, (std::numeric_limits<float>::quiet_NaN)(), 100.0f);
        Expect(body.Damage(CharacterBodyPart::Head) == 0.0f &&
            body.Severity(CharacterBodyPart::Unspecified, 100.0f) == 0.0f,
            "body injury rejects nonfinite damage and invalid region queries");
        Expect(ClassifyHumanoidBodyHit({0.0f, 1.65f, 0.0f}, 1.8f) == CharacterBodyPart::Head &&
            ClassifyHumanoidBodyHit({0.0f, 1.0f, 0.0f}, 1.8f) == CharacterBodyPart::Torso &&
            ClassifyHumanoidBodyHit({-0.35f, 1.0f, 0.0f}, 1.8f) == CharacterBodyPart::RightArm &&
            ClassifyHumanoidBodyHit({0.2f, 0.3f, 0.0f}, 1.8f) == CharacterBodyPart::LeftLeg,
            "capsule hit fallback identifies height and Kevin local side");
        CharacterVitalsComponent impaired;
        impaired.body.ApplyDamage(CharacterBodyPart::Torso, 30.0f, impaired.maxHealth);
        NpcTacticalComponent assault;
        assault.activeStyle = NpcTacticalStyle::Assault;
        Expect(NpcTacticalDecisionSystem::EvaluateCoverRequest(assault, impaired).requested,
            "local impairment can interrupt assault without revealing the opponent");
    }

    // Контракт перехода: хорошее укрытие A нельзя менять на худшее B только
    // потому, что B осталось единственным кандидатом после фильтрации.
    const auto badAlternativeUnderFire =
        NpcCoverTransitionDecision::Evaluate(
            5.0f,
            12.0f,
            16.0f,
            true,
            true);
    Expect(!badAlternativeUnderFire.shouldSwitch,
        "a protected NPC keeps good cover instead of crossing fire to a worse option");

    const auto clearlyBetterAlternative =
        NpcCoverTransitionDecision::Evaluate(
            30.0f,
            4.0f,
            1.0f,
            false,
            true);
    Expect(clearlyBetterAlternative.shouldSwitch,
        "a clearly better nearby cover position may replace the current one");
    {
        // Mirror the candidates across the NPC-to-contact axis. Travel, range,
        // angle, height and individual style match; only teammate proximity differs.
        NpcTacticalComponent tactical;
        const DirectX::XMFLOAT3 npc{0, 0, 0}, contact{0, 0, 12};
        const DirectX::XMFLOAT3 left{-3, 0, 1}, right{3, 0, 1};
        tactical.squadBuddy = 42;
        tactical.squadBuddyAnchor = left;
        const auto score = [&](NpcSquadRole role, const DirectX::XMFLOAT3& point)
        {
            tactical.role = role;
            return NpcCoverQuery::ScorePosition(tactical, npc, contact, point);
        };
        Expect(score(NpcSquadRole::None, left) == score(NpcSquadRole::None, right) &&
            score(NpcSquadRole::Flanker, left) > score(NpcSquadRole::Flanker, right),
            "flanker prefers the equally accessible cover away from its support partner");
        tactical.injuryCaution = 1.0f;
        Expect(score(NpcSquadRole::Flanker, left) == score(NpcSquadRole::Flanker, right) &&
            score(NpcSquadRole::Flanker, left) == score(NpcSquadRole::None, left),
            "a severely injured flanker drops the crowding penalty from actual cover selection");
        tactical.injuryCaution = 0.0f;
        // Isolate the suppressor's own travel cost from pair separation.
        tactical.underFireTime = 1.0f;
        const auto supportPremium = [&](float travel)
        {
            const DirectX::XMFLOAT3 candidate{travel, 0, 0};
            const float individual = score(NpcSquadRole::None, candidate);
            return score(NpcSquadRole::Suppressor, candidate) - individual;
        };
        const float shortPremium = supportPremium(1.0f);
        const float limit = supportPremium(4.0f);
        Expect(shortPremium > 0.0f && shortPremium < limit && std::abs(limit - 5.6f) < 0.0001f &&
            std::abs(supportPremium(15.0f) - limit) < 0.0001f,
            "the suppressor's extra cover travel cost grows on short moves and is bounded on long ones");
        tactical.underFireTime = 0.0f;
        tactical.squadBuddyAnchor = {-30, 0, 1};
        const float independent = score(NpcSquadRole::None, left);
        for (NpcSquadRole role : {NpcSquadRole::Suppressor, NpcSquadRole::Flanker})
        {
            Expect(score(role, left) < score(role, right),
                "both roles prefer reducing an existing large separation when covers are equivalent");
        }
        tactical.underFireTime = 1.0f;
        Expect(score(NpcSquadRole::Flanker, left) == independent &&
            score(NpcSquadRole::Flanker, right) == independent,
            "under fire a far partner does not bias the choice of an escape cover");
        tactical.underFireTime = 0.0f;
        tactical.injuryCaution = 1.0f;
        Expect(score(NpcSquadRole::Flanker, left) == score(NpcSquadRole::Flanker, right),
            "severe injuries take precedence over restoring pair distance");
        tactical.injuryCaution = 0.0f;
        const DirectX::XMFLOAT3 closeContact{0, 0, 2};
        Expect(NpcCoverQuery::ScorePosition(tactical, npc, closeContact, left) ==
            NpcCoverQuery::ScorePosition(tactical, npc, closeContact, right),
            "a close contact allows either retreat even when one cover increases the squad gap");
    }
    const auto longRouteWhenQuiet = NpcCoverTransitionDecision::Evaluate(
        30.0f, 7.0f, 16.0f, false, true);
    const auto sameRouteUnderFire = NpcCoverTransitionDecision::Evaluate(
        30.0f, 7.0f, 16.0f, true, true);
    const auto shortRouteUnderFire = NpcCoverTransitionDecision::Evaluate(
        30.0f, 11.0f, 1.0f, true, true);
    Expect(longRouteWhenQuiet.shouldSwitch &&
        !sameRouteUnderFire.shouldSwitch && shortRouteUnderFire.shouldSwitch &&
        shortRouteUnderFire.adjustedCandidateScore < sameRouteUnderFire.adjustedCandidateScore,
        "incoming fire raises the cost of a long cover transfer without vetoing a better nearby one");

    const auto replacementForInvalidCover =
        NpcCoverTransitionDecision::Evaluate(
            2.0f,
            40.0f,
            25.0f,
            true,
            false);
    Expect(replacementForInvalidCover.shouldSwitch,
        "invalid protection may be abandoned even when the replacement route is costly");

    Expect(NpcCombatMath::IsInsideViewCone(0.0f, 0.0f, -5.0f, 120.0f),
        "combat math accepts a target in front of the NPC");
    Expect(!NpcCombatMath::IsInsideViewCone(0.0f, 0.0f, 5.0f, 120.0f),
        "combat math rejects a target behind the ordinary view cone");
    Expect(NpcCombatMath::IsInsideViewCone(0.0f, 0.0f, 5.0f, 360.0f),
        "a full view cone accepts a target behind the NPC");
    Expect(!NpcCombatMath::IsInsideViewCone(
            0.0f,
            (std::numeric_limits<float>::infinity)(),
            0.0f,
            120.0f),
        "combat view math rejects non-finite directions");
    Expect(!NpcCombatMath::IsWithinDistanceSquared(
            (std::numeric_limits<float>::infinity)(), 10.0f),
        "combat distance math rejects non-finite input");
    Expect(!NpcCombatMath::IsWithinDistanceSquared(-1.0f, 10.0f),
        "combat distance math rejects a negative squared distance");
    float unchangedYaw = 1.25f;
    Expect(!NpcCombatMath::TryTargetYaw(0.0f, 0.0f, unchangedYaw) &&
        unchangedYaw == 1.25f,
        "zero target direction does not overwrite the caller's yaw");
    const float wrappedStep = NpcCombatMath::StepYawToward(
        DirectX::XM_PI - 0.05f,
        -DirectX::XM_PI + 0.05f,
        0.025f);
    Expect(std::fabs(NpcCombatMath::ShortestYawDelta(
            wrappedStep,
            -DirectX::XM_PI + 0.05f)) <= 0.076f,
        "yaw stepping follows the short path across the pi boundary");

    NpcSimulationStudio::ClearHistory();
    NpcDebugCombatActionRequest queuedAction;
    queuedAction.npc = 42;
    queuedAction.action = NpcDebugCombatAction::DodgeLeft;
    NpcSimulationStudio::QueueCombatAction(queuedAction);
    NpcDebugCombatActionRequest consumedAction;
    Expect(NpcSimulationStudio::ConsumeCombatAction(consumedAction) &&
        consumedAction.npc == 42 &&
        consumedAction.action == NpcDebugCombatAction::DodgeLeft,
        "a Combat Lab action request is consumed with its original payload");
    Expect(!NpcSimulationStudio::ConsumeCombatAction(consumedAction),
        "a Combat Lab action request is consumed exactly once");
    const auto dodgeLeft = NpcCombatMath::HorizontalLeft(
        { 0.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, -1.0f });
    Expect(dodgeLeft.x < 0.0f && std::fabs(dodgeLeft.z) < 0.0001f,
        "left dodge direction is perpendicular to a north-facing threat");
    Expect(NpcCombatDecisionRules::HasCloseProximityAwareness(0.01f, 2.0f),
        "a nearby enemy is noticed even outside the ordinary view cone");
    Expect(!NpcCombatDecisionRules::HasCloseProximityAwareness(9.0f, 2.0f),
        "proximity awareness does not become long-range omnidirectional sight");
    Expect(!NpcCombatDecisionRules::ShouldFaceCombatAttention(
            NpcState::Chasing, true, false),
        "a long combat run faces its route instead of backpedaling");
    Expect(NpcCombatDecisionRules::ShouldFaceCombatAttention(
            NpcState::TakingCover, true, true),
        "the short peek step may keep attention on the threat");
    Expect(NpcCombatDecisionRules::CanUsePeekPose(
            true, true, false, NpcState::Attacking),
        "a stationary exposed attacker may use the authored peek pose");
    Expect(!NpcCombatDecisionRules::CanUsePeekPose(
            true, true, true, NpcState::Chasing),
        "a stale peek flag cannot override locomotion during repositioning");
    Expect(NpcCombatDecisionRules::ShouldRunDuringCombat(
            NpcState::TakingCover, false, 0.5f, 0.0f, 4.0f),
        "returning to protected cover uses an emergency run at short range");
    Expect(!NpcCombatDecisionRules::ShouldRunDuringCombat(
            NpcState::TakingCover, true, 0.5f, 0.0f, 4.0f),
        "the short peek motion is not replaced by a run animation");
    Expect(NpcCombatDecisionRules::ShouldRunDuringCombat(
            NpcState::Chasing, false, 15.0f, 10.0f, 4.0f),
        "a long remaining chase route can use sprint");
    Expect(!NpcCombatDecisionRules::ShouldRunDuringCombat(
            NpcState::Chasing, false, 12.0f, 10.0f, 4.0f),
        "distance to the target does not force a sprint near the firing position");
    Expect(NpcCombatDecisionRules::ShouldHoldCoverForWeapon(true, 12, 60),
        "an active reload blocks the next peek");
    Expect(NpcCombatDecisionRules::ShouldHoldCoverForWeapon(false, 0, 60),
        "an empty magazine blocks a peek before the reload begins");
    Expect(NpcCombatDecisionRules::ShouldHoldCoverForWeapon(false, 0, 0),
        "an NPC without ammunition remains behind protection");
    Expect(NpcCombatDecisionRules::ShouldRelocateAfterFailedPeeks(2, 2),
        "repeated exposed hits compromise the current cover");
    Expect(!NpcCombatDecisionRules::ShouldRelocateAfterFailedPeeks(0, 2),
        "productive peeks alone never trigger a cover change");
    Expect(NpcCombatDecisionRules::CanReactToIncomingFireDirection(
            false, 20.0f * 20.0f, 25.0f),
        "a nearby ordinary hit reveals only its incoming direction");
    Expect(!NpcCombatDecisionRules::CanReactToIncomingFireDirection(
            false, 500.0f * 500.0f, 25.0f),
        "a distant hit does not provide an exact turn direction");
    Expect(!NpcCombatDecisionRules::CanReactToIncomingFireDirection(
            true, 2.0f * 2.0f, 25.0f),
        "a silent kill never triggers the incoming-fire reaction");
    Expect(NpcCombatDecisionRules::CanFinishFlank(true, true, false, true),
        "flank ends early after acquiring a separated usable firing position");
    Expect(!NpcCombatDecisionRules::CanFinishFlank(true, false, false, true),
        "seeing target without a usable shot does not finish flank");
    Expect(!NpcCombatDecisionRules::CanFinishFlank(true, true, true, true),
        "incoming fire does not force NPC to stop in the open");
    Expect(!NpcCombatDecisionRules::CanFinishFlank(true, true, false, false),
        "flanker does not settle against its teammate");
    NpcTacticalComponent squadDestination{};
    squadDestination.role = NpcSquadRole::Flanker;
    squadDestination.squadBuddy = 12;
    squadDestination.squadBuddyAnchor = {0.0f, 0.0f, 0.0f};
    const DirectX::XMFLOAT3 knownThreat{0.0f, 0.0f, 10.0f};
    Expect(!NpcCombatDecisionRules::AllowsSquadDestination(
            squadDestination, {0.0f, 0.0f, 8.0f},
            {0.0f, 0.0f, 13.0f}, knownThreat),
        "flanker does not take a cover point behind the enemy contact");
    Expect(!NpcCombatDecisionRules::AllowsSquadDestination(
            squadDestination, {0.0f, 0.0f, 0.0f},
            {12.0f, 0.0f, 8.0f}, knownThreat),
        "flanker does not abandon its buddy for a distant flank");
    Expect(NpcCombatDecisionRules::AllowsSquadDestination(
            squadDestination, {0.0f, 0.0f, 8.0f},
            {5.0f, 0.0f, 8.0f}, knownThreat),
        "flanker can still take a nearby lateral angle");
    Expect(!NpcCombatDecisionRules::AllowsSquadDestination(
            squadDestination, {0.0f, 0.0f, 4.0f},
            {0.0f, 0.0f, -2.0f}, knownThreat),
        "flanker does not circle behind the team without incoming fire");
    squadDestination.underFireTime = 1.0f;
    Expect(!NpcCombatDecisionRules::AllowsSquadDestination(
            squadDestination, {0.0f, 0.0f, 8.0f},
            {0.0f, 0.0f, 9.0f}, knownThreat),
        "incoming fire does not justify running closer to the known enemy");
    Expect(NpcCombatDecisionRules::AllowsSquadDestination(
            squadDestination, {0.0f, 0.0f, 8.0f},
            {12.0f, 0.0f, 8.0f}, knownThreat),
        "escaping incoming fire overrides squad spacing");
    if (failures != 0)
    {
        std::cerr << failures << " contract test(s) failed.\n";
        return 1;
    }

    std::cout << "All core contract tests passed.\n";
    return 0;
}
