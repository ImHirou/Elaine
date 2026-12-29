// SPDX-License-Identifier: GPL-3.0-or-later
// The enchantments of data packs, at work (server/entities/enchantment_effects.hpp). From the 26.3 jar: EnchantmentHelper,
// Enchantment (its contexts, doPostAttack, runLocationChangedEffects, stopLocationBasedEffects), EnchantedItemInUse, and the
// effects themselves - AllOf, ApplyEntityImpulse, ApplyExhaustion, ApplyMobEffect, ChangeItemDamage, DamageEntity,
// EnchantmentAttributeEffect, ExplodeEffect, Ignite, PlaySoundEffect, ReplaceBlock, ReplaceDisk, RunFunction, SetBlockProperties,
// SpawnParticlesEffect, SummonEntityEffect -, each a function below.
//
// Vanilla does what a pack says for as long as that lasts. Here all of it has an end (Purse), what an effect throws somebody by
// has one, and a number that is none does nothing.
#include "server/entities/enchantment_effects.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <tuple>

#include "base/log.hpp"
#include "server/commands/run.hpp"
#include "server/items/loot_level.hpp"
#include "server/items/state_level.hpp"
#include "server/packs/library.hpp"
#include "server/records/teams.hpp"
#include "world/block.hpp"

#include PROTO_GEN_MINING_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using item::ItemStack;
using packs::EntityEffect;
using world::BlockState;
namespace equip = item::equip;
namespace flag = entity::flag;

namespace {

constexpr i32 kWidestDisk = 64;  // (vanilla: as wide as an int; what is not loaded is no block here, and a view is no wider)
// (A TNT's is 4, a wither's 7. The rays of one of 32 take 4 ms on the ground and 7 in the open, those of 64 13 and 28, those of a
// charged creeper's 254 50 and 90: world::blast_positions, measured 2026-12-27 on a busy machine.)
constexpr float kStrongestBlast = 32.0f;

// What the effects cost, in the units of LootWork: some fifty nanoseconds.
constexpr i64 kAsked = 4;  // a context for one effect, beside what its condition walks
constexpr i64 kGiven = 8, kHurt = 64, kWorn = 64, kPushed = 8, kHeard = 32, kShown = 32, kSet = 64, kSummoned = 1024, kOwed = 64;
constexpr i64 kBlast = 1024;
// ...of what a blast has walked, known behind it: a point of a ray (20 to 35 ns), a block that is broken (a microsecond, and more
// of one that others hang on); how many blocks of a line of sight are one (16 ns each), and how many stacks asked to take what
// dropped.
constexpr i64 kPoint = 1, kBroken = 64, kSightAUnit = 3, kAskedAUnit = 8;
// ...of what is told: so many bytes are one, to one who hears of it, and so many for the packet itself, which is deflated.
constexpr i64 kBytesAUnit = 16, kBytesPacked = 6, kTold = 4;

}  // namespace

// ---------------------------------------------------------------------------- who pays

// What one hook may ask and do of the enchantments of packs: a part of what the loop has left for all of them, and of what
// whoever has the stack has left. (Whose effects are dear has nothing for them for a while: nobody else has less for it, and no
// client takes from the others what it makes the server do.) **The jar's own ask nothing of either**: they are as they are
// without a pack, whatever a pack does beside them, and what they cost is in the jar.
class Game::Enchants::Purse {
  public:
    // `whose`: who has the stack, by row; kNone: nobody, a dispenser or who shot it and is gone.
    Purse(Game& g, u32 whose) : g_(g), its_(*g.enchants_), whose_(whose == kNone ? 0 : g.ents_.handle(whose)) {
        its_.count(g);
        began_ = std::clamp<i64>(std::min(its_.left, its_.share_of(g, whose).left), 0, kMostSaved);
        work.left = began_;
    }
    ~Purse() {
        const i64 cost = began_ - work.left + owed_;
        its_.left -= cost;
        const u32 whose = whose_ ? g_.ents_.resolve(whose_) : kNone;
        if (!whose_ || whose != kNone) its_.share_of(g_, whose).left -= cost;
        if (UNLIKELY(work.spent)) too_much(g_);
    }
    Purse(const Purse&) = delete;
    Purse& operator=(const Purse&) = delete;

    entity::Handle whose() const { return whose_; }
    LootWork& of(const packs::EnchantmentDoes& does) { return does.of_the_jar ? jars : work; }

    // Something is to be done that costs `n`: it is, as long as there is anything left at all - a blast costs more than a hook
    // has - and all of it is taken off.
    bool may(i64 n) {
        if (work.spent || work.left <= 0 || owed_ >= work.left) return work.spent = true, false;
        const i64 here = std::min(n, work.left);
        work.left -= here, owed_ += n - here;
        return true;
    }
    // ...what it has cost above that, as is known behind it.
    void owe(i64 n) { owed_ += n; }

    LootWork work, jars{kWorkOfTheJars};

  private:
    Game& g_;
    Enchants& its_;
    entity::Handle whose_;
    i64 began_ = 0, owed_ = 0;
};

void Game::Enchants::count(const Game& g) {
    if (LIKELY(counted == g.tick_)) return;
    counted = g.tick_, left = kWorkOfATick, commands = std::max<i64>(1, g.max_command_sequence_length_ / kCommandsOfATick);
}

// (What has cost more than there was is taken off what comes: so what somebody's effects do has its measure over the ticks.)
Game::Enchants::Share& Game::Enchants::share_of(const Game& g, u32 whose) {
    const u32 slot = whose == kNone ? 0 : g.ents_.slot[whose] + 1;
    const entity::Handle who = whose == kNone ? 0 : g.ents_.handle(whose);
    if (slot >= shares.size()) shares.resize(std::max<usize>(slot + 1, g.ents_.slot_count() + 1));
    Share& its = shares[slot];
    const i64 most = std::max<i64>(1, g.max_command_sequence_length_ / kCommandsOfATick);
    if (its.who != who || its.counted == ~0ull) its = {who, g.tick_, kMostSaved, most};
    if (LIKELY(its.counted == g.tick_)) return its;
    const i64 since = static_cast<i64>(std::min<u64>(g.tick_ - its.counted, 1 << 16));
    its.left = std::min(kMostSaved, its.left + kShareOfATick * since);
    its.commands = std::min(most, its.commands + std::max<i64>(1, g.max_command_sequence_length_ / kCommandsShare) * since);
    its.counted = g.tick_;
    return its;
}

void Game::Enchants::too_much(Game& g) {
    if (g.tick_ms_ < g.enchants_->said_ms) return;
    g.enchants_->said_ms = g.tick_ms_ + 60'000;
    LOG_WARN("What the enchantments of data packs do takes more than there is for it in a tick: some of it is not done");
}

// EnchantedItemInUse, of a stack that is where `at` says.
struct Game::Enchants::InUse {
    entity::Handle owner = 0;  // 0: nobody
    u32 slot = kNowhere;       // inSlot; kNowhere: null
    u32 at = kNowhere;         // where it lies: an EquipmentSlot of its owner, or kSpun, kShotWeapon, kShotItem
    entity::Handle shot = 0;   // ...whose
};
// An effect as it is run: apply(serverLevel, enchantmentLevel, item, entity, position).
struct Game::Enchants::Doing {
    Game& g;
    Purse& purse;
    const packs::EnchantmentDoes& of;  // whose it is
    i32 level;
    const InUse& item;
    entity::Handle who;  // the entity: there, or gone a moment ago
    u32 part;            // ...a part of a dragon, or kNone
    double at[3];        // the position

    LootWork& work() const { return purse.of(of); }
    void owe(i64 n) const {
        if (!of.of_the_jar) purse.owe(n);
    }
    bool may(i64 n) const { return of.of_the_jar || purse.may(n); }
    u32 row() const { return g.ents_.resolve(who); }
    bool whole() const { return part == kNone; }
    float value(const EntityEffect& e, usize i) const { return e.values[i].at(level); }
    // Mth.randomBetween(random, min, max)
    float between(const EntityEffect& e, usize i) const {
        const float least = value(e, i), most = value(e, i + 1);
        return g.random_float() * (most - least) + least;
    }
    u32 owner() const { return item.owner ? g.ents_.resolve(item.owner) : kNone; }
    u32 player() const {  // "item.owner() instanceof ServerPlayer"
        const u32 row = owner();
        return row < g.players_.size() ? row : kNone;
    }
};

