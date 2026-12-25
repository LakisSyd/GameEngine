#pragma once
#include <array>
#include <memory>
#include <string_view>
#include "ECSRegistry.h"
#include "CharacterVitalsComponent.h"
#include "AnimationComponent.h"

// Only a real death requests physics. Disabled prefab actors remain invisible.
struct FallenCharacter
{
    btVector3 velocity{0, 0, 0};
    static void Begin(ECSRegistry& registry, Entity id)
    {
        if (!registry.HasComponent<ActiveComponent>(id)) return;
        FallenCharacter fall;
        if (const auto* m = registry.GetComponent<CharacterMovement>(id))
            fall.velocity = btVector3(m->walkDirection.x, 0, m->walkDirection.z) *
                std::clamp(m->currentSpeed, 0.0f, 9.0f);
        registry.AddComponent<FallenCharacter>(id, fall);
        registry.RemoveComponent<ActiveComponent>(id);
    }
};

struct RagdollRecoveryComponent
{
    std::vector<DirectX::XMFLOAT4X4> startPose;

    float elapsedTime = 0.0f;
    float blendDuration = 0.5f;

    bool blending = true;
    bool getUpStarted = false;

    int getUpAnimationIndex = -1;

    std::vector<DirectX::XMFLOAT4X4> targetPose;
};

// One doll owns all its constraints and rigid bodies. Its ECS owner is move-only.
class CharacterRagdoll
{
    enum Part : size_t { Pelvis, Chest, Head, LThigh, LShin, RThigh, RShin,
        LArm, LForearm, RArm, RForearm, Count };
    struct Link
    {
        std::unique_ptr<btCapsuleShape> shape;
        std::unique_ptr<btRigidBody> body;
        btTransform initialInverse;
    };
    struct Binding
    {
        Part part = Pelvis;
        XMFLOAT4X4 local{};
    };
    std::array<Link, Count> links;
    std::vector<std::unique_ptr<btTypedConstraint>> joints;
    std::vector<Binding> bindings;
    btDiscreteDynamicsWorld* world = nullptr;

    static XMMATRIX MatrixOf(const btTransform& t)
    {
        const auto q = t.getRotation();
        const auto& p = t.getOrigin();
        return XMMatrixRotationQuaternion(XMVectorSet(q.x(), q.y(), q.z(), q.w())) *
            XMMatrixTranslation(p.x(), p.y(), p.z());
    }

    

    // Fingers, toes and helper joints follow the same rigid delta as their limb.
    static Part Owner(std::string_view name)
    {
        if (name.starts_with("mixamorig:")) name.remove_prefix(10);
        if (name == "Hips" || name == "Spine") return Pelvis;
        if (name.starts_with("Head") || name == "Neck") return Head;
        const bool left = name.starts_with("Left");
        if (!left && !name.starts_with("Right")) return Chest;
        name.remove_prefix(left ? 4 : 5);
        if (name.starts_with("UpLeg")) return left ? LThigh : RThigh;
        if (name.starts_with("Leg") || name.starts_with("Foot") || name.starts_with("Toe"))
            return left ? LShin : RShin;
        if (name.starts_with("Arm")) return left ? LArm : RArm;
        if (name.starts_with("ForeArm") || name.starts_with("Hand"))
            return left ? LForearm : RForearm;
        return Chest;
    }

