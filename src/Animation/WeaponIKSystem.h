#pragma once
#include "Gameplay/Inventory/CarryPose.h"
#include "ECSRegistry.h"
#include "Json/json.hpp"
#include <fstream>
#include <unordered_set>
#include "Components.h"
#include "Gameplay/Combat/WeaponComponent.h"
#include "Gameplay/Player/PlayerComponents.h"

class WeaponIKSystem
{
public:
    static DirectX::XMMATRIX GripMatrix(const WeaponGripTransform& grip)
    {
        using namespace DirectX;
        return XMMatrixTranslation(-grip.pivot.x, -grip.pivot.y, -grip.pivot.z) *
            XMMatrixScaling(grip.scale.x, grip.scale.y, grip.scale.z) *
            XMMatrixRotationRollPitchYaw(grip.rotation.x, grip.rotation.y, grip.rotation.z) *
            XMMatrixTranslation(grip.pivot.x + grip.position.x,
                grip.pivot.y + grip.position.y, grip.pivot.z + grip.position.z);
    }
    static DirectX::XMFLOAT3 AttachmentPosition(const WeaponGripTransform& grip)
    {
        DirectX::XMFLOAT3 position{};
        DirectX::XMStoreFloat3(&position, GripMatrix(grip).r[3]);
        return position;
    }
    // Published Kevin actions share names across both views. The upper
    // layer owns the arms when present. Legacy actions retain profile IK.
    static bool UseBakedHands(const std::string& clip)
    {
        static const auto locked = [] {
            std::unordered_set<std::string> result;
            std::ifstream input("assets/model/Kevin_Combat_Game.hands.json");
            if (!input) return result;
            const auto doc = nlohmann::json::parse(input, nullptr, false);
            if (!doc.is_object() || !doc.contains("baked") || !doc["baked"].is_array())
                return result;
            for (const auto& name : doc["baked"])
                if (name.is_string()) result.insert(name.get<std::string>());
            return result;
        }();
        return locked.count(clip) != 0;
    }

    static void Update(ECSRegistry& registry)
    {
        registry.ForEach<AnimationComponent, MeshRendererComponent>(
            [&](Entity entity, AnimationComponent& animation, MeshRendererComponent& mesh) {
                animation.leftHandIKApplied = false;
                animation.leftHandIKError = 0.0f;
                if (!mesh.model || !animation.isPlaying) return;
                const auto* view = registry.GetComponent<FirstPersonViewComponent>(entity);
                if (view && !view->followCamera) return;
                const bool firstPerson = view != nullptr;
                const auto* armClip = mesh.model->GetAnimation(animation.upperBodyAnimationIndex);
                if (!armClip) armClip = mesh.model->GetAnimation(animation.animationIndex);

                const Entity owner = firstPerson ? view->owner : entity;
                if (const auto* ownerAnimation = registry.GetComponent<AnimationComponent>(owner);
                    ownerAnimation && ownerAnimation->socketPreviewEnabled &&
                    !ownerAnimation->socketPreviewApplyIK)
                    return;
                if (const auto* player = registry.GetComponent<PlayerComponent>(owner);
                    player && player->punchActive)
                    return;
                if (const auto* prop = registry.GetComponent<CarryPose>(owner)) {
                    // Authored inspection actions already place the hand.
                    if (!prop->raised || prop->raisedClip != "Kevin_Aim_Rifle") return;
                    using namespace DirectX;
                    XMMATRIX hand, head;
                    if (!mesh.model->TryGetBoneModelTransform(animation,"mixamorig:RightHand",hand)) return;
                    XMVECTOR eye = XMVectorSet(0,2.0f,-.08f,1);
                    if (mesh.model->TryGetBoneModelTransform(animation,"mixamorig:Head",head))
                        eye = head.r[3];
                    hand.r[3] = XMVectorAdd(eye,XMVectorSet(-.08f,-.10f,-.40f,0));
                    mesh.model->ApplyTwoBoneIK(animation,"mixamorig:RightArm",
                        "mixamorig:RightForeArm","mixamorig:RightHand",hand);
                    return;
                }
                if (armClip && UseBakedHands(armClip->name)) return;
                const auto* equipped = registry.GetComponent<EquippedWeaponComponent>(owner);
                const auto* weapon = registry.GetComponent<WeaponComponent>(equipped ? equipped->weapon : owner);
                if (!weapon || !(firstPerson ? weapon->enableFirstPersonLeftHandIK
                    : weapon->enableLeftHandIK)) return;
                using namespace DirectX;
                XMMATRIX rightHand;
                if (!mesh.model->TryGetBoneModelTransform(animation, weapon->rightHandBone, rightHand)) return;
                const XMMATRIX weaponModel = GripMatrix(firstPerson
                    ? weapon->firstPersonGrip : weapon->worldGrip) * rightHand;
                const auto& r = firstPerson ? weapon->firstPersonLeftHandRotation
                    : weapon->leftHandRotation;
                const auto& p = firstPerson ? weapon->firstPersonLeftHandGrip
                    : weapon->leftHandGrip;
                const XMMATRIX target = XMMatrixRotationRollPitchYaw(r.x, r.y, r.z) *
                    XMMatrixTranslation(p.x, p.y, p.z) * weaponModel;
                animation.leftHandIKApplied = mesh.model->ApplyTwoBoneIK(animation,
                    weapon->leftUpperArmBone, weapon->leftForearmBone, weapon->leftHandBone, target);
            });
    }
};
