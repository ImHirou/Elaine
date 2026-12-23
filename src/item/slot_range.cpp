// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/slot_range.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace item {

namespace {

// By EquipmentSlot: hands from 98, what a person wears from 100 - the feet first -, what an animal wears at 105, a saddle.
constexpr i32 kEquipmentNumber[equip::kCount] = {98, 99, 100, 101, 102, 103, 105, 106};
static_assert(equip::kMainhand == 0 && equip::kOffhand == 1 && equip::kFeet == 2 && equip::kLegs == 3 && equip::kChest == 4 &&
              equip::kHead == 5 && equip::kBody == 6 && equip::kSaddle == 7);

std::vector<SlotRange> make_ranges() {
    std::vector<SlotRange> out;
    const auto single = [&](std::string_view name, i32 slot) { out.push_back({std::string(name), {slot}}); };
    const auto range = [&](std::string_view prefix, i32 offset, i32 size) {  // addSlotRange: each, then all of them
        std::vector<i32> all;
        for (i32 i = 0; i < size; ++i) {
            single(std::string(prefix) + std::to_string(i), offset + i);
            all.push_back(offset + i);
        }
        out.push_back({std::string(prefix) + "*", std::move(all)});
    };
    const auto worn = [](u32 slot) { return kEquipmentNumber[slot]; };
    single("contents", 0);
    range("container.", 0, 54);
    range("hotbar.", 0, 9);
    range("inventory.", 9, 27);
    range("enderchest.", slot_number::kEnderChest, 27);
    range("mob.inventory.", slot_number::kMobInventory, 8);
    range("horse.", slot_number::kMount, 15);
    single("weapon", worn(equip::kMainhand));
    single("weapon.mainhand", worn(equip::kMainhand));
    single("weapon.offhand", worn(equip::kOffhand));
    out.push_back({"weapon.*", {worn(equip::kMainhand), worn(equip::kOffhand)}});
    single("armor.head", worn(equip::kHead));
    single("armor.chest", worn(equip::kChest));
    single("armor.legs", worn(equip::kLegs));
    single("armor.feet", worn(equip::kFeet));
    single("armor.body", worn(equip::kBody));
    out.push_back(
        {"armor.*", {worn(equip::kHead), worn(equip::kChest), worn(equip::kLegs), worn(equip::kFeet), worn(equip::kBody)}});
    single("saddle", worn(equip::kSaddle));
    single("horse.chest", slot_number::kChest);
    single("player.cursor", slot_number::kChest);
    range("player.crafting.", slot_number::kCrafting, slot_number::kCraftingSlots);
    return out;
}

}  // namespace

i32 number_of_equipment(u32 slot) { return kEquipmentNumber[slot]; }

u32 equipment_of_number(i32 number) {
    const i32* const at = std::find(std::begin(kEquipmentNumber), std::end(kEquipmentNumber), number);
    return at == std::end(kEquipmentNumber) ? kNoEquipSlot : static_cast<u32>(at - std::begin(kEquipmentNumber));
}

std::span<const SlotRange> slot_ranges() {
    static const std::vector<SlotRange> ranges = make_ranges();
    return ranges;
}

const SlotRange* slot_range(std::string_view name) {
    for (const SlotRange& r : slot_ranges())
        if (r.name == name) return &r;
    return nullptr;
}

}  // namespace item
