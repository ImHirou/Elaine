// SPDX-License-Identifier: GPL-3.0-or-later
// What a mob is made holding and wearing (docs/conventions/mob-ai.md, "A class's own code"): the armour of
// Mob.populateDefaultEquipmentSlots and what its classes put in its hands instead or beside it, the enchantments of
// populateDefaultEquipmentEnchantments, the pumpkin of Halloween - and its drop chances as a tag says them.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   Mob (populateDefaultEquipmentSlots, getEquipmentForSlot, populateDefaultEquipmentEnchantments, enchantSpawnedWeapon,
//   enchantSpawnedArmor, enchantSpawnedEquipment, setDropChance), Zombie (populateDefaultEquipmentSlots, the end of
//   finalizeSpawn), ZombifiedPiglin (populateDefaultEquipmentSlots), AbstractSkeleton (populateDefaultEquipmentSlots,
//   the end of finalizeSpawn), WitherSkeleton (populateDefaultEquipmentSlots, populateDefaultEquipmentEnchantments),
//   Vindicator (populateDefaultEquipmentSlots),
//   EquipmentUser (equip, resolveSlot) of an EquipmentTable,
//   EnchantmentHelper.enchantItemFromProvider and updateEnchantments, EnchantmentsByCostWithDifficulty.enchant,
//   Mth.randomBetweenInclusive, SpecialDates.isHalloween, DropChances (CODEC, filterDefaultValues).
// Who asks, and in which order with the class's other draws, is Game::finalize_monster (server/mobs/mob_monsters.cpp);
// what a mob leaves of it when it dies is Game::drop_death_loot (server/items/loot.cpp); what it is worth in experience
// Game::experience_reward.
//
// What is NOT here:
//   * what a mob picks up and what a dispenser puts on it, with the drop chance of 2 that makes that "preserved"
//     (setGuaranteedDrop): server/mobs/pickup.cpp.
#include "server/mobs/equipment.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include "base/platform.hpp"
#include "item/codec.hpp"
#include "item/components.hpp"
#include "item/tool.hpp"
#include "server/blocks/enchanting.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/goals.hpp"
#include "server/packs/enchantment_provider.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP

