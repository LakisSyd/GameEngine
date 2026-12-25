#pragma once
#include "InventoryComponent.h"
#include "HandsComponent.h"
#include "EquipmentComponent.h"
#include "EquipmentRegistry.h"
#include "Json/json.hpp"
#include <unordered_map>

namespace InventoryJson
{
    using Json = nlohmann::json;

    // IDs are offsets in this ordered scene catalog. Never skip a broken entry.
    inline Json WriteCatalog(const EquipmentRegistry& defs)
    {
        Json list = Json::array();
        for (uint32_t id = 0; id < defs.Count(); ++id)
        {
            const auto& d = *defs.Get(id);
            list.push_back({{"name", d.name}, {"slot", static_cast<int>(d.slot)},
                {"model", d.modelPath}, {"mesh", d.meshName}, {"weight", d.weight},
                {"max_durability", d.maxDurability}, {"capacity", d.storageCapacity}});
        }
        return list;
    }

    inline bool ReadCatalog(const Json& list, EquipmentRegistry& output)
    {
        if (!list.is_array()) return false;
        EquipmentRegistry defs;
        try
        {
            for (const auto& data : list)
            {
                EquipmentDefinition d;
                const int slot = data.at("slot").get<int>();
                if (slot < 0 || slot >= static_cast<int>(EquipmentSlot::Count)) return false;
                d.slot = static_cast<EquipmentSlot>(slot);
                d.name = data.at("name").get<std::string>();
                d.modelPath = data.value("model", std::string{});
                d.meshName = data.value("mesh", std::string{});
                d.weight = data.value("weight", 0.f);
                d.maxDurability = data.value("max_durability", 100.f);
                d.storageCapacity = data.value("capacity", 0u);
                if (d.weight < 0 || d.storageCapacity > InventoryComponent::MaxCells ||
                    defs.Register(std::move(d)) == INVALID_EQUIPMENT_ID) return false;
            }
        }
        catch (const Json::exception&) { return false; }
        output = std::move(defs);
        return true;
    }

    // У рук и сумок один формат ячейки. Ссылки на оружие обновляем после создания всех сущностей.
    inline Json WriteCell(const InventoryCell& cell, const ItemRegistry& items)
    {
        if (cell.IsEmpty()) return nullptr;
        if (const auto* item = items.Get(cell.Item()))
            return {{"definition", item->definitionID}, {"damage", item->damageID},
                {"container", item->containerID}, {"durability", item->durability},
                {"dirt", item->dirt}, {"wetness", item->wetness}};
        if (cell.Weapon() == INVALID_ENTITY) return nullptr;
        return {{"weapon", cell.Weapon()}};
    }

    // Пустая ячейка записана как null. Для старых сохранений подставляем исходное состояние вещи.
    inline InventoryCell ReadCell(const Json& entry, ItemRegistry& items)
    {
        InventoryCell cell{};
        if (!entry.is_object()) return cell;
        if (entry.contains("weapon"))
        {
            const auto weapon = entry.at("weapon").get<Entity>();
            if (weapon != INVALID_ENTITY) cell.value = weapon;
        }
        else if (entry.contains("definition"))
        {
            EquipmentInstance item{};
            item.definitionID = entry.at("definition").get<std::uint32_t>();
            item.damageID = entry.value("damage", INVALID_DAMAGE_ID);
            item.containerID = entry.value("container", INVALID_CONTAINER_ID);
            item.durability = std::clamp(entry.value("durability", 1.f), 0.f, 1.f);
            item.dirt = std::clamp(entry.value("dirt", 0.f), 0.f, 1.f);
            item.wetness = std::clamp(entry.value("wetness", 0.f), 0.f, 1.f);
            if (!item.IsEmpty()) cell.value = items.Create(item);
        }
        return cell;
    }

