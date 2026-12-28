// SPDX-License-Identifier: GPL-3.0-or-later
// What eating asks of a stack: its `consumable` component and the components that come into its
// use - `food`, `use_remainder`, `use_cooldown`. Of an item's own they are tables (tools/mcgen/gen_food.py);
// a stack whose patch says something of one is read for all of them (patched_edible, item/patched.hpp).
//
// The effects a consumable gives are of two kinds. Its own ConsumeEffects (on_consume_effects: a
// golden apple's, milk's) are rows of the item's, like the rest, or stand in the patch. What it gives by a
// component that hears of its being consumed - a potion's contents, a stew's effects, an ominous bottle's
// strength: whatever the item is - is the STACK's: those components are read off its patch here, and are nothing
// where it has none (the items' own are empty: the generator sees to it).
#pragma once

#include <span>
#include <vector>

#include "base/types.hpp"
#include "item/patched.hpp"
#include "item/stack.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_FOOD_HPP

namespace item {

// A MobEffectInstance as data has it (flags: 1 ambient, 2 visible, 4 show icon).
using EffectInstance = proto::gen::effect::Instance;

// How many effects of its own a stack gives, mixes its colour of, and is a stew of: the first so many. There are forty kinds, and
// a second of a kind does something only where it is stronger or lasts longer.
inline constexpr u32 kMostGiven = 256;
// ...and how many ConsumeEffects of a patch's list are done, and how many of those are leaps: each looks down sixteen columns.
inline constexpr u32 kMostConsumeEffects = 64, kMostLeaps = 4;

// A ConsumeEffect, as Game::consume_effects does it.
struct ConsumeEffect {
    u32 kind = 0;                           // consume_effect::kApplyEffects...
    float amount = 1.0f;                    // kApplyEffects: the chance that they are given; kTeleportRandomly: how far
    bool trail = true;                      // TeleportRandomlyConsumeEffect.directionalParticles
    u64 removes = 0;                        // kRemoveEffects: a bit an effect
    Sound sound;                            // kPlaySound
    std::span<const EffectInstance> given;  // kApplyEffects: good until the next one is asked for
};
// A list of them in its order (Consumable.onConsumeEffects, DeathProtection.deathEffects): rows, where it is an item's own, or as
// it stands in a patch - which whoever goes through it holds on to, for an effect may be the end of the stack.
class ConsumeEffects {
  public:
    ConsumeEffects() = default;
    explicit ConsumeEffects(std::span<const proto::gen::food::Consumed> rows) : rows_(rows) {}
    explicit ConsumeEffects(proto::Reader in);  // from its count on
    bool empty() const { return rows_.empty() && left_ == 0; }
    // The next of them. `room`: where the effects that a patch gives are put.
    bool next(ConsumeEffect& out, std::vector<EffectInstance>& room);