namespace {

// The enchantments of a stack that have a component, with their levels: gathered first, for what they do may change the stack.
struct Found {
    std::shared_ptr<const packs::EnchantmentEffects> of;  // (...or what there is of them)
    std::vector<std::tuple<const packs::EnchantmentDoes*, i32, u16>> all;
};
Found found_on(const std::shared_ptr<const packs::EnchantmentEffects>& of, const ItemStack& stack, packs::Does which, u32 slot) {
    Found out{of, {}};
    packs::each_that_does(*of, stack, which, slot, [&](const packs::EnchantmentDoes& does, i32 level, u32 number) {
        out.all.emplace_back(&does, level, static_cast<u16>(number));
    });
    return out;
}

i32 value_whole(float v) { return java_int(static_cast<double>(v)); }  // "(int) value"

}  // namespace

// ---------------------------------------------------------------------------- the library

void Game::Enchants::library_changed(Game& g) {
    const packs::EnchantmentEffects* const its = g.library_->effects.get();
    g.beside_ = its ? its->components : 0;
    if (!its) return;
    if (!g.enchants_) g.enchants_ = std::make_unique<Enchants>();
    std::vector<u32>& at = g.enchants_->functions;
    at.assign(its->functions.size(), kNone);
    for (usize i = 0; i < at.size(); ++i)
        if (const packs::Function* const f = g.library_->function(its->functions[i]))
            at[i] = static_cast<u32>(f - g.library_->functions->all.data());
}

// (An armor stand, a crystal, a boat is gone with the hit that breaks it, where vanilla has the object still: what is done where
// it stood is done there.)
void Game::Enchants::entity_gone(Game& g, u32 row) {
    g.enchants_->gone = {g.ents_.handle(row), {g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]}, g.ents_.type[row], g.living(row)};
}

// ---------------------------------------------------------------------------- values

namespace {

// ENCHANTMENT_LEVEL, and who pays for what is asked of this one.
template <class Asked, class Purse>
void of_level(Asked& asked, Purse& purse, const packs::EnchantmentDoes& does, i32 level) {
    asked.ctx.enchantment_level = level, asked.ctx.level.work = &purse.of(does);
}
template <class Asked, class Purse>
void of_level(Asked& asked, Purse& purse, const packs::EnchantmentDoes* does, i32 level) {
    of_level(asked, purse, *does, level);
}

}  // namespace

// Who pays for a stack that this has: itself, or whoever shot it.
u32 Game::Enchants::payer(Game& g, u32 row) {
    const u32 slot = g.ents_.slot[row];
    return g.is_shot(slot) ? g.shot_owner(slot) : row;
}

// What the contexts of Enchantment have (LootContextParamSets.ENCHANTED_...), but for the level.
struct Game::Enchants::Contexts {
    // THIS_ENTITY and ORIGIN, of whoever is there
    static void about(const Game& g, Tables::Asked& asked, u32 row) {
        asked.who(LootTarget::kThis, row);
        asked.origin(g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]);
    }
    // damageContext: DAMAGE_SOURCE, and who is behind it
    static void damage(Game& g, Tables::Asked& asked, const DamageSource& source) {
        const auto row_of = [&](u32 slot) { return slot == entity::kNoEntity ? kNone : g.ents_.by_slot(slot); };
        asked.who(LootTarget::kAttacker, row_of(source.cause));
        asked.who(LootTarget::kDirectAttacker, row_of(source.direct));
        asked.ctx.damage = &source;
    }
};

float Game::Enchants::of_damage(Game& g, Does which, const ItemStack& stack, u32 victim, const DamageSource& source,
                                float value) {
    if (LIKELY(!stack.enchanted())) return value;
    if (UNLIKELY(victim == kNone && !g.enchants_->gone.who)) return value;
    Purse purse(g, source.cause == entity::kNoEntity ? kNone : g.ents_.by_slot(source.cause));
    Tables::Asked asked(g, Tables::kTheGame, &purse.work);
    if (LIKELY(victim != kNone)) {
        Contexts::about(g, asked, victim);
    } else {  // (the hit was the end of it: an armor stand that broke is what goes last)
        asked.gone_one(LootTarget::kThis, g.enchants_->gone.type);
        asked.origin(g.enchants_->gone.at);
    }
    Contexts::damage(g, asked, source);
    const packs::Draws draws = g.provider_draws();
    const float before = value;
    packs::each_that_does(*g.library_->effects, stack, which, packs::kAnySlot,
                          [&](const packs::EnchantmentDoes& does, i32 level) {
                              of_level(asked, purse, does, level);
                              packs::modify(does, which, level, asked.ctx, draws, value);
                          });
    // (LivingEntity.hurtServer takes no number for the most there is - and what has no such line, a boat, is not to be given one.
    // Of the other three no number is as if no enchantment had said anything.)
    if (UNLIKELY(value != value)) return which == combat::kDoesDamage ? std::numeric_limits<float>::max() : before;
    // (By no enchantment of the jar's, at the highest level a command gives, is anybody thrown by more than 256.)
    return which == combat::kDoesKnockback ? std::clamp(value, -1024.0f, 1024.0f) : value;
}

bool Game::Enchants::immune(Game& g, u32 victim, const DamageSource& source) {
    Purse purse(g, victim);
    std::optional<Tables::Asked> asked;
    bool is = false;
    for (u32 slot = 0; slot < equip::kCount && !is; ++slot) {
        const ItemStack& worn = g.equipment(victim, slot);
        if (LIKELY(!worn.enchanted())) continue;
        if (!asked) {
            asked.emplace(g, Tables::kTheGame, &purse.work);
            Contexts::about(g, *asked, victim);
            Contexts::damage(g, *asked, source);
        }
        packs::each_that_does(*g.library_->effects, worn, combat::kDoesDamageImmunity, slot,
                              [&](const packs::EnchantmentDoes& does, i32 level) {
                                  of_level(*asked, purse, does, level);
                                  // (isImmuneToDamage: the first that says so)
                                  is = is || std::ranges::any_of(does.values_of(combat::kDoesDamageImmunity),
                                                                 [&](const auto& v) { return v.needs.hold(asked->ctx); });
                              });
    }
    return is;
}

float Game::Enchants::protection(Game& g, u32 victim, const DamageSource& source) {
    Purse purse(g, victim);
    std::optional<Tables::Asked> asked;
    const packs::Draws draws = g.provider_draws();
    float result = 0.0f;
    for (u32 slot = 0; slot < equip::kCount; ++slot) {
        const ItemStack& worn = g.equipment(victim, slot);
        if (LIKELY(!worn.enchanted())) continue;
        if (!asked) {
            asked.emplace(g, Tables::kTheGame, &purse.work);
            Contexts::about(g, *asked, victim);
            Contexts::damage(g, *asked, source);
        }
        packs::each_that_does(*g.library_->effects, worn, combat::kDoesDamageProtection, slot,
                              [&](const packs::EnchantmentDoes& does, i32 level) {
                                  of_level(*asked, purse, does, level);
                                  packs::modify(does, combat::kDoesDamageProtection, level, asked->ctx, draws, result);
                              });
    }
    return result;  // (of no number nothing is kept off: "if (enchantmentArmor > 0.0f)")
}

// "processEquipmentDropChance(serverLevel, livingSource, source, dropChance)": the entity is whoever killed - its own things say
// what of theirs is for a VICTIM first, and then, for it is the source's as well, what is for an ATTACKER.
float Game::Enchants::drop_chance(Game& g, u32 killer, const DamageSource& source, float chance) {
    Purse purse(g, killer);
    Tables::Asked asked(g, Tables::kTheGame, &purse.work);
    Contexts::about(g, asked, killer);
    Contexts::damage(g, asked, source);
    const packs::Draws draws = g.provider_draws();
    for (const packs::Target whose : {packs::Target::kVictim, packs::Target::kAttacker})
        for (u32 slot = 0; slot < equip::kCount; ++slot)
            packs::each_that_does(*g.library_->effects, g.equipment(killer, slot), combat::kDoesEquipmentDrops, slot,
                                  [&](const packs::EnchantmentDoes& does, i32 level) {
                                      of_level(asked, purse, does, level);
                                      for (const auto& v : does.values_of(combat::kDoesEquipmentDrops))
                                          if (v.enchanted == whose && v.needs.hold(asked.ctx))
                                              chance = v.effect.process(level, draws, chance, purse.of(does));
                                  });
    return chance;
}