    void Connect(Part parent, Part child, const btVector3& anchor,
        const btVector3& axis, float swing, float twist, float lower = 0.0f)
    {
        auto& a = *links[parent].body;
        auto& b = *links[child].body;
        const bool hinge = twist == 0;
        // A common world frame gives exactly coincident pivots at activation.
        const btTransform frame(shortestArcQuat(hinge ? btVector3(0,0,1) :
            btVector3(1,0,0), axis.normalized()), anchor);
        const auto fa = links[parent].initialInverse * frame;
        const auto fb = links[child].initialInverse * frame;
        if (hinge)
        {
            auto joint = std::make_unique<btHingeConstraint>(a, b, fa, fb, true);
            joint->setLimit(lower, swing);
            joints.push_back(std::move(joint));
        }
        else
        {
            auto joint = std::make_unique<btConeTwistConstraint>(a, b, fa, fb);
            joint->setLimit(swing, swing, twist);
            joints.push_back(std::move(joint));
        }
    }

public:
    XMFLOAT3 boundsMin{}, boundsMax{};
    std::vector<XMFLOAT4X4> original;
    CharacterRagdoll() = default;
    CharacterRagdoll(const CharacterRagdoll&) = delete;
    CharacterRagdoll& operator=(const CharacterRagdoll&) = delete;
    ~CharacterRagdoll()
    {
        if (!world || PhysicsWorld::Get().GetWorld() != world) return;
        for (auto& joint : joints) world->removeConstraint(joint.get());
        for (auto& link : links) world->removeRigidBody(link.body.get());
    }

    btVector3 GetPelvisPosition() const
    {
        return links[Pelvis].body->getCenterOfMassPosition();
    }

    btQuaternion GetPelvisRotation() const
    {
        return links[Pelvis].body->getOrientation();
    }

    bool IsSettled() const
    {
        for (const auto& link : links)
        {
            if (!link.body)
                return false;

            if (link.body->getLinearVelocity().length2() > 0.04f)
                return false;

            if (link.body->getAngularVelocity().length2() > 0.09f)
                return false;
        }

        return true;
    }