  private:
    std::span<const proto::gen::food::Consumed> rows_;
    std::span<const u8> value_;
    u32 left_ = 0, instances_ = kMostGiven, leaps_ = kMostLeaps;
};

// Consumable and FoodProperties of a stack, as it is used.
struct Edible {
    bool consumable = false;  // it is consumed: without this nothing else here means anything
    i32 ticks = 0;            // Consumable.consumeTicks; 0: it is gone as soon as it is used
    Sound sound;              // Consumable.sound, if it has one: of a patch's, good for as long as somebody has the stack
    bool drink = false;       // Consumable.animation == DRINK
    bool food = false;        // it has a food component
    bool always = false;      // FoodProperties.canAlwaysEat
    i32 nutrition = 0;        // FoodProperties.nutrition: none, or more
    float saturation = 0;     // FoodProperties.saturation: any
    // What hears of its being consumed besides the food (ConsumableListener), by what the stack holds:
    bool potion = false, stew = false, ominous = false;
    ConsumeEffects effects;  // Consumable.onConsumeEffects
    bool consumed() const { return consumable; }
};

Edible edible_of(const ItemStack& stack);
// "stack.get(DataComponents.FOOD)", of what need not be eaten: true, `nutrition` is its FoodProperties' - of a fish in a bucket,
// which is food and no consumable, as well.
bool food_of(const ItemStack& stack, i32& nutrition);
// UseRemainder.convertInto.create(): what is left of one of these; none where it has no USE_REMAINDER.
ItemStack remainder_of(const ItemStack& stack);

// Whether the stack's own patch sets the component - which is what decides when it hears of the
// stack's being consumed: ItemStack.getAllOfType walks the patch's components first, then the
// item's own (whose order is a hash map's by identity: another every run of a JVM).
bool patch_sets(const ItemStack& stack, u32 component);
// PotionContents.forEachEffect of the stack's potion_contents: the effects of its potion, then its
// custom ones - as they are, before the scale. And getOrDefault(POTION_DURATION_SCALE, 1.0f).
// (No more of its own than kMostGiven: a stack may list a hundred thousand of them, and each is given to everybody it reaches -
// which vanilla does.)
void potion_effects(const ItemStack& stack, std::vector<EffectInstance>& out);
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
// UseCooldown.ticks() - "(int) (seconds * 20.0f)" -: how long it is before the next of these is used, after one was. kNoCooldown:
// it has no USE_COOLDOWN (one of nought is one: it is told of, and over with the next tick).
inline constexpr i32 kNoCooldown = -1;
i32 use_cooldown(const ItemStack& stack);
// ItemCooldowns.getCooldownGroup: what cannot be used for as long. As a rule the item (`name` is empty); the name of a group
// where a patch says one that is no item's. (It lies in the patch.)
struct CooldownGroup {
    u32 item = 0;
    std::string_view name;
    std::string_view id() const { return name.empty() ? world::item_name(item) : name; }
};
CooldownGroup cooldown_group(const ItemStack& stack);
// DeathProtection.deathEffects of a stack that has the component, in their order; false: it has none.
bool death_protection(const ItemStack& stack, ConsumeEffects& effects);
inline std::span<const EffectInstance> instances_of(const proto::gen::food::Consumed& c) {
    return {proto::gen::food::kConsumeInstances + c.first, c.count};
}

// BlockState.is(BlockTags.ENTITIES_CAN_TELEPORT_TO), of a block: what a random teleport lands on.
bool teleports_onto(u32 block);
// ...#consumable_does_not_teleport_to: and of a consumable's what it does not land in or on.
bool keeps_consumers_off(u32 block);

// ItemStack.is(ItemTags.CANDLES), of an item: what CakeBlock.useItemOn puts on a whole cake.
bool is_candle(u32 item);
bool is_note_block_top(u32 item);  // #noteblock_top_instruments
bool is_axe(u32 item);             // #axes
bool is_washed_of_dye(u32 item);   // #cauldron_can_remove_dye
bool is_bookshelf_book(u32 item);  // #bookshelf_books
bool is_beacon_payment(u32 item);  // #beacon_payment_items
bool is_lectern_book(u32 item);    // #lectern_books
bool is_cart_fuel(u32 item);       // #furnace_minecart_fuel
bool leaves_a_furnace(u32 item);   // #furnace_fuel_bottom_takeable
// **What an item's own fuel, brewing fuel and compost come to are numbers that have a name** ("minecraft:cooking/time_coal"),
// which a data pack may say anew (packs::Loot::own_numbers). The program has them worked out, by the item; where one of a kind is
// another with the packs of this thread's game, `said_fuel` and its two like say of an item what its component names, as of a
// stack that has one of its own, and nobody asks those tables.
enum OwnNumbers : u8 { kFuelNumbers = 1, kBrewingNumbers = 2, kCompostNumbers = 4 };
extern constinit thread_local u8 t_own_numbers;
// The value of a component that `stack` says itself, or its item does where `which` go by other numbers. False: neither.
bool says_numbers(const ItemStack& stack, u32 component, OwnNumbers which, std::span<const u8>& value);

// BREWING_FUEL of an item's own: the brews one of it is good for (BrewingFuel.uses), 0 for what is no fuel to a brewing stand.
// (Its speed is one: mcgen holds every fuel to that.) What a patch says instead, and whether there is one at all.
u32 brewing_fuel(const ItemStack& stack);
bool said_brewing_fuel(const ItemStack& stack, Resolvable& uses, Resolvable& speed);
bool is_brewing_fuel(const ItemStack& stack);
// COMPOSTABLE, and whether there is one. Of an item's own it is the chance of a hundred that one of it is a layer - and always
// one, in a composter that is empty -; what a patch says is another number of layers (`layers`): true, it says one.
bool compostable(const ItemStack& stack);
bool said_compostable(const ItemStack& stack, Resolvable& layers);
bool douses_campfires(u32 item);  // #douses_campfires
// JukeboxSong.fromStack: the song of the stack's jukebox_playable - its id in minecraft:jukebox_song - with how
// long it is (lengthInTicks) and what a comparator reads of it; false: the stack has none.
struct Song {
    u32 id = 0, ticks = 0, comparator = 0;
    // JukeboxSong.hasFinished: twenty ticks after its end (SONG_END_PADDING_TICKS).
    // ("ticksElapsed >= (long) (lengthInTicks() + 20)": of the longest there may be that is less than nothing.)
    bool finished(i64 elapsed) const { return elapsed >= java_add(static_cast<i32>(ticks), 20); }
};
bool song_of(const ItemStack& stack, Song& out);
Song song_by_id(u32 id);  // (of an id song_of gave)
// ItemStack.get(DataComponents.INSTRUMENT): what a goat's horn sounds like, how far, and how long it is held up for it - and may
// not be played again. False: the stack has none.
struct Instrument {
    u32 sound = 0;  // proto/sounds.hpp
    i32 ticks = 0;  // Mth.floor(useDuration * 20.0f)
    float range = 0.0f;
    i32 wear = 0;  // durabilityDamage
};
bool instrument_of(const ItemStack& stack, Instrument& out);
// "Block.byItem(item) instanceof ShulkerBoxBlock": what BlockItem.canFitInsideContainerItems says no for, and what
// a shulker box takes through no face.
bool is_shulker_box(u32 item);

}  // namespace item