i32 Game::Enchants::of_mob_experience(Game& g, u32 killer, u32 killed, i32 amount) {
    if (killer == kNone || !g.living(killer)) return amount;
    Purse purse(g, killer);
    Tables::Asked asked(g, Tables::kTheGame, &purse.work);
    Contexts::about(g, asked, killed);
    const packs::Draws draws = g.provider_draws();
    float value = static_cast<float>(amount);
    for (u32 slot = 0; slot < equip::kCount; ++slot)
        packs::each_that_does(*g.library_->effects, g.equipment(killer, slot), combat::kDoesMobExperience, slot,
                              [&](const packs::EnchantmentDoes& does, i32 level) {
                                  of_level(asked, purse, does, level);
                                  packs::modify(does, combat::kDoesMobExperience, level, asked.ctx, draws, value);
                              });
    return points(value);
}

float Game::Enchants::of_item(Game& g, Does which, const ItemStack& stack, const ItemStack& asks, u32 whose, float value) {
    if (LIKELY(!stack.enchanted())) return value;
    Purse purse(g, whose);
    Tables::Asked asked(g, Tables::kTheGame, &purse.work);
    asked.ctx.tool = &asks;  // itemContext: TOOL and ENCHANTMENT_LEVEL
    const packs::Draws draws = g.provider_draws();
    packs::each_that_does(*g.library_->effects, stack, which, packs::kAnySlot,
                          [&](const packs::EnchantmentDoes& does, i32 level) {
                              of_level(asked, purse, does, level);
                              packs::modify(does, which, level, asked.ctx, draws, value);
                          });
    return value;
}

float Game::Enchants::of_entity(Game& g, Does which, const ItemStack& stack, u32 who, float value) {
    if (LIKELY(!stack.enchanted()) || who == kNone) return value;
    Purse purse(g, payer(g, who));
    Tables::Asked asked(g, Tables::kTheGame, &purse.work);
    Contexts::about(g, asked, who);  // entityContext
    const packs::Draws draws = g.provider_draws();
    packs::each_that_does(*g.library_->effects, stack, which, packs::kAnySlot,
                          [&](const packs::EnchantmentDoes& does, i32 level) {
                              of_level(asked, purse, does, level);
                              packs::modify(does, which, level, asked.ctx, draws, value);
                          });
    return value;
}

float Game::Enchants::plain(Game& g, Does which, const ItemStack& stack, u32 whose, float value) {
    if (LIKELY(!stack.enchanted())) return value;
    Purse purse(g, whose);
    const packs::Draws draws = g.provider_draws();
    packs::each_that_does(*g.library_->effects, stack, which, packs::kAnySlot,
                          [&](const packs::EnchantmentDoes& does, i32 level) {
                              for (const auto& v : does.values_of(which))
                                  value = v.effect.process(level, draws, value, purse.of(does));
                          });
    return value;
}

i32 Game::Enchants::crossbow_charge_ticks(Game& g, const ItemStack& crossbow, u32 user) {
    if (LIKELY(!g.beside(combat::kDoesCrossbowChargeTime))) return item::crossbow_charge_ticks(crossbow);
    // "Mth.floor(EnchantmentHelper.modifyCrossbowChargingTime(crossbow, user, 1.25f) * 20.0f)"
    const float seconds = java_most(0.0f, plain(g, combat::kDoesCrossbowChargeTime, crossbow, user, 1.25f));
    return floor_int(static_cast<double>(seconds * 20.0f));
}

namespace {

// EnchantmentHelper.getHighestLevel: "found.getValue() == null || found.getValue().getSecond() < level", of the enchantments that
// have the component; then "list.get(Math.min(level, list.size()) - 1)". Null: none has it, or has nothing in it.
template <class T>
const T* highest(const packs::EnchantmentEffects& all, const ItemStack& stack, packs::Does which,
                 std::vector<T> packs::EnchantmentDoes::* list) {
    const std::vector<T>* its = nullptr;
    i32 best = 0;
    packs::each_that_does(all, stack, which, packs::kAnySlot, [&](const packs::EnchantmentDoes& does, i32 level) {
        if (!its || best < level) its = &(does.*list), best = level;
    });
    return its && !its->empty() && best > 0 ? &(*its)[std::min<usize>(static_cast<usize>(best), its->size()) - 1] : nullptr;
}

}  // namespace

item::ChargingSounds Game::Enchants::charging_sounds(const Game& g, const ItemStack& crossbow) {
    if (LIKELY(!g.beside(combat::kDoesCrossbowChargingSounds))) return item::crossbow_charging_sounds(crossbow);
    const packs::ChargingSounds* const its =
        highest(*g.library_->effects, crossbow, combat::kDoesCrossbowChargingSounds, &packs::EnchantmentDoes::charging);
    return its ? item::ChargingSounds{its->start, its->mid, its->end} : item::crossbow_charging_sounds(ItemStack{});
}
u32 Game::Enchants::trident_sound(const Game& g, const ItemStack& trident) {
    if (LIKELY(!g.beside(combat::kDoesTridentSound))) return item::trident_sound(trident);
    const u16* const its = highest(*g.library_->effects, trident, combat::kDoesTridentSound, &packs::EnchantmentDoes::trident);
    return its ? *its : item::trident_sound(ItemStack{});
}

i32 Game::Enchants::fishing_lure_ticks(Game& g, const ItemStack& rod, u32 fisher) {
    if (LIKELY(!g.beside(combat::kDoesFishingTimeReduction))) return item::fishing_lure_ticks(rod);
    return value_whole(java_most(0.0f, of_entity(g, combat::kDoesFishingTimeReduction, rod, fisher, 0.0f)) * 20.0f);
}
i32 Game::Enchants::fishing_luck(Game& g, const ItemStack& rod, u32 fisher) {
    if (LIKELY(!g.beside(combat::kDoesFishingLuckBonus))) return item::fishing_luck(rod);
    return std::max(0, value_whole(of_entity(g, combat::kDoesFishingLuckBonus, rod, fisher, 0.0f)));
}

// EnchantmentAttributeEffect.idForSlot: "this.id.withSuffix("/" + slot.getSerializedName())"
static std::string id_for_slot(const std::string& id, u32 slot) { return id + "/" + std::string(gen::mining::kSlotNames[slot]); }

void Game::Enchants::modifiers(const Game& g, const ItemStack& stack, u32 slot, std::vector<item::Given>& out) {
    if (LIKELY(!g.beside(combat::kDoesAttributes))) return item::enchantment_modifiers(stack, slot, out);
    packs::each_that_does(*g.library_->effects, stack, combat::kDoesAttributes, slot,
                          [&](const packs::EnchantmentDoes& does, i32 level) {
                              for (const packs::GivenAttribute& a : does.attributes)
                                  out.push_back({static_cast<decltype(item::Given::attribute)>(a.attribute),
                                                 id_for_slot(a.id, slot), static_cast<double>(a.amount.at(level)), a.operation});
                          });
}

// ---------------------------------------------------------------------------- effects

namespace {

// (A place that an offset leads out of the world is none: nothing is done there.)
bool within(const double (&at)[3]) {
    return std::fabs(at[0]) < 3.0e7 && std::fabs(at[2]) < 3.0e7 && std::fabs(at[1]) < 2.0e7;  // Level.isInSpawnableBounds
}
BlockPos containing(const double (&at)[3]) { return {floor_int(at[0]), floor_int(at[1]), floor_int(at[2])}; }
BlockPos moved(BlockPos p, const i32 (&by)[3]) { return {java_add(p.x, by[0]), java_add(p.y, by[1]), java_add(p.z, by[2])}; }

}  // namespace

// How many are told of what is heard this far.
u32 Game::Enchants::near(const Game& g, const double (&at)[3], double range) {
    u32 n = 0;
    for (u32 pi = 0; pi < g.players_.size(); ++pi) {
        const double x = g.ents_.x[pi] - at[0], y = g.ents_.y[pi] - at[1], z = g.ents_.z[pi] - at[2];
        n += x * x + y * y + z * z < range * range;
    }
    return n;
}

