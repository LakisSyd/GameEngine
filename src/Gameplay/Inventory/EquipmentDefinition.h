#pragma once

// Общее описание модели. Все экземпляры одного типа ссылаются на него по ID.
#include <cstdint>
#include <string>
#include "EquipmentSlot.h"
#include "EquipmentInstance.h"

struct EquipmentDefinition
{

    uint32_t storageCapacity = 0; // Вместимость контейнера (если предмет является контейнером)

    uint32_t id = INVALID_EQUIPMENT_ID;        // Уникальный идентификатор

    std::string    name = "";        //Название предмета

    std::string modelPath = "";        //Путь к модели

    EquipmentSlot slot = EquipmentSlot::Torso;        //Слот экипировки

    float weight = 0.0f;        //Вес в килограммах

    float maxDurability = 0.0f;        //    Максимальная прочность

    std::string meshName = ""; // Имя меша предмета внутри модели
};