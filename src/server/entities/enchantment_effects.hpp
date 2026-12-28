// SPDX-License-Identifier: GPL-3.0-or-later
// What the enchantments of data packs do in the game (docs/conventions/data-packs.md, "What an enchantment does"): the static
// functions of EnchantmentHelper (26.3) over what is read of `effects` (server/packs/enchantment_effects.hpp).
//
// **A hook asks one bit first.** What the jar's enchantments do are rows that a hit walks (item/combat.hpp, item/ammo.hpp,
// item/tool.hpp, server/entities/boots.cpp); Game::beside(component) says whether any enchantment that has this component is not
// the jar's own, and then all of them are asked here, in the order the stack has them, and no row is. The functions below that
// begin with that question are what the game calls; without a pack they are the rows.
//
// **What a pack's do is paid for** (Purse) by whoever has the stack: what is asked, by what is walked, and what is done, by what
// it costs. Somebody has a share of each tick and saves some of it, and a dimension has an end for all; what is behind it is not
// done, and the log says so once a minute. The jar's own ask nothing of it. A function is not run where an effect says so, for it
// may do anything: it is owed, and run at the next place where a command may (Game::give_owed_rewards).
//
// **Behind each of these that runs effects a row is asked for anew**, and nothing that points into a table is held across it.
#pragma once

#include <bit>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "item/ammo.hpp"
#include "item/combat.hpp"
#include "item/tool.hpp"
#include "server/game.hpp"
#include "server/items/loot_context.hpp"
#include "server/packs/enchantment_effects.hpp"

namespace server {

namespace combat = proto::gen::combat;

struct Game::Enchants {
    using Does = packs::Does;

    // ---------------------------------------------------------------------------- values
    // `who`: what the rows ask of the types; `victim`: whom it is about, a row (kNone: who has just gone, by the hit).
    static float damage(Game& g, const ItemStack& weapon, const item::Hit& who, u32 victim, const DamageSource& source,
                        float value) {
        return LIKELY(!g.beside(combat::kDoesDamage)) ? item::enchanted_damage(weapon, who, value)
                                                      : of_damage(g, combat::kDoesDamage, weapon, victim, source, value);
    }
    static float knockback(Game& g, const ItemStack& weapon, const item::Hit& who, u32 victim, const DamageSource& source,
                           float value) {
        return LIKELY(!g.beside(combat::kDoesKnockback)) ? item::enchanted_knockback(weapon, who, value)
                                                         : of_damage(g, combat::kDoesKnockback, weapon, victim, source, value);
    }
    static float smash(Game& g, const ItemStack& weapon, const item::Hit& who, u32 victim, const DamageSource& source,
                       float value) {
        return LIKELY(!g.beside(combat::kDoesSmashDamagePerFallenBlock))
                   ? item::enchanted_smash(weapon, who, value)
                   : of_damage(g, combat::kDoesSmashDamagePerFallenBlock, weapon, victim, source, value);
    }
    static float armor_effectiveness(Game& g, const ItemStack& weapon, const item::Hit& who, u32 victim,
                                     const DamageSource& source, float value) {
        return LIKELY(!g.beside(combat::kDoesArmorEffectiveness))
                   ? item::enchanted_armor_effectiveness(weapon, who, value)
                   : of_damage(g, combat::kDoesArmorEffectiveness, weapon, victim, source, value);
    }
    // isImmuneToDamage, getDamageProtection, where the bit is set (Game::immune_to, Game::after_magic have the rows).
    static bool immune(Game& g, u32 victim, const DamageSource& source);
    static float protection(Game& g, u32 victim, const DamageSource& source);
    // processEquipmentDropChance, likewise: of what somebody holds and wears who has killed (`killer`, whom vanilla hands on as
    // the entity the context is about as well).
    static float drop_chance(Game& g, u32 killer, const DamageSource& source, float chance);
    // processMobExperience. (None of the jar's says anything of it.)
    static i32 mob_experience(Game& g, u32 killer, u32 killed, i32 amount) {
        return LIKELY(!g.beside(combat::kDoesMobExperience)) ? amount : of_mob_experience(g, killer, killed, amount);
    }

