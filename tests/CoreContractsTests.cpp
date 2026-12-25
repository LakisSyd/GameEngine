#include "FileSystem.h"
#include "JobSystem.h"
#include "../GameTimer.h"
#pragma warning(push)
#pragma warning(disable: 4100 4456)
#include "../src/Gameplay/Inventory/InventorySystem.h"
#include "../src/Gameplay/Inventory/InventoryJson.h"
#include "../src/Gameplay/Inventory/ItemSpawn.h"
#include "../src/Gameplay/Inventory/ItemGrip.h"
#include "../src/Gameplay/Inventory/WeaponPickupSystem.h"
#include "../ItemDropSystem.h"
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
#include "Gameplay/AI/Components/NPCComponents.h"
#include "Gameplay/AI/Crew/CrewTaskCoordinator.h"
#include "Gameplay/Medical/MedicalTreatment.h"
#include "Gameplay/AI/Cover/NpcCoverQuery.h"
#include "Gameplay/AI/Decisions/NpcTacticalDecisionSystem.h"
#include "../CharacterBodyDebug.h"
#include "Gameplay/AI/Navigation/NpcCrowdSpacing.h"
#include "Gameplay/AI/Navigation/NpcDoorwayGeometry.h"
#include "Gameplay/AI/Decisions/NpcCombatDecisionRules.h"
#include "Gameplay/AI/Combat/NpcEngagementPosition.h"
#include "Gameplay/AI/Combat/NpcCombatMath.h"
#include "Gameplay/AI/Components/NpcCombatModules.h"
#include "Gameplay/AI/Cover/NpcCoverLifecycle.h"
#include "Gameplay/AI/Cover/NpcCoverProtection.h"
#include "Gameplay/AI/Cover/NpcCoverReservations.h"
#include "Gameplay/AI/Cover/NpcCoverTransitionDecision.h"
#include "Gameplay/AI/Navigation/NpcRouteGeometry.h"
#include "Gameplay/AI/Debug/NpcSimulationStudio.h"
#include "Gameplay/AI/Lifecycle/NpcPlaySessionReset.h"
#include "../src/Editor/SceneCatalog.h"
#include "../src/Gameplay/Combat/WeaponFiringRules.h"
#include "../src/Physics/PhysicsRaycast.h"
#include <BulletCollision/CollisionDispatch/btGhostObject.h>

#include "Gameplay/Inventory/EquipmentPackages.h"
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

void TestContainerRegistry(void (*check)(bool, const char*));