void Game::Enchants::apply(Doing& d, const EntityEffect& e, bool begins) {
    using E = EntityEffect;
    Game& g = d.g;
    if (!d.work().pay()) return;
    switch (e.kind) {
        case E::kAllOf:
            for (const EntityEffect& t : e.terms) apply(d, t, begins);
            return;
        case E::kApplyMobEffect: {
            const u32 row = d.row();
            if (row == kNone || !d.whole() || !g.living(row) || e.set.members.empty() || !d.may(kGiven)) return;
            const u16 effect = e.set.members[g.random_int(static_cast<u32>(e.set.members.size()))];
            const i32 ticks = java_round(d.between(e, 0) * 20.0f);
            const i32 amplifier = std::max(0, java_round(d.between(e, 2)));
            // "new MobEffectInstance(effect, duration, amplifier)": "Math.clamp(amplifier, 0, 255)"
            g.add_effect(row, {ticks, static_cast<u8>(effect), static_cast<u8>(std::min(amplifier, 255))});
            return;
        }
        case E::kAttribute: {
            const u32 row = d.row();
            if (begins && row != kNone && g.living(row) && d.may(kWorn)) attribute(g, row, e, d.level, d.item.slot, true);
            return;
        }
        case E::kChangeItemDamage: {
            // "if (itemStack.has(MAX_DAMAGE) && itemStack.has(DAMAGE)) itemStack.hurtAndBreak((int) amount, level, player,
            // onBreak)"
            if (!d.may(kWorn)) return;
            const i32 amount = value_whole(d.value(e, 0));
            const u32 owner = d.owner();
            if (d.item.at < equip::kCount) {
                if (owner != kNone) g.wear(owner, d.item.at, amount);
            } else if (d.item.at == kSpun) {
                if (owner < g.players_.size()) g.wear_weapon_item(owner, amount);
            } else if (const u32 shot = d.item.at != kNowhere && d.item.shot ? g.ents_.resolve(d.item.shot) : kNone;
                       shot != kNone) {
                const u32 slot = g.ents_.slot[shot];
                if (!g.is_shot(slot) || (d.player() != kNone && g.players_[d.player()].instabuild())) return;
                ItemStack stack = d.item.at == kShotItem ? g.ents_.item[shot] : g.shots_[slot].weapon;
                if (stack.empty()) return;
                const u32 was = stack.item();
                g.wear_stack(stack, amount, owner);
                const bool broke = stack.empty();
                if (d.item.at == kShotWeapon)
                    g.shots_[slot].weapon = std::move(stack);
                else if (!broke)
                    g.ents_.item[shot] = std::move(stack);
                if (!broke) return;
                if (owner != kNone && d.item.slot < equip::kCount) g.item_broke(owner, d.item.slot, was);
                // (ThrownTrident: "item -> this.kill(level)" where nobody threw it. Of one that somebody threw nothing is left to
                // fly on either, and vanilla's does, as no item.)
                if (d.item.at == kShotItem) g.remove_shot(slot);
            }
            return;
        }
        case E::kDamageEntity: {
            const u32 row = d.row();
            if (row == kNone || !d.may(kHurt)) return;
            const float damage = d.between(e, 0);
            DamageSource source;  // new DamageSource(damageType, item.owner())
            source.type = e.damage_type;
            if (const u32 owner = d.owner(); owner != kNone) source.cause = source.direct = g.ents_.slot[owner];
            g.hurt_part(row, d.part, source, damage != damage ? std::numeric_limits<float>::max() : damage);
            return;
        }
        case E::kExplode: return explode(d, *e.explosion);
        case E::kIgnite: {
            const u32 row = d.row();
            if (row != kNone && d.whole() && d.may(kGiven)) g.ignite(row, d.value(e, 0));
            return;
        }
        case E::kApplyImpulse: {
            const u32 row = d.row();
            if (row != kNone && d.whole() && d.may(kPushed)) g.throw_as_it_looks(row, e.direction, e.scale, d.value(e, 0));
            return;
        }
        case E::kApplyExhaustion: {
            const u32 row = d.row();
            const float amount = d.value(e, 0);
            if (row < g.players_.size() && amount == amount) g.cause_exhaustion(row, amount);
            return;
        }
        case E::kPlaySound: {
            const u32 row = d.row();
            if ((row != kNone && d.whole() && g.silent(row)) || e.sounds.empty() || !d.may(kHeard)) return;
            const usize at = static_cast<usize>(std::clamp<i64>(i64{d.level} - 1, 0, static_cast<i64>(e.sounds.size()) - 1));
            const packs::Draws draws = g.provider_draws();
            const float volume = e.volume.sample(draws), pitch = e.pitch.sample(draws);
            const u32 source = row != kNone && d.whole() ? g.sound_source(row) : u32{cb::Sound::kSourceNeutral};
            d.owe(kTold * i64{near(g, d.at, proto::sound_range(e.sounds[at], volume))});
            g.play_sound(e.sounds[at], source, d.at[0], d.at[1], d.at[2], volume, pitch);
            return;
        }
        case E::kReplaceBlock: return replace(d, e, false);
        case E::kReplaceDisk: return replace(d, e, true);
        case E::kRunFunction: return owe(d, e.function);
        case E::kSetBlockProperties: return set_properties(d, e);
        case E::kSpawnParticles: return particles(d, *e.particles);
        case E::kSummonEntity: return summon(d, e);
    }
}

void Game::Enchants::explode(Doing& d, const packs::Explosion& e) {
    Game& g = d.g;
    double at[3];
    for (u32 a = 0; a < 3; ++a) at[a] = d.at[a] + e.offset[a];  // "position.add(this.offset)"
    const float said = java_most(0.0f, e.radius.at(d.level));   // "Math.max(this.radius.calculate(level), 0.0f)"
    const float radius = said != said ? 0.0f : std::min(said, kStrongestBlast);
    if (!within(at) || !d.may(kBlast)) return;
    const u32 row = d.row();
    // getDamageSource: null, where it hurts nobody. (Then it is a blast's own, of whoever it is attributed to: a fireball that it
    // throws back is theirs.)
    DamageSource source;
    const bool hurts = e.damage_type != packs::Numbers::kNone;
    if (hurts) {
        source.type = e.damage_type;
        if (e.attribute_to_user) {
            if (row != kNone) source.cause = source.direct = g.ents_.slot[row];
        } else {
            source.has_position = true;
            std::copy_n(at, 3, source.pos);
        }
    }
    std::vector<cb::ExplosionParticle> rises;
    for (const packs::Explosion::Cloud& c : e.clouds) rises.push_back({0, c.scaling, c.speed, c.weight, c.particle});
    using X = packs::Explosion;
    Blast blast{thrust(e.knockback.empty() ? 1.0f : e.knockback.front().at(d.level)), hurts, e.blocks != X::kTrigger, true, false,
                // (By its options, below; without any, and without a sound, it has none in its packet: Optional.empty().)
                e.small_particle.empty() ? kNone : 0, e.large_particle.empty() ? kNone : 0,
                e.sound == combat::kNoSound ? kNone : e.sound};
    blast.of_a_pack = true;
    blast.immune = e.has_immune ? &e.immune.bits : nullptr;
    if (hurts) blast.hurts_as = &source;
    blast.by_source = !hurts && e.attribute_to_user;
    blast.small_made = e.small_particle, blast.large_made = e.large_particle, blast.rises = rises;
    blast.fire = e.create_fire;
    // Level.ExplosionInteraction. ("this.blockInteraction != NONE": explodesBlocks, without which no ray takes a block along.)
    blast.keeps_blocks = blast.spares_blocks = e.blocks == X::kNone;
    blast.interaction = e.blocks == X::kBlock ? Blast::kBlock : e.blocks == X::kMob ? Blast::kMob : Blast::kTnt;
    Blast::Walked walked;
    blast.walked = &walked;
    g.explode(at[0], at[1], at[2], radius, e.attribute_to_user && row != kNone ? g.ents_.slot[row] : kNone, &blast);
    const i64 bytes = static_cast<i64>(walked.bytes);
    // (Its fire is laid on a third of what it reached. Whom it throws is told in a packet of their own.)
    d.owe(static_cast<i64>(walked.points) * kPoint + walked.reached * (e.create_fire ? kSet / 3 : kPoint) +
          walked.broken * kBroken + static_cast<i64>(walked.asked) / kAskedAUnit + static_cast<i64>(walked.sight) / kSightAUnit +
          bytes / kBytesPacked + walked.told * (kTold + bytes / kBytesPacked));
}