    // Persist the instance, not a process-local generational ID. Bags on the
    // floor are detached, so no character inventory will save their cells.
    inline Json WritePickup(ItemID id, const ItemRegistry& items, const ContainerRegistry& bags)
    {
        Json data = WriteCell(InventoryCell{id}, items);
        const auto* instance = items.Get(id);
        const auto* bag = instance ? bags.Get(instance->containerID) : nullptr;
        if (bag)
        {
            data["bag_name"] = bag->name;
            auto& contents = data["contents"] = Json::array();
            for (const auto& cell : bag->cells) contents.push_back(WriteCell(cell, items));
        }
        return data;
    }

    inline ItemID ReadPickup(const Json& data, ItemRegistry& items, ContainerRegistry& bags)
    {
        // Old pickups only stored definition and durability; ReadCell provides defaults.
        const auto id = ReadCell(data, items).Item();
        auto* instance = items.Get(id);
        if (!instance) return INVALID_ITEM_ID;
        instance->containerID = INVALID_CONTAINER_ID;
        if (!data.contains("contents")) return id;
        const auto& cells = data.at("contents");
        if (!cells.is_array() || cells.empty() || cells.size() > InventoryComponent::MaxCells)
        {
            items.Destroy(id);
            return INVALID_ITEM_ID;
        }
        const auto bagID = bags.Create(data.value("bag_name", std::string("Backpack")),
            static_cast<uint32_t>(cells.size()));
        auto* bag = bags.Get(bagID);
        if (!bag)
        {
            items.Destroy(id);
            return INVALID_ITEM_ID;
        }
        instance->containerID = bagID;
        // ReadCell may reallocate the item registry. Never use instance below.
        for (size_t n = 0; n < cells.size(); ++n)
        {
            bag->cells[n] = ReadCell(cells[n], items);
            if (auto* child = items.Get(bag->cells[n].Item())) child->containerID = INVALID_CONTAINER_ID;
        }
        return id;
    }

    inline void Write(
        Json& record,
        const InventoryComponent& inventory,
        const ContainerRegistry& registry,
        const ItemRegistry& items, const HandsComponent* hands = nullptr,
        const EquipmentComponent* equipment = nullptr)
    {
        if (hands)
            record["inventory_hands"] = {{"held", WriteCell(hands->held, items)},
                {"grip", static_cast<unsigned>(hands->grip)}, {"allow_stow", hands->allowStow}};
        else if (record.is_object()) record.erase("inventory_hands");
        record["inventory_pockets"] = inventory.pocketsID;
        record["has_inventory"] = true;
        record["inventory_active_slot"] = inventory.activeSlot;
        auto& keys = record["inventory_shortcuts"] = Json::array();
        // В файле адрес указывает, где искать вещь после загрузки. Числовые ItemID
        // принадлежат текущему миру, поэтому переносить их в другой мир нельзя.
        for (const auto& target : inventory.shortcuts)
        {
            const auto slot = equipment ? equipment->Locate(target) : EquipmentSlot::Count;
            if (slot != EquipmentSlot::Count)
                keys.push_back({{"equipment", static_cast<std::size_t>(slot)}});
            else
            {
                const auto address = inventory.Locate(registry, target);
                keys.push_back({address.container, address.cell});
            }
        }
        auto& worn = record["inventory_equipment"] = Json::array();
        if (equipment)
            for (const auto& cell : equipment->equipmentInstances)
                worn.push_back(WriteCell(cell, items));

        auto& bags = record["inventory_containers"] = Json::array();
        auto saveBag = [&](uint32_t id, bool attached)
        {
            const auto* bag = registry.Get(id);
            if (!bag) return;
            Json cells = Json::array();
            for (const auto& cell : bag->cells) cells.push_back(WriteCell(cell, items));
            bags.push_back({{"id", id}, {"name", bag->name}, {"attached", attached},
                {"cells", std::move(cells)}});
        };
        for (auto id : inventory.containerIDs) saveBag(id, true);
        // Снятый рюкзак сохраняем вместе с содержимым, но без доступа через инвентарь.
        if (hands)
            if (const auto* item = items.Get(hands->held.Item());
                item && item->containerID != INVALID_CONTAINER_ID &&
                std::find(inventory.containerIDs.begin(), inventory.containerIDs.end(), item->containerID)
                    == inventory.containerIDs.end())
                saveBag(item->containerID, false);
    }

