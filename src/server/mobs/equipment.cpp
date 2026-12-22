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
//   EnchantmentHelper.enchantItemFromProvider and updateEnchantments, EnchantmentsByCostWithDifficulty.enchant,
//   Mth.randomBetweenInclusive, SpecialDates.isHalloween, DropChances (CODEC, filterDefaultValues).
// Who asks, and in which order with the class's other draws, is Game::finalize_monster (server/mobs/mob_monsters.cpp);
// what a mob leaves of it when it dies is Game::drop_death_loot (server/items/loot.cpp); what it is worth in experience
// Game::experience_reward.
//
// What is NOT here:
//   * an EquipmentTable (Mob.equip: a spawner's SpawnData.equipment, a trial spawner's, a structure's): what a
//     spawner's data says is kept and written, not put on (server/blocks/spawners.cpp);
//   * what a mob picks up, and the drop chance of 2 that makes it "preserved" (setGuaranteedDrop: a stack picked up,
//     equipped by a dispenser or a hand) - a tag that says more than 1 is kept, and counts as vanilla counts it.
#include "server/mobs/equipment.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include "base/platform.hpp"
#include "item/codec.hpp"
#include "item/components.hpp"
#include "nbt/ops.hpp"
#include "server/blocks/enchanting.hpp"
#include "server/mobs/goals.hpp"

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
        const float f = v.type == nbt::kLong ? static_cast<float>(v.as_long()) : static_cast<float>(v.as_double());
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

constexpr u32 kNone = entity::kNone;

}  // namespace

// SpecialDates.dayNow: "MonthDay.from(ZonedDateTime.now())" - looked at once a second by the loop, not by who asks.
void Game::look_at_the_date() {
    std::tm now{};
    base::local_time(std::time(nullptr), now);
    halloween_ = equipment::halloween(now);
}