// ReplaceBlock.apply, ReplaceDisk.apply (of a mob nothing, while mobs may not grief): a block, or all that are nearer to the
// place than `radius`, sideways, in the layers from `height - 1` up to its own -
// "BlockPos.betweenClosed(centerBlock.offset(-dist, 0, -dist), centerBlock.offset(dist, Math.min(height - 1, 0), dist))", x
// first, then y, then z -, where the predicate says so, each asked and set by itself.
void Game::Enchants::replace(Doing& d, const EntityEffect& e, bool disk) {
    Game& g = d.g;
    if (!within(d.at)) return;
    // "if (entity instanceof Mob && !serverLevel.getGameRules().get(GameRules.MOB_GRIEFING)) return"
    if (const u32 row = d.row(); disk && row != kNone && g.spared_by_rule(row)) return;
    const packs::Replaces& r = *e.replaces;
    const BlockPos centre = moved(containing(d.at), e.offset);
    Here level(g);
    const packs::Draws draws = g.provider_draws();
    const auto one = [&](BlockPos pos) {
        // (What is asked of the blocks is paid as all else. Where vanilla ends in an exception nothing is put there.)
        level.left = d.work().left, level.over = false, draws.threw = false;
        const bool is = r.predicate.empty() || r.predicate.front().test(level, pos);
        const i32 state = is ? r.state.optional_state(level, draws, pos) : -1;  // getState: where it has none, what stands there
        const bool asked = d.work().pay(d.work().left - std::max<i64>(level.left, 0)) && !level.over && !draws.threw;
        if (!is || state < 0 || !asked) return;
        if (static_cast<BlockState>(state) == g.world_.block(pos.x, pos.y, pos.z) || !d.may(kSet)) return;
        if (g.set_block(pos, static_cast<BlockState>(state)) && e.event >= 0)
            g.game_event(static_cast<u32>(e.event), pos, d.row());
    };
    if (!disk) return one(centre);
    const i32 wide = value_whole(r.radius.at(d.level)), high = value_whole(r.height.at(d.level));
    const i32 dist = std::min(std::abs(std::max(wide, -kWidestDisk)), kWidestDisk);
    const double nearer = static_cast<double>(dist) * static_cast<double>(dist);
    const i32 lowest = std::max(java_add(centre.y, std::min(java_sub(high, 1), 0)), g.world_.min_y());
    const i32 highest = std::min(centre.y, g.world_.max_y());
    for (i32 dz = -dist; dz <= dist; ++dz) {
        // "pos.distToCenterSqr(x, (double) pos.getY() + 0.5, z)": which of a row are near enough is the same in each layer, and
        // they stand side by side. (An offset may lead the disk away from what it is measured from, and none is.)
        if (!d.work().pay(1 + dist / 16)) return;
        const double oz = static_cast<double>(java_add(centre.z, dz)) + 0.5 - d.at[2];
        i32 from = dist + 1, to = -dist - 1;
        for (i32 dx = -dist; dx <= dist; ++dx) {
            const double ox = static_cast<double>(java_add(centre.x, dx)) + 0.5 - d.at[0];
            if (ox * ox + oz * oz < nearer) from = std::min(from, dx), to = dx;
        }
        if (from > to) continue;
        for (i32 y = lowest; y <= highest; ++y) {
            for (i32 dx = from; dx <= to; ++dx) {
                if (!d.work().pay()) return;
                one({java_add(centre.x, dx), y, java_add(centre.z, dz)});
            }
        }
    }
}

// SetBlockProperties.apply: those of the properties that the block has, set to the values that they may have.
void Game::Enchants::set_properties(Doing& d, const EntityEffect& e) {
    Game& g = d.g;
    if (!within(d.at)) return;
    const BlockPos pos = moved(containing(d.at), e.offset);
    const BlockState was = g.world_.block(pos.x, pos.y, pos.z);
    const u32 block = world::block_of(was), first = world::block_info(block).first_state;
    BlockState state = was;
    if (!d.work().pay(static_cast<i64>(e.properties.size()))) return;
    for (const auto& [name, value] : e.properties) {
        for (u32 i = 0, count = world::block_property_count(block); i < count; ++i) {
            const world::BlockProperty p = world::block_property(block, i);
            if (p.name != name) continue;
            if (const auto it = std::find(p.values.begin(), p.values.end(), value); it != p.values.end()) {
                const i32 now = static_cast<i32>((state - first) / p.stride % p.values.size());
                state =
                    static_cast<BlockState>(state + (static_cast<i32>(it - p.values.begin()) - now) * static_cast<i32>(p.stride));
            }
            break;
        }
    }
    if (state == was || !d.may(kSet)) return;
    if (g.set_block(pos, state) && e.event >= 0) g.game_event(static_cast<u32>(e.event), pos, d.row());
}

// SpawnParticlesEffect.apply: "sendParticles(particle, x, y, z, 0, xv, yv, zv, speed)" - one, that flies so. Its draws in the
// order in which its arguments are worked out.
void Game::Enchants::particles(Doing& d, const packs::Particles& p) {
    Game& g = d.g;
    const u32 row = d.row();
    if (row == kNone || !d.may(kShown)) return;
    const PoseSize size = g.size_of(row);
    const std::array<double, 3> movement = g.known_movement(row);
    const packs::Draws draws = g.provider_draws();
    // PositionSource.getCoordinate(position, center, boundingBoxSpan, random)
    const auto coordinate = [&](const packs::Particles::Place& of, double at, double middle, float span) {
        const double base = of.in_box ? middle + (g.random_double() - 0.5) * static_cast<double>(span * of.scale) : at;
        return base + static_cast<double>(of.offset);
    };
    // VelocitySource.getVelocity(movement, random)
    const auto velocity = [&](const packs::Particles::Speed& of, double moves) {
        return moves * static_cast<double>(of.movement_scale) + static_cast<double>(of.base.sample(draws));
    };
    const double x = coordinate(p.across, d.at[0], d.at[0], size.width);
    const double y = coordinate(p.up, d.at[1], d.at[1] + static_cast<double>(size.height / 2.0f), size.height);
    const double z = coordinate(p.across, d.at[2], d.at[2], size.width);
    const float vx = static_cast<float>(velocity(p.along, movement[0])), vy = static_cast<float>(velocity(p.rising, movement[1])),
                vz = static_cast<float>(velocity(p.along, movement[2]));
    const float speed = p.speed.sample(draws);
    cb::LevelParticles shown{0, false, false, x, y, z, vx, vy, vz, speed, speed, speed, 0};
    shown.made = p.particle;
    const i64 bytes = static_cast<i64>(p.particle.size()) + 64;
    d.owe(bytes / kBytesPacked + i64{g.send_particles(shown)} * (kTold + bytes / kBytesAUnit));
}

// SummonEntityEffect.apply. EntityType.spawn has it at the foot of the block, and "spawned.snapTo(position)" puts it where the
// effect is, before anybody has seen it: here it is there at once.
void Game::Enchants::summon(Doing& d, const EntityEffect& e) {
    Game& g = d.g;
    if (!within(d.at) || e.set.members.empty()) return;
    const u32 type = e.set.members[g.random_int(static_cast<u32>(e.set.members.size()))];
    if (!d.may(kSummoned) || !world::summonable(type) || !g.can_spawn(type)) return;
    // (The team is asked ahead of it: making one moves the rows.)
    const u32 row = d.row();
    const std::string team = e.join_team && row != kNone && g.team_of(row) != 0 ? std::string(g.team_name(g.team_of(row))) : "";
    u32 made = kNone;  // its row
    if (type == gen::entity_type::kLightningBolt) {
        made = g.strike_lightning(d.at[0], d.at[1], d.at[2], d.player());  // "lightningBolt.setCause(player)"
    } else {
        const u32 slot = g.spawn_type(type, containing(d.at), SpawnReason::kTriggered, d.at);
        made = slot == kNone ? kNone : g.ents_.by_slot(slot);
    }
    if (made != kNone && !team.empty()) Teams::join(g, made, team);
}

// EnchantmentAttributeEffect.onChangedBlock (addTransientAttributeModifiers), onDeactivated (removeAttributeModifiers).
void Game::Enchants::attribute(Game& g, u32 row, const EntityEffect& e, i32 level, u32 slot, bool comes) {
    if (slot >= equip::kCount) return;
    const u32 a = e.attribute;
    const std::string id = id_for_slot(e.id, slot);
    g.change_attribute(row, a, [&](entity::Attributes& at, u32 s) {
        if (!at.has(s, a)) return;
        at.remove_modifier(s, a, id);
        // (No entity has more of them than by its stacks: Game::change_worn_modifiers.)
        if (comes && at.weight(s) + id.size() + 24 <= kMaxModifierBytes)
            at.add_modifier(s, a, entity::make_modifier(id, static_cast<double>(e.values.front().at(level)), e.operation), false);
    });
}

// EnchantmentLocationBasedEffect.onDeactivated: nothing, of all but an attribute.
void Game::Enchants::ended(Game& g, u32 row, const EntityEffect& e, i32 level, u32 slot) {
    for (const EntityEffect& t : e.terms) ended(g, row, t, level, slot);
    if (e.kind == EntityEffect::kAttribute && g.living(row)) attribute(g, row, e, level, slot, false);
}

// ...of one that was at work.
void Game::Enchants::end(Game& g, u32 row, const Working& a, i32 level) {
    const packs::EnchantmentDoes* const does = g.library_->effects->of(a.enchantment);
    if (!does) return;
    const auto& list = does->effects_of(combat::kDoesLocationChanged);
    a.each([&](u16 effect) {
        if (effect < list.size()) ended(g, row, list[effect].effect, level, a.slot);
    });
}