    inline InventoryComponent Read(
        const Json& record,
        ContainerRegistry& registry,
        ItemRegistry& items, HandsComponent* hands = nullptr, EquipmentComponent* equipment = nullptr)
    {
        InventoryComponent result;
        const auto active = record.value("inventory_active_slot", std::size_t{0});
        if (result.IsValidSlot(active)) result.activeSlot = active;
        if (hands) *hands = {};
        if (equipment)
        {
            *equipment = {};
            if (record.contains("inventory_equipment") && record.at("inventory_equipment").is_array())
            {
                const auto& worn = record.at("inventory_equipment");
                auto& cells = equipment->equipmentInstances;
                for (std::size_t i = 0; i < cells.size() && i < worn.size(); ++i)
                    cells[i] = ReadCell(worn[i], items);
            }
        }
        if (hands && record.contains("inventory_hands"))
        {
            const auto& data = record.at("inventory_hands");
            if (data.is_object() && data.contains("held"))
            {
                HandsComponent restored;
                restored.held = ReadCell(data.at("held"), items);
                restored.grip = data.value("grip", 2) == 1 ? HandGrip::One : HandGrip::Both;
                restored.allowStow = data.value("allow_stow", true);
                *hands = restored;
                if (result.IsValidSlot(active) && !restored.IsEmpty())
                    result.shortcuts[active] = restored.held;
                else result.ClearHandBinding();
            }
        }
        // В старом формате оружие лежало прямо в трёх слотах. Переносим его в карманы.
        if (!record.contains("inventory_containers") || !record.at("inventory_containers").is_array())
        {
            if (!result.EnsurePockets(registry)) return {};
            if (record.contains("inventory_slots") && record.at("inventory_slots").is_array())
            {
                const auto& legacy = record.at("inventory_slots");
                auto& cells = registry.Get(result.pocketsID)->cells;
                for (std::size_t i = 0; i < result.SlotCount && i < legacy.size(); ++i)
                {
                    if (!legacy[i].is_number_integer()) continue;
                    const auto id = legacy[i].get<Entity>();
                    if (id == INVALID_ENTITY || result.Contains(registry, id)) continue;
                    cells[i].value = id;
                    result.shortcuts[i] = cells[i];
                }
            }
            return result;
        }

        // Ключ — ID из файла, значение — новый ID. Таблица нужна только при чтении этой записи.
        std::unordered_map<uint32_t, uint32_t> containerRemap;
        const auto oldPockets = record.value("inventory_pockets", uint32_t{0});
        // Во время Create вектор реестра может переехать. До конца загрузки храним только ID.
        const auto heldID = hands ? hands->held.Item() : INVALID_ITEM_ID;
        const auto& bags = record.at("inventory_containers");
        for (const auto& bag : bags)
        {
            if (!bag.is_object() || !bag.contains("cells")) continue;
            const auto id = bag.value("id", INVALID_CONTAINER_ID);
            if (id == INVALID_CONTAINER_ID || containerRemap.contains(id)) continue;
            const auto& cells = bag.at("cells");
            if (!cells.is_array() || cells.empty() || cells.size() > result.MaxCells) continue;
            const bool attached = bag.value("attached", true);
            if (attached && result.containerIDs.size() >= result.MaxContainers) continue;
            const auto* held = items.Get(heldID);
            if (!attached && (!held || held->containerID != id)) continue;
            const auto newID = registry.Create(bag.value("name", "Storage"),
                static_cast<uint32_t>(cells.size()));
            if (newID == INVALID_CONTAINER_ID) continue;
            if (attached && !result.AttachContainer(registry, newID))
            {
                registry.Destroy(newID);
                continue;
            }
            containerRemap.emplace(id, newID);
            if (attached && id == oldPockets) result.pocketsID = newID;
            auto& target = registry.Get(newID)->cells;
            for (std::size_t i = 0; i < cells.size(); ++i)
                target[i] = ReadCell(cells[i], items);
        }
        result.EnsurePockets(registry);

        // Сначала создаём все контейнеры, затем восстанавливаем ссылки между ними.
        auto fixLink = [&](EquipmentInstance& item)
        {
            const auto it = containerRemap.find(item.containerID);
            item.containerID = it == containerRemap.end() ? INVALID_CONTAINER_ID : it->second;
        };
        if (auto* held = items.Get(heldID)) fixLink(*held);
        if (equipment)
            for (const auto& cell : equipment->equipmentInstances)
                if (auto* item = items.Get(cell.Item())) fixLink(*item);
        for (const auto& pair : containerRemap)
            for (auto& cell : registry.Get(pair.second)->cells)
                if (auto* item = items.Get(cell.Item())) fixLink(*item);

        if (record.contains("inventory_shortcuts") && record.at("inventory_shortcuts").is_array())
        {
            const auto& keys = record.at("inventory_shortcuts");
            for (std::size_t i = 0; i < result.SlotCount && i < keys.size(); ++i)
            {
                if (!result.shortcuts[i].IsEmpty()) continue;
                const auto& key = keys[i];
                if (equipment && key.is_object() && key.contains("equipment"))
                {
                    const auto index = key.at("equipment").get<std::size_t>();
                    if (index < equipment->equipmentInstances.size())
                    {
                        const auto& cell = equipment->equipmentInstances[index];
                        if (result.ShortcutFor(cell) == result.InvalidSlot) result.shortcuts[i] = cell;
                    }
                    continue;
                }
                if (!key.is_array() || key.size() != 2 || !key[0].is_number_integer() ||
                    !key[1].is_number_integer()) continue;
                const auto it = containerRemap.find(key[0].get<uint32_t>());
                if (it == containerRemap.end()) continue;
                InventoryAddress address{it->second, key[1].get<std::size_t>()};
                const auto* cell = result.Resolve(registry, address);
                if (cell && !cell->IsEmpty() && result.ShortcutFor(*cell) == result.InvalidSlot)
                    result.shortcuts[i] = *cell;
            }
        }
        return result;
    }

