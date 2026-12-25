#pragma once
#include "EquipmentRegistry.h"
#include "Json/json.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <cmath>

namespace EquipmentPackages
{
    namespace fs = std::filesystem;
    struct Package
    {
        EquipmentDefinition definition;
        fs::path wornModel;
    };

    // The Blender panel writes a world model ("model") and a separate, skinned
    // "wear_model". Only the latter belongs to the character's skeleton.
    inline std::vector<Package> Discover(const fs::path& directory)
    {
        std::error_code ec;
        std::vector<fs::path> manifests;
        for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec))
        {
            const auto path = it->path() / "item.json";
            std::error_code error;
            if (fs::is_regular_file(path, error)) manifests.push_back(path);
        }
        std::sort(manifests.begin(), manifests.end());
        std::vector<Package> result;
        std::set<std::string> meshes;
        for (const auto& file : manifests)
        {
            try
            {
                std::ifstream input(file);
                const auto data = nlohmann::json::parse(input);
                const auto& slot = data.at("slot");
                const auto cells = data.value("capacity", nlohmann::json(0));
                if (!slot.is_number_integer() || slot < 0 || slot >= int(EquipmentSlot::PrimaryWeapon) ||
                    !cells.is_number_integer() || cells < 0 || cells > 256) continue;
                Package p;
                auto& d = p.definition;
                d.slot = static_cast<EquipmentSlot>(slot.get<int>());
                d.storageCapacity = cells.get<uint32_t>();
                d.name = data.at("name").get<std::string>();
                d.meshName = data.at("mesh").get<std::string>();
                d.modelPath = data.value("model", std::string{});
                d.weight = data.value("weight", 0.f);
                d.maxDurability = data.value("max_durability", 100.f);
                if (d.name.empty() || !std::isfinite(d.weight) || d.weight < 0.f ||
                    !std::isfinite(d.maxDurability) || d.maxDurability <= 0.f ||
                    (d.meshName != "DX_Shirt" && !d.meshName.starts_with("DX_Wear_"))) continue;
                const auto filename = data.at("wear_model").get<std::string>();
                const fs::path relative(std::u8string(filename.begin(), filename.end()));
                if (relative.has_parent_path() || relative.extension() != ".glb") continue;
                p.wornModel = file.parent_path() / relative;
                std::error_code error;
                if (!fs::is_regular_file(p.wornModel, error) || !meshes.insert(d.meshName).second) continue;
                result.push_back(std::move(p));
            }
            catch (const std::exception&) { continue; } // A bad package cannot block a scene load.
        }
        return result;
    }

    // Saved definitions keep their IDs and any gameplay tuning made in the scene.
    inline void Merge(EquipmentRegistry& registry, const std::vector<Package>& packages)
    {
        std::set<std::string> known;
        for (uint32_t id = 0; id < registry.Count(); ++id)
            known.insert(registry.Get(id)->meshName);
        for (const auto& p : packages)
            if (known.insert(p.definition.meshName).second)
                registry.Register(p.definition);
    }
}