    static i32 wear(Game& g, const ItemStack& stack, i32 amount, u32 whose) {  // processDurabilityChange
        return LIKELY(!g.beside(combat::kDoesItemDamage)) || !stack.enchanted()
                   ? item::wear_after_enchantments(stack, amount, &Game::random_float_of, &g)
                   : whole(of_item(g, combat::kDoesItemDamage, stack, stack, whose, static_cast<float>(amount)));
    }
    static i32 block_experience(Game& g, const ItemStack& tool, i32 amount, u32 whose) {
        return LIKELY(!g.beside(combat::kDoesBlockExperience)) || !tool.enchanted()
                   ? item::block_experience(tool, amount)
                   : points(of_item(g, combat::kDoesBlockExperience, tool, tool, whose, static_cast<float>(amount)));
    }
    static i32 durability_from_xp(Game& g, const ItemStack& stack, i32 amount, u32 whose) {  // modifyDurabilityToRepairFromXp
        return LIKELY(!g.beside(combat::kDoesRepairWithXp))
                   ? item::durability_from_xp(stack, amount)
                   : std::max(0, whole(of_item(g, combat::kDoesRepairWithXp, stack, stack, whose, static_cast<float>(amount))));
    }
    // getRandomItemWith, of REPAIR_WITH_XP: how many enchantments of the stack in this slot have it, and are for the slot.
    static u32 repairs_with_xp(const Game& g, const ItemStack& stack, u32 slot) {
        return LIKELY(!g.beside(combat::kDoesRepairWithXp)) ? item::repairs_with_xp(stack, slot)
                                                            : item::enchantments_that(stack, combat::kDoesRepairWithXp, slot);
    }
    static i32 ammo_use(Game& g, const ItemStack& weapon, const ItemStack& ammo, i32 count, u32 whose) {
        return LIKELY(!g.beside(combat::kDoesAmmoUse)) || !weapon.enchanted()
                   ? item::ammo_use(weapon, ammo, count)
                   : whole(of_item(g, combat::kDoesAmmoUse, weapon, ammo, whose, static_cast<float>(count)));
    }
    static i32 piercing(Game& g, const ItemStack& weapon, const ItemStack& ammo, u32 whose) {  // getPiercingCount
        return LIKELY(!g.beside(combat::kDoesProjectilePiercing))
                   ? item::piercing_count(weapon)
                   : std::max(0, whole(of_item(g, combat::kDoesProjectilePiercing, weapon, ammo, whose, 0.0f)));
    }
    static i32 projectiles(Game& g, const ItemStack& weapon, u32 shooter, i32 count) {  // processProjectileCount
        if (LIKELY(!g.beside(combat::kDoesProjectileCount))) return item::projectile_count(weapon, count);
        return std::clamp(whole(of_entity(g, combat::kDoesProjectileCount, weapon, shooter, static_cast<float>(count))), 0,
                          kMostShots);
    }
    static float spread(Game& g, const ItemStack& weapon, u32 shooter, float angle) {  // processProjectileSpread
        return LIKELY(!g.beside(combat::kDoesProjectileSpread))
                   ? item::projectile_spread(weapon, angle)
                   : finite(java_most(0.0f, of_entity(g, combat::kDoesProjectileSpread, weapon, shooter, angle)));
    }
    // ThrownTrident.getLoyaltyFromItem: "(byte) Mth.clamp(getTridentReturnToOwnerAcceleration(level, item, this), 0, 127)"
    static i32 loyalty(Game& g, const ItemStack& stack, u32 trident) {
        return LIKELY(!g.beside(combat::kDoesTridentReturnAcceleration))
                   ? item::trident_loyalty(stack)
                   : std::clamp(whole(of_entity(g, combat::kDoesTridentReturnAcceleration, stack, trident, 0.0f)), 0, 127);
    }
    static float spin_strength(Game& g, const ItemStack& trident, u32 whose) {  // getTridentSpinAttackStrength
        return LIKELY(!g.beside(combat::kDoesTridentSpinAttackStrength))
                   ? item::trident_spin_strength(trident)
                   : thrust(plain(g, combat::kDoesTridentSpinAttackStrength, trident, whose, 0.0f));
    }
    static i32 crossbow_charge_ticks(Game& g, const ItemStack& crossbow, u32 user);
    static item::ChargingSounds charging_sounds(const Game& g, const ItemStack& crossbow);
    static u32 trident_sound(const Game& g, const ItemStack& trident);
    static i32 fishing_lure_ticks(Game& g, const ItemStack& rod, u32 fisher);
    static i32 fishing_luck(Game& g, const ItemStack& rod, u32 fisher);
    // ItemStack.forEachModifier, the second half of it: ATTRIBUTES, onto the end of `out`.
    static void modifiers(const Game& g, const ItemStack& stack, u32 slot, std::vector<item::Given>& out);