    template<class Remap>
    // После загрузки номера сущностей могут измениться. Обновляем также ярлык предмета в руках.
    void RemapWeapons(InventoryComponent& inventory, ContainerRegistry& registry, const ItemRegistry& items,
        Remap remap, HandsComponent* hands = nullptr, EquipmentComponent* equipment = nullptr)
    {
        if (hands && hands->Weapon() != INVALID_ENTITY)
        {
            const Entity mapped = remap(hands->Weapon());
            if (mapped == INVALID_ENTITY) { *hands = {}; inventory.ClearHandBinding(); }
            else
            {
                hands->held.value = mapped;

            }
        }
        auto remapCell = [&](InventoryCell& cell)
        {
            if (cell.Weapon() == INVALID_ENTITY) return;
            const auto mapped = remap(cell.Weapon());
            cell = mapped == INVALID_ENTITY ? InventoryCell{} : InventoryCell{mapped};
        };
        if (equipment)
            for (auto& cell : equipment->equipmentInstances) remapCell(cell);
        auto ids = inventory.containerIDs;
        if (hands)
            if (const auto* item = items.Get(hands->held.Item());
                item && item->containerID != INVALID_CONTAINER_ID &&
                std::find(ids.begin(), ids.end(), item->containerID) == ids.end())
                ids.push_back(item->containerID);
        for (auto id : ids)
        {
            auto* bag = registry.Get(id);
            if (!bag) continue;
            for (auto& cell : bag->cells) remapCell(cell);
        }
        for (auto& key : inventory.shortcuts) remapCell(key);
    }
}
