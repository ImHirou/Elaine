// SPDX-License-Identifier: GPL-3.0-or-later
// What eating asks of a stack: its `consumable` component and the components that come into its
// use - `food`, `use_remainder`, `use_cooldown` - as tables of the items' own components
// (tools/mcgen/gen_food.py).
//
// As with a tool (item/tool.hpp): a patch may take a component away (`!food`), and one that sets
// another is no stack here (item/components.cpp refuses it) - so there is nothing to read of a
// patch but whether it removed the component.
//
// The effects a consumable gives are of two kinds. Its own ConsumeEffects (on_consume_effects: a
// golden apple's, milk's) are rows of the item's, like the rest. What it gives by a component that
// hears of its being consumed - a potion's contents, a stew's effects, an ominous bottle's
// strength - is the STACK's: those components are read off its patch here, and are nothing where
// it has none (the items' own are empty: the generator sees to it).
#pragma once

#include <span>
#include <vector>

#include "base/types.hpp"
#include "item/stack.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_FOOD_HPP

namespace item {

// Consumable, FoodProperties, UseRemainder and UseCooldown of a stack, as it is used.
struct Edible {
    u32 ticks = 0;         // Consumable.consumeTicks; 0: the stack is not consumed (and nothing else here means anything)
    u32 sound = 0;         // Consumable.sound
    bool drink = false;    // Consumable.animation == DRINK
    bool food = false;     // it has a food component
    bool always = false;   // FoodProperties.canAlwaysEat
    u32 nutrition = 0;     // FoodProperties.nutrition
    float saturation = 0;  // FoodProperties.saturation
    u32 remainder = 0;     // UseRemainder.convertInto, an item; kNoRemainder: none
    u32 cooldown = 0;      // UseCooldown.ticks; 0: none
    float teleport = 0;    // TeleportRandomlyConsumeEffect.diameter; 0: it does not
    // What hears of its being consumed besides the food (ConsumableListener), by what the stack holds:
    bool potion = false, stew = false, ominous = false;
    // Consumable.onConsumeEffects, in their order.
    std::span<const proto::gen::food::Consumed> effects;
    bool consumed() const { return ticks != 0; }
};
// A MobEffectInstance as data has it (flags: 1 ambient, 2 visible, 4 show icon).
using EffectInstance = proto::gen::effect::Instance;
inline constexpr u32 kNoRemainder = ~0u;

Edible edible_of(const ItemStack& stack);
// "stack.get(DataComponents.FOOD)", of what need not be eaten: true, `nutrition` is its FoodProperties' - of a fish in a bucket,
// which is food and no consumable, as well.
bool food_of(const ItemStack& stack, u32& nutrition);

// Whether the stack's own patch sets the component - which is what decides when it hears of the
// stack's being consumed: ItemStack.getAllOfType walks the patch's components first, then the
// item's own (whose order is a hash map's by identity: another every run of a JVM).
bool patch_sets(const ItemStack& stack, u32 component);
// PotionContents.forEachEffect of the stack's potion_contents: the effects of its potion, then its
// custom ones - as they are, before the scale. And getOrDefault(POTION_DURATION_SCALE, 1.0f).
// (No more of its own than kMostGiven: a stack may list a hundred thousand of them, and each is given to everybody it reaches -
// which vanilla does.)
void potion_effects(const ItemStack& stack, std::vector<EffectInstance>& out);
// How many effects of its own a stack gives, mixes its colour of, and is a stew of: the first so many. There are forty kinds, and
// a second of a kind does something only where it is stronger or lasts longer.
inline constexpr u32 kMostGiven = 256;
float potion_duration_scale(const ItemStack& stack);
// PotionContents.withEffectAdded(effect), of the stack's potion_contents - PotionContents.EMPTY where it has none:
// the stack with the effect behind its custom ones (Arrow.addEffect: what a stray's, a bogged's and a parched's
// arrows carry). The stack as it was where its contents are not what a stack keeps.
ItemStack with_effect_added(const ItemStack& stack, const EffectInstance& effect);
// Arrow.updateColor: "potionContents.equals(PotionContents.EMPTY) ? -1 : potionContents.getColor()" - the colour
// of the potion a stack carries (its own, or its visible effects' mixed by their strength; -13083194 where it
// has none of either), -1 for a stack that carries none.
i32 potion_color(const ItemStack& stack);
// What of a stack's PotionContents - EMPTY where it has none - they ask who throw it, spill it or let it linger.
struct PotionFacts {
    bool empty = true;         // it is EMPTY: no potion, no colour, no effects, no name
    bool some = false;         // potion().isPresent()
    bool instant = false;      // ...and that potion.hasInstantEffects()
    bool has_effects = false;  // hasEffects(): the potion's or its own
    bool plain = false;        // isPotionWithoutCustomEffects(): only then `is(potion)` and `is(tag)` say yes of any
    u32 potion = 0;            // its id, where there is one
    u8 tags = 0;               // PotionContents.is(PotionTags.X): proto::gen::effect::kPotionDousesFire ...
    i32 colour = 0;            // getColor(): what the level event and a cloud are coloured by
    bool is_water() const;     // PotionContents.is(Potions.WATER)
};
PotionFacts potion_facts(const ItemStack& stack);
// PotionContents.createItemStack(item, potion): one of the item with the potion - no colour, no effects of its own, no name.
ItemStack potion_stack(u32 item, u32 potion);
ItemStack water_bottle();  // ...of (Items.POTION, Potions.WATER)
// SuspiciousStewEffects.effects, each "new MobEffectInstance(effect, duration)".
void stew_effects(const ItemStack& stack, std::vector<EffectInstance>& out);
// "new ItemStack(Items.SUSPICIOUS_STEW)" with SUSPICIOUS_STEW_EFFECTS set to `value`, as the component keeps it.
ItemStack suspicious_stew(std::span<const u8> value);
// OminousBottleAmplifier.value.
u32 ominous_amplifier(const ItemStack& stack);
// UseCooldown.ticks() of an item that is not consumed (a pearl): the ticks before the next use of one after a use
// that did something; 0: it has none. (A stack that says otherwise is refused where stacks are read.)
inline u32 use_cooldown(u32 item) {
    for (u32 i = 0; i < proto::gen::food::kUseCooldownCount; ++i)
        if (proto::gen::food::kUseCooldowns[i].item == item) return proto::gen::food::kUseCooldowns[i].ticks;
    return 0;
}
// DeathProtection.deathEffects of a stack that has the component, in their order; false: it has none.
bool death_protection(const ItemStack& stack, std::span<const proto::gen::food::Consumed>& effects);
inline std::span<const EffectInstance> instances_of(const proto::gen::food::Consumed& c) {
    return {proto::gen::food::kConsumeInstances + c.first, c.count};
}

// BlockState.is(BlockTags.ENTITIES_CAN_TELEPORT_TO), of a block: what a random teleport lands on.
bool teleports_onto(u32 block);

// ItemStack.is(ItemTags.CANDLES), of an item: what CakeBlock.useItemOn puts on a whole cake.
bool is_candle(u32 item);
bool is_note_block_top(u32 item);  // #noteblock_top_instruments
bool is_axe(u32 item);             // #axes
bool is_washed_of_dye(u32 item);   // #cauldron_can_remove_dye
bool is_bookshelf_book(u32 item);  // #bookshelf_books
bool is_beacon_payment(u32 item);  // #beacon_payment_items
bool is_lectern_book(u32 item);    // #lectern_books
bool is_cart_fuel(u32 item);       // #furnace_minecart_fuel
// ItemStack.get(DataComponents.BREWING_FUEL): the brews one of it is good for (BrewingFuel.uses), 0 for what is no
// fuel to a brewing stand. (Its speed is one: mcgen holds every fuel to that.)
u32 brewing_fuel(const ItemStack& stack);
bool douses_campfires(u32 item);  // #douses_campfires
// JukeboxSong.fromStack: the song of the stack's jukebox_playable - its id in minecraft:jukebox_song - with how
// long it is (lengthInTicks) and what a comparator reads of it; false: the stack has none.
struct Song {
    u32 id = 0, ticks = 0, comparator = 0;
    // JukeboxSong.hasFinished: twenty ticks after its end (SONG_END_PADDING_TICKS).
    bool finished(i64 elapsed) const { return elapsed >= static_cast<i64>(ticks) + 20; }
};
bool song_of(const ItemStack& stack, Song& out);
Song song_by_id(u32 id);  // (of an id song_of gave)
// ItemStack.get(DataComponents.INSTRUMENT): what a goat's horn sounds like, how far, and how long it is held up for it - and may
// not be played again. Null: the stack has none. (Its durability_damage is none: gen_food.py holds every instrument to that.)
struct Instrument {
    u32 sound = 0;  // a sound_event id
    u32 ticks = 0;  // Mth.floor(useDuration * 20.0f)
    float range = 0.0f;
};
const Instrument* instrument_of(const ItemStack& stack);
// "Block.byItem(item) instanceof ShulkerBoxBlock": what BlockItem.canFitInsideContainerItems says no for, and what
// a shulker box takes through no face.
bool is_shulker_box(u32 item);

}  // namespace item