    bool Start(const std::unordered_map<std::string, AssimpModelClass::BoneInfo>& bones,
        const std::vector<XMFLOAT4X4>& pose, const XMMATRIX& model, const btVector3& velocity)
    {
        if (world || !PhysicsWorld::Get().GetWorld() || pose.empty() ||
            XMMatrixIsNaN(model) || XMMatrixIsInfinite(model) ||
            XMVectorGetX(XMMatrixDeterminant(model)) == 0.0f) return false;
        enum Point { Hip, Spine, Neck, Skull, LH, LK, LA, RH, RK, RA,
            LS, LE, LW, RS, RE, RW, Points };
        static constexpr const char* names[Points] = {
            "Hips","Spine","Neck","Head","LeftUpLeg","LeftLeg","LeftFoot",
            "RightUpLeg","RightLeg","RightFoot","LeftArm","LeftForeArm","LeftHand",
            "RightArm","RightForeArm","RightHand" };
        std::array<btVector3, Points> p;
        for (size_t i = 0; i < Points; ++i)
        {
            auto it = bones.find(std::string("mixamorig:") + names[i]);
            if (it == bones.end()) it = bones.find(names[i]);
            if (it == bones.end()) return false;
            const auto& info = it->second;
            if (static_cast<size_t>(info.boneIndex) >= pose.size()) return false;
            const auto boneWorld = XMMatrixInverse(nullptr, XMLoadFloat4x4(&info.offsetMatrix)) *
                XMLoadFloat4x4(&pose[info.boneIndex]) * model;
            if (XMMatrixIsNaN(boneWorld) || XMMatrixIsInfinite(boneWorld)) return false;
            const auto pos = boneWorld.r[3];
            p[i] = btVector3(XMVectorGetX(pos), XMVectorGetY(pos), XMVectorGetZ(pos));
        }
        const float unit = p[Hip].distance(p[Neck]) / 0.55f;
        if (unit < 0.15f || unit > 10.0f || p[LS].distance2(p[RS]) < 1e-6f)
            return false;
        const auto up = (p[Neck] - p[Hip]).normalized();
        const auto right = (p[RS] - p[LS]).normalized();
        const auto waist = p[Spine];
        const auto segment = [&](Part part, btVector3 start, btVector3 end,
            float radius, float mass)
        {
            const auto delta = end - start;
            const float length = delta.length();
            if (!(length > 0.01f * unit && length < unit)) return false;
            auto& link = links[part];
            radius *= unit;
            link.shape = std::make_unique<btCapsuleShape>(radius,
                (std::max)(0.001f, length - 2 * radius));
            btVector3 inertia;
            link.shape->calculateLocalInertia(mass, inertia);
            const btTransform t(shortestArcQuat(btVector3(0,1,0), delta / length),
                (start + end) * 0.5f);
            link.initialInverse = t.inverse();
            link.body = std::make_unique<btRigidBody>(mass, nullptr, link.shape.get(), inertia);
            link.body->setCenterOfMassTransform(t);
            link.body->setInterpolationWorldTransform(t);
            link.body->setDamping(0.14f, 0.68f);
            link.body->setFriction(0.8f);
            link.body->setSleepingThresholds(0.12f, 0.25f);
            link.body->setLinearVelocity(velocity);
            return true;
        };
        if (!segment(Pelvis, p[Hip] - up * (0.09f * unit), waist, 0.134f, 12) ||
            !segment(Chest, waist, p[Neck], 0.148f, 21) ||
            !segment(Head, p[Neck], p[Skull] + up * (0.16f * unit), 0.105f, 5))
            return false;
        Connect(Pelvis, Chest, waist, up, 0.45f, 0.36f);
        Connect(Chest, Head, p[Neck], up, 0.55f, 0.48f);
        for (const bool left : {true, false})
        {
            const auto thigh = left ? LThigh : RThigh, shin = left ? LShin : RShin;
            const auto arm = left ? LArm : RArm, fore = left ? LForearm : RForearm;
            const auto hip = p[left ? LH : RH], knee = p[left ? LK : RK], ankle = p[left ? LA : RA];
            const auto shoulder = p[left ? LS : RS], elbow = p[left ? LE : RE], wrist = p[left ? LW : RW];
            if (!segment(thigh, hip, knee, 0.087f, 8) ||
                !segment(shin, knee, ankle, 0.065f, 4) ||
                !segment(arm, shoulder, elbow, 0.059f, 3) ||
                !segment(fore, elbow, wrist, 0.05f, 2)) return false;
            Connect(Pelvis, thigh, hip, knee - hip, 1.05f, 0.48f);
            Connect(Chest, arm, shoulder, elbow - shoulder, 1.45f, 0.75f);
            // Follow the bend plane already visible in the animation. At full
            // extension use the shoulder line as a stable fallback axis.
            const auto bend = [&](Part a, Part b, btVector3 ab, btVector3 bc,
                btVector3 pivot, btVector3 fallback)
            {
                ab.normalize();
                bc.normalize();
                const auto axis = ab.cross(bc);
                const float angle = btAcos(std::clamp(ab.dot(bc), -1.0f, 1.0f));
                Connect(a, b, pivot, axis.length2() > 0.01f ? axis : fallback,
                    (std::max)(0.05f, 2.4f - angle), 0, -angle - 0.05f);
            };
            bend(thigh, shin, knee - hip, ankle - knee, knee, right);
            bend(arm, fore, elbow - shoulder, wrist - elbow, elbow, -right);
        }

        original = pose;
        bindings.resize(pose.size());
        for (const auto& [name, info] : bones)
        {
            const auto index = static_cast<size_t>(info.boneIndex);
            if (index >= pose.size()) return false;
            auto& bind = bindings[index];
            bind.part = Owner(name);
            XMStoreFloat4x4(&bind.local, XMLoadFloat4x4(&pose[index]) *
                model * MatrixOf(links[bind.part].initialInverse));
        }
        // Register only after the whole rig passed validation. A separate
        // group avoids self-collisions, character controllers and other dolls.
        world = PhysicsWorld::Get().GetWorld();
        constexpr int dollGroup = 1 << 10;
        for (auto& link : links)
            world->addRigidBody(link.body.get(), dollGroup,
                btBroadphaseProxy::StaticFilter | btBroadphaseProxy::KinematicFilter |
                btBroadphaseProxy::DefaultFilter);
        for (auto& joint : joints) world->addConstraint(joint.get(), true);
        // A small loss of balance lets even a perfectly symmetric idle fall.
        links[Chest].body->applyCentralImpulse(right.cross(up) * 5.0f);
        return true;
    }