    // ---------------------------------------------------------------------------- effects
    // Where the stack is that an effect wears (EnchantedItemInUse.itemStack): in a slot of its owner, by EquipmentSlot, or -
    static constexpr u32 kSpun = 100;        // what its owner is taken along by (Game::weapon_item)
    static constexpr u32 kShotWeapon = 101;  // what a shot was shot with (Shot::weapon)
    static constexpr u32 kShotItem = 102;    // what a shot is: a trident
    static constexpr u32 kNowhere = ~0u;     // nobody has it
    // doPostAttackEffectsWithItemSourceOnBreak, where the bit is set (Game::post_attack_effects has the rows).
    static void after_hit(Game& g, entity::Handle victim, u32 part, const DamageSource& source, const ItemStack* weapon, u32 at);
    static void after_stab(Game& g, u32 user);  // doPostPiercingAttackEffects: likewise (Game::post_piercing_attack)
    static void spawned(Game& g, u32 shot, const ItemStack& stack, u32 at);  // onProjectileSpawned: likewise (Game::spawned_of)
    // onHitBlock: of a stack in somebody's hand (`entity`: whoever holds it), or of what was shot. None of the jar's but
    // channeling's, which Game::trident_hit_block has a row for.
    static void hit_block(Game& g, const ItemStack& weapon, u32 at, u32 entity, u32 owner, const double (&place)[3],
                          world::BlockState state);

    // tickEffects, runLocationChangedEffects, stopLocationBasedEffects - of whoever holds or wears anything that has such an
    // effect (Mover::boots), in the places where Game::tick_boots, run_boots and stop_boots stand.
    static bool walks(const Game& g) {
        return UNLIKELY((g.beside_ & (packs::does_bit(combat::kDoesLocationChanged) | packs::does_bit(combat::kDoesTick))) != 0);
    }
    static void worn_changed(Game& g, u32 row, const ItemStack* before, const ItemStack* now);
    static void tick(Game& g, u32 row);
    static void run(Game& g, u32 row, u32 slots = ~0u);  // `slots`: a bit each
    static void stop(Game& g, u32 row);
    static void forget(Game& g, u32 slot);  // it is another entity, and nothing is at work of it
    // The same of the block in a sulfur cube (EnchantmentEffects::cubes; server/mobs/mob_sulfur_cube.cpp): what it is by its
    // archetype, a number of the registry. `put_in`: a tick has just found it there (SulfurCube.collectEquipmentChanges).
    static bool of_cubes(const Game& g) { return g.library_ && g.library_->effects && !g.library_->effects->cubes.empty(); }
    static void of_the_block(Game& g, u32 row, u32 archetype, bool put_in);
    static void block_out(Game& g, u32 row);  // ...it is out, or another is in: nothing of it is at work any more

    // What is at work: an effect that has begun and not ended (LivingEntity.activeLocationDependentEnchantments).
    struct AtWork {
        u8 slot;          // EquipmentSlot
        u16 enchantment;  // by number
        u16 effect;       // ConditionalEffect::same_as
        bool operator==(const AtWork&) const = default;
    };
    static u64 packed(const AtWork& a) { return u64{a.slot} << 32 | u64{a.enchantment} << 16 | a.effect; }
    static AtWork unpacked(u64 a) { return {static_cast<u8>(a >> 32), static_cast<u16>(a >> 16), static_cast<u16>(a)}; }
    static std::vector<AtWork> leaves(Game& g, u32 slot);  // a player goes to another dimension, and is there
    static void arrives(Game& g, u32 slot, const std::vector<AtWork>& all);

    // A function that is owed (Game::RewardOwed::call): run, of whom and where the effect was.
    struct Call {
        u32 function;  // EnchantmentEffects::functions
        entity::Handle who;
        entity::Handle whose;  // who pays for it (share_of); 0: nobody
        double at[3];
        float yaw, pitch;
    };
    static void run_call(Game& g, u32 call);
    static void library_changed(Game& g);       // Packs::take_over, begin: beside_, and where the functions are
    static void entity_gone(Game& g, u32 row);  // Game::remove_entity: what a hit takes away at once is still where it stood

    // ---- what a game has of it
    struct Working {  // ...of one slot's stack and one of its enchantments: a bit an effect
        u8 slot;
        u16 enchantment;
        std::vector<u64> bits;
        template <class F>
        void each(F&& fn) const {
            for (usize i = 0; i < bits.size(); ++i)
                for (u64 left = bits[i]; left; left &= left - 1)
                    fn(static_cast<u16>(i * 64 + static_cast<usize>(std::countr_zero(left))));
        }
    };
    struct Kept {  // (by entity slot)
        entity::Handle who = 0;
        std::vector<Working> all;
        std::vector<std::pair<u8, ItemStack>> as_left;  // of a mob: a piece that wore as it was put on, as it is since
        // Of a sulfur cube, what its block does: an archetype, and one of its effects
        // (SulfurCube.activeLocationDependentEffects).
        std::vector<std::pair<u16, u16>> of_the_block;
        usize last = 0;                                 // which of `all` was asked for last
        bool is(const Working& at, u16 effect);
        void set(const Working& at, u16 effect, bool on);

