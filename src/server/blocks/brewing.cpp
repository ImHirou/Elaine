// SPDX-License-Identifier: GPL-3.0-or-later
// The brewing stand. Ports of (26.3), each function naming the method it follows:
//   BrewingStandBlock (useWithoutItem: server/blocks/block_entities.cpp), BrewingStandBlockEntity (serverTick, isBrewable,
//   doBrew, getPotionBits, canPlaceItem, getSlotsForFace, canTakeItemThroughFace), BrewingStandMenu and its slots
//   (server/items/inventory.cpp), BrewingRecipe, PotionIngredient, BrewingFuel (item/recipes.cpp: brewing is recipes since 26.1)
//
// Three bottles, a reagent over them and fuel beside it. A fuel is good for twenty brews; while the reagent
// makes something of one of the bottles the stand brews for four hundred ticks, then every bottle the reagent
// has a recipe for is what the recipe makes - a new stack, with that potion and nothing else - one of the
// reagent is used up, and the stand is heard. Taking the reagent away, or the last bottle it works on, ends a
// brew. The block says which of the three places hold a bottle.
//
// The five stacks are a Chest's (chest_kind): what a hopper fills from above (the reagent), from the sides (the
// bottles and the fuel) and empties from below, what a comparator reads, what spills, what is written with the
// chunk. Chest::num has the four numbers its menu shows - in the menu's order - the reagent it brews with, which
// places held a bottle at its last tick, and the speed of its fuel.
#include <bit>
#include <cmath>

#include "item/codec.hpp"
#include "item/food.hpp"
#include "item/recipes.hpp"
#include "server/game.hpp"
#include "server/items/loot_level.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace comp = item::component;

namespace {

constexpr u32 kReagentSlot = 3, kFuelSlot = 4;  // BrewingStandBlockEntity.INGREDIENT_SLOT, FUEL_SLOT
constexpr u32 kEventBrewed = 1035;              // LevelEvent.SOUND_BREWING_STAND_BREW

}  // namespace

bool brewable_now(Chest& c) {
    const ItemStack* const lies[4] = {&c.items[0], &c.items[1], &c.items[2], &c.items[kReagentSlot]};
    if (lies[3]->empty()) return false;
    if (!c.brewable) c.brewable = std::make_unique<Chest::Brewable>();
    Chest::Brewable& b = *c.brewable;
    bool same = b.known;
    for (u32 k = 0; k < 4; ++k) same &= b.of[k].item() == lies[k]->item() && b.of[k].patch() == lies[k]->patch();
    if (LIKELY(same)) return b.yes;
    for (u32 k = 0; k < 4; ++k) b.of[k] = *lies[k];
    b.known = true, b.yes = false;
    if (!item::brewing_reagent(*lies[3])) return false;
    item::Brewer brewer(*lies[3], c.last_recipe);
    for (u32 slot = 0; slot < 3 && !b.yes; ++slot) b.yes = brewer.makes(*lies[slot]);
    return b.yes;
}

