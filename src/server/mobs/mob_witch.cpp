// SPDX-License-Identifier: GPL-3.0-or-later
// The witch (net.minecraft.world.entity.monster.Witch, 26.3): what is her class's own beside her goals (tools/mcgen/mobs/
// raiders.py), each function named for the method it follows:
//   Witch.aiStep               what she drinks and when, and that she stands still for it
//   Witch.performRangedAttack  what she throws at whom: a raider is healed
// Elsewhere: of magic she takes three twentieths, and nothing of her own (getDamageAfterMagicAbsorb: Game::after_magic); her two
// target goals, by which the raiders of her raid come before any player (goals_raid.cpp); that one who comes by herself joins no
// raid (Raider.finalizeSpawn: Game::finalize_raider); that lightning makes one of a villager (server/lightning.cpp). The sparks
// about her are her client's (entity event 15).
// That she drinks is not saved, nor is the modifier that holds her: one that comes back with a potion in her hand holds it, until
// she wants another. So it is in vanilla.
#include <cmath>
#include <utility>
#include <vector>

#include "server/mobs/class_hooks.hpp"

#include "item/food.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace ed = proto::gen::entity_data;
namespace fx = proto::gen::effect;
namespace own_data = proto::gen::mobs::raiders;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr u32 kNoPotion = ~0u;
constexpr std::string_view kDrinking = "minecraft:drinking";  // Witch.SPEED_MODIFIER_DRINKING_ID
constexpr u8 kSparks = 15;                                    // EntityEvent.WITCH_HAT_MAGIC

}  // namespace

struct Witch;
template <>
struct ClassCode<Witch> {
    static bool has(const Game& g, u32 row, u32 effect) { return g.ents_.effects.has(g.ents_.slot[row], effect); }

    // setUsingItem
    static void set_drinking(Game& g, u32 row, bool on) { g.ents_.set_shown(row, ed::witch::kUsingItem, on); }

    // "getAttribute(MOVEMENT_SPEED).removeModifier(SPEED_MODIFIER_DRINKING.id())" - and, of one that begins, "speed
    // .addTransientModifier(SPEED_MODIFIER_DRINKING)": a quarter less, which is all she has.
    static void hold_still(Game& g, u32 row, bool on) {
        g.change_attribute(row, attr::kMovementSpeed, [&](entity::Attributes& at, u32 s) {
            at.remove_modifier(s, attr::kMovementSpeed, kDrinking);
            if (on) at.add_modifier(s, attr::kMovementSpeed, entity::make_modifier(kDrinking, -0.25, attr::kAddValue), false);
        });
    }

    // "playSound(null, getX(), getY(), getZ(), sound, getSoundSource(), 1.0f, 0.8f + random.nextFloat() * 0.4f)", of one that is
    // not silent - who draws nothing.
    static void heard(Game& g, u32 row, u32 sound) {
        if (!g.silent(row)) g.mob_play_sound(row, sound, 1.0f, 0.8f + g.random_float() * 0.4f);
    }

    // "potion.forEachEffect(this::addEffect, itemStack.getOrDefault(POTION_DURATION_SCALE, 1.0f))", of a stack that is a potion.
    // Vanilla has it between the turn of the effects she has, which is her base tick's, and her move; here effects have their
    // turn behind the move. So what changes how she moves - an effect with modifiers: swiftness - is given ahead of it (`moves`),
    // with a tick more for the turn it has at once, and all else behind her tick. (An instant one is added like any other, for
    // one tick, whose turn it is that heals her: HealOrHarmMobEffect.applyEffectTick.)
    static void drinks(Game& g, u32 row, const ItemStack& stack, bool moves) {
        if (stack.empty() || stack.item() != gen::item::kPotion) return;
        std::vector<item::EffectInstance> given;
        item::potion_effects(stack, given);
        const float scale = item::potion_duration_scale(stack);
        for (const item::EffectInstance& i : given) {
            if ((fx::kInfo[i.effect].modifiers != 0) != moves) continue;
            entity::Effect e = entity::Effect::of(i).scaled(scale);
            if (moves && !e.infinite()) e.duration = java_add(e.duration, 1);
            g.add_effect(row, e);
        }
    }
    static bool after(Game& g, u32, u32 row, ai::Mind& m) {
        WitchOwn& o = own<WitchOwn>(m, mobs::kClassWitch);
        if (LIKELY(o.drunk.empty())) return false;
        const ItemStack stack = std::exchange(o.drunk, {});
        if (!g.dead_or_dying(row)) drinks(g, row, stack, false);
        return true;
    }

