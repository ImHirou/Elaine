// SPDX-License-Identifier: GPL-3.0-or-later
// The pillager (net.minecraft.world.entity.monster.illager.Pillager, 26.3): what is its class's own beside its goals
// (tools/mcgen/ mobs/raiders.py), each function named for the method it follows:
//   Pillager.finalizeSpawn, populateDefaultEquipmentSlots, enchantSpawnedWeapon   the crossbow it is made with
//   Pillager.performRangedAttack, setChargingCrossbow, canUseNonMeleeWeapon       what it does with it
//   Pillager.getPreferredWeaponType, pickUpItem   of what lies about it takes a banner, and nothing else
//   Pillager.add / readAdditionalSaveData         the five stacks it carries
// Elsewhere: how it loads and shoots (RangedCrossbowAttackGoal: goals_weapons.cpp, Game::perform_crossbow_attack), the crossbow a
// late wave of a raid gives it (Game::apply_raid_buffs), who leads (Game::finalize_raider).
//
// Nothing it does puts a stack into what it carries: pickUpItem takes a white banner in a raid ("wantsItem"), and whatever is a
// banner has gone to "super.pickUpItem" by then. So a pillager carries what a tag says, and nothing of it falls when it dies.
#include <algorithm>
#include <span>

#include "server/mobs/class_hooks.hpp"

#include "item/codec.hpp"
#include "item/container.hpp"
#include "server/items/loot.hpp"
#include "server/mobs/pickup.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace ed = proto::gen::entity_data;
namespace eq = item::equip;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr float kShootingPower = 1.6f;  // CROSSBOW_POWER

}  // namespace

struct Pillager;
template <>
struct ClassCode<Pillager> {
    static PillagerOwn& of(ai::Mind& m) { return own<PillagerOwn>(m, mobs::kClassPillager); }

    // populateDefaultEquipmentSlots: "setItemSlot(EquipmentSlot.MAINHAND, new ItemStack(Items.CROSSBOW))"
    static bool equip(Game& g, u32 slot, float) {
        g.set_mob_item(g.ents_.by_slot(slot), eq::kMainhand, ItemStack(gen::item::kCrossbow, 1));
        return g.ents_.by_slot(slot) != kNone;
    }

    // finalizeSpawn: its crossbow, and what is on that by the difficulty as on any mob's weapon - and, by one draw in three
    // hundred, piercing (enchantSpawnedWeapon, "if (random.nextInt(300) == 0)": VanillaEnchantmentProviders.
    // PILLAGER_SPAWN_CROSSBOW) -, then all that is Raider's. (It wears nothing yet: enchantSpawnedArmor draws nothing behind it.)
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        u32 row = g.ents_.by_slot(slot);
        const mobs::ClassMask classes = mobs::kMobs[mobs::kMobOf[g.ents_.type[row]]].classes;
        const float special =
            g.special_multiplier({floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])});
        if (!g.populate_equipment(slot, classes, special) || !g.enchant_spawn_equipment(slot, classes, special)) return;
        if (g.random_int(300) == 0) {
            row = g.ents_.by_slot(slot);
            ItemStack weapon = g.equipment(row, eq::kMainhand);
            loot::enchant_stack(weapon, gen::reg::enchantment::kPiercing, 1);
            g.set_mob_item(row, eq::kMainhand, std::move(weapon));
        }
        g.finalize_shared(slot, group, reason);
    }

    // performRangedAttack: "performCrossbowAttack(this, 1.6f)"
    static void ranged(Game::MobTick& t, u32, float) { t.g.perform_crossbow_attack(t, kShootingPower); }
    static void charging(Game& g, u32 row, bool charging) { g.ents_.set_shown(row, ed::pillager::kIsChargingCrossbow, charging); }
    static bool non_melee(const Game&, u32, const ItemStack& stack) { return stack.item() == gen::item::kCrossbow; }

    static std::span<const unsigned short> preferred_weapon(const Game&, u32) { return mobs::raiders::kPillagerPreferredWeapons; }

    // pickUpItem: "itemStack.getItem() instanceof BannerItem" - as a raider does, and any mob.
    static bool pick_up(Game& g, u32 slot, u32 lies) {
        if (!item::is_banner(g.ents_.item[g.ents_.by_slot(lies)])) return false;
        return g.raider_takes_banner(slot, lies) || g.mob_picks_up(slot, lies, g.pickup_bases(slot));
    }

    // readAdditionalSaveData: "readInventoryFromTag(input); setCanPickUpLoot(true)" - whatever its tag says of that.
    // (InventoryCarrier: a tag without the list leaves what it carries as it is; the stacks of one go in as
    // SimpleContainer.addItem puts them, and what there is no room for is gone.)
    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag) {
        if (const nbt::Tag list = tag.get("Inventory"); list.type == nbt::kList) {
            std::span<ItemStack> carried = of(m).inventory;
            for (ItemStack& s : carried) s = {};
            for (const nbt::Tag e : list.elements())
                if (ItemStack s; item::stack_from_nbt(e, s, true) == item::Verdict::kOk) item::add_to(carried, std::move(s));
        }
        g.ents_.make_cold(row).bits |= entity::cold::kPickUpLoot;
    }
    // writeInventoryToTag: those that are there, in their order.
    static void write(const Game&, u32, const ai::Mind& m, nbt::Writer& w, bool all) {
        const std::span<const ItemStack> carried = own<PillagerOwn>(m, mobs::kClassPillager).inventory;
        const u32 n = static_cast<u32>(std::ranges::count_if(carried, [](const ItemStack& s) { return !s.empty(); }));
        if (!all && n == 0) return;
        w.begin_list("Inventory", n ? nbt::kCompound : nbt::kEnd, n);
        for (const ItemStack& s : carried) {
            if (s.empty()) continue;
            w.begin_compound();
            item::stack_to_nbt(s, w);
            w.end_compound();
        }
    }
    // It goes: the stacks are given back, for what a class keeps behind its mind is plain memory. (Its tag is written by then.)
    static void removed(Game& g, u32 slot, bool) {
        if (ai::Mind* const m = g.mind_of(slot))
            for (ItemStack& s : of(*m).inventory) s = {};
    }
};

constinit const ClassHooks kHooksPillager = {
    .ranged = ClassCode<Pillager>::ranged,
    .non_melee = ClassCode<Pillager>::non_melee,
    .charging = ClassCode<Pillager>::charging,
    .removed = ClassCode<Pillager>::removed,
    .finalize = ClassCode<Pillager>::finalize,
    .equip = ClassCode<Pillager>::equip,
    .loaded = ClassCode<Pillager>::loaded,
    .write = ClassCode<Pillager>::write,
    .preferred_weapon = ClassCode<Pillager>::preferred_weapon,
    .pick_up = ClassCode<Pillager>::pick_up,
};

}  // namespace server