    void Sample(const XMMATRIX& model, std::vector<XMFLOAT4X4>& pose)
    {
        const auto inverse = XMMatrixInverse(nullptr, model);
        if (XMMatrixIsNaN(inverse) || XMMatrixIsInfinite(inverse)) return;
        std::array<XMMATRIX, Count> current;
        btVector3 low(BT_LARGE_FLOAT, BT_LARGE_FLOAT, BT_LARGE_FLOAT);
        btVector3 high = -low;
        for (size_t i = 0; i < Count; ++i)
        {
            const auto& t = links[i].body->getCenterOfMassTransform();
            current[i] = MatrixOf(t) * inverse;
            btVector3 a, b;
            links[i].shape->getAabb(t, a, b);
            low.setMin(a);
            high.setMax(b);
        }
        boundsMin = {low.x(), low.y(), low.z()};
        boundsMax = {high.x(), high.y(), high.z()};
        pose.resize(bindings.size());
        for (size_t i = 0; i < bindings.size(); ++i)
            XMStoreFloat4x4(&pose[i], XMLoadFloat4x4(&bindings[i].local) * current[bindings[i].part]);
    }
};

struct RagdollComponent
{
    std::unique_ptr<CharacterRagdoll> doll;
};

namespace RagdollSystem
{

    inline DirectX::XMFLOAT4X4 BlendBone(
        const DirectX::XMFLOAT4X4& from,
        const DirectX::XMFLOAT4X4& to,
        float alpha)
    {
        using namespace DirectX;

        XMVECTOR scaleA, rotationA, positionA;
        XMVECTOR scaleB, rotationB, positionB;

        if (!XMMatrixDecompose(
            &scaleA, &rotationA, &positionA,
            XMLoadFloat4x4(&from)))
            return to;

        if (!XMMatrixDecompose(
            &scaleB, &rotationB, &positionB,
            XMLoadFloat4x4(&to)))
            return to;

        const XMVECTOR scale =
            XMVectorLerp(scaleA, scaleB, alpha);

        const XMVECTOR position =
            XMVectorLerp(positionA, positionB, alpha);

        const XMVECTOR rotation =
            XMQuaternionSlerp(rotationA, rotationB, alpha);

        XMFLOAT4X4 result;

        XMStoreFloat4x4(
            &result,
            XMMatrixAffineTransformation(
                scale,
                XMVectorZero(),
                rotation,
                position
            )
        );

        return result;
    }

    inline void UpdateRecovery(
        ECSRegistry& registry,
        float deltaTime)
    {
        std::vector<Entity> finished;

        registry.ForEach<RagdollRecoveryComponent>(
            [&](Entity id, RagdollRecoveryComponent& recovery)
            {
                auto* animation =
                    registry.GetComponent<AnimationComponent>(id);

                if (!animation ||
                    !registry.HasComponent<ActiveComponent>(id))
                {
                    finished.push_back(id);
                    return;
                }

                auto& pose = animation->finalBoneMatrices;

                // Проверяем размеры до обращения к костям.
                if (pose.empty() ||
                    pose.size() != recovery.startPose.size() ||
                    pose.size() != recovery.targetPose.size())
                {
                    finished.push_back(id);
                    return;
                }

                // Смешивание завершено.
                // Удерживаем первый кадр Kevin_GetUp.
                if (!recovery.blending)
                {
                    pose = recovery.targetPose;
                    return;
                }

                recovery.elapsedTime += deltaTime;

                float alpha = std::clamp(
                    recovery.elapsedTime /
                    max(recovery.blendDuration, 0.0001f),
                    0.0f, 1.0f
                );

                // Smoothstep.
                alpha = alpha * alpha * (3.0f - 2.0f * alpha);

                for (size_t i = 0; i < pose.size(); ++i)
                {
                    pose[i] = BlendBone(
                        recovery.startPose[i],
                        recovery.targetPose[i],
                        alpha
                    );
                }

                if (alpha >= 1.0f)
                {
                    recovery.blending = false;
                    pose = recovery.targetPose;
                }
            });

        for (Entity id : finished)
        {
            registry.RemoveComponent<RagdollRecoveryComponent>(id);
        }
    }
  