bool Game::Enchants::Kept::is(const Working& at, u16 effect) {
    const Working* const its = of(at);
    return its && effect / 64u < its->bits.size() && (its->bits[effect / 64u] >> (effect % 64) & 1);
}
void Game::Enchants::Kept::set(const Working& at, u16 effect, bool on) {
    Working* its = of(at);
    if (!its) {
        if (!on) return;
        last = all.size();
        its = &all.emplace_back(at);
    }
    if (effect / 64u >= its->bits.size()) its->bits.resize(effect / 64u + 1);
    its->bits[effect / 64u] &= ~(1ull << (effect % 64));
    its->bits[effect / 64u] |= u64{on} << (effect % 64);
}
// (An enchantment's effects are asked one behind another: it is nearly always the last that was.)
Game::Enchants::Working* Game::Enchants::Kept::of(const Working& at) {
    const auto same = [&](const Working& w) { return w.slot == at.slot && w.enchantment == at.enchantment; };
    if (last < all.size() && same(all[last])) return &all[last];
    const auto its = std::ranges::find_if(all, same);
    if (its == all.end()) return nullptr;
    last = static_cast<usize>(its - all.begin());
    return &*its;
}

// ---------------------------------------------------------------------------- functions

// RunFunction.apply: "functions.execute(function.get(), source)", with a gamemaster's rights and nobody told, as the entity,
// where the effect is and as the entity looks. In vanilla that is done here and now; what a function does may be anything, so it
// is done where a command may be - behind the packet, the entities' ticks, the command that this is a part of - in the order in
// which they were owed, among what advancements give.
void Game::Enchants::owe(Doing& d, u32 function) {
    Game& g = d.g;
    Enchants& its = *g.enchants_;
    if (its.functions[function] == kNone) {
        if (g.tick_ms_ < its.missing_ms) return;
        its.missing_ms = g.tick_ms_ + 60'000;
        LOG_WARN("Enchantment run_function effect failed for non-existent function %s",
                 g.library_->effects->functions[function].c_str());
        return;
    }
    const u32 whose = d.purse.whose() ? g.ents_.resolve(d.purse.whose()) : kNone;
    if (!d.may(kOwed) || its.commands <= 0 || its.share_of(g, whose).commands <= 0) return too_much(g);
    if (its.calls.size() >= kMostCalls) return too_much(g);
    const u32 row = d.row();
    its.calls.push_back({function,
                         d.who,
                         d.purse.whose(),
                         {d.at[0], d.at[1], d.at[2]},
                         row == kNone ? 0.0f : g.ents_.yaw[row],
                         row == kNone ? 0.0f : g.ents_.pitch[row]});
    g.rewards_owed_.push_back({d.who, 0, true, static_cast<u32>(its.calls.size()) - 1});
}

void Game::Enchants::run_call(Game& g, u32 call) {
    Enchants& its = *g.enchants_;
    const Call owed = its.calls[call];
    const u32 function = its.functions[owed.function], row = g.ents_.resolve(owed.who);
    if (function == kNone) return;
    its.count(g);  // (those that are left over from the last loop are of this one's)
    const auto whose = [&] { return owed.whose ? g.ents_.resolve(owed.whose) : kNone; };
    if (its.commands <= 0 || its.share_of(g, whose()).commands <= 0) return too_much(g);
    cmd::Source source;
    source.level = cmd::kGamemasters, source.silent = true, source.dimension = static_cast<u8>(g.dimension_);
    if (row != kNone) {
        if (row < g.players_.size()) source.is_player = true;
        source.entity = owed.who, source.uuid = g.ents_.uuid[row];
    }  // (whom the hit was the end of: a function that is nobody's, where that stood)
    source.x = owed.at[0], source.y = owed.at[1], source.z = owed.at[2];
    source.yaw = owed.yaw, source.pitch = owed.pitch;
    const u64 before = g.run_->commands;
    g.run_functions(std::span<const u32>(&function, 1), source);
    const i64 ran = static_cast<i64>(g.run_->commands - before);
    its.commands -= 1 + ran;
    if (!owed.whose || whose() != kNone) its.share_of(g, whose()).commands -= 1 + ran;
    g.rewards_left_ -= ran;
}

// ---------------------------------------------------------------------------- when

void Game::Enchants::after_hit(Game& g, entity::Handle victim, u32 part, const DamageSource& source, const ItemStack* weapon,
                               u32 at) {
    const auto all = g.library_->effects;
    const auto handle = [&](u32 slot) -> entity::Handle {
        const u32 row = slot == entity::kNoEntity ? kNone : g.ents_.by_slot(slot);
        return row == kNone ? 0 : g.ents_.handle(row);
    };
    const entity::Handle cause = handle(source.cause), direct = handle(source.direct);
    // (What an effect does may move whatever holds the weapon, or leave nothing of it: from here on it is this one. An attacker
    // who dies of the answer hits with it all the same.)
    const ItemStack stack = weapon && weapon->enchanted() ? *weapon : ItemStack();
    // Where somebody is: as it stands there, or as it was a moment ago. False: nobody knows.
    const auto place = [&](entity::Handle who, u32 of_part, double (&out)[3]) {
        const Gone& gone = g.enchants_->gone;
        if (const u32 row = who ? g.ents_.resolve(who) : kNone; row != kNone) {
            out[0] = g.ents_.x[row], out[1] = g.ents_.y[row], out[2] = g.ents_.z[row];
            if (UNLIKELY(of_part != kNone)) {
                const world::Aabb box = g.dragon_part_box(row, of_part);
                out[0] = (box.min[0] + box.max[0]) / 2.0, out[1] = box.min[1], out[2] = (box.min[2] + box.max[2]) / 2.0;
            }
            return true;
        }
        if (!who || gone.who != who) return false;
        std::copy_n(gone.at, 3, out);
        return true;
    };
    // Enchantment.doPostAttack, of every effect of these that is for whoever has the stack.
    const auto run = [&](const ItemStack& its, u32 slot, packs::Target whose, const InUse& in_use) {
        Purse purse(g, in_use.owner ? g.ents_.resolve(in_use.owner) : kNone);
        for (const auto& [does, level, number] : found_on(all, its, combat::kDoesPostAttack, slot).all) {
            for (const packs::ConditionalEffect& e : does->effects_of(combat::kDoesPostAttack)) {
                if (!purse.of(*does).pay(kAsked)) break;
                if (e.enchanted != whose) continue;
                double stood[3];
                if (!place(victim, part, stood)) return;
                {
                    Tables::Asked asked(g, Tables::kTheGame, &purse.work);
                    if (const u32 row = g.ents_.resolve(victim); row != kNone)
                        asked.who(LootTarget::kThis, row);
                    else
                        asked.gone_one(LootTarget::kThis, g.enchants_->gone.type);
                    asked.origin(stood);
                    Contexts::damage(g, asked, source);
                    of_level(asked, purse, does, level);
                    if (!e.needs.hold(asked.ctx)) continue;
                }
                const bool on_victim = e.affected == packs::Target::kVictim;
                const entity::Handle whom = on_victim ? victim : e.affected == packs::Target::kAttacker ? cause : direct;
                Doing d{g, purse, *does, level, in_use, whom, on_victim ? part : kNone, {0, 0, 0}};
                if (place(whom, d.part, d.at)) apply(d, e.effect, true);
            }
        }
    };
    // runIterationOnEquipment(livingVictim, ...)
    if (part == kNone) {
        for (u32 slot = 0; slot < equip::kCount; ++slot) {
            const u32 row = g.ents_.resolve(victim);
            if (row == kNone || !g.living(row)) break;
            if (LIKELY(!g.equipment(row, slot).enchanted())) continue;
            const ItemStack piece = g.equipment(row, slot);  // (copied: the effect may wear the stack it is read from)
            run(piece, slot, packs::Target::kVictim, {victim, slot, slot, 0});
        }
    }
    if (LIKELY(stack.empty())) return;
    const u32 attacker = cause ? g.ents_.resolve(cause) : kNone;
    const entity::Handle shot = at == kShotWeapon || at == kShotItem ? direct : 0;
    if (attacker != kNone && g.living(attacker))
        run(stack, equip::kMainhand, packs::Target::kAttacker, {cause, equip::kMainhand, at, shot});
    else if (at == kShotItem)  // "attackerlessOnBreak != null": a trident that nobody has thrown
        run(stack, packs::kAnySlot, packs::Target::kAttacker, {0, kNowhere, at, shot});
}

