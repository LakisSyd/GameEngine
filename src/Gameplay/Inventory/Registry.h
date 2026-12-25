#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

// T — тип объекта. Например, Registry<InventoryContainer> хранит контейнеры.
// У каждого экземпляра реестра свои записи. ID имеет смысл только в своём реестре.
//
// Пример для индекса 5
//   Create  -> 0x00010005  (поколение 1)
//   Destroy -> место свободно, следующее поколение 2
//   Create  -> 0x00020005  (тот же индекс, другой объект)
// Get(0x00010005) теперь вернёт nullptr, даже если индекс 5 снова занят.
template<class T>
class Registry
{
public:
    using ID = std::uint32_t;
    static constexpr ID InvalidID = UINT32_MAX;

    // Младшие 16 бит хранят индекс, старшие 16 бит — поколение.
    static constexpr ID MakeID(std::uint16_t index, std::uint16_t generation) noexcept
    {
        return (static_cast<ID>(generation) << 16) | index;
    }

    static constexpr std::uint16_t GetIndex(ID id) noexcept
    {
        return static_cast<std::uint16_t>(id & 0xFFFFu);
    }

    static constexpr std::uint16_t GetGeneration(ID id) noexcept
    {
        return static_cast<std::uint16_t>(id >> 16);
    }

    // Принимаем объект по значению. Можно передать копию или переместить объект
    // через std::move. Даже если entries вырастет, параметр уже лежит отдельно.
    ID Create(T value)
    {
        if (!freeIndices.empty())
        {
            const auto index = freeIndices.back();
            auto& entry = entries[index];
            // Сначала создаём объект. Если конструктор бросит исключение,
            // индекс останется в списке свободных мест.
            entry.object.emplace(std::move(value));
            freeIndices.pop_back();
            return MakeID(index, entry.generation);
        }

        // Индекс 0xFFFF зарезервирован, поэтому ID 0xFFFFFFFF не выдаётся.
        // Размер до добавления равен индексу новой записи.
        if (entries.size() >= UINT16_MAX) return InvalidID;
        const auto index = static_cast<std::uint16_t>(entries.size());
        entries.emplace_back(std::move(value));
        return MakeID(index, entries.back().generation);
    }

    // Храни ID, если объект понадобится позже. При росте вектора указатели
    // могут устареть, а Destroy завершает время жизни самого объекта.
    const T* Get(ID id) const noexcept
    {
        const auto index = GetIndex(id);
        if (index >= entries.size()) return nullptr;

        const auto& entry = entries[index];
        if (!entry.object || entry.generation != GetGeneration(id)) return nullptr;
        return &*entry.object;
    }

    T* Get(ID id) noexcept
    {
        // Все проверки выполняет версия для чтения. Здесь сам реестр изменяемый,
        // поэтому разрешено вернуть указатель на изменение его объекта.
        return const_cast<T*>(std::as_const(*this).Get(id));
    }

    bool Destroy(ID id)
    {
        if (!Get(id)) return false;

        const auto index = GetIndex(id);
        auto& entry = entries[index];
        if (entry.generation < UINT16_MAX)
        {
            // push_back может потребовать память. Выполняем его до удаления T.
            freeIndices.push_back(index);
            ++entry.generation;
        }
        // При последнем поколении индекс навсегда выбывает из оборота.
        // Иначе после переполнения старый ID мог бы снова пройти проверку.
        entry.object.reset();
        return true;
    }

private:
    struct Entry
    {
        explicit Entry(T&& value) : object(std::move(value)) {}

        // optional хранит T прямо в записи. После reset() остаётся только
        // свободное место под T и служебные данные. Отдельный alive не нужен.
        std::optional<T> object;
        std::uint16_t generation = 1;
    };

    // Не вызываем erase для entries, иначе изменятся индексы соседей.
    std::vector<Entry> entries;
    std::vector<std::uint16_t> freeIndices;
};
