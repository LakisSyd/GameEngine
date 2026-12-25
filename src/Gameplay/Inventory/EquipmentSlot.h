#pragma once

// Порядок слотов задаёт индексы массива экипировки. Count оставляем последним.
#include <cstdint>

enum class EquipmentSlot : uint8_t
{
    Head, //    Головной убор
    Face, //    Маска, балаклава
    Eyes, //    Очки
    Ears, //    Наушники
    Torso, //    Футболка
    Outerwear, //    Куртка
    Legs, //    Брюки
    Hands, //    Перчатки
    Feet, //    Обувь    
    Armor, //    Бронежилет
    Rig, //    Разгрузка
    Backpack, //    Рюкзак
    Belt, //    Ремень
    PrimaryWeapon,   // Основное оружие за спиной
    SecondaryWeapon, // Дополнительное оружие за спиной
    Holster,         // Кобура
    Count //    Количество слотов

};