    inline bool Recover(ECSRegistry& registry, Entity id)
    {
        auto* state = registry.GetComponent<RagdollComponent>(id);
        auto* transform = registry.GetComponent<TransformComponent>(id);

        if (!state || !state->doll || !transform)
            return false;

        if (!state->doll->IsSettled())
            return false;

        const btVector3 pelvis = state->doll->GetPelvisPosition();

        auto* mesh =
            registry.GetComponent<MeshRendererComponent>(id);

        if (!mesh || !mesh->model)
            return false;

        const int getUpIndex =
            mesh->model->FindAnimationIndexByName("Kevin_GetUp");

        if (getUpIndex < 0)
            return false;

        transform->position.x = pelvis.x();
        transform->position.z = pelvis.z();

        RagdollRecoveryComponent recovery;

        recovery.getUpAnimationIndex = getUpIndex;

        // Последняя физическая поза.
        state->doll->Sample(
            transform->GetWorldMatrix(),
            recovery.startPose
        );

        // Первый кадр анимации подъёма.
        mesh->model->ComputeBoneMatrices(
            getUpIndex,
            0.0f,
            recovery.targetPose
        );

        registry.AddComponent<RagdollRecoveryComponent>(
            id, std::move(recovery)
        );

        registry.AddComponent<ActiveComponent>(
            id, ActiveComponent{}
        );

        return true;
    }

    inline void Update(ECSRegistry& registry, bool playing)
    {
        std::vector<Entity> release;
        registry.ForEach<FallenCharacter>([&](Entity id, FallenCharacter& fall)
        {
            auto* animation = registry.GetComponent<AnimationComponent>(id);
            auto* transform = registry.GetComponent<TransformComponent>(id);
            auto* mesh = registry.GetComponent<MeshRendererComponent>(id);
            auto* state = registry.GetComponent<RagdollComponent>(id);
            if (!playing || registry.HasComponent<ActiveComponent>(id) ||
                !animation || !mesh || !mesh->model || !transform)
            {
                if (state && animation)
                {
                    if (const auto* recovery =
                        registry.GetComponent<RagdollRecoveryComponent>(id))
                    {
                        animation->finalBoneMatrices = recovery->startPose;
                    }
                    else
                    {
                        animation->finalBoneMatrices = state->doll->original;
                    }
                }
                release.push_back(id);
                return;
            }
            if (!state)
            {
                if (animation->finalBoneMatrices.empty() && mesh->model->HasAnimations())
                    mesh->model->UpdateAnimation(*animation, 0.0f);
                auto doll = std::make_unique<CharacterRagdoll>();
                if (!doll->Start(mesh->model->m_boneInfoMap, animation->finalBoneMatrices,
                    transform->GetWorldMatrix(), fall.velocity))
                {
                    release.push_back(id);
                    return;
                }
                registry.AddComponent<RagdollComponent>(id, RagdollComponent{std::move(doll)});
                state = registry.GetComponent<RagdollComponent>(id);
            }
            state->doll->Sample(transform->GetWorldMatrix(), animation->finalBoneMatrices);
        });
        for (Entity id : release)
        {
            registry.RemoveComponent<RagdollComponent>(id);
            registry.RemoveComponent<FallenCharacter>(id);
        }
    }
}