void Game::Enchants::after_stab(Game& g, u32 user) {
    const ItemStack weapon = g.weapon_of(user);  // "user.getWeaponItem()"
    if (LIKELY(weapon.empty() || !weapon.enchanted())) return;
    const entity::Handle self = g.ents_.handle(user);
    const bool spun = user < g.players_.size() && g.spinning(user);
    const InUse in_use{self, equip::kMainhand, spun ? kSpun : equip::kMainhand, 0};
    Purse purse(g, user);
    for (const auto& [does, level, number] :
         found_on(g.library_->effects, weapon, combat::kDoesPostPiercingAttack, equip::kMainhand).all) {
        for (const packs::ConditionalEffect& e : does->effects_of(combat::kDoesPostPiercingAttack)) {
            if (!purse.of(*does).pay(kAsked)) break;
            const u32 row = g.ents_.resolve(self);
            if (row == kNone) return;
            Doing d{g, purse, *does, level, in_use, self, kNone, {g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]}};
            {
                Tables::Asked asked(g, Tables::kTheGame, &purse.work);
                Contexts::about(g, asked, row);
                of_level(asked, purse, does, level);
                if (!e.needs.hold(asked.ctx)) continue;
            }
            apply(d, e.effect, true);
        }
    }
}

void Game::Enchants::spawned(Game& g, u32 shot, const ItemStack& of, u32 at) {
    if (LIKELY(of.empty() || !of.enchanted())) return;
    const ItemStack stack = of;
    const u32 first = g.ents_.by_slot(shot), owner = g.shot_owner(shot);
    const entity::Handle self = g.ents_.handle(first);
    const InUse in_use{owner != kNone && g.living(owner) ? g.ents_.handle(owner) : 0, kNowhere, at, self};
    Purse purse(g, owner);
    for (const auto& [does, level, number] :
         found_on(g.library_->effects, stack, combat::kDoesProjectileSpawned, packs::kAnySlot).all) {
        for (const packs::ConditionalEffect& e : does->effects_of(combat::kDoesProjectileSpawned)) {
            if (!purse.of(*does).pay(kAsked)) break;
            const u32 row = g.ents_.resolve(self);
            if (row == kNone) return;
            Doing d{g, purse, *does, level, in_use, self, kNone, {g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]}};
            {
                Tables::Asked asked(g, Tables::kTheGame, &purse.work);
                Contexts::about(g, asked, row);
                of_level(asked, purse, does, level);
                if (!e.needs.hold(asked.ctx)) continue;
            }
            apply(d, e.effect, true);
        }
    }
}

void Game::Enchants::hit_block(Game& g, const ItemStack& weapon, u32 at, u32 entity, u32 owner, const double (&place)[3],
                               BlockState state) {
    if (LIKELY(weapon.empty() || !weapon.enchanted())) return;
    const ItemStack stack = weapon;
    const entity::Handle self = g.ents_.handle(entity);
    const bool held = at < equip::kCount;
    const InUse in_use{owner != kNone && g.living(owner) ? g.ents_.handle(owner) : 0, held ? at : kNowhere, at, held ? 0 : self};
    Purse purse(g, owner);
    for (const auto& [does, level, number] : found_on(g.library_->effects, stack, combat::kDoesHitBlock, packs::kAnySlot).all) {
        for (const packs::ConditionalEffect& e : does->effects_of(combat::kDoesHitBlock)) {
            if (!purse.of(*does).pay(kAsked)) break;
            const u32 row = g.ents_.resolve(self);
            if (row == kNone) return;
            {
                Tables::Asked asked(g, Tables::kTheGame, &purse.work);  // blockHitContext
                asked.who(LootTarget::kThis, row);
                asked.origin(place);
                asked.ctx.has_state = true, asked.ctx.state = state;
                of_level(asked, purse, does, level);
                if (!e.needs.hold(asked.ctx)) continue;
            }
            Doing d{g, purse, *does, level, in_use, self, kNone, {place[0], place[1], place[2]}};
            apply(d, e.effect, true);
        }
    }
}

// ---------------------------------------------------------------------------- where its wearer goes

namespace {
constexpr u32 kAllSlots = (1u << equip::kCount) - 1;
}

// LivingEntity.collectEquipmentChanges, of what changes with the stacks: "stopLocationBasedEffects(previous, slot, attributes)"
// of each that is another - and what is put on is run by whoever's tick it is, as of the boots (Game::boots_changed says why).
void Game::Enchants::worn_changed(Game& g, u32 row, const ItemStack* before, const ItemStack* now) {
    static const ItemStack kNothing;
    const u32 slot = g.ents_.slot[row];
    if (slot >= g.movers_.size()) return;
    Enchants& its = *g.enchants_;
    u32 fresh = 0;
    bool places = false, always = false;
    for (u32 s = 0; s < equip::kCount; ++s) {
        const ItemStack &was = before ? before[s] : kNothing, &is = now[s];
        const bool goes_places = item::enchantments_do(is, combat::kDoesLocationChanged);
        places |= goes_places, always |= item::enchantments_do(is, combat::kDoesTick);
        if (item::matches(was, is)) continue;
        const bool known = slot < its.at_work.size() && its.at_work[slot].who == g.ents_.handle(row);
        // handleEquipmentChanges: "lastEquipmentItems.put(slot, newItem.copy())" - as worn as what it did as it was put on has
        // left it, which is so no other stack.
        if (known && UNLIKELY(!its.at_work[slot].as_left.empty())) {
            const auto left = std::ranges::find(its.at_work[slot].as_left, static_cast<u8>(s), &std::pair<u8, ItemStack>::first);
            if (left != its.at_work[slot].as_left.end()) {
                const bool that = item::matches(left->second, is);
                its.at_work[slot].as_left.erase(left);
                if (that) continue;
            }
        }
        if (goes_places && !item::broken(is)) fresh |= 1u << s;
        if (!known) continue;
        // Enchantment.stopLocationBasedEffects, of each that the old stack has: with its level there.
        std::vector<Working>& all = its.at_work[slot].all;
        for (usize i = 0; i < all.size();) {
            if (all[i].slot != s) {
                ++i;
                continue;
            }
            const Working a = std::move(all[i]);
            all.erase(all.begin() + static_cast<std::ptrdiff_t>(i));
            end(g, row, a, static_cast<i32>(was.enchantment_level(a.enchantment)));
        }
    }
    Mover& mv = g.movers_[slot];
    if (!places && !always) {
        mv.boots = mv.quick = 0;
        return;
    }
    mv.boots = static_cast<u8>((mv.boots & Mover::kBootsFresh) | Mover::kBootsWorn | (always ? Mover::kWalksAlways : 0));
    if (fresh) mv.boots |= Mover::kBootsFresh, mv.quick |= static_cast<u8>(fresh);
    g.wake(slot);
}

// "EnchantmentHelper.tickEffects(serverLevel, this)", and "if (!Objects.equal(this.lastPos, pos)) ...": as Game::tick_boots.
void Game::Enchants::tick(Game& g, u32 row) {
    const u32 slot = g.ents_.slot[row];
    const entity::Handle self = g.ents_.handle(row);
    if (g.movers_[slot].boots & Mover::kWalksAlways) {
        Purse purse(g, row);
        for (u32 s = 0; s < equip::kCount; ++s) {
            if (LIKELY(!g.equipment(row, s).enchanted())) continue;
            const ItemStack worn = g.equipment(row, s);
            const InUse in_use{self, s, s, 0};
            for (const auto& [does, level, number] : found_on(g.library_->effects, worn, combat::kDoesTick, s).all) {
                for (const packs::ConditionalEffect& e : does->effects_of(combat::kDoesTick)) {
                    if (!purse.of(*does).pay(kAsked)) break;
                    Doing d{g, purse, *does, level, in_use, self, kNone, {g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]}};
                    {
                        Tables::Asked asked(g, Tables::kTheGame, &purse.work);
                        Contexts::about(g, asked, row);
                        of_level(asked, purse, does, level);
                        if (!e.needs.hold(asked.ctx)) continue;
                    }
                    apply(d, e.effect, true);
                    if ((row = g.ents_.resolve(self)) == kNone) return;
                }
            }
        }
    }
    Mover& mv = g.movers_[slot];
    const BlockPos at{floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])};
    const bool moved = mv.boots_at[0] != at.x || mv.boots_at[1] != at.y || mv.boots_at[2] != at.z;
    if (moved && !g.dead_or_dying(row)) {
        mv.boots_at[0] = at.x, mv.boots_at[1] = at.y, mv.boots_at[2] = at.z;
        if (row < g.players_.size() && g.players_[row].spectator()) return;  // ServerPlayer.onChangedBlock
        return run(g, row);
    }
    if (LIKELY(!(mv.boots & Mover::kBootsFresh))) return;
    // What has been put on, or has worn. (Of a player: Game::show_equipment, where it is shown behind that.)
    const u32 fresh = mv.quick;
    ItemStack was[equip::kCount];
    for (u32 s = 0; s < equip::kCount; ++s)
        if (fresh >> s & 1) was[s] = g.equipment(row, s);
    run(g, row, fresh);
    if ((row = g.ents_.resolve(self)) == kNone || row < g.players_.size()) return;
    for (u32 s = 0; s < equip::kCount; ++s)
        if (const ItemStack& now = g.equipment(row, s); (fresh >> s & 1) && !now.empty() && !item::matches(was[s], now))
            g.enchants_->at_work[slot].as_left.emplace_back(static_cast<u8>(s), now);
}