namespace server {

namespace equipment {

namespace it = proto::gen::item;
namespace eq = item::equip;

// Mob.getEquipmentForSlot: "switch (slot) { case HEAD: if (type == 0) return Items.LEATHER_HELMET; ..." - by tier,
// leather, copper, golden, chainmail, iron, diamond, of HEAD, CHEST, LEGS and FEET (the cases fall through one into
// the next: a tier past the sixth asks the next slot's, and FEET's past the sixth is null - none is drawn).
u32 armor_for(u32 slot, u32 tier) {
    static constexpr u32 kHead[kTiers] = {it::kLeatherHelmet,   it::kCopperHelmet, it::kGoldenHelmet,
                                          it::kChainmailHelmet, it::kIronHelmet,   it::kDiamondHelmet};
    static constexpr u32 kChest[kTiers] = {it::kLeatherChestplate,   it::kCopperChestplate, it::kGoldenChestplate,
                                           it::kChainmailChestplate, it::kIronChestplate,   it::kDiamondChestplate};
    static constexpr u32 kLegs[kTiers] = {it::kLeatherLeggings,   it::kCopperLeggings, it::kGoldenLeggings,
                                          it::kChainmailLeggings, it::kIronLeggings,   it::kDiamondLeggings};
    static constexpr u32 kFeet[kTiers] = {it::kLeatherBoots,   it::kCopperBoots, it::kGoldenBoots,
                                          it::kChainmailBoots, it::kIronBoots,   it::kDiamondBoots};
    if (tier >= kTiers) return kNoItem;
    switch (slot) {
        case eq::kHead: return kHead[tier];
        case eq::kChest: return kChest[tier];
        case eq::kLegs: return kLegs[tier];
        case eq::kFeet: return kFeet[tier];
        default: return kNoItem;
    }
}

void draw_armor(const loot::Draws& r, float special, bool hard, u32 worn, u32 out[eq::kCount]) {
    for (u32 s = 0; s < eq::kCount; ++s) out[s] = kNoItem;
    if (!(r.next_float(r.user) < 0.15f * special)) return;
    i32 tier = r.next_int(r.user, 3);
    for (i32 i = 1; static_cast<float>(i) <= 3.0f; ++i)  // "for (int i = 1; (float) i <= 3.0f; i++)"
        if (r.next_float(r.user) < 0.1087f) ++tier;
    const float partial = hard ? 0.1f : 0.25f;
    static constexpr u32 kOrder[4] = {eq::kHead, eq::kChest, eq::kLegs, eq::kFeet};  // EQUIPMENT_POPULATION_ORDER
    bool first = true;
    for (const u32 slot : kOrder) {
        if (!first && r.next_float(r.user) < partial) return;
        first = false;
        if (!(worn >> slot & 1)) out[slot] = armor_for(slot, static_cast<u32>(tier));
    }
}

u32 spawn_enchantments(const loot::Draws& r, u32 item, u32 value, float special, loot::Chosen* out) {
    namespace rows = proto::gen::loot;
    const i32 lo = rows::kMobSpawnMinCost;
    const i32 hi = lo + static_cast<i32>(special * static_cast<float>(rows::kMobSpawnCostSpan));
    const i32 cost = r.next_int(r.user, hi - lo + 1) + lo;  // Mth.randomBetweenInclusive
    return loot::select_enchantments(r, item, value, cost, rows::kMobSpawnEquipment, out);
}

bool halloween(const std::tm& local) { return local.tm_mon == 9 && local.tm_mday == 31; }

void read_drop_chances(nbt::Tag tag, float chances[eq::kCount]) {
    for (u32 s = 0; s < eq::kCount; ++s) chances[s] = entity::kDefaultDropChance;
    if (tag.type != nbt::kCompound) return;  // (NbtOps.getMap: no map - an error, and nothing of it)
    for (u32 s = 0; s < eq::kCount; ++s) {
        const nbt::Tag v = tag.get(kSlotNames[s]);
        if (!v.numeric()) continue;  // Codec.FLOAT: a number tag, as Number.floatValue hands it out
        const float f = v.as_float();
        // NON_NEGATIVE_FLOAT: "value.compareTo(0.0f) < 0 || value.compareTo(Float.MAX_VALUE) > 0" is an error - and
        // by Float.compareTo -0.0 is below 0.0 and a NaN above everything.
        if (std::signbit(f) || std::isnan(f) || f > std::numeric_limits<float>::max()) continue;
        chances[s] = f;
    }
}

bool default_drop_chances(const float chances[eq::kCount]) {
    for (u32 s = 0; s < eq::kCount; ++s)
        if (chances[s] != entity::kDefaultDropChance) return false;
    return true;
}

// (In EquipmentSlot's order. Vanilla's is the order a HashMap keyed by EquipmentSlot iterates in, put into a
// CompoundTag, whose entries are a HashMap of their own by name: not read further - nothing here, nor a client, is
// told the order of a compound's entries but a printed tag, and `/data get` of one key is the same either way.)
void write_drop_chances(const float chances[eq::kCount], nbt::Writer& w) {
    if (default_drop_chances(chances)) return;  // "if (!dropChances.equals(DropChances.DEFAULT))"
    w.begin_compound("drop_chances");
    for (u32 s = 0; s < eq::kCount; ++s)
        if (chances[s] != entity::kDefaultDropChance) w.put_float(kSlotNames[s], chances[s]);
    w.end_compound();
}

}  // namespace equipment

namespace {

namespace it = proto::gen::item;
namespace eq = item::equip;
namespace entity_type = proto::gen::entity_type;

constexpr u32 kNone = entity::kNone;

}  // namespace

// SpecialDates.dayNow: "MonthDay.from(ZonedDateTime.now())" - looked at once a second by the loop, not by who asks.
void Game::look_at_the_date() {
    std::tm now{};
    base::local_time(std::time(nullptr), now);
    halloween_ = equipment::halloween(now);
}

// The populateDefaultEquipmentSlots of the mob's class: WitherSkeleton's, ZombifiedPiglin's and Vindicator's put a weapon in its
// hand and nothing of Mob's; Zombie's and AbstractSkeleton's are Mob's armour, then a weapon; others are behind their class's
// hook (a drowned's: mob_drowned.cpp). (Of the classes entered in gen_mobs.PORTED_MOBS no other has one, nor calls it from its
// finalizeSpawn.)
bool Game::populate_equipment(u32 slot, const mobs::ClassMask& classes, float special) {
    u32 row = ents_.by_slot(slot);
    if (row == kNone) return false;
    if (const auto fn = hooks_of(ents_.type[row]).equip; UNLIKELY(fn != nullptr)) return fn(*this, slot, special);
    if (classes & mobs::kClassWitherSkeleton) {  // "setItemSlot(MAINHAND, new ItemStack(Items.STONE_SWORD))"
        set_mob_item(row, eq::kMainhand, ItemStack(it::kStoneSword, 1));
        return ents_.by_slot(slot) != kNone;
    }
    if (classes & mobs::kClassZombifiedPiglin) {
        // "setItemSlot(MAINHAND, new ItemStack(random.nextInt(20) == 0 ? Items.GOLDEN_SPEAR : Items.GOLDEN_SWORD))"
        set_mob_item(row, eq::kMainhand, ItemStack(random_int(20) == 0 ? it::kGoldenSpear : it::kGoldenSword, 1));
        return ents_.by_slot(slot) != kNone;
    }
    if (classes & mobs::kClassVindicator) {  // "if (getCurrentRaid() == null) setItemSlot(MAINHAND, IRON_AXE)": else its raid's
        if (raid_id(row) != 0) return true;
        set_mob_item(row, eq::kMainhand, ItemStack(it::kIronAxe, 1));
        return ents_.by_slot(slot) != kNone;
    }
    const bool zombie{classes & mobs::kClassZombie}, skeleton{classes & mobs::kClassAbstractSkeleton};
    if (!zombie && !skeleton) return true;
    // Mob.populateDefaultEquipmentSlots - "this.level().getDifficulty() == Difficulty.HARD": the game's, not the instance's.
    const bool hard = difficulty_ == Difficulty::kHard;
    u32 worn = 0;
    for (u32 s = 0; s < eq::kCount; ++s) worn |= static_cast<u32>(!equipment(row, s).empty()) << s;
    const loot::Draws draws{
        this, [](void* g, i32 bound) { return static_cast<i32>(static_cast<Game*>(g)->random_int(static_cast<u32>(bound))); },
        &Game::random_float_of};
    u32 armor[eq::kCount];
    equipment::draw_armor(draws, special, hard, worn, armor);
    for (const u32 s : {eq::kHead, eq::kChest, eq::kLegs, eq::kFeet}) {  // (in the order they were drawn)
        if (armor[s] == equipment::kNoItem) continue;
        set_mob_item(row, s, ItemStack(armor[s], 1));
        if ((row = ents_.by_slot(slot)) == kNone) return false;
    }
    if (zombie) {
        // Zombie's: "if (random.nextFloat() < (level().getDifficulty() == Difficulty.HARD ? 0.05f : 0.01f))" - an iron
        // sword, an iron spear or an iron shovel, by "random.nextInt(6)": 0, 1, else.
        if (random_float() < (hard ? 0.05f : 0.01f)) {
            const u32 drawn = random_int(6);
            set_mob_item(row, eq::kMainhand,
                         ItemStack(drawn == 0   ? it::kIronSword
                                   : drawn == 1 ? it::kIronSpear
                                                : it::kIronShovel,
                                   1));
        }
    } else {
        set_mob_item(row, eq::kMainhand, ItemStack(it::kBow, 1));  // AbstractSkeleton's: "new ItemStack(Items.BOW)"
    }
    return ents_.by_slot(slot) != kNone;
}

// Mob.populateDefaultEquipmentEnchantments: what it holds - "enchantSpawnedWeapon": a chance of a quarter times the
// special multiplier - then what it wears, of EquipmentSlot.VALUES those of HUMANOID_ARMOR (feet, legs, chest, head),
// each of a half: "enchantSpawnedEquipment": of a stack that is there, "random.nextFloat() < chance *
// difficulty.getSpecialMultiplier()" - then EnchantmentHelper.enchantItemFromProvider(MOB_SPAWN_EQUIPMENT), and
// "setItemSlot(slot, itemStack)". WitherSkeleton's is nothing.
bool Game::enchant_spawn_equipment(u32 slot, const mobs::ClassMask& classes, float special) {
    if (classes & mobs::kClassWitherSkeleton) return ents_.by_slot(slot) != kNone;
    static constexpr struct {
        u32 slot;
        float chance;
    } kTried[] = {{eq::kMainhand, 0.25f}, {eq::kFeet, 0.5f}, {eq::kLegs, 0.5f}, {eq::kChest, 0.5f}, {eq::kHead, 0.5f}};
    for (const auto& t : kTried) {
        const u32 row = ents_.by_slot(slot);
        if (row == kNone) return false;
        ItemStack stack = equipment(row, t.slot);
        if (stack.empty() || !(random_float() < t.chance * special)) continue;
        enchant_by(packs::kMobSpawnEquipment, stack, special);
        set_mob_item(row, t.slot, std::move(stack));
    }
    return ents_.by_slot(slot) != kNone;
}

void Game::enchant_by(u32 provider, ItemStack& stack, float special) {
    if (UNLIKELY(library_->providers != nullptr)) {  // (null: no pack says anything of them)
        if (const packs::EnchantmentProvider* const its = library_->providers->all[provider].get())
            its->enchant(stack, provider_draws(), special);
        return;
    }
    // updateEnchantments: "if (oldEnchantments == null) return ItemEnchantments.EMPTY" - before the provider draws.
    if (item::effective(stack, item::component::kEnchantments).state != item::Patches::State::kSet) return;
    namespace e = proto::reg::enchantment;
    switch (provider) {  // ("minecraft:single", each a level that is a number: no draw)
        case packs::kEndermanLootDrop: return loot::enchant_stack(stack, e::kSilkTouch, 1);
        case packs::kPillagerSpawnCrossbow: return loot::enchant_stack(stack, e::kPiercing, 1);
        case packs::kPillagerPostWave3: return loot::enchant_stack(stack, e::kQuickCharge, 1);
        case packs::kPillagerPostWave5: return loot::enchant_stack(stack, e::kQuickCharge, 2);
        case packs::kVindicator: return loot::enchant_stack(stack, e::kSharpness, 1);
        case packs::kVindicatorPostWave5: return loot::enchant_stack(stack, e::kSharpness, 2);
        default: break;
    }
    const packs::Draws all = provider_draws();
    loot::Chosen chosen[loot::kMostChosen];
    const u32 n = equipment::spawn_enchantments({all.user, all.next_int, all.next_float}, stack.item(),
                                                enchanting::enchantable_value(stack), special, chosen);
    for (u32 k = 0; k < n; ++k) loot::enchant_stack(stack, chosen[k].enchantment, chosen[k].level);  // Mutable.upgrade
}

// EquipmentUser.equip(EquipmentTable, LootParams), of a mob a spawner makes: what the table makes - by the world's sequence of
// it - goes where it is worn, or into its hand, over what is there; of two for one place the first. One of it, but in a hand
// (EquipmentSlot.limit). How likely each is dropped again is the table's to say, or stays (a chance under nought stops a vanilla
// server: here it is not one).
void Game::equip_from_table(u32 slot, const EquipmentTable& table) {
    u32 row = ents_.by_slot(slot);
    loot::Params given;  // Mob.createEquipmentParams: ORIGIN "this.position()", THIS_ENTITY itself
    given.at(ents_.x[row], ents_.y[row], ents_.z[row]);
    given.self = row;
    std::vector<ItemStack> made;
    roll_table(table.loot_table, LootDraws::kSequence, given, made);
    u32 filled = 0;
    for (const ItemStack& stack : made) {
        u32 where = stack.equip_slot();
        if (where == item::kNoEquipSlot) where = eq::kMainhand;
        if (filled >> where & 1) continue;
        filled |= 1u << where;
        const bool hand = where == eq::kMainhand || where == eq::kOffhand;
        set_mob_item(row, where, hand ? stack : stack.with_count(1));
        if ((row = ents_.by_slot(slot)) == kNone) return;
        if ((table.named >> where & 1) && table.chance[where] >= 0.0f)
            ents_.make_cold(row).drop_chance[where] = table.chance[where];
    }
    if (filled) reassess_weapon(row);  // AbstractSkeleton.onEquipItem
}

// Mob.dropPreservedEquipment(level), of one that is about to be taken away: what it is sure to leave - DropChances.isPreserved:
// more than a certainty, as of what it picked up - lies where it is.
void Game::drop_preserved_equipment(u32 row) {
    const entity::Cold* c = ents_.cold(row);
    if (!c) return;
    const u32 slot = ents_.slot[row];
    for (u32 s = 0; s < eq::kCount; ++s) {
        c = ents_.cold(ents_.by_slot(slot));
        if (c->worn[s].empty() || !(c->drop_chance[s] > 1.0f)) continue;
        const ItemStack stack = c->worn[s];
        const u32 now = ents_.by_slot(slot);
        set_mob_item(now, s, {});
        if (LIKELY(!item::broken(stack)))  // spawnAtLocation: "if (itemStack.isEmpty() || itemStack.isBroken()) return null"
            spawn_item(stack, ents_.x[now], ents_.y[now], ents_.z[now], 10);
    }
}

// The end of Zombie.finalizeSpawn and of AbstractSkeleton's: "if (getItemBySlot(HEAD).isEmpty() &&
// SpecialDates.isHalloween() && random.nextFloat() < 0.25f)" a jack o'lantern on its head - "random.nextFloat() <
// 0.1f" - or a carved pumpkin, which it never drops: "setDropChance(HEAD, 0.0f)".
bool Game::halloween_head(u32 slot) {
    u32 row = ents_.by_slot(slot);
    if (row == kNone) return false;
    if (!equipment(row, eq::kHead).empty() || !halloween_ || !(random_float() < 0.25f)) return true;
    set_mob_item(row, eq::kHead, ItemStack(random_float() < 0.1f ? it::kJackOLantern : it::kCarvedPumpkin, 1));
    if ((row = ents_.by_slot(slot)) == kNone) return false;
    ents_.make_cold(row).drop_chance[eq::kHead] = 0.0f;
    return true;
}

}  // namespace server
