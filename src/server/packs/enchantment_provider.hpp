// SPDX-License-Identifier: GPL-3.0-or-later
// EnchantmentProvider (net.minecraft.world.item.enchantment.providers, 26.3): what a mob's equipment is enchanted by as it is
// made, as data packs have it. Which of them is asked where stays the program's to say (VanillaEnchantmentProviders); while no
// pack says anything of them what they do is written where they are asked (Game::enchant_by).
#pragma once

#include <memory>
#include <vector>

#include "base/types.hpp"
#include "item/stack.hpp"
#include "server/packs/int_provider.hpp"

namespace server::packs {

// VanillaEnchantmentProviders, by their numbers in the registry (its files' names, sorted: tests/unit/packs/providers_test.cpp).
inline constexpr u32 kEndermanLootDrop = 0, kMobSpawnEquipment = 1, kPillagerSpawnCrossbow = 2, kPillagerPostWave3 = 3,
                     kPillagerPostWave5 = 4, kVindicator = 5, kVindicatorPostWave5 = 6;

struct EnchantmentProvider {
    enum Kind : u8 { kSingle, kByCost, kByCostWithDifficulty } kind = kSingle;
    u16 enchantment = 0;         // kSingle
    NamedSet enchantments;       // the others
    IntProvider number;          // kSingle: `level`; kByCost: `cost`
    i32 min_cost = 1, span = 0;  // kByCostWithDifficulty

    // EnchantmentHelper.enchantItemFromProvider: "updateEnchantments(itemStack, enchantments -> provider.enchant(itemStack,
    // enchantments, random, difficulty))". `special`: DifficultyInstance.getSpecialMultiplier. A stack that has no enchantments
    // to change - none of its own, not so much as an empty list - is as it was, and nothing is drawn.
    void enchant(item::ItemStack& stack, const Draws& draws, float special) const;
};
struct EnchantmentProviders {
    std::vector<std::shared_ptr<const EnchantmentProvider>>
        all;  // by their numbers; null: there is none to be had, and nothing is done
};
std::shared_ptr<const EnchantmentProviders> with_tags(std::shared_ptr<const EnchantmentProviders> of, const proto::Tags& tags,
                                                      Allowance* may);

}  // namespace server::packs
