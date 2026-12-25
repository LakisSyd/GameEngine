#pragma once
#include "ItemGrip.h"
#include "SceneManager.h"
#include <unordered_map>

namespace FoyeGrip
{
    inline void ApplyWeapon(SceneManager& scene,WeaponComponent& weapon)
    {
        Profile profile;
        if(Load(weapon.visualModelPath,profile,&weapon)) return;
        // The existing Kevin publisher writes one shared sidecar for the M4.
        if(weapon.visualModelPath=="assets/model/Rifle_M4_CC0.glb"){
            std::string status;
            if(scene.ImportBlenderWeaponSockets(weapon,status)){
                FromHandSpace(weapon.worldGrip);
                weapon.leftHandRotation=Wrist(weapon.leftHandRotation);
                weapon.firstPersonGrip=weapon.worldGrip;
                weapon.firstPersonLeftHandGrip=weapon.leftHandGrip;
                weapon.firstPersonLeftHandRotation=weapon.leftHandRotation;
            }
        }
    }

    struct Link {
        ItemID item = INVALID_ITEM_ID;
        Entity arms = INVALID_ENTITY, world = INVALID_ENTITY, first = INVALID_ENTITY;
    };
    struct State { std::unordered_map<Entity,Link> links; };

    // Spawn only when the item changes. The regular attachment pass then follows
    // the animated hand every frame. World pickups retain the same ItemID.
    inline void Sync(SceneManager& scene,bool play)
    {
        auto& ecs=scene.GetECSRegistry();
        auto& links=ecs.Context<State>().links;
        std::unordered_map<Entity,Entity> arms;
        if(play) for(auto& [id,view]:ecs.GetComponents<FirstPersonViewComponent>())
            if(view.followCamera) arms[view.owner]=id;
        auto armFor=[&](Entity owner){return arms.contains(owner)?arms.at(owner):INVALID_ENTITY;};
        auto alive=[&](Entity id){return id==INVALID_ENTITY || ecs.HasComponent<HeldPropVisual>(id);};
        for(auto it=links.begin();it!=links.end();){
            const auto owner=it->first;
            const auto& link=it->second;
            const auto* hands=ecs.GetComponent<HandsComponent>(owner);
            if(play && hands && hands->held.Item()==link.item && ecs.HasComponent<ActiveComponent>(owner) &&
                link.arms==armFor(owner) && alive(link.world) && alive(link.first)){
                ++it;
                continue;
            }
            for(Entity id:{link.world,link.first})
                if(id!=INVALID_ENTITY && alive(id)) scene.RemoveObject(id);
            if(ecs.HasComponent<CarryPose>(owner))ecs.RemoveComponent<CarryPose>(owner);
            it=links.erase(it);
        }
        if(!play)return;
        auto& items=ecs.Context<ItemRegistry>();
        auto& catalog=ecs.Context<EquipmentRegistry>();
        for(auto& [owner,hands]:ecs.GetComponents<HandsComponent>()){
            if(links.contains(owner)||!ecs.HasComponent<ActiveComponent>(owner))continue;
            const auto id=hands.held.Item();
            const auto* item=items.Get(id);
            const auto* def=item?catalog.Get(item->definitionID):nullptr;
            if(!def||def->modelPath.empty())continue;
            auto& link=links[owner];
            link.item=id;
            link.arms=armFor(owner);
            auto* model=scene.GetOrCreateModel(def->modelPath);
            if(!model)continue;
            Profile grip;
            Load(def->modelPath,grip);
            ecs.AddComponent<CarryPose>(owner,CarryPose{grip.clip,grip.raisedClip});
            auto spawn=[&](Entity parent,bool fp){
                SpawnObjectDesc desc;
                desc.name="Held / "+def->name;
                desc.model=model;
                desc.meshCastsShadow=!fp;
                Entity visual=scene.SpawnObject(std::move(desc));
                if(visual==INVALID_ENTITY)return visual;
                BoneAttachmentComponent attachment;
                attachment.parent=parent;
                attachment.boneName=grip.bone;
                attachment.localPosition=grip.local.position;
                attachment.localRotation=grip.local.rotation;
                attachment.localScale=grip.local.scale;
                ecs.AddComponent<BoneAttachmentComponent>(visual,attachment);
                ecs.AddComponent<HeldPropVisual>(visual,{});
                ecs.AddComponent<WeaponOwnerComponent>(visual,WeaponOwnerComponent{owner});
                if(fp){
                    FirstPersonViewComponent view;
                    view.owner=owner;
                    view.followCamera=view.syncAnimation=view.hideOwner=false;
                    ecs.AddComponent<FirstPersonViewComponent>(visual,view);
                }
                return visual;
            };
            link.world=spawn(owner,false);
            if(link.arms!=INVALID_ENTITY){
                Read(def->modelPath,grip,nullptr,true);
                link.first=spawn(link.arms,true);
            }
        }
    }
}