    // What she would drink now: each of the four by a draw of its own, which is made before anything is asked.
    static u32 wants(Game& g, u32 row, const ai::Mind& m) {
        const phys::Body& body = g.movers_[g.ents_.slot[row]].body;
        if (g.random_float() < 0.15f && body.eyes_in_water && !has(g, row, fx::kWaterBreathing)) return own_data::kWaterBreathing;
        if (g.random_float() < 0.15f) {
            // "isOnFire() || getLastDamageSource() != null && getLastDamageSource().is(DamageTypeTags.IS_FIRE)"
            const gen::damage::Type* last = g.last_damage(row, 40);
            if ((g.on_fire(row) || (last && (last->tags & gen::damage::kTagIsFire))) && !has(g, row, fx::kFireResistance))
                return own_data::kFireResistance;
        }
        if (g.random_float() < 0.05f && g.health(row) < g.max_health(row)) return own_data::kHealing;
        if (g.random_float() < 0.5f) {
            const u32 target = g.target_of(row, m);
            if (target == kNone || has(g, row, fx::kSpeed)) return kNoPotion;
            const double dx = g.ents_.x[target] - g.ents_.x[row], dy = g.ents_.y[target] - g.ents_.y[row],
                         dz = g.ents_.z[target] - g.ents_.z[row];
            if (dx * dx + dy * dy + dz * dz > 121.0) return own_data::kSwiftness;
        }
        return kNoPotion;
    }

    // aiStep, all of it before "super.aiStep()". (Whether her eyes are in water is what her last tick found: vanilla has looked
    // again by then.)
    static bool before(Game& g, u32, u32& row, ai::Mind& m) {
        if (g.dead_or_dying(row)) return true;
        g.witch_goals_step(row);
        WitchOwn& o = own<WitchOwn>(m, mobs::kClassWitch);
        if (g.ents_.shown(row, ed::witch::kUsingItem)) {  // isDrinkingPotion
            if (o.using_time-- <= 0) {
                set_drinking(g, row, false);
                o.drunk = g.equipment(row, item::equip::kMainhand);  // (whatever is in her hand by then)
                g.equip_in_world(row, item::equip::kMainhand, {});
                drinks(g, row, o.drunk, true);
                g.game_event_of(events::kDrink, row);
                hold_still(g, row, false);
            }
        } else if (const u32 potion = wants(g, row, m); UNLIKELY(potion != kNoPotion)) {
            const ItemStack stack = item::potion_stack(gen::item::kPotion, potion);
            g.equip_in_world(row, item::equip::kMainhand, stack);
            o.using_time = static_cast<i32>(item::edible_of(stack).ticks);  // getUseDuration
            set_drinking(g, row, true);
            heard(g, row, gen::sound::kEntityWitchDrink);
            hold_still(g, row, true);
        }
        if (g.random_float() < 7.5E-4f) g.entity_event(row, kSparks);
        return true;
    }

    // What she throws at whom she is after, from `dist` off. A raider: what heals it - and it is her target no more. Anybody
    // else what he has not yet, the slower first where he is far off; one draw in four of who is close and is not weak yet.
    static u32 throws(Game::MobTick& t, u32 target, double dist) {
        Game& g = t.g;
        const float left = g.health(target);
        if (listed(mobs::kRaiders, g.ents_.type[target])) {  // "target instanceof Raider"
            g.set_target(t.row, t.mind, kNone);
            return left <= 4.0f ? own_data::kHealing : own_data::kRegeneration;
        }
        if (dist >= 8.0 && !has(g, target, fx::kSlowness)) return own_data::kSlowness;
        if (left >= 8.0f && !has(g, target, fx::kPoison)) return own_data::kPoison;
        if (dist <= 3.0 && !has(g, target, fx::kWeakness) && t.next_float() < 0.25f) return own_data::kWeakness;
        return own_data::kHarming;
    }

    // performRangedAttack: a splash potion from where her eyes are, a tenth lower, at where he will be in a tick - 1.1 under his
    // eyes, a fifth of the way higher -, harder at who is further than two blocks; off by eight (rangedAttackUncertainty,
    // whatever the difficulty).
    static void ranged(Game::MobTick& t, u32 target, float) {
        Game& g = t.g;
        if (g.ents_.shown(t.row, ed::witch::kUsingItem)) return;
        const double xd = g.ents_.x[target] + g.ents_.vx[target] - t.self.x;
        const double yd = g.ents_.y[target] + static_cast<double>(g.size_of(target).eyes) - 1.100000023841858 - t.self.y;
        const double zd = g.ents_.z[target] + g.ents_.vz[target] - t.self.z;
        const double dist = std::sqrt(xd * xd + zd * zd);
        const u32 potion = throws(t, target, dist);
        if (LIKELY(!g.ents_.full())) {
            const double at[3] = {t.self.x, t.self.eye_y() - 0.10000000149011612, t.self.z};
            const double way[3] = {xd, yd + dist * 0.2, zd};
            g.shoot_towards(gen::entity_type::kSplashPotion, at, way, item::potion_stack(gen::item::kSplashPotion, potion),
                            dist > 2.0 ? 0.75f : 0.45f, 8.0f, t.row);
            if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
        }
        heard(g, t.row, gen::sound::kEntityWitchThrow);
    }
};

constinit const ClassHooks kHooksWitch = {
    .before = ClassCode<Witch>::before, .after = ClassCode<Witch>::after, .ranged = ClassCode<Witch>::ranged};

}  // namespace server
