#include "Gameplay/Inventory/ContainerRegistry.h"

#include "Gameplay/Inventory/ItemRegistry.h"
#include <memory>
#include <type_traits>

static_assert(!std::is_convertible_v<ItemID, Entity>);
static_assert(!std::is_convertible_v<Entity, ItemID>);
static_assert(std::is_same_v<decltype(std::declval<const ItemRegistry&>().Get(ItemID{})),
    const EquipmentInstance*>);

static void TestGenericRegistry(void (*check)(bool, const char*))
{
    // Move-only objects must survive vector growth and release their resources on Destroy.
    Registry<std::unique_ptr<int>> objects;
    const auto first = objects.Create(std::make_unique<int>(17));
    for (int i = 0; i < 128; ++i) objects.Create(std::make_unique<int>(i));
    const auto* original = std::as_const(objects).Get(first);
    check(original && *original && **original == 17, "registry preserves move-only objects across growth");

    Registry<int> full;
    const auto reusable = full.Create(11);
    for (unsigned i = 1; i < UINT16_MAX; ++i) full.Create(22);
    check(full.Create(33) == Registry<int>::InvalidID, "registry rejects index overflow");
    check(full.Destroy(reusable), "a full registry can release an entry");
    const auto next = full.Create(44);
    check(next != reusable && full.Get(next) && *full.Get(next) == 44 &&
        !full.Get(reusable) && !full.Destroy(reusable),
        "a full registry reuses only the freed slot with a fresh ID");

    ItemRegistry items;
    check(items.Create({}) == INVALID_ITEM_ID && !items.Get(INVALID_ITEM_ID),
        "empty instances are not registered");
    EquipmentInstance kit{};
    kit.definitionID = 15;
    const ItemID a = items.Create(kit);
    const ItemID b = items.Create(kit);
    if (auto* used = items.Get(b)) used->durability = 0.25f;
    const auto& view = std::as_const(items);
    check(a != b && view.Get(a) && view.Get(b) && view.Get(a)->durability == 1.f &&
        view.Get(b)->durability == 0.25f, "two items with one definition have independent condition");
    check(items.Destroy(b) && !items.Destroy(b), "item can only be destroyed once");
    const auto c = items.Create(kit);
    check(c != b && !items.Get(b) && items.Get(a) && items.Get(c) && items.Get(c)->durability == 1.f,
        "an old item shortcut cannot resolve to a replacement");
}

void TestContainerRegistry(void (*check)(bool, const char*))
{
    TestGenericRegistry(check);
    using Registry = ContainerRegistry;
    const auto packed = Registry::MakeID(0x5678, 0xABCD);
    check(packed == 0xABCD5678u && Registry::GetIndex(packed) == 0x5678 &&
        Registry::GetGeneration(packed) == 0xABCD, "container ID preserves both 16-bit fields");

    Registry registry;
    check(!registry.Get(INVALID_CONTAINER_ID) && !registry.Destroy(INVALID_CONTAINER_ID),
        "reserved ID is rejected");
    const auto first = registry.Create("Backpack", 12);
    auto* bag = registry.Get(first);
    check(first != INVALID_CONTAINER_ID && bag && bag->id == first &&
        bag->name == "Backpack" && bag->cells.size() == 12 && bag->Used() == 0,
        "new backpack has twelve empty cells");
    if (!bag || bag->cells.size() != 12) return;

    EquipmentInstance item{};
    item.definitionID = 42;
    ItemRegistry itemStore;
    bag->cells.back().value = itemStore.Create(item);
    check(!registry.Destroy(first), "nonempty backpack cannot be destroyed");
    bag = registry.Get(first);
    check(bag && bag->Used() == 1, "failed destruction preserves the item");
    if (!bag || bag->cells.empty()) return;
    bag->cells.back() = {};

    // Create may reallocate entries. Reacquire pointers after it.
    const auto neighbor = registry.Create("Vest", 4);
    check(registry.Destroy(first), "empty backpack can be destroyed");
    check(!registry.Get(first) && !registry.Destroy(first), "reject stale ID and double destruction");
    check(registry.Create("", 2) == INVALID_CONTAINER_ID &&
        registry.Create("Empty", 0) == INVALID_CONTAINER_ID, "reject empty name and zero capacity");

    const auto next = registry.Create("Spare", 24);
    check(Registry::GetIndex(next) == Registry::GetIndex(first) &&
        Registry::GetGeneration(next) == Registry::GetGeneration(first) + 1 &&
        !registry.Get(first), "reuse a free index with a fresh generation");
    const auto* spare = registry.Get(next);
    check(spare && spare->id == next && spare->name == "Spare" &&
        spare->cells.size() == 24 && spare->Used() == 0, "reused entry starts clean");
    const auto other = registry.Create("Other", 2);
    spare = registry.Get(next);
    check(other != next && registry.Get(other) && spare && spare->name == "Spare",
        "a freed index is handed out only once");
    const auto* vest = registry.Get(neighbor);
    check(vest && vest->name == "Vest" && vest->cells.size() == 4, "neighbor survives reuse");

    Registry cycles;
    auto id = cycles.Create("Test", 1);
    const auto original = id;
    for (uint32_t i = 1; i <= UINT16_MAX; ++i)
    {
        if (Registry::GetGeneration(id) != i || Registry::GetIndex(id) != Registry::GetIndex(original) ||
            !cycles.Destroy(id))
        {
            check(false, "increment generation exactly once per reuse");
            return;
        }
        id = cycles.Create("Test", 1);
    }
    check(cycles.Get(id) && !cycles.Get(original) &&
        Registry::GetIndex(id) != Registry::GetIndex(original), "retire exhausted container index");
}