int main()
{
    try
    {
        TestContainerRegistry(Expect);
        {
            TemporaryDirectory root;
            auto model = (root.Path()/"test.glb").string();
            auto base = nlohmann::json::parse(R"({"version":1,"weapon":true,"bone":"mixamorig:RightHand","clip":"Kevin_Aim_Rifle","position":[0.036,0.044,0.08],"rotation":[0,0,0],"scale":[1,1,1]})");
            WriteTextFile(root.Path()/"test.grip.json",base.dump());
            WeaponComponent weapon;
            FoyeGrip::Profile source;
            Expect(FoyeGrip::Load(model,source,&weapon) && weapon.foyeGrip &&
                !weapon.separateFPGrip && weapon.firstPersonGrip.position.y==.08f &&
                weapon.worldGrip.position.z==-.044f &&
                std::abs(weapon.worldGrip.rotation.x+DirectX::XM_PIDIV2)<.00001f,
                "Foyeblend v1 converts hand axes once and initializes both views");
            base["position"][0]=.12;
            WriteTextFile(root.Path()/"test.fp.grip.json",base.dump());
            Expect(FoyeGrip::Load(model,source,&weapon) && weapon.separateFPGrip &&
                weapon.worldGrip.position.x==.036f && weapon.firstPersonGrip.position.x==.12f,
                "FP sidecar changes only the first person grip");
            WriteTextFile(root.Path()/"test.fp.grip.json","{");
            Expect(FoyeGrip::Load(model,source,&weapon) && !weapon.separateFPGrip &&
                weapon.firstPersonGrip.position.x==.036f && !FoyeGrip::Load(model,source),
                "Malformed FP falls back to main grip and weapons cannot load as props");
        }
        {
            TemporaryDirectory root;
            auto addPackage = [&](const char* key, const std::string& manifest) {
                const auto folder = root.Path() / key;
                fs::create_directory(folder);
                WriteTextFile(folder / "item.json", manifest);
                WriteTextFile(folder / "model.glb", "fixture");
            };
            const std::string shirt = R"({"name":"Shirt","mesh":"DX_Shirt","slot":4,"wear_model":"model.glb"})";
            addPackage("shirt", shirt);
            addPackage("shirt2", shirt);
            addPackage("bad", "{");
            addPackage("missing", R"({"name":"X","mesh":"DX_Wear_X","slot":4,"wear_model":"missing.glb"})");
            addPackage("flap", R"({"name":"Flap","mesh":"DX_Wear_1","slot":12,"wear_model":"model.glb","model":"drop.obj"})");
            auto packages = EquipmentPackages::Discover(root.Path());
            Expect(packages.size() == 2 && packages[0].definition.modelPath == "drop.obj" &&
                packages[0].wornModel == root.Path() / "flap" / "model.glb",
                "equipment separates worn and dropped models and ignores duplicate or broken manifests");
            EquipmentRegistry catalog;
            EquipmentDefinition saved;
            saved.name = "Old shirt";
            saved.maxDurability = 80.f;
            saved.meshName = "DX_Shirt";
            catalog.Register(saved);
            EquipmentPackages::Merge(catalog, packages);
            EquipmentPackages::Merge(catalog, packages);
            Expect(catalog.Count() == 2 && catalog.Get(0)->name == "Old shirt" &&
                catalog.Get(1)->meshName == "DX_Wear_1", "equipment imports preserve scene IDs across reloads");
        }
        Expect(NpcCombatMath::IsCloseChallenger(144, 25) &&
            !NpcCombatMath::IsCloseChallenger(36, 25) &&
            !NpcCombatMath::IsCloseChallenger(400, 49),
            "only a materially closer threat within six metres challenges a lock");
        {
            ECSRegistry registry;
            const auto create = [&]() {
                const Entity e = registry.CreateEntity();
                registry.AddComponent<ActiveComponent>(e, {});
                registry.AddComponent<TransformComponent>(e, {});
                registry.AddComponent<CharacterVitalsComponent>(e, {});
                registry.AddComponent<FactionComponent>(e, {});
                return e;
            };
            const auto medic = create(), first = create(), second = create();
            registry.AddComponent<NPCComponent>(medic, {});
            registry.AddComponent<NpcBrainComponent>(medic, {});
            CrewMemberComponent crew;
            crew.role = CrewRole::Medic;
            registry.AddComponent<CrewMemberComponent>(medic, crew);
            auto& current = *registry.GetComponent<CharacterVitalsComponent>(first);
            auto& urgent = *registry.GetComponent<CharacterVitalsComponent>(second);
            current.health = 65;
            CrewTaskCoordinator::Update(registry, 1);
            auto& assignment = registry.GetComponent<CrewMemberComponent>(medic)->assignedTask;
            Expect(assignment == first, "medic takes stable patient");
            urgent.health = 48;
            CrewTaskCoordinator::Update(registry, 2);
            Expect(assignment == first, "moderate injury does not interrupt stable care");
            current.bleedingRate = 1;
            MedicalTreatment::ApplyFirstAid(registry, medic, first, 1);
            registry.GetComponent<NpcBrainComponent>(medic)->state = NpcState::Treating;
            urgent.health = 15;
            CrewTaskCoordinator::Update(registry, 3);
            Expect(assignment == first, "finish an active bandage before switching");
            MedicalTreatment::ApplyFirstAid(registry, medic, first, 1);
            CrewTaskCoordinator::Update(registry, 4);
            Expect(assignment == second && !registry.HasComponent<CrewTaskClaimComponent>(first),
                "emergency patient interrupts routine healing and frees the old claim");

            auto& physics = PhysicsWorld::Get();
            physics.Initialize();
            auto* world = physics.GetWorld();
            registry.GetComponent<TransformComponent>(second)->position.x = 1.5f;
            btBoxShape wallShape(btVector3(0.1f, 2, 1));
            btRigidBody wall(0, nullptr, &wallShape);
            wall.setCenterOfMassTransform(btTransform(btQuaternion::getIdentity(), btVector3(0.75f,1,0)));
            world->addRigidBody(&wall);
            MedicalTreatment::ApplyMedicTreatment(registry, medic, second, 1, 1);
            Expect(urgent.health == 15, "wall blocks treatment within the distance threshold");
            world->removeRigidBody(&wall);
            MedicalTreatment::ApplyMedicTreatment(registry, medic, second, 1, 1);
            Expect(urgent.health > 15, "treatment resumes after opening a passage");

            btStaticPlaneShape floorShape(btVector3(0,1,0), 0);
            btRigidBody floorBody(0, nullptr, &floorShape);
            world->addRigidBody(&floorBody);
            std::unordered_map<std::string, AssimpModelClass::BoneInfo> bones;
            std::vector<XMFLOAT4X4> pose;
            const auto bone = [&](const std::string& name, float x, float y, float z) {
                auto& info = bones["mixamorig:" + name];
                info.boneIndex = static_cast<int>(pose.size());
                XMStoreFloat4x4(&info.offsetMatrix, XMMatrixTranslation(-x, -y, -z));
                XMStoreFloat4x4(&pose.emplace_back(), XMMatrixIdentity());
            };
            bone("Hips", 0, 1, 0);
            bone("Spine", 0, 1.12f, 0);
            bone("Neck", 0, 1.55f, 0);
            bone("Head", 0, 1.65f, 0);
            for (float sign : {-1.0f, 1.0f})
            {
                const std::string side = sign < 0 ? "Left" : "Right";
                bone(side+"UpLeg", sign*0.1f, 0.96f, 0);
                bone(side+"Leg", sign*0.1f, 0.52f, 0.05f);
                bone(side+"Foot", sign*0.1f, 0.09f, 0);
                bone(side+"Arm", sign*0.21f, 1.48f, 0);
                bone(side+"ForeArm", sign*0.31f, 1.23f, 0.02f);
                bone(side+"Hand", sign*0.32f, 1.02f, 0.2f);
            }
            const auto model = XMMatrixScaling(1.1f,1.1f,1.1f) *
                XMMatrixRotationY(1.2f) * XMMatrixTranslation(4,0.2f,3);
            {
                CharacterRagdoll doll;
                Expect(!doll.Start({}, pose, model, btVector3(0,0,0)) &&
                    world->getNumCollisionObjects() == 1, "invalid skeleton leaves no orphan bodies");
                if (!doll.Start(bones, pose, model, btVector3(0,0,0)))
                    throw std::runtime_error("valid ragdoll rejected");
                doll.Sample(model, pose);
                bool matched = true;
                for (const auto& m : pose)
                    for (int row = 0; row < 4; ++row)
                        for (int col = 0; col < 4; ++col)
                            matched &= std::abs(m.m[row][col] - (row == col ? 1.0f : 0.0f)) < 0.0001f;
                Expect(matched && world->getNumConstraints() == 10,
                    "ragdoll handoff preserves the pose under rotated scaled world transform");
                for (int step = 0; step < 240; ++step) physics.Update(1.0f/60);
                doll.Sample(model, pose);
                Expect(doll.boundsMax.y < 0.95f && doll.boundsMin.y > -0.08f &&
                    doll.boundsMax.y > 0.1f, "ragdoll settles on the floor under gravity");
            }
            Expect(world->getNumConstraints() == 0 && world->getNumCollisionObjects() == 1,
                "ragdoll destruction removes joints and bodies");
            world->removeRigidBody(&floorBody);
            physics.Shutdown();
        }
        TemporaryDirectory temporaryDirectory;
        const fs::path sandbox = temporaryDirectory.Path();
        const fs::path root = sandbox / "root";
        const fs::path outside = sandbox / "outside";
        fs::create_directories(outside);

        {
            const fs::path levels = sandbox / "levels";
            fs::create_directories(levels);
            WriteTextFile(levels / "Alpha.json",
                R"({"scene_name":"Alpha","objects":[]})");
            WriteTextFile(levels / "report.json",
                R"({"scenario":"duel","actors":[]})");
            WriteTextFile(levels / "unfinished.json", "{\"scene_name\":");
            const auto found = SceneCatalog::Discover(levels);
            Expect(found.size() == 1 && found.front().name == "Alpha",
                "level picker lists scenes but excludes reports and incomplete JSON");
        }

        {
            ECSRegistry registry;
            const Entity medic = registry.CreateEntity();
            const Entity patient = registry.CreateEntity();
            const Entity equipment = registry.CreateEntity();

            registry.AddComponent<ActiveComponent>(medic, ActiveComponent{});
            NPCComponent combatMedic;
            combatMedic.isHostile = true;
            registry.AddComponent<NPCComponent>(medic, combatMedic);
            registry.AddComponent<NPCCombatComponent>(medic, NPCCombatComponent{});
            registry.AddComponent<NpcBrainComponent>(medic, NpcBrainComponent{});
            registry.AddComponent<FactionComponent>(medic, FactionComponent{});
            registry.AddComponent<CharacterVitalsComponent>(medic, CharacterVitalsComponent{});
            registry.AddComponent<TransformComponent>(medic, TransformComponent{});
            CrewMemberComponent crew;
            crew.role = CrewRole::Medic;
            registry.AddComponent<CrewMemberComponent>(medic, crew);

            registry.AddComponent<ActiveComponent>(patient, ActiveComponent{});
            registry.AddComponent<FactionComponent>(patient, FactionComponent{});
            registry.AddComponent<CharacterVitalsComponent>(patient, CharacterVitalsComponent{});
            registry.AddComponent<TransformComponent>(patient, TransformComponent{});

            registry.AddComponent<ActiveComponent>(equipment, ActiveComponent{});
            registry.AddComponent<TransformComponent>(equipment, TransformComponent{});
            registry.AddComponent<RepairableComponent>(equipment, RepairableComponent{});
            DamageableComponent damagedEquipment;
            damagedEquipment.health = 90.0f;
            registry.AddComponent<DamageableComponent>(equipment, damagedEquipment);

            CrewTaskCoordinator::Update(registry, 1.0);
            Expect(registry.GetComponent<CrewMemberComponent>(medic)->assignedTask == equipment,
                "medic takes repair work while the crew is healthy");

            registry.GetComponent<CharacterVitalsComponent>(patient)->health = 95.0f;
            CrewTaskCoordinator::Update(registry, 1.5);
            Expect(registry.GetComponent<CrewMemberComponent>(medic)->assignedTask == equipment,
                "minor injury does not interrupt an existing repair assignment");

            registry.GetComponent<CharacterVitalsComponent>(patient)->health = 20.0f;
            CrewTaskCoordinator::Update(registry, 2.0);
            const auto* medicalClaim = registry.GetComponent<CrewTaskClaimComponent>(patient);
            Expect(registry.GetComponent<CrewMemberComponent>(medic)->assignedTask == patient &&
                medicalClaim && medicalClaim->assignee == medic &&
                medicalClaim->type == CrewTaskType::TreatPatient &&
                !registry.HasComponent<CrewTaskClaimComponent>(equipment),
                "urgent patient preempts repair and releases the equipment claim");

            registry.GetComponent<NPCCombatComponent>(medic)->targetVisible = true;
            CrewTaskCoordinator::Update(registry, 2.5);
            Expect(registry.GetComponent<CrewMemberComponent>(medic)->assignedTask == INVALID_ENTITY &&
                !registry.HasComponent<CrewTaskClaimComponent>(patient),
                "combat medic releases care assignment while facing an enemy");
            registry.GetComponent<NPCCombatComponent>(medic)->targetVisible = false;
            CrewTaskCoordinator::Update(registry, 2.75);
            Expect(registry.GetComponent<CrewMemberComponent>(medic)->assignedTask == patient,
                "combat medic resumes care after immediate threat ends");

            registry.GetComponent<CharacterVitalsComponent>(patient)->health = 100.0f;
            CrewTaskCoordinator::Update(registry, 3.0);
            Expect(registry.GetComponent<CrewMemberComponent>(medic)->assignedTask == equipment &&
                !registry.HasComponent<CrewTaskClaimComponent>(patient),
                "completed medical assignment releases patient and resumes repair work");
        }

        {
            ECSRegistry registry;
            const Entity helper = registry.CreateEntity();
            const Entity patient = registry.CreateEntity();
            registry.AddComponent<ActiveComponent>(helper, ActiveComponent{});
            registry.AddComponent<NPCComponent>(helper, NPCComponent{});
            registry.AddComponent<NpcBrainComponent>(helper, NpcBrainComponent{});
            registry.AddComponent<CrewMemberComponent>(helper, CrewMemberComponent{});
            registry.AddComponent<FactionComponent>(helper, FactionComponent{});
            registry.AddComponent<CharacterVitalsComponent>(helper, CharacterVitalsComponent{});
            registry.AddComponent<TransformComponent>(helper, TransformComponent{});
            registry.AddComponent<ActiveComponent>(patient, ActiveComponent{});
            registry.AddComponent<FactionComponent>(patient, FactionComponent{});
            registry.AddComponent<TransformComponent>(patient, TransformComponent{});
            CharacterVitalsComponent wounded;
            wounded.health = 80.0f;
            wounded.bleedingRate = 1.0f;
            wounded.body.ApplyDamage(CharacterBodyPart::LeftLeg, 12.0f, 100.0f);
            registry.AddComponent<CharacterVitalsComponent>(patient, wounded);

            CrewTaskCoordinator::Update(registry, 1.0);
            Expect(registry.GetComponent<CrewMemberComponent>(helper)->assignedTask == patient,
                "free crew member receives a bleeding ally for first aid");
            PlayerVitalsSystem::Update(registry, 1.0f);
            Expect(registry.GetComponent<CharacterVitalsComponent>(patient)->health == 79.0f,
                "active bleeding drains patient HP over time");
            Expect(!MedicalTreatment::ApplyFirstAid(registry, helper, patient, 1.0f),
                "first aid requires time beside the patient");
            Expect(MedicalTreatment::ApplyFirstAid(registry, helper, patient, 1.0f) &&
                registry.GetComponent<CharacterVitalsComponent>(patient)->bleedingRate == 0.0f &&
                registry.GetComponent<CharacterVitalsComponent>(patient)->health == 79.0f &&
                registry.GetComponent<CharacterVitalsComponent>(patient)->body.Damage(
                    CharacterBodyPart::LeftLeg) == 12.0f,
                "first aid stops bleeding without healing HP or a leg injury");
            CrewTaskCoordinator::Update(registry, 2.0);
            Expect(registry.GetComponent<CrewMemberComponent>(helper)->assignedTask != patient,
                "ordinary crew member releases the patient after bandaging");

            registry.GetComponent<CrewMemberComponent>(helper)->role = CrewRole::Medic;
            const bool finished = MedicalTreatment::ApplyMedicTreatment(
                registry, helper, patient, 1.0f, 1.0f);
            Expect(!finished &&
                registry.GetComponent<CharacterVitalsComponent>(patient)->health > 79.0f &&
                registry.GetComponent<CharacterVitalsComponent>(patient)->body.Damage(
                    CharacterBodyPart::LeftLeg) < 12.0f,
                "medic restores HP and local injury after bleeding is stopped");

            const Entity player = registry.CreateEntity();
            registry.AddComponent<ActiveComponent>(player, ActiveComponent{});
            registry.AddComponent<TransformComponent>(player, TransformComponent{});
            CharacterVitalsComponent playerVitals;
            playerVitals.bleedingRate = 1.0f;
            registry.AddComponent<CharacterVitalsComponent>(player, playerVitals);
            Expect(MedicalTreatment::ApplyFirstAid(registry, player, player, 2.0f) &&
                registry.GetComponent<CharacterVitalsComponent>(player)->bleedingRate == 0.0f,
                "player can bandage their own wound");
        }

        NPCCombatComponent meleeRange;
        {
            ECSRegistry playRegistry;
            const Entity npc = playRegistry.CreateEntity();
            const Entity enemy = playRegistry.CreateEntity();
            playRegistry.AddComponent<NPCComponent>(npc, NPCComponent{});
            TransformComponent placed{};
            placed.position = {7.0f, 3.0f, -4.0f};
            playRegistry.AddComponent<TransformComponent>(npc, placed);
            NpcBrainComponent brain{};
            brain.state = NpcState::TakingCover;
            brain.wanderTarget = {-12.0f, 3.0f, 2.0f};
            brain.wanderTargetValid = true;
            brain.squadAssistActive = true;
            brain.detectionRange = 42.0f;
            playRegistry.AddComponent<NpcBrainComponent>(npc, brain);
            NPCCombatComponent combat{};
            combat.targetEntity = enemy;
            combat.hasLastKnownPosition = true;
            combat.lastKnownPosition = {-12.0f, 3.0f, 2.0f};
            combat.seeRange = 29.0f;
            playRegistry.AddComponent<NPCCombatComponent>(npc, combat);
            NpcTacticalComponent tactical{};
            tactical.role = NpcSquadRole::Flanker;
            tactical.dynamicCoverActive = true;
            tactical.coverPosition = {-12.0f, 3.0f, 2.0f};
            tactical.squadId = 8;
            playRegistry.AddComponent<NpcTacticalComponent>(npc, tactical);
            NpcPlaySessionReset::Run(playRegistry);
            const auto* resetBrain = playRegistry.GetComponent<NpcBrainComponent>(npc);
            const auto* resetCombat = playRegistry.GetComponent<NPCCombatComponent>(npc);
            const auto* resetTactical = playRegistry.GetComponent<NpcTacticalComponent>(npc);
            Expect(resetBrain->state == NpcState::Idle && !resetBrain->wanderTargetValid &&
                !resetBrain->squadAssistActive && resetBrain->detectionRange == 42.0f &&
                resetCombat->targetEntity == INVALID_ENTITY &&
                !resetCombat->hasLastKnownPosition && resetCombat->seeRange == 29.0f &&
                resetTactical->role == NpcSquadRole::None &&
                !resetTactical->dynamicCoverActive && resetTactical->squadId == 8 &&
                playRegistry.GetComponent<TransformComponent>(npc)->position.x == 7.0f,
                "new Play session clears old NPC orders but keeps authored settings and placement");
        }
        {
            // После прохождения точки подхода NPC не должен получать приказ
            // вернуться к ней из середины открытого дверного проёма.
            const DirectX::XMFLOAT3 door{0.0f, 0.0f, 0.0f};
            const DirectX::XMFLOAT3 exit{0.0f, 0.0f, 2.0f};
            const auto approach = NpcDoorwayGeometry::MakeApproach(
                door, exit, 1.0f);
            const float approachProgress =
                NpcDoorwayGeometry::ProgressAlongExitAxis(
                    approach.position, door, exit, approach.exitLength);
            const float beforeApproach =
                NpcDoorwayGeometry::ProgressAlongExitAxis(
                    {0.0f, 0.0f, -1.0f}, door, exit, approach.exitLength);
            const float insideDoor =
                NpcDoorwayGeometry::ProgressAlongExitAxis(
                    {0.0f, 0.0f, -0.2f}, door, exit, approach.exitLength);
            Expect(beforeApproach < approachProgress &&
                approachProgress < insideDoor,
                "door approach stops pulling NPC backward once it enters the doorway");
        }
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
        NPCCombatComponent playerFlankMemory;
        playerFlankMemory.recentPlayerThreat = 42;
        playerFlankMemory.recentPlayerThreatTime = 0.5f;
        playerFlankMemory.TickTargetObservation(0.25f);
        Expect(playerFlankMemory.recentPlayerThreat == 42,
            "a recently seen player remains a flank threat during short occlusion");
        playerFlankMemory.TickTargetObservation(0.25f);
        Expect(playerFlankMemory.recentPlayerThreat == INVALID_ENTITY,
            "old player flank memory expires without refreshed personal sight");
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
        auto& items = inventoryRegistry.Context<ItemRegistry>();
        auto& stores = inventoryRegistry.Context<ContainerRegistry>();
        std::array<Entity, 4> testWeapons{};
        for (Entity& weapon : testWeapons)
        {
            weapon = inventoryRegistry.CreateEntity();
            inventoryRegistry.AddComponent<WeaponComponent>(
                weapon, WeaponComponent{});
        }

        Expect(InventorySystem::EnsureInventory(
            inventoryRegistry, inventoryOwner) != nullptr,
            "inventory creates storage for a valid owner");
        for (std::size_t slot = 0; slot < InventoryComponent::SlotCount; ++slot)
        {
            const InventoryOperation pickup = InventorySystem::PickupWeapon(
                inventoryRegistry, inventoryOwner, testWeapons[slot], slot, false);
            Expect(pickup && pickup.slot == slot,
                "inventory stores a weapon in the next available slot");
        }
        const auto fourth = InventorySystem::PickupWeapon(
            inventoryRegistry, inventoryOwner, testWeapons.back(), InventorySystem::AnySlot, false);
        auto& pack = *inventoryRegistry.GetComponent<InventoryComponent>(inventoryOwner);
        Expect(fourth && fourth.slot == InventoryComponent::InvalidSlot &&
            pack.Contains(stores, testWeapons.back()) && pack.GetItemCount(stores) == 4,
            "a full quick bar does not limit cargo");
        Expect(InventorySystem::AddContainer(pack, stores, "Vest", 2), "attach vest");
        const auto vestID = pack.containerIDs.back();
        Expect(!pack.AttachContainer(stores, vestID) &&
            InventorySystem::Move(pack, stores, pack.Locate(stores, testWeapons[1]), {vestID, 1}) &&
            pack.GetItem(1) == testWeapons[1] && !InventorySystem::RemoveContainer(pack, stores, vestID),
            "bindings follow a moved weapon and occupied containers cannot be removed");
        EquipmentInstance sample{};
        sample.definitionID = 31;
        sample.damageID = 44;
        auto sampleID = items.Create(sample);
        Expect(!InventorySystem::ExchangeItem(pack, stores, items, {vestID, 1}, sampleID) &&
            InventorySystem::ExchangeItem(pack, stores, items, {vestID, 0}, sampleID) && sampleID == INVALID_ITEM_ID,
            "a value item cannot overwrite a weapon");
        InventorySystem::Sanitize(inventoryRegistry, inventoryOwner);
        Expect(InventorySystem::ExchangeItem(pack, stores, items, {vestID, 0}, sampleID) &&
            items.Get(sampleID) && items.Get(sampleID)->definitionID == 31 && items.Get(sampleID)->damageID == 44,
            "value state survives weapon cleanup");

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
            equippedAfterDrop && equippedAfterDrop->weapon == INVALID_ENTITY &&
            !inventoryRegistry.HasComponent<WeaponOwnerComponent>(testWeapons[1]),
            "dropping a weapon clears ownership and empties hands");

        Expect(InventorySystem::RemoveContainer(pack, stores, vestID) &&
            InventorySystem::BindShortcut(inventoryRegistry, inventoryOwner, 0, pack.Locate(stores, testWeapons[3])) &&
            pack.Contains(stores, testWeapons[0]) && pack.GetItem(0) == testWeapons[3] &&
            equippedAfterDrop->weapon == INVALID_ENTITY, "rebinding never drops a stored item");
        Expect(InventorySystem::BindShortcut(inventoryRegistry, inventoryOwner, 0, {}) &&
            pack.Contains(stores, testWeapons[3]) && pack.GetActiveItem() == INVALID_ENTITY,
            "clearing a shortcut leaves the weapon stored");
        nlohmann::json cargoRecord;
        InventoryJson::Write(cargoRecord, pack, stores, items);
        auto restoredPack = InventoryJson::Read(cargoRecord, stores, items);
        Expect(restoredPack.pocketsID != pack.pocketsID &&
            restoredPack.Locate(stores, restoredPack.shortcuts[2]).container == restoredPack.pocketsID,
            "loading translates shortcut addresses into new pockets");
        InventoryJson::RemapWeapons(restoredPack, stores, items, [](Entity id) { return id + 100u; });
        Expect(restoredPack.GetItem(2) == testWeapons[2] + 100u &&
            restoredPack.Contains(stores, testWeapons[3] + 100u) && restoredPack.GetItemCount(stores) == 3,
            "save roundtrip includes unbound weapons and remaps cargo");
        // Legacy local containers used 0 for pockets. A bad shortcut must not
        // resolve to an unrelated live container with the same numeric ID.
        auto oldCargo = cargoRecord;
        oldCargo.erase("inventory_pockets");
        oldCargo["inventory_containers"][0]["id"] = 0;
        oldCargo["inventory_shortcuts"][2][0] = 0;
        oldCargo["inventory_shortcuts"][0] = {pack.pocketsID, 0};
        oldCargo["inventory_containers"].push_back(cargoRecord.at("inventory_containers").at(0));
        oldCargo["inventory_containers"][1]["id"] = 0;
        auto converted = InventoryJson::Read(oldCargo, stores, items);
        Expect(converted.containerIDs.size() == 1 && converted.shortcuts[0].IsEmpty() &&
            converted.GetItem(2) == testWeapons[2] && converted.Capacity(stores) == 6,
            "legacy pockets remap once and stale shortcuts are discarded");
        InventoryComponent emptyInventory;
        Expect(emptyInventory.EnsurePockets(stores) && emptyInventory.EnsurePockets(stores) &&
            emptyInventory.containerIDs.size() == 1 && stores.Destroy(emptyInventory.pocketsID) &&
            emptyInventory.EnsurePockets(stores) && emptyInventory.containerIDs.size() == 1 &&
            emptyInventory.Capacity(stores) == 6, "pockets are unique and stale generations recover");
        auto legacyPack = InventoryJson::Read({{"inventory_slots", {19, INVALID_ENTITY, 42}},
            {"inventory_active_slot", 2}}, stores, items);
        Expect(legacyPack.GetActiveItem() == 42 && legacyPack.GetItemCount(stores) == 2 &&
            legacyPack.GetItem(1) == INVALID_ENTITY, "legacy links become cargo and shortcuts");
        while (pack.FindFreeCell(stores) != InventoryAddress{})
        {
            EquipmentInstance filler{};
            filler.definitionID = 22;
            auto fillerID = items.Create(filler);
            if (!InventorySystem::ExchangeItem(pack, stores, items, pack.FindFreeCell(stores), fillerID)) break;
        }
        Expect(InventorySystem::PickupWeapon(inventoryRegistry, inventoryOwner, testWeapons[1], InventorySystem::AnySlot, false).status ==
            InventoryStatus::InventoryFull && !inventoryRegistry.HasComponent<WeaponOwnerComponent>(testWeapons[1]),
            "only actual cargo capacity blocks pickup");

        const auto unboundDrop = InventorySystem::DropItem(inventoryRegistry, inventoryOwner, testWeapons[3]);
        Expect(unboundDrop && unboundDrop.slot == InventoryComponent::InvalidSlot &&
            !pack.Contains(stores, testWeapons[3]) && pack.GetItem(2) == testWeapons[2],
            "drop an unbound item without disturbing another shortcut");
        const auto beforeMove = pack.GetItemCount(stores);
        const auto originalWeaponAddress = pack.Locate(stores, testWeapons[2]);
        const auto valueAddress = InventoryAddress{pack.pocketsID, 1};
        Expect(InventorySystem::GetInstance(pack, stores, items, originalWeaponAddress) == nullptr &&
            InventorySystem::GetInstance(pack, stores, items, valueAddress) &&
            InventorySystem::Move(pack, stores, valueAddress, originalWeaponAddress) &&
            pack.GetItem(2) == testWeapons[2] && pack.Locate(stores, testWeapons[2]) == valueAddress &&
            pack.GetItemCount(stores) == beforeMove, "swap weapon and value without copying or losing a binding");
        const auto* afterSwap = InventorySystem::GetInstance(pack, stores, items, originalWeaponAddress);
        Expect(afterSwap && afterSwap->definitionID == 22 &&
            !InventorySystem::Move(pack, stores, valueAddress, {999, 42}),
            "invalid move leaves the contents untouched");
        InventoryJson::Write(cargoRecord, pack, stores, items);
        auto roundtrip = InventoryJson::Read(cargoRecord, stores, items);
        const auto* afterSave = InventorySystem::GetInstance(roundtrip, stores, items, {roundtrip.pocketsID, originalWeaponAddress.cell});
        Expect(afterSave && afterSave->definitionID == 22 && roundtrip.GetItem(2) == testWeapons[2],
            "mixed storage roundtrips through scene JSON");
        inventoryRegistry.DestroyEntity(testWeapons[2]);
        InventorySystem::Sanitize(inventoryRegistry, inventoryOwner);
        Expect(pack.shortcuts[2].IsEmpty() && pack.Resolve(stores, valueAddress)->IsEmpty(),
            "a destroyed weapon releases both cargo and shortcut");

        // A held rifle occupies no cargo cell, even when its shortcut remains visible.
        auto& world = inventoryRegistry;
        const auto actor = world.CreateEntity();
        const auto rifle = world.CreateEntity();
        const auto pistol = world.CreateEntity();
        world.AddComponent<WeaponComponent>(rifle, WeaponComponent{});
        world.AddComponent<WeaponComponent>(pistol, WeaponComponent{});
        const auto picked = InventorySystem::PickupWeapon(world, actor, rifle);
        auto& gear = *world.GetComponent<InventoryComponent>(actor);
        const auto* hands = world.GetComponent<HandsComponent>(actor);
        Expect(picked && hands && hands->Weapon() == rifle && gear.GetItemCount(stores) == 0 &&
            gear.GetItem(0) == rifle && !gear.Contains(stores, rifle), "hands free the original cell");
        Expect(InventorySystem::PickupWeapon(world, actor, rifle).status == InventoryStatus::AlreadyStored,
            "a held weapon cannot be duplicated by pickup");
        Expect(InventorySystem::PickupWeapon(world, actor, pistol, 1, false) &&
            gear.GetItemCount(stores) == 1, "other weapons stay in storage");
        for (auto& cell : stores.Get(gear.pocketsID)->cells)
            if (cell.IsEmpty()) cell.value = items.Create(sample);
        Expect(InventorySystem::StowHands(world, actor).status == InventoryStatus::InventoryFull &&
            hands->Weapon() == rifle && gear.GetItem(0) == rifle,
            "stow fails atomically when storage is full");
        Expect(InventorySystem::SelectSlot(world, actor, 1) && hands->Weapon() == pistol &&
            gear.Contains(stores, rifle) && gear.GetItem(0) == rifle && gear.GetItem(1) == pistol &&
            gear.GetItemCount(stores) == gear.Capacity(stores), "full inventory permits a direct swap");
        nlohmann::json savedHands;
        InventoryJson::Write(savedHands, gear, stores, items, hands);
        HandsComponent loadedHands;
        auto loadedGear = InventoryJson::Read(savedHands, stores, items, &loadedHands);
        InventoryJson::RemapWeapons(loadedGear, stores, items, [](Entity e) { return e + 100; }, &loadedHands);
        Expect(loadedHands.Weapon() == pistol + 100 && loadedGear.GetItem(1) == pistol + 100 &&
            !loadedGear.Contains(stores, pistol + 100), "remap held weapon once after loading");
        Expect(InventorySystem::BindShortcut(world, actor, 1, {}) &&
            hands->Weapon() == pistol && gear.GetItem(1) == INVALID_ENTITY,
            "unlinking does not remove a held weapon");
        Expect(InventorySystem::DropActive(world, actor) && hands->IsEmpty() &&
            !world.HasComponent<WeaponOwnerComponent>(pistol), "drop an unbound held weapon");


        const auto bagID = stores.Create("Bag", 1);
        stores.Get(bagID)->cells.front().value = pistol;
        Expect(gear.AttachContainer(stores, bagID) &&
            InventorySystem::BindShortcut(world, actor, 1, {bagID, 0}) &&
            InventorySystem::SelectSlot(world, actor, 1) &&
            stores.Get(bagID)->Used() == 0, "take from an attached container");
        Expect(gear.DetachContainer(bagID) && hands->Weapon() == pistol &&
            gear.GetItem(1) == pistol && world.GetComponent<EquippedWeaponComponent>(actor)->weapon == pistol,
            "detaching backpack does not remove a held weapon");
        Expect(InventorySystem::StowHands(world, actor).status == InventoryStatus::InventoryFull &&
            gear.AttachContainer(stores, bagID) && InventorySystem::StowHands(world, actor) &&
            gear.GetItem(1) == pistol && hands->IsEmpty(), "stow into accessible storage only");
        EquipmentInstance backpack{};
        backpack.definitionID = 33;
        backpack.containerID = bagID;
        auto backpackID = items.Create(backpack);
        gear.DetachContainer(bagID);
        Expect(InventorySystem::HoldItem(world, actor, backpackID, HandGrip::Both) && backpackID == INVALID_ITEM_ID &&
            hands->OccupiedHands() == 2 && InventorySystem::SelectSlot(world, actor, 0).status ==
            InventoryStatus::HandsBusy && gear.Contains(stores, rifle), "a carried bag blocks automatic stow");
        InventoryJson::Write(savedHands, gear, stores, items, hands);
        auto loadedCarrier = InventoryJson::Read(savedHands, stores, items, &loadedHands);
        InventoryJson::RemapWeapons(loadedCarrier, stores, items, [](Entity id) { return id + 100; }, &loadedHands);
        const auto* carried = items.Get(loadedHands.held.Item());
        const auto* contents = carried ? stores.Get(carried->containerID) : nullptr;
        Expect(contents && contents->id != bagID && contents->cells[0].Weapon() == pistol + 100 &&
            !loadedCarrier.Resolve(stores, {contents->id, 0}) && stores.Get(bagID)->cells[0].Weapon() == pistol,
            "held bag roundtrip preserves contents without granting cargo access");
        Expect(InventorySystem::ReleaseItem(world, actor, backpackID) &&
            items.Get(backpackID) && items.Get(backpackID)->containerID == bagID && stores.Get(bagID)->Used() == 1 && hands->IsEmpty(),
            "hand-off preserves the backpack and its contents");

        const auto freeAddress = InventoryAddress{gear.pocketsID, 0};
        Expect(!InventorySystem::ExchangeItem(gear, stores, items, freeAddress, backpackID) &&
            items.Get(backpackID) && items.Get(backpackID)->containerID == bagID, "a carried container cannot be nested in cargo");
        EquipmentInstance tool{};
        tool.definitionID = 34;
        tool.durability = .25f;
        auto toolID = items.Create(tool);
        Expect(InventorySystem::HoldItem(world, actor, toolID, HandGrip::One, true) &&
            hands->OccupiedHands() == 1 && toolID == INVALID_ITEM_ID &&
            !InventorySystem::ReleaseItem(world, actor, backpackID) &&
            InventorySystem::ReleaseItem(world, actor, toolID) && items.Get(toolID) && items.Get(toolID)->durability == .25f,
            "one-handed item keeps its condition and cannot overwrite a destination");

        // A shortcut identifies an instance, even when two items look identical.
        {
            ECSRegistry game;
            const auto player = game.CreateEntity();
            auto& cargo = game.Context<ContainerRegistry>();
            auto& things = game.Context<ItemRegistry>();
            auto& inv = *InventorySystem::EnsureInventory(game, player);
            auto& equipped = *game.GetComponent<EquipmentComponent>(player);
            auto& grip = *game.GetComponent<HandsComponent>(player);
            EquipmentRegistry definitions;
            EquipmentDefinition shirtDef{};
            shirtDef.name = "Shirt";
            shirtDef.slot = EquipmentSlot::Torso;
            shirtDef.maxDurability = 100.f;
            EquipmentInstance shirt{};
            shirt.definitionID = definitions.Register(shirtDef);
            const auto a = things.Create(shirt);
            shirt.durability = .25f;
            const auto b = things.Create(shirt);
            const InventoryAddress one{inv.pocketsID, 0}, two{inv.pocketsID, 1};
            inv.Resolve(cargo, one)->value = a;
            inv.Resolve(cargo, two)->value = b;
            Expect(InventorySystem::BindShortcut(game, player, 0, two) &&
                InventorySystem::Move(inv, cargo, one, two) &&
                InventorySystem::SelectSlot(game, player, 0) && grip.held.Item() == b &&
                inv.Resolve(cargo, two)->Item() == a && inv.activeSlot == 0,
                "quick key follows an instance instead of a cell or definition");
            Expect(InventorySystem::StowHands(game, player) &&
                InventorySystem::EquipFromInventory(inv, cargo, equipped, definitions, things, one) &&
                equipped.GetSlot(EquipmentSlot::Torso).Item() == b &&
                InventorySystem::SelectSlot(game, player, 0) && grip.held.Item() == b &&
                equipped.GetSlot(EquipmentSlot::Torso).IsEmpty(),
                "item shortcut follows the same ID through equipment and hands");
            Expect(InventorySystem::StowHands(game, player) &&
                InventorySystem::BindShortcut(game, player, 1, two) &&
                InventorySystem::SelectSlot(game, player, 1), "select second value item");
            const auto gun = game.CreateEntity();
            game.AddComponent<WeaponComponent>(gun, WeaponComponent{});
            Expect(InventorySystem::PickupWeapon(game, player, gun, 2, false) &&
                InventorySystem::SelectSlot(game, player, 2) &&
                InventorySystem::StowToEquipment(game, player, EquipmentSlot::PrimaryWeapon) &&
                grip.IsEmpty() && inv.activeSlot == inv.InvalidSlot && inv.GetItem(2) == gun &&
                InventorySystem::SelectSlot(game, player, 2) && grip.Weapon() == gun &&
                inv.activeSlot == 2, "weapon key works on sling and in hands");
            Expect(InventorySystem::StowToEquipment(game, player, EquipmentSlot::PrimaryWeapon) &&
                InventorySystem::SelectSlot(game, player, 1), "prepare mixed save");
            nlohmann::json save;
            InventoryJson::Write(save, inv, cargo, things, &grip, &equipped);
            HandsComponent loadedGrip;
            EquipmentComponent loadedWear;
            auto loaded = InventoryJson::Read(save, cargo, things, &loadedGrip, &loadedWear);
            InventoryJson::RemapWeapons(loaded, cargo, things, [](Entity x) { return x + 17u; },
                &loadedGrip, &loadedWear);
            const auto loadedID = loaded.shortcuts[0].Item();
            Expect(loadedID != b && things.Get(loadedID) && things.Get(loadedID)->durability == .25f &&
                loaded.Locate(cargo, loaded.shortcuts[0]) != InventoryAddress{} &&
                loaded.shortcuts[1] == loadedGrip.held && loadedGrip.held.Item() != a &&
                loaded.GetItem(2) == gun + 17 && loadedWear.GetSlot(EquipmentSlot::PrimaryWeapon).Weapon() == gun + 17,
                "rebuild item, held and equipment keys after save/load with new IDs");
            Expect(things.Destroy(b), "destroy bound instance");
            const auto replacement = things.Create(shirt);
            Expect(replacement != b && !InventorySystem::SelectSlot(game, player, 0) &&
                grip.held.Item() == a && inv.shortcuts[0].IsEmpty() && inv.Resolve(cargo, one)->IsEmpty(),
                "stale key never selects a reused index or stows the held item");
            const auto detached = cargo.Create("Detached", 1);
            cargo.Get(detached)->cells[0].value = replacement;
            Expect(inv.AttachContainer(cargo, detached) &&
                InventorySystem::BindShortcut(game, player, 0, {detached, 0}) && inv.DetachContainer(detached) &&
                !InventorySystem::SelectSlot(game, player, 0) && inv.shortcuts[0].IsEmpty() &&
                grip.held.Item() == a && cargo.Get(detached)->cells[0].Item() == replacement,
                "key cannot reach a detached container");
        }

        {
            ECSRegistry game;
            const auto spawnActor = game.CreateEntity();
            auto& defs = game.Context<EquipmentRegistry>();
            EquipmentDefinition shirt{};
            shirt.name = "Shirt"; shirt.maxDurability = 100.f; shirt.meshName = "DX_Shirt";
            const auto shirtID = defs.Register(shirt);
            auto bag = shirt;
            bag.name = "Pack"; bag.slot = EquipmentSlot::Backpack; bag.storageCapacity = 8;
            const auto spawnBagID = defs.Register(bag);
            EquipmentRegistry loaded;
            auto data = InventoryJson::WriteCatalog(defs);
            Expect(InventoryJson::ReadCatalog(data, loaded) && loaded.Count() == 2 &&
                loaded.Get(shirtID)->meshName == "DX_Shirt" && loaded.Get(spawnBagID)->storageCapacity == 8,
                "catalog preserves item references and mesh names");
            data[0]["slot"] = 99;
            Expect(!InventoryJson::ReadCatalog(data, loaded) && loaded.Count() == 2, "reject broken catalog without remapping IDs");
            using D = ItemSpawn::Destination;
            using L = InventorySystem::Location;
            game.AddComponent<EquipmentVisualComponent>(spawnActor, EquipmentVisualComponent{});
            auto& mask = *game.GetComponent<EquipmentVisualComponent>(spawnActor);
            mask.Show(31); mask.Show(32); mask.Show(0); mask.Hide(0);
            Expect(mask.IsVisible(31) && !mask.IsVisible(32) && !mask.IsVisible(0), "garment mask boundaries");
            mask.dirty = false;
            Expect(ItemSpawn::Give(game, spawnActor, {shirtID, .4f}, D::Worn) && mask.dirty &&
                !ItemSpawn::Give(game, spawnActor, {shirtID}, D::Worn), "equip from catalog only into an empty slot");
            mask.dirty = false;
            Expect(InventorySystem::Transfer(game, spawnActor, L::Worn(EquipmentSlot::Torso), L::Held()) &&
                mask.dirty && game.Context<ItemRegistry>().Get(game.GetComponent<HandsComponent>(spawnActor)->held.Item())->durability == .4f,
                "taking worn item invalidates visibility and keeps condition");
            Expect(!ItemSpawn::Give(game, spawnActor, {spawnBagID}, D::Hands) &&
                !ItemSpawn::Give(game, spawnActor, {spawnBagID}, D::Cargo) &&
                !ItemSpawn::Give(game, spawnActor, {spawnBagID, 0.f}, D::Worn) &&
                ItemSpawn::Give(game, spawnActor, {spawnBagID}, D::Worn) &&
                ItemSpawn::Give(game, spawnActor, {shirtID}, D::Cargo), "spawn respects hands, storage and backpack rules");
        }

        {
            ECSRegistry pickupWorld;
            const auto collector = pickupWorld.CreateEntity();
            const auto parcel = pickupWorld.CreateEntity();
            EquipmentDefinition type{};
            type.name = "Gloves"; type.slot = EquipmentSlot::Hands; type.maxDurability = 50;
            const auto typeID = pickupWorld.Context<EquipmentRegistry>().Register(type);
            pickupWorld.AddComponent<ActiveComponent>(parcel, ActiveComponent{});
            pickupWorld.AddComponent<InteractionComponent>(parcel, InteractionComponent{});
            EquipmentInstance originalGloves{};
            originalGloves.definitionID = typeID;
            originalGloves.durability = .6f;
            originalGloves.wetness = .9f;
            originalGloves.dirt = .3f;
            originalGloves.damageID = 17;
            const auto glovesID = pickupWorld.Context<ItemRegistry>().Create(originalGloves);
            pickupWorld.AddComponent<ItemPickupComponent>(parcel, ItemPickupComponent{glovesID});
            EventQueue inputs;
            inputs.Emit(InteractionEvent{collector, parcel});
            WeaponPickupSystem pickups;
            ItemSpawn::Give(pickupWorld, collector, {typeID}, ItemSpawn::Destination::Hands);
            pickups.Update(pickupWorld, collector, inputs, .01f);
            Expect(!pickups.GetFeedback().success && pickupWorld.HasComponent<ActiveComponent>(parcel) &&
                pickupWorld.HasComponent<ItemPickupComponent>(parcel), "occupied hands leave pickup in scene");
            using Loc = InventorySystem::Location;
            InventorySystem::Transfer(pickupWorld, collector, Loc::Held(), Loc::Worn(type.slot));
            pickups.Update(pickupWorld, collector, inputs, .01f);
            const auto collected = pickupWorld.GetComponent<HandsComponent>(collector)->held.Item();
            const auto* collectedData = pickupWorld.Context<ItemRegistry>().Get(collected);
            Expect(pickups.GetFeedback().success && collected == glovesID && collectedData && collectedData->durability == .6f &&
                collectedData->dirt == .3f && collectedData->wetness == .9f && collectedData->damageID == 17 &&
                !pickupWorld.HasComponent<ActiveComponent>(parcel) && !pickupWorld.HasComponent<ItemPickupComponent>(parcel)
                && !pickupWorld.HasComponent<InteractionComponent>(parcel), "take authored pickup once into hands");
            Expect(!ItemSpawn::MoveToWorld(pickupWorld, collector, INVALID_ENTITY) &&
                pickupWorld.GetComponent<HandsComponent>(collector)->held.Item() == glovesID,
                "failed placement leaves original item in hands");
            const auto onFloor = pickupWorld.CreateEntity();
            pickupWorld.AddComponent<ItemPickupComponent>(onFloor, ItemPickupComponent{});
            pickupWorld.AddComponent<ActiveComponent>(onFloor, ActiveComponent{});
            auto* collectorInv = pickupWorld.GetComponent<InventoryComponent>(collector);
            collectorInv->shortcuts[0].value = glovesID;
            Expect(ItemSpawn::MoveToWorld(pickupWorld, collector, onFloor) &&
                collectorInv->shortcuts[0].IsEmpty() && pickupWorld.GetComponent<HandsComponent>(collector)->IsEmpty() &&
                pickupWorld.GetComponent<ItemPickupComponent>(onFloor)->itemID == glovesID,
                "drop keeps the same ID and clears the previous shortcut");
            const auto receiver = pickupWorld.CreateEntity();
            EventQueue nextInput;
            nextInput.Emit(InteractionEvent{receiver, onFloor});
            pickups.Update(pickupWorld, receiver, nextInput, .01f);
            Expect(pickupWorld.GetComponent<HandsComponent>(receiver)->held.Item() == glovesID,
                "another owner picks up the original instance");
            pickups.Update(pickupWorld, collector, inputs, .01f);
            Expect(pickupWorld.GetComponent<HandsComponent>(collector)->IsEmpty(), "replaying interaction cannot duplicate pickup");
        }

        {
            TransformComponent dropOrigin{};
            dropOrigin.position = {10.f, 0.f, 5.f};
            dropOrigin.scale = {3.f, 3.f, 3.f};
            DirectX::XMFLOAT3 place{}, throwVelocity{};
            Expect(ItemDropSystem::CalculateDrop(dropOrigin, place, throwVelocity) &&
                std::abs(place.z - 4.3f) < .001f && std::abs(place.y - 1.2f) < .001f &&
                std::abs(throwVelocity.z + 1.f) < .001f, "drop faces character front and ignores scale");
            dropOrigin.rotation.y = -DirectX::XM_PIDIV2;
            Expect(ItemDropSystem::CalculateDrop(dropOrigin, place, throwVelocity) &&
                std::abs(place.x - 10.7f) < .001f && std::abs(place.z - 5.f) < .001f &&
                std::abs(throwVelocity.x - 1.f) < .001f, "drop follows rotated character");
            ECSRegistry dropWorld;
            auto& dropDefs = dropWorld.Context<EquipmentRegistry>();
            auto& dropItems = dropWorld.Context<ItemRegistry>();
            auto& dropBags = dropWorld.Context<ContainerRegistry>();
            const auto carrierID = dropWorld.CreateEntity();
            EquipmentDefinition packType{};
            packType.name = "Field pack";
            packType.slot = EquipmentSlot::Backpack;
            packType.storageCapacity = 5;
            packType.maxDurability = 80;
            const auto packTypeID = dropDefs.Register(packType);
            Expect(ItemSpawn::Give(dropWorld, carrierID, {packTypeID, .75f}, ItemSpawn::Destination::Worn),
                "create pack for world handoff");
            const auto packItem = dropWorld.GetComponent<EquipmentComponent>(carrierID)->GetSlot(EquipmentSlot::Backpack).Item();
            const auto packStorage = dropItems.Get(packItem)->containerID;
            EquipmentInstance shirtData{};
            auto shirtType = packType;
            shirtType.name = "T-shirt";
            shirtType.slot = EquipmentSlot::Torso;
            shirtType.storageCapacity = 0;
            shirtData.definitionID = dropDefs.Register(shirtType);
            shirtData.wetness = .8f;
            const auto shirtItem = dropItems.Create(shirtData);
            dropBags.Get(packStorage)->cells[3].value = shirtItem;
            using Place = InventorySystem::Location;
            const auto packEntity = dropWorld.CreateEntity();
            dropWorld.AddComponent<ItemPickupComponent>(packEntity, ItemPickupComponent{});
            dropWorld.AddComponent<ActiveComponent>(packEntity, ActiveComponent{});
            Expect(InventorySystem::Transfer(dropWorld, carrierID, Place::Worn(EquipmentSlot::Backpack), Place::Held()) &&
                ItemSpawn::MoveToWorld(dropWorld, carrierID, packEntity) &&
                dropWorld.GetComponent<ItemPickupComponent>(packEntity)->itemID == packItem &&
                dropBags.Get(packStorage)->cells[3].Item() == shirtItem, "dropped pack retains its original contents");
            const auto serializedPack = InventoryJson::WritePickup(packItem, dropItems, dropBags);
            ItemRegistry freshItems;
            ContainerRegistry freshBags;
            // Occupy both old addresses (pockets, pack) to force an actual remap.
            freshBags.Create("Other", 1);
            freshBags.Create("Other 2", 1);
            const auto restoredID = InventoryJson::ReadPickup(serializedPack, freshItems, freshBags);
            const auto* restoredGroundPack = freshItems.Get(restoredID);
            const auto* restoredBag = restoredGroundPack ? freshBags.Get(restoredGroundPack->containerID) : nullptr;
            const auto* restoredShirt = restoredBag ? freshItems.Get(restoredBag->cells.at(3).Item()) : nullptr;
            Expect(restoredGroundPack && restoredGroundPack->durability == .75f && restoredGroundPack->containerID != packStorage &&
                restoredShirt && restoredShirt->wetness == .8f, "scene restores detached pack and remaps storage");
            const auto newCarrier = dropWorld.CreateEntity();
            EventQueue takePack;
            takePack.Emit(InteractionEvent{newCarrier, packEntity});
            WeaponPickupSystem packPickups;
            packPickups.Update(dropWorld, newCarrier, takePack, .01f);
            Expect(InventorySystem::Transfer(dropWorld, newCarrier, Place::Held(), Place::Worn(EquipmentSlot::Backpack)) &&
                dropWorld.GetComponent<InventoryComponent>(newCarrier)->Locate(dropBags, InventoryCell{shirtItem}) ==
                InventoryAddress{packStorage, 3}, "new wearer has access to the same stored item");
            const auto legacyID = InventoryJson::ReadPickup({{"definition", packTypeID}, {"durability", .25f}},
                freshItems, freshBags);
            Expect(freshItems.Get(legacyID) && freshItems.Get(legacyID)->durability == .25f,
                "old scene pickup without contents remains readable");
        }

        // The inventory panel and direct transfers share the same validation.
        {
            ECSRegistry game;
            const auto actorID = game.CreateEntity();
            auto& inv = *InventorySystem::EnsureInventory(game, actorID);
            auto& bags = game.Context<ContainerRegistry>();
            auto& objects = game.Context<ItemRegistry>();
            auto& catalog = game.Context<EquipmentRegistry>();
            auto& worn = *game.GetComponent<EquipmentComponent>(actorID);
            auto& grip = *game.GetComponent<HandsComponent>(actorID);
            using Where = InventorySystem::Location;
            auto transfer = [&](Where from, Where to) {
                return InventorySystem::Transfer(game, actorID, from, to);
            };
            const auto heldGun = game.CreateEntity();
            const auto storedGun = game.CreateEntity();
            game.AddComponent<WeaponComponent>(heldGun, WeaponComponent{});
            game.AddComponent<WeaponComponent>(storedGun, WeaponComponent{});
            InventorySystem::PickupWeapon(game, actorID, heldGun, 0);
            InventorySystem::PickupWeapon(game, actorID, storedGun, 1, false);
            const auto pocket = Where::Cargo(inv.Locate(bags, storedGun));
            const auto sling = Where::Worn(EquipmentSlot::PrimaryWeapon);
            const auto holster = Where::Worn(EquipmentSlot::Holster);
            Expect(transfer(pocket, sling) && inv.Resolve(bags, pocket.address)->IsEmpty() &&
                worn.GetSlot(sling.slot).Weapon() == storedGun && grip.Weapon() == heldGun &&
                inv.activeSlot == 0 && inv.GetItem(1) == storedGun,
                "place a stored rifle on the sling without changing occupied hands");
            Expect(!transfer(sling, holster) && worn.GetSlot(holster.slot).IsEmpty() &&
                worn.GetSlot(sling.slot).Weapon() == storedGun && grip.Weapon() == heldGun,
                "reject rifle in pistol holster without changing slots");
            Expect(transfer(Where::Held(), sling) && grip.Weapon() == storedGun &&
                worn.GetSlot(sling.slot).Weapon() == heldGun && inv.activeSlot == 1 &&
                game.GetComponent<EquippedWeaponComponent>(actorID)->weapon == storedGun,
                "direct sling swap updates the active weapon and shortcut");
            Expect(transfer(sling, pocket) && transfer(Where::Held(), sling) && grip.IsEmpty(),
                "return sling weapon to a specific cell and put held weapon on sling");

            EquipmentDefinition shirtType{};
            shirtType.name = "Shirt";
            shirtType.slot = EquipmentSlot::Torso;
            shirtType.maxDurability = 1.f;
            EquipmentInstance shirtData{};
            shirtData.definitionID = catalog.Register(shirtType);
            const auto shirtHandle = objects.Create(shirtData);
            const auto origin = Where::Cargo(inv.FindFreeCell(bags));
            inv.Resolve(bags, origin.address)->value = shirtHandle;
            const auto torso = Where::Worn(EquipmentSlot::Torso);
            Expect(!transfer(origin, sling) && transfer(origin, torso) &&
                worn.GetSlot(torso.slot).Item() == shirtHandle && !transfer(torso, pocket) &&
                inv.Resolve(bags, pocket.address)->Weapon() == heldGun &&
                transfer(torso, origin) && inv.Resolve(bags, origin.address)->Item() == shirtHandle,
                "clothing checks both sides of a transfer and returns the same shirt");
            EquipmentDefinition bagType = shirtType;
            bagType.name = "Backpack";
            bagType.slot = EquipmentSlot::Backpack;
            bagType.storageCapacity = 8;
            EquipmentInstance bagData{};
            bagData.definitionID = catalog.Register(bagType);
            auto handle = objects.Create(bagData);
            const auto back = Where::Worn(EquipmentSlot::Backpack);
            Expect(InventorySystem::HoldItem(game, actorID, handle) && transfer(Where::Held(), back) &&
                inv.Capacity(bags) == 14 && !transfer(back, Where::Cargo(inv.FindFreeCell(bags))) &&
                transfer(back, Where::Held()) && !grip.allowStow && inv.Capacity(bags) == 6 &&
                transfer(Where::Held(), back) && inv.Capacity(bags) == 14,
                "wearing and removing a backpack attaches its capacity exactly once");
        }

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

    NpcTacticalComponent contactRecovery;
    contactRecovery.contactObservationAttempts = 3;
    contactRecovery.contactPhaseTimer = 5.0f;
    contactRecovery.BeginContactLoss();
    Expect(contactRecovery.contactPhase ==
            NpcTacticalComponent::ContactPhase::ReturnToCover &&
        contactRecovery.contactObservationAttempts == 0 &&
        contactRecovery.contactPhaseTimer == 0.0f,
        "a new lost-contact episode starts with a clean return-to-cover budget");
    contactRecovery.BeginContactObservation(0.35f);
    Expect(contactRecovery.contactPhase ==
            NpcTacticalComponent::ContactPhase::ObserveFromCover &&
        std::abs(contactRecovery.contactPhaseTimer - 0.35f) < 0.0001f,
        "reaching protection starts one bounded observation delay");
    contactRecovery.contactObservationAttempts = 1;
    contactRecovery.BeginContactSearchHandoff();
    Expect(contactRecovery.contactPhase ==
            NpcTacticalComponent::ContactPhase::HandOffToSearch &&
        contactRecovery.contactPhaseTimer == 0.0f,
        "an exhausted observation hands control to ordinary search");
    contactRecovery.ResetContactPhase();
    Expect(!contactRecovery.HasActiveContactPhase() &&
        contactRecovery.contactObservationAttempts == 0,
        "reacquiring or forgetting the target clears lost-contact state");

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
        Expect(NpcRouteGeometry::Assess(crossing, &contact).crossesContact &&
            !NpcRouteGeometry::Assess(crossing, nullptr).crossesContact,
            "cover route rejects a visible crossing without exposing hidden targets");
        const auto walked = NpcRouteGeometry::Assess(detour, &contact);
        Expect(!walked.crossesContact && std::abs(walked.length - 14.0f) < 0.001f,
            "cover route follows Detour corners and measures the entire detour");
        Expect(!NpcRouteGeometry::Assess(escape, &contact).crossesContact &&
            !NpcRouteGeometry::Assess(otherFloor, &contact).crossesContact,
            "cover route permits escape from a nearby opponent and movement on another floor");
        NPCCombatComponent observer;
        Expect(!observer.RecentRouteContact(),
            "an unobserved corner supplies no enemy position to a cover query");
        observer.ObserveVisibleTarget(contact, 0.0f, false, true);
        observer.targetVisible = true;
        const XMFLOAT3 walkToOpening[]{{-3.5f, 0.0f, 1.0f}, {-0.7f, 0.0f, 1.0f}};
        Expect(NpcRouteGeometry::Assess(walkToOpening, observer.RecentRouteContact()).crossesContact,
            "a safe waiting position does not legalize an opening beside a seen opponent");
        observer.targetVisible = false;
        observer.TickTargetObservation(1.0f);
        Expect(NpcRouteGeometry::Assess(walkToOpening, observer.RecentRouteContact()).crossesContact &&
            !NpcRouteGeometry::Assess(escape, observer.RecentRouteContact()).crossesContact,
            "a brief occlusion retains the old corner but still permits an outward escape");
        observer.TickTargetObservation(0.30f);
        Expect(observer.hasLastKnownPosition && !observer.RecentRouteContact() &&
            !NpcRouteGeometry::Assess(walkToOpening, observer.RecentRouteContact()).crossesContact,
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
        tactical.squadBuddyFiringPoint = left;
        const auto score = [&](NpcSquadRole role, const DirectX::XMFLOAT3& point)
        {
            tactical.role = role;
            return NpcCoverQuery::ScorePosition(tactical, npc, contact, point);
        };
        Expect(score(NpcSquadRole::None, left) == score(NpcSquadRole::None, right) &&
            score(NpcSquadRole::Flanker, left) > score(NpcSquadRole::Flanker, right),
            "flanker prefers the equally accessible cover away from its support partner");
        tactical.role = NpcSquadRole::Flanker;
        tactical.squadBuddyAnchor = npc;
        tactical.squadBuddyFiringPoint = npc;
        tactical.squadCoveringFireReady = true;
        const DirectX::XMFLOAT3 sameWall{0, 0, 2};
        const DirectX::XMFLOAT3 sideOpening{6, 0, 2};
        Expect(NpcCoverQuery::ScorePosition(tactical, npc, contact, sameWall,
                &sideOpening) <
            NpcCoverQuery::ScorePosition(tactical, npc, contact, sameWall),
            "flank cover is ranked by its actual firing opening, not its waiting point");
        tactical.squadCoveringFireReady = false;
        tactical.squadBuddyAnchor = left;
        tactical.squadBuddyFiringPoint = left;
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
        tactical.squadBuddyFiringPoint = tactical.squadBuddyAnchor;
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
    NpcTacticalComponent crossfire{};
    crossfire.role = NpcSquadRole::Flanker;
    crossfire.squadBuddy = 11;
    crossfire.squadBuddyAnchor = {0.0f, 0.0f, 0.0f};
    crossfire.squadBuddyFiringPoint = {0.0f, 0.0f, 0.0f};
    const DirectX::XMFLOAT3 crossfireThreat{0.0f, 0.0f, 10.0f};
    Expect(NpcCombatDecisionRules::SharesEnemyShotLane(
            crossfireThreat, {0.0f, 0.0f, 4.0f}, {0.5f, 0.0f, 0.0f}),
        "fighters at different depths in one corridor share an enemy shot lane");
    Expect(!NpcCombatDecisionRules::SharesEnemyShotLane(
            crossfireThreat, {0.0f, 0.0f, 4.0f}, {3.0f, 0.0f, 0.0f}),
        "a separated lateral firing point breaks the shared shot lane");
    Expect(NpcCombatDecisionRules::CrowdsAlly(
            {1.5f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}),
        "fighters less than two meters apart crowd the same firing position");
    Expect(!NpcCombatDecisionRules::CrowdsAlly(
            {2.1f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}),
        "fighters with separate firing positions do not crowd each other");
    Expect(!NpcCombatDecisionRules::CrowdsAlly(
            {0.0f, 3.0f, 0.0f}, {0.0f, 0.0f, 0.0f}),
        "fighters on different decks can use the same horizontal position");
    Expect(!NpcCombatDecisionRules::HasUsefulSquadCrossfire(
            crossfire, {0.5f, 0.0f, 0.0f}, crossfireThreat),
        "flanker standing beside the suppressor has no useful crossfire angle");
    Expect(NpcCombatDecisionRules::HasUsefulSquadCrossfire(
            crossfire, {5.0f, 0.0f, 5.0f}, crossfireThreat),
        "a separated lateral position forms a useful squad crossfire angle");
    Expect(NpcCombatDecisionRules::HasUsefulSquadCrossfire(
            crossfire, {0.0f, 0.0f, 20.0f}, crossfireThreat),
        "a separated rear position is also a useful crossfire angle");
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