// Enchantment.runLocationChangedEffects, of each enchantment of what is in these slots.
void Game::Enchants::run(Game& g, u32 row, u32 slots) {
    const u32 slot = g.ents_.slot[row];
    const entity::Handle self = g.ents_.handle(row);
    Enchants& its = *g.enchants_;
    {
        Mover& mv = g.movers_[slot];
        if (mv.boots & Mover::kBootsFresh) {  // (just put on, where its base tick has looked, or is about to)
            if (!(slots & ~u32{mv.quick} & kAllSlots)) {
                mv.boots_at[0] = floor_int(g.ents_.x[row]), mv.boots_at[1] = floor_int(g.ents_.y[row]);
                mv.boots_at[2] = floor_int(g.ents_.z[row]);
            }
            mv.boots &= static_cast<u8>(~Mover::kBootsFresh), mv.quick = 0;
        }
    }
    if (slot >= its.at_work.size()) its.at_work.resize(std::max<usize>(slot + 1, g.ents_.slot_count()));
    if (its.at_work[slot].who != self) its.at_work[slot] = {self, {}, {}, {}};
    Purse purse(g, row);
    for (u32 s = 0; s < equip::kCount; ++s) {
        if (!(slots >> s & 1) || LIKELY(!g.equipment(row, s).enchanted())) continue;
        const ItemStack worn = g.equipment(row, s);
        const InUse in_use{self, s, s, 0};
        for (const auto& [does, level, number] : found_on(g.library_->effects, worn, combat::kDoesLocationChanged, s).all) {
            for (const packs::ConditionalEffect& e : does->effects_of(combat::kDoesLocationChanged)) {
                if (!purse.of(*does).pay(kAsked)) break;
                const Working at{static_cast<u8>(s), number, {}};
                const bool was = its.at_work[slot].is(at, e.same_as);
                Doing d{g, purse, *does, level, in_use, self, kNone, {g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]}};
                bool holds = false;
                {
                    Tables::Asked asked(g, Tables::kTheGame, &purse.work);  // locationContext
                    Contexts::about(g, asked, row);
                    of_level(asked, purse, does, level), asked.ctx.enchantment_active = was ? 1 : 0;
                    holds = e.needs.hold(asked.ctx);
                }
                if (UNLIKELY(d.work().spent)) continue;  // (what is at work stays at work, for want of time to ask)
                if (holds) {
                    apply(d, e.effect, !was);
                    if ((row = g.ents_.resolve(self)) == kNone) return;
                    if (was) continue;
                    // (One that could not be done to its end has not begun: it does with the next step.)
                    if (LIKELY(!d.work().spent))
                        its.at_work[slot].set(at, e.same_as, true);
                    else
                        ended(g, row, e.effect, level, s);
                } else if (was) {
                    its.at_work[slot].set(at, e.same_as, false);
                    ended(g, row, e.effect, level, s);
                }
            }
        }
    }
}

// EnchantmentHelper.stopLocationBasedEffects(entity), of all that it holds and wears.
void Game::Enchants::stop(Game& g, u32 row) {
    const u32 slot = g.ents_.slot[row];
    Enchants& its = *g.enchants_;
    if (slot >= its.at_work.size() || its.at_work[slot].who != g.ents_.handle(row)) return;
    const std::vector<Working> all = std::exchange(its.at_work[slot].all, {});
    for (const Working& a : all) end(g, row, a, static_cast<i32>(g.equipment(row, a.slot).enchantment_level(a.enchantment)));
}

// SulfurCube.onChangedBlock and collectEquipmentChanges, of one archetype: its effects are run as those of an enchantment of
// level one, of the block in it ("new EnchantedItemInUse(item, EquipmentSlot.BODY, this)"). (An effect that two archetypes of one
// block have both, word for word, is one in vanilla's set, and here each's own.)
void Game::Enchants::of_the_block(Game& g, u32 row, u32 archetype, bool put_in) {
    const std::shared_ptr<const packs::EnchantmentEffects> all = g.library_->effects;
    if (archetype >= all->cubes.size() || !all->cubes[archetype]) return;
    const packs::EnchantmentDoes& does = *all->cubes[archetype];
    const u32 slot = g.ents_.slot[row];
    const entity::Handle self = g.ents_.handle(row);
    Enchants& its = *g.enchants_;
    if (slot >= its.at_work.size()) its.at_work.resize(std::max<usize>(slot + 1, g.ents_.slot_count()));
    if (its.at_work[slot].who != self) its.at_work[slot] = {self, {}, {}, {}};
    Purse purse(g, row);
    const InUse in_use{self, equip::kBody, equip::kBody, 0};
    for (const packs::ConditionalEffect& e : does.effects_of(combat::kDoesLocationChanged)) {
        if (!purse.of(does).pay(kAsked)) break;
        const std::pair<u16, u16> number{static_cast<u16>(archetype), e.same_as};
        const auto at_work = [&]() -> auto& { return its.at_work[slot].of_the_block; };
        const bool was = !put_in && std::ranges::find(at_work(), number) != at_work().end();
        Doing d{g, purse, does, 1, in_use, self, kNone, {g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]}};
        bool holds = false;
        {
            Tables::Asked asked(g, Tables::kTheGame, &purse.work);  // getContext
            Contexts::about(g, asked, row);
            of_level(asked, purse, does, 1), asked.ctx.enchantment_active = was ? 1 : 0;
            holds = e.needs.hold(asked.ctx);
        }
        if (UNLIKELY(d.work().spent)) continue;
        if (holds) {
            apply(d, e.effect, !was);
            if ((row = g.ents_.resolve(self)) == kNone) return;
            if (was) continue;
            if (UNLIKELY(d.work().spent))  // (as `run` has it: it has not begun)
                ended(g, row, e.effect, 1, equip::kBody);
            else if (std::ranges::find(at_work(), number) == at_work().end())
                at_work().push_back(number);
        } else if (was) {
            std::erase(at_work(), number);
            ended(g, row, e.effect, 1, equip::kBody);
        }
    }
}

void Game::Enchants::block_out(Game& g, u32 row) {
    const u32 slot = g.ents_.slot[row];
    Enchants& its = *g.enchants_;
    if (slot >= its.at_work.size() || its.at_work[slot].who != g.ents_.handle(row)) return;
    const std::shared_ptr<const packs::EnchantmentEffects> all = g.library_->effects;
    for (const auto& [archetype, effect] : std::exchange(its.at_work[slot].of_the_block, {})) {
        if (archetype >= all->cubes.size() || !all->cubes[archetype]) continue;
        const auto& list = all->cubes[archetype]->effects_of(combat::kDoesLocationChanged);
        if (effect < list.size()) ended(g, row, list[effect].effect, 1, equip::kBody);
    }
}

void Game::Enchants::forget(Game& g, u32 slot) {
    if (slot < g.enchants_->at_work.size()) g.enchants_->at_work[slot] = {};
}

std::vector<Game::Enchants::AtWork> Game::Enchants::leaves(Game& g, u32 slot) {
    Enchants& its = *g.enchants_;
    std::vector<AtWork> out;
    if (slot >= its.at_work.size()) return out;
    for (const Working& a : std::exchange(its.at_work[slot], {}).all)
        a.each([&](u16 effect) { out.push_back({a.slot, a.enchantment, effect}); });
    return out;
}
void Game::Enchants::arrives(Game& g, u32 slot, const std::vector<AtWork>& all) {
    Enchants& its = *g.enchants_;
    if (slot >= its.at_work.size()) its.at_work.resize(std::max<usize>(slot + 1, g.ents_.slot_count()));
    its.at_work[slot] = {g.ents_.handle(g.ents_.by_slot(slot)), {}, {}, {}};
    for (const AtWork& a : all) its.at_work[slot].set({a.slot, a.enchantment, {}}, a.effect, true);
}

}  // namespace server