      private:
        Working* of(const Working& at);
    };
    std::vector<Kept> at_work;
    std::vector<Call> calls;     // those that are owed; let go of when none is
    std::vector<u32> functions;  // of each function that an effect names, its place in the library; kNone: there is none
    // What whoever has such stacks may ask and do yet, a player or a mob, by entity slot and one (0: nobody's, a dispenser's).
    struct Share {
        entity::Handle who = 0;
        u64 counted = ~0ull;  // the loop it is counted in
        i64 left = 0;
        i64 commands = 0;
    };
    std::vector<Share> shares;
    Share& share_of(const Game& g, u32 whose);  // ...as it is in this loop; good until another is asked for
    u64 counted = ~0ull;                        // the loop that is counted, for all of them
    i64 left = 0;                               // ...what may be asked and done in it yet
    i64 commands = 0;                           // ...and how many commands functions may run
    void count(const Game& g);                  // it is another loop: there is as much again
    static void too_much(Game& g);              // the log says that some of it is not done, once a minute
    u64 said_ms = 0, missing_ms = 0;            // when the log may say so again
    struct Gone {
        entity::Handle who = 0;
        double at[3] = {0, 0, 0};
        u32 type = 0;
        bool living = false;
    } gone;

    // In units of fifty nanoseconds, or what is taken for that: a dimension's in a tick; somebody's in a tick, and as much as
    // they save up of it, which is what one hook has at the most; and of the jar's own in a hook, of which none asks that much.
    static constexpr i64 kWorkOfATick = 1 << 18, kShareOfATick = 1 << 13, kMostSaved = 1 << 16, kWorkOfTheJars = 1 << 20;
    // Of max_command_sequence_length: so much for the functions of a dimension in a tick, which is as much as somebody saves up;
    // and somebody's in a tick.
    static constexpr i64 kCommandsOfATick = 4, kCommandsShare = 64;
    static constexpr i32 kMostShots = 1024;       // ChargedProjectiles.MAX_SIZE
    static constexpr i32 kMostPoints = 1 << 20;   // of experience, of one block or mob: some four hundred orbs
    static constexpr usize kMostCalls = 4096;     // owed at a time
    static constexpr float kMostThrust = 100.0f;  // blocks a tick: how hard an effect throws anybody

  private:
    class Purse;
    struct Contexts;
    struct InUse;
    struct Doing;
    static float of_damage(Game& g, Does which, const ItemStack& stack, u32 victim, const DamageSource& source, float value);
    static float of_item(Game& g, Does which, const ItemStack& stack, const ItemStack& asked, u32 whose, float value);
    static float of_entity(Game& g, Does which, const ItemStack& stack, u32 who, float value);
    static float plain(Game& g, Does which, const ItemStack& stack, u32 whose, float value);  // modifyUnfilteredValue
    static u32 near(const Game& g, const double (&at)[3], double range);
    static u32 payer(Game& g, u32 row);
    static i32 of_mob_experience(Game& g, u32 killer, u32 killed, i32 amount);
    static i32 whole(float v) { return proto::java_int(static_cast<double>(v)); }  // MutableFloat.intValue
    static i32 points(float v) { return std::min(whole(v), kMostPoints); }
    static float java_most(float a, float b) { return b > a || b != b ? b : a; }  // Math.max
    static float finite(float v) { return std::isfinite(v) ? v : 0.0f; }          // (an angle: nothing flies along no number)
    static float thrust(float v) { return v != v ? 0.0f : std::clamp(v, -kMostThrust, kMostThrust); }
    static void apply(Doing& d, const packs::EntityEffect& e, bool begins);
    static void ended(Game& g, u32 row, const packs::EntityEffect& e, i32 level, u32 slot);  // onDeactivated
    static void end(Game& g, u32 row, const Working& a, i32 level);
    static void explode(Doing& d, const packs::Explosion& e);
    static void replace(Doing& d, const packs::EntityEffect& e, bool disk);
    static void set_properties(Doing& d, const packs::EntityEffect& e);
    static void particles(Doing& d, const packs::Particles& p);
    static void summon(Doing& d, const packs::EntityEffect& e);
    static void owe(Doing& d, u32 function);
    static void attribute(Game& g, u32 row, const packs::EntityEffect& e, i32 level, u32 slot, bool comes);
};

}  // namespace server