// BrewingStandBlockEntity.serverTick.
void Game::tick_brewing_stand(u32 chest) {
    Chest& c = chests_[chest];
    const BlockPos pos{c.x, c.y, c.z};
    bool changed = false;
    // A fuel that has run out is replaced by the next of the stack: its uses, and what it leaves behind where
    // it leaves anything (none of vanilla's does).
    if (c.num[Chest::kBrewFuel] <= 0) {
        i32 uses = static_cast<i32>(item::brewing_fuel(c.items[kFuelSlot]));
        float speed = 1.0f;
        item::Resolvable says_uses, says_speed;
        const bool said = item::said_brewing_fuel(c.items[kFuelSlot], says_uses, says_speed);
        if (UNLIKELY(said)) {  // getUses, getSpeedMultiplier
            const BlockState state = world_.block(pos.x, pos.y, pos.z);
            uses = Tables::resolved(*this, says_uses, pos, state, i32{0});
            speed = Tables::resolved(*this, says_speed, pos, state, 1.0f);
        }
        if (uses != 0 || said) {  // (one that is good for nothing is used up all the same, one with every tick)
            c.num[Chest::kBrewFuel] = c.num[Chest::kBrewFuelTotal] = uses;
            c.num[Chest::kBrewSpeed] = static_cast<i32>(std::bit_cast<u32>(speed));
            ItemStack& fuel = c.items[kFuelSlot];
            const u32 left = item::crafting_remainder(fuel.item());
            fuel.shrink(1);
            if (fuel.empty())
                fuel = left ? ItemStack(left, 1) : ItemStack();
            else if (left) {
                ItemStack rest(left, 1);
                drop_contents(pos, &rest, 1);
            }
            changed = true;
        }
    }
    const bool can = brewable_now(c);
    const ItemStack& reagent = c.items[kReagentSlot];
    if (c.num[Chest::kBrewTime] > 0) {
        if (--c.num[Chest::kBrewTime] == 0 && can)
            brew(chest);
        else if (!can || reagent.item() != static_cast<u32>(c.num[Chest::kBrewReagent]))
            c.num[Chest::kBrewTime] = 0;  // (the reagent went, or the bottles it works on, or it is another now)
        changed = true;
    } else if (can && c.num[Chest::kBrewFuel] > 0) {
        const float speed = std::bit_cast<float>(static_cast<u32>(c.num[Chest::kBrewSpeed]));
        --c.num[Chest::kBrewFuel];
        // "(int) Math.ceil(400.0F / speedMultiplier)", of a speed that is above nothing - else one
        c.num[Chest::kBrewTime] = java_int(std::ceil(static_cast<double>(400.0f / (speed > 0.0f ? speed : 1.0f))));
        c.num[Chest::kBrewTotal] = c.num[Chest::kBrewTime];
        c.num[Chest::kBrewReagent] = static_cast<i32>(reagent.item());
        changed = true;
    }
    if (changed) {  // setChanged
        world_.mark_dirty(pos.x, pos.z);
        container_changed(pos);
    }
    // The block's three `has_bottle` follow the three places: "level.setBlock(pos, state, 2)".
    i32 bottles = 0;
    for (u32 slot = 0; slot < 3; ++slot) bottles |= c.items[slot].empty() ? 0 : 1 << slot;
    if (bottles == c.num[Chest::kBrewBottles]) return;
    c.num[Chest::kBrewBottles] = bottles;
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    const BlockInfo& info = world::block_info_of(state);
    if (info.kind != block_kind::kBrewingStand) return;
    // (has_bottle_0, has_bottle_1, has_bottle_2: the first is the widest stride, "true" comes first.)
    set_block(
        pos,
        static_cast<BlockState>(info.first_state + ((bottles & 1) ? 0 : 4) + ((bottles & 2) ? 0 : 2) + ((bottles & 4) ? 0 : 1)),
        kUpdateClients);
}

// BrewingStandBlockEntity.doBrew: every bottle the reagent has a recipe for becomes what the recipe makes; one of
// the reagent goes - what it leaves behind takes its place, or drops where more of it is left - and the stand
// is heard.
void Game::brew(u32 chest) {
    Chest& c = chests_[chest];
    const BlockPos pos{c.x, c.y, c.z};
    ItemStack& reagent = c.items[kReagentSlot];
    item::Brewer brewer(reagent, c.last_recipe);
    for (u32 slot = 0; slot < 3; ++slot) {
        ItemStack made;
        if (brewer.makes(c.items[slot], &made)) c.items[slot] = std::move(made);
    }
    if (c.brewable) c.brewable->known = false;  // (whether it can go on is asked anew, by the recipe that was the last)
    const u32 left = item::crafting_remainder(reagent.item());
    reagent.shrink(1);
    if (reagent.empty()) {
        reagent = left ? ItemStack(left, 1) : ItemStack();
    } else if (left) {
        ItemStack rest(left, 1);
        drop_contents(pos, &rest, 1);
    }
    level_event(kEventBrewed, pos, 0);
}

}  // namespace server
