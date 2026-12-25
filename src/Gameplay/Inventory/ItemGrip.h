#pragma once
#include "CarryPose.h"
#include "HandsComponent.h"
#include "EquipmentRegistry.h"
#include "Gameplay/Combat/WeaponComponent.h"
#include "Json/json.hpp"
#include <filesystem>
#include <fstream>
#include <cmath>

namespace FoyeGrip
{
    // v1 swaps Y/Z for both spaces. Kevin's publisher converts the root only:
    // child bone axes need the Assimp Z reflection instead of the model swap.
    inline DirectX::XMFLOAT3 Angles(DirectX::FXMMATRIX matrix)
    {
        DirectX::XMFLOAT4X4 m;
        DirectX::XMStoreFloat4x4(&m,matrix);
        const float h=std::hypot(m._31,m._33);
        return {std::atan2(-m._32,h), h<1e-5f ? std::atan2(-m._13,m._11) : std::atan2(m._31,m._33),
            h<1e-5f ? 0.f : std::atan2(m._12,m._22)};
    }

    inline void FromHandSpace(WeaponGripTransform& grip)
    {
        using namespace DirectX;
        const auto p=grip.position, r=grip.rotation;
        grip.position={p.x,p.z,-p.y};
        grip.rotation=Angles(XMMatrixRotationRollPitchYaw(r.x,r.y,r.z)*XMMatrixRotationX(-XM_PIDIV2));
    }

    inline DirectX::XMFLOAT3 Wrist(DirectX::XMFLOAT3 r)
    {
        using namespace DirectX;
        return Angles(XMMatrixRotationX(XM_PIDIV2)*XMMatrixRotationRollPitchYaw(r.x,r.y,r.z));
    }

    struct Profile
    {
        std::string bone = "mixamorig:RightHand";
        std::string clip = "Kevin_Idle_Gun_R_SoftSway";
        std::string raisedClip = "Kevin_Aim_Rifle";
        WeaponGripTransform local{{.036f,.044f,.080f},{0,0,-1.535f},{1,1,1}};
        Profile() { FromHandSpace(local); }
    };

    inline DirectX::XMFLOAT3 Vector(const nlohmann::json& j)
    {
        if (!j.is_array() || j.size()!=3) throw std::invalid_argument("Expected xyz");
        DirectX::XMFLOAT3 v{j[0].get<float>(),j[1].get<float>(),j[2].get<float>()};
        if (!std::isfinite(v.x)||!std::isfinite(v.y)||!std::isfinite(v.z))
            throw std::invalid_argument("Invalid grip");
        return v;
    }

    inline bool Read(const std::string& model, Profile& output, WeaponComponent* weapon, bool fp)
    {
        try {
            std::ifstream input(std::filesystem::path(model).replace_extension(fp ? ".fp.grip.json" : ".grip.json"));
            if (!input) return false;
            const auto j=nlohmann::json::parse(input);
            if(j.at("version")!=1 || j.at("weapon")!=(weapon!=nullptr)) return false;
            Profile p;
            p.bone=j.at("bone").get<std::string>();
            p.clip=j.at("clip").get<std::string>();
            p.local.position=Vector(j.at("position"));
            p.local.rotation=Vector(j.at("rotation"));
            p.local.scale=Vector(j.at("scale"));
            if (p.bone.empty()||p.clip.empty()||p.local.scale.x<=0||p.local.scale.y<=0||p.local.scale.z<=0)
                return false;
            p.raisedClip=j.value("raised_clip",p.raisedClip);
            FromHandSpace(p.local);
            if(weapon){
                auto copy=*weapon;
                copy.foyeGrip=true;
                copy.separateFPGrip=false;
                copy.enableLeftHandIK=copy.enableFirstPersonLeftHandIK=false;
                copy.rightHandBone=p.bone;
                copy.worldGrip=copy.firstPersonGrip=p.local;
                copy.rifleIdleAnimation=p.clip;
                if(j.contains("left_hand")){
                    copy.leftHandGrip=copy.firstPersonLeftHandGrip=Vector(j.at("left_hand"));
                    copy.leftHandRotation=copy.firstPersonLeftHandRotation=Wrist(Vector(j.at("left_rotation")));
                }
                if(j.contains("muzzle")) copy.muzzlePosition=Vector(j.at("muzzle"));
                *weapon=std::move(copy);
            }
            output=std::move(p);
            return true;
        } catch(const std::exception&){ return false; }
    }
    inline bool Load(const std::string& model, Profile& output, WeaponComponent* weapon=nullptr)
    {
        if (!Read(model,output,weapon,false)) return false;
        if (weapon) {
            auto separate=*weapon;
            Profile fp;
            if (Read(model,fp,&separate,true) && fp.bone==output.bone) {
                weapon->firstPersonGrip=fp.local;
                weapon->firstPersonLeftHandGrip=separate.firstPersonLeftHandGrip;
                weapon->firstPersonLeftHandRotation=separate.firstPersonLeftHandRotation;
                weapon->separateFPGrip=true;
            }
        }
        return true;
    }
}