// The populateDefaultEquipmentSlots of the mob's class: WitherSkeleton's, ZombifiedPiglin's and Vindicator's put a
// weapon in its hand and nothing of Mob's; Zombie's and AbstractSkeleton's are Mob's armour, then a weapon. (Of the
// classes entered in gen_mobs.PORTED_MOBS no other has one, nor calls it from its finalizeSpawn.)
bool Game::populate_equipment(u32 slot, const ai::Mind& m, float special) {
    u32 row = ents_.by_slot(slot);
    if (row == kNone) return false;
    if (is_a(m, mobs::kClassWitherSkeleton)) {  // "setItemSlot(MAINHAND, new ItemStack(Items.STONE_SWORD))"
        set_mob_item(row, eq::kMainhand, ItemStack(it::kStoneSword, 1));
        return ents_.by_slot(slot) != kNone;
    }
    if (is_a(m, mobs::kClassZombifiedPiglin)) {
        // "setItemSlot(MAINHAND, new ItemStack(random.nextInt(20) == 0 ? Items.GOLDEN_SPEAR : Items.GOLDEN_SWORD))"
        set_mob_item(row, eq::kMainhand, ItemStack(random_int(20) == 0 ? it::kGoldenSpear : it::kGoldenSword, 1));
        return ents_.by_slot(slot) != kNone;
    }
    if (is_a(m, mobs::kClassVindicator)) {  // "if (getCurrentRaid() == null) setItemSlot(MAINHAND, IRON_AXE)"
        set_mob_item(row, eq::kMainhand, ItemStack(it::kIronAxe, 1));
        return ents_.by_slot(slot) != kNone;
    }
    const bool zombie = is_a(m, mobs::kClassZombie), skeleton = is_a(m, mobs::kClassAbstractSkeleton);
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
bool Game::enchant_spawn_equipment(u32 slot, const ai::Mind& m, float special) {
    if (is_a(m, mobs::kClassWitherSkeleton)) return ents_.by_slot(slot) != kNone;
    const loot::Draws draws{
        this, [](void* g, i32 bound) { return static_cast<i32>(static_cast<Game*>(g)->random_int(static_cast<u32>(bound))); },
        &Game::random_float_of};
    static constexpr struct {
        u32 slot;
        float chance;
    } kTried[] = {{eq::kMainhand, 0.25f}, {eq::kFeet, 0.5f}, {eq::kLegs, 0.5f}, {eq::kChest, 0.5f}, {eq::kHead, 0.5f}};
    for (const auto& t : kTried) {
        const u32 row = ents_.by_slot(slot);
        if (row == kNone) return false;
        ItemStack stack = equipment(row, t.slot);
        if (stack.empty() || !(random_float() < t.chance * special)) continue;
        // updateEnchantments: "if (oldEnchantments == null) return ItemEnchantments.EMPTY" - before the provider draws.
        if (item::effective(stack, item::component::kEnchantments).state != item::Patches::State::kSet) continue;
        loot::Chosen chosen[loot::kMostChosen];
        const u32 n = equipment::spawn_enchantments(draws, stack.item(), enchanting::enchantable_value(stack), special, chosen);
        for (u32 k = 0; k < n; ++k) loot::enchant_stack(stack, chosen[k].enchantment, chosen[k].level);  // Mutable.upgrade
        set_mob_item(row, t.slot, std::move(stack));
    }
    return ents_.by_slot(slot) != kNone;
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

// The part of a spawn egg's tag that is put over what Mob.finalizeSpawn made of it. EntityType.create runs finalizeSpawn
// first and the tag after (postSpawnConfig, updateCustomEntityTag -> TypedEntityData.loadInto): what the entity saves -
// "equipment" and "drop_chances" among it - with the tag merged over it by CompoundTag.merge (a compound that both
// have is merged key by key, anything else replaced), loaded again. So a slot the tag does not name keeps what was
// drawn, one it names is the tag's stack merged over the drawn one's (an enchanted iron sword under {id:"stick"} is an
// enchanted stick), and a chance it does not name stays what finalizeSpawn left (a pumpkin's head 0). The rest of
// the tag is read before finalize_spawn here (Game::hatch_egg), which comes to the same for everything else.
bool Game::put_tag_equipment(u32 slot, nbt::Tag over) {
    const nbt::Tag worn_over = over.get("equipment"), chances_over = over.get("drop_chances");
    u32 row = ents_.by_slot(slot);
    if (row == kNone) return false;
    if (!worn_over && !chances_over) return true;
    base::ByteBuf own, given, merged;
    {  // (Mob.addAdditionalSaveData: the slots that hold something, the chances that are not DEFAULT's)
        const entity::Cold* c = ents_.cold(row);
        nbt::Writer w(own);
        w.root(nbt::kCompound);
        if (c && std::any_of(std::begin(c->worn), std::end(c->worn), [](const ItemStack& st) { return !st.empty(); })) {
            w.begin_compound("equipment");
            for (u32 s = 0; s < eq::kCount; ++s) {
                if (c->worn[s].empty()) continue;
                w.begin_compound(equipment::kSlotNames[s]);
                item::stack_to_nbt(c->worn[s], w);
                w.end_compound();
            }
            w.end_compound();
        }
        if (c) equipment::write_drop_chances(c->drop_chance, w);
        w.end_compound();
    }
    {
        nbt::Writer w(given);
        w.root(nbt::kCompound);
        if (worn_over) w.put_raw("equipment", worn_over.type, worn_over.bytes());
        if (chances_over) w.put_raw("drop_chances", chances_over.type, chances_over.bytes());
        w.end_compound();
    }
    nbt::Doc own_doc, given_doc, merged_doc;
    if (own_doc.parse({own.data, own.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
        given_doc.parse({given.data, given.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone)
        return true;
    nbt::Writer(merged).root(nbt::kCompound);
    nbt::merge(own_doc.root(), given_doc.root(), merged);
    if (merged_doc.parse({merged.data, merged.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return true;
    // Mob.readAdditionalSaveData: "equipment" as EntityEquipment.CODEC (no compound: nothing worn; a slot that does not
    // read: not there), "drop_chances" as DropChances.CODEC.
    ItemStack now[eq::kCount];
    if (const nbt::Tag worn = merged_doc.root().get("equipment"); worn.type == nbt::kCompound)
        for (u32 s = 0; s < eq::kCount; ++s)
            if (const nbt::Tag st = worn.get(equipment::kSlotNames[s]);
                st && item::stack_from_nbt(st, now[s], true) != item::Verdict::kOk)
                now[s] = ItemStack();
    entity::Cold& c = ents_.make_cold(row);
    equipment::read_drop_chances(merged_doc.root().get("drop_chances"), c.drop_chance);
    for (u32 s = 0; s < eq::kCount; ++s) c.worn[s] = std::move(now[s]);
    equipment_changed(row, tracker_.shown_equipment(row), c.worn);  // (as set_mob_item, for all eight at once)
    if ((row = ents_.by_slot(slot)) == kNone) return false;
    tracker_.show_equipment(row, ents_.cold(row)->worn, out_.data());
    return true;
}

}  // namespace server
