// SPDX-License-Identifier: GPL-3.0-or-later
// Mob effects, the game's side of them. What effects an entity has is entity::Effects'
// (ents_.effects: LivingEntity.activeEffects, and MobEffectInstance's own arithmetic); what follows
// from one that comes, changes, ticks and goes is here, and every write goes through here for it -
// a port of LivingEntity.addEffect / removeEffect / removeAllEffects / tickEffects, of
// MobEffectInstance.tickServer and of the classes of net.minecraft.world.effect (the 26.4 jar):
//
//   * its attributes - an effect's modifiers are permanent ones of the id the effect names, their
//     amount times the amplifier and one (MobEffect.addAttributeModifiers), written through
//     change_attribute like every other, and what rests on an attribute is looked at where vanilla
//     looks: at once (refreshDirtyAttributes in onEffectUpdated and onEffectsRemoved);
//   * who is told - the entity's own client, of every effect as it is (update_mob_effect,
//     remove_mob_effect): nobody else. What the others see is its data: the particles of its
//     visible effects, whether it glows, whether it is seen at all - made of the effects when the
//     tracker next sends (updateDirtyEffects), not where they changed;
//   * what an effect does by the tick - poison, wither, regeneration, hunger, frost, the instant ones
//     (apply_effect_tick) - when it begins (absorption), when its holder is hurt (infested) and
//     when it is gone for good (weaving, wind charged).
//
// An effect that has no consequence on this server is kept, ticked, shown and saved all the same: luck (no loot table here has
// bonus rolls), and what only a client makes something of (night vision, nausea, darkness). A bad omen is a raid omen where its
// holder is in a village, and that a raid when it ends (apply_effect_tick; server/mobs/raids.cpp) - or a trial omen, where a
// trial spawner sees its holder (server/blocks/trial_spawners.cpp).
//
// The order of an entity's effects is the order they came in (entity/effects.hpp says why).
#include <algorithm>
#include <cmath>
#include <utility>

#include "base/clamp.hpp"
#include "item/food.hpp"
#include "phys/mth.hpp"
#include "server/game.hpp"
#include "server/mobs/cubes.hpp"
#include "server/mobs/raids.hpp"
#include "server/records/criteria.hpp"
#include "server/records/tracks.hpp"

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using entity::Active;
namespace fx = proto::gen::effect;
namespace attr = entity::attr;
namespace dmg = proto::gen::damage;
namespace gp = proto::gen::physics;

namespace {

u8 packet_flags(const entity::Effect& e, bool blend) {
    return static_cast<u8>(e.flags | (blend ? cb::UpdateMobEffect::kBlend : 0));
}

// "25 >> amplifier" as Java shifts an int: by the low five bits of the count.
constexpr i32 java_shr(i32 v, u32 by) { return v >> (by & 31); }
constexpr i32 java_shl(i32 v, u32 by) { return static_cast<i32>(static_cast<u32>(v) << (by & 31)); }

// MobEffect.shouldApplyEffectTickThisTick(tickCount, amplifier), by the class of the effect.
bool applies_this_tick(u32 kind, i32 tick_count, u32 amplifier) {
    const auto every = [&](i32 interval) {
        const i32 i = java_shr(interval, amplifier);
        return i > 0 ? tick_count % i == 0 : true;
    };
    switch (kind) {
        case fx::kKindPoison: return every(fx::kPoisonInterval);
        case fx::kKindWither: return every(fx::kWitherInterval);
        case fx::kKindRegeneration: return every(50);
        case fx::kKindHunger:
        case fx::kKindAbsorption:
        case fx::kKindFreezing:
        case fx::kKindBadOmen: return true;
        case fx::kKindHeal:
        case fx::kKindHarm:
        case fx::kKindSaturation: return tick_count >= 1;  // InstantaneousMobEffect: "remainingDuration >= 1"
        case fx::kKindRaidOmen: return tick_count == 1;
        default: return false;
    }
}

}  // namespace

// LivingEntity.canBeAffected, and the two that answer every addEffect with no.
bool Game::can_be_affected(u32 row, u32 effect) const {
    return living(row) && !(fx::kImmune[ents_.type[row]] & (fx::kNeverAffected | u64{1} << effect));
}

// "!effects.stream().noneMatch(entity::canBeAffected)": can what is of this type be affected by one of these at the least? By
// LivingEntity.canBeAffected and what overrides it alone - a wither and a dragon, who have no effect that is added, answer it as
// anybody does (AreaEffectCloud.serverTick: an instant one is none that is added).
bool Game::can_be_affected_by(u32 type, u64 effects) { return (effects & ~fx::kImmune[type]) != 0; }

// Entity.tickCount: how many ticks it has had. Entity.commonTick counts one as the first thing of it, behind checkDespawn
// and the question whether its chunk ticks: so it is nought until its first tick begins, and has that tick in it from then
// on - and whoever asks between two of its ticks, or in a pass that has not come to it, is told the last one's number. (What
// nothing moves here has no place among those that tick: its turn is as a pass begins - tick_untickable_vitals,
// tick_untickable_effects.)
// A player's is Player::ticks, which goes up as its own tick begins, in a game that stands too - behind the pass, where
// vanilla has the rest of its tick (doTick) as well. But there it is counted in the pass, at its turn among the others: so
// a mob that came into the level after the player finds it a tick older already, one that was there before does not.
i32 Game::tick_count(u32 row) const {
    const u32 slot = ents_.slot[row];
    if (row < players_.size())
        return static_cast<i32>(players_[row].ticks + (entities_ticked_ && movers_[slot].order < ticked_ ? 1u : 0u));
    if (slot >= movers_.size()) return 0;
    if ((entities_ticked_ && (movers_[slot].order == kNone || movers_[slot].order < ticked_)) || UNLIKELY(slot == in_turn_))
        return static_cast<i32>(tick_count_in_turn(slot));
    // (What was made in this pass has its first tick in the next. And who rides may have had more ticks than there were passes:
    // tick_out_of_turn.)
    const i64 had = static_cast<i64>(entity_tick_ - movers_[slot].born);
    return had > 0 ? static_cast<i32>(had) : 0;
}

void Game::effects_dirty(u32 row) { effects_dirty_.push_back(ents_.handle(row)); }

// MobEffect.addAttributeModifiers / removeAttributeModifiers: "instance = map.getInstance(attribute);
// if (instance != null) { instance.removeModifier(id); instance.addPermanentModifier(create(amplifier)); }".
void Game::effect_modifiers(u32 row, u32 effect, i32 amplifier) {
    const fx::Info& info = fx::kInfo[effect];
    for (u32 i = 0; i < info.modifiers; ++i) {
        const fx::Modifier& m = fx::kModifiers[info.first_modifier + i];
        change_attribute(row, m.attribute, [&](entity::Attributes& at, u32 s) {
            if (!at.has(s, m.attribute)) return;
            at.touch(s, m.attribute);
            at.remove_modifier(s, m.attribute, m.id);
            if (amplifier >= 0)
                at.add_modifier(s, m.attribute,
                                entity::make_modifier(m.id, m.amount * static_cast<double>(amplifier + 1), m.operation), true);
        });
    }
}

// LivingEntity.onEffectAdded (ServerPlayer's: its client is told, and shown the effect coming; whoever begins to levitate does so
// from here; and EFFECTS_CHANGED, with who gave it).
void Game::on_effect_added(u32 row, const entity::Effect& e, u32 source) {
    effects_dirty(row);
    effect_modifiers(row, e.effect, e.amplifier);
    if (row < players_.size())
        send(row, cb::UpdateMobEffect{ents_.net_id(row), e.effect, e.amplifier, e.duration, packet_flags(e, true)});
    if (UNLIKELY(ents_.mounted(row))) effect_to_riders(row, e, false);
    effect_moves(row, e.effect);
    if (row < players_.size()) {
        if (UNLIKELY(e.effect == fx::kLevitation)) Tracks::levitates(*this, row, true);
        Criteria::effects_changed(*this, row, source);
    }
}

// LivingEntity.sendEffectToPassengers, and onEffectsRemoved's own of the kind: a player's client is told of the effects of what
// it sits on - whose speed is its client's to work out - as of its own.
void Game::effect_to_riders(u32 row, const entity::Effect& e, bool gone) {
    for (const u32 slot : ents_.riding.passengers(ents_.slot[row])) {
        const u32 pi = ents_.by_slot(slot);
        if (pi >= players_.size()) continue;
        if (gone)
            send(pi, cb::RemoveMobEffect{ents_.net_id(row), e.effect});
        else
            send(pi, cb::UpdateMobEffect{ents_.net_id(row), e.effect, e.amplifier, e.duration, packet_flags(e, false)});
    }
}

// LivingEntity.onEffectUpdated(effect, doRefreshAttributes, source).
void Game::on_effect_updated(u32 row, const entity::Effect& e, bool refresh, u32 source) {
    effects_dirty(row);
    if (refresh) {
        effect_modifiers(row, e.effect, -1);
        effect_modifiers(row, e.effect, e.amplifier);
        refresh_attributes(row);
        effect_moves(row, e.effect);
    }
    if (row < players_.size())
        send(row, cb::UpdateMobEffect{ents_.net_id(row), e.effect, e.amplifier, e.duration, packet_flags(e, false)});
    if (UNLIKELY(ents_.mounted(row))) effect_to_riders(row, e, false);
    if (row < players_.size()) Criteria::effects_changed(*this, row, source);
}

// LivingEntity.onEffectsRemoved, of one. (ServerPlayer's ends with "EFFECTS_CHANGED.trigger(this, null)", once for all that went
// together: its callers say that.)
void Game::on_effect_removed(u32 row, const entity::Effect& e) {
    effects_dirty(row);
    effect_modifiers(row, e.effect, -1);
    if (row < players_.size()) send(row, cb::RemoveMobEffect{ents_.net_id(row), e.effect});
    if (UNLIKELY(ents_.mounted(row))) effect_to_riders(row, e, true);
    effect_moves(row, e.effect);
    if (UNLIKELY(e.effect == fx::kLevitation) && row < players_.size()) Tracks::levitates(*this, row, false);
}

// What moves an entity is read by its tick: one that rested has another tick to make of it.
void Game::effect_moves(u32 row, u32 effect) {
    (void)effect;
    if (row >= players_.size()) wake(ents_.slot[row]);
}

// LivingEntity.addEffect(newEffect, source). True: what the entity has is another now.
bool Game::add_effect(u32 row, entity::Effect e, u32 source_slot) {
    if (!can_be_affected(row, e.effect)) return false;
    const u32 slot = ents_.slot[row], source = source_slot == kNone ? kNone : ents_.by_slot(source_slot);
    bool changed = false;
    if (Active* have = ents_.effects.find(slot, e.effect); have == nullptr) {
        ents_.effects.put(slot, e);
        on_effect_added(row, e, source);
        changed = true;
        // MobEffectInstance.onEffectAdded -> MobEffect.onEffectAdded: the sound it comes with, for everyone ("if (mob.isSilent())
        // return").
        if (const u32 sound = fx::kInfo[e.effect].sound; sound != fx::kNone && !silent(row))
            play_sound(sound, sound_source(row), ents_.x[row], ents_.y[row], ents_.z[row], 1.0f, 1.0f);
        queue_effects(row);
    } else if (have->update(e)) {
        on_effect_updated(row, have->now, true, source);
        changed = true;
    }
    effect_started(row, e);  // "newEffect.onEffectStarted(this)": always, and with what was given - not with what it became
    return changed;
}

// addEffect of a mob to itself, out of its goals. A tick of vanilla's counts its effects (LivingEntity.baseTick) and then has it
// think (aiStep), so that what a goal gives it has its first turn in the next one. Here they are counted behind the thought
// (tick_base_health), in the same tick: it is given the tick more that this takes, which nobody sees it have.
bool Game::add_own_effect(u32 row, entity::Effect e) {
    if (!e.infinite()) ++e.duration;
    return add_effect(row, e);
}

// MobEffectUtil.addEffectToPlayersAround(level, source, position, radius, effectInstance, displayEffectLimit): of the players in
// survival or on an adventure ("gameMode.isSurvival()"), none of them of its side (`source`: a row; kNone, "source == null"),
// and nearer to `at` than that, whoever has none of it, or less of it, or not so many ticks of it left. All of them are found
// first, and then each is given it. Their rows, until the next that asks.
std::span<const u32> Game::effect_on_players_around(u32 source, const double at[3], double radius, const entity::Effect& e,
                                                    i32 limit) {
    effect_given_.clear();
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        const GameType mode = players_[pi].mode;
        if ((mode != GameType::kSurvival && mode != GameType::kAdventure) || (ents_.flags[pi] & entity::flag::kGone)) continue;
        if (source != kNone && allied(source, pi)) continue;
        const double dx = at[0] - ents_.x[pi], dy = at[1] - ents_.y[pi], dz = at[2] - ents_.z[pi];
        if (!(dx * dx + dy * dy + dz * dz < radius * radius)) continue;
        if (const Active* has = ents_.effects.get(ents_.slot[pi], e.effect);
            has && has->now.amplifier >= e.amplifier && !has->now.ends_within(limit - 1))
            continue;
        effect_given_.push_back(pi);
    }
    const u32 source_slot = source == kNone ? kNone : ents_.slot[source];
    for (const u32 pi : effect_given_) add_effect(pi, e, source_slot);
    return effect_given_;
}

// MobEffect.onEffectStarted: AbsorptionMobEffect's, which alone does something.
void Game::effect_started(u32 row, const entity::Effect& e) {
    if (fx::kInfo[e.effect].kind == fx::kKindAbsorption)
        set_absorption(row, std::max(ents_.absorption(row), static_cast<float>(4 * (1 + static_cast<i32>(e.amplifier)))));
}

// LivingEntity.removeEffect.
bool Game::remove_effect(u32 row, u32 effect) {
    Active gone;
    if (!ents_.effects.take(ents_.slot[row], effect, gone)) return false;
    on_effect_removed(row, gone.now);
    refresh_attributes(row);
    if (row < players_.size()) Criteria::effects_changed(*this, row, kNone);
    return true;
}

// LivingEntity.removeAllEffects.
bool Game::remove_all_effects(u32 row) {
    std::vector<Active> gone;
    ents_.effects.take_all(ents_.slot[row], gone);
    if (gone.empty()) return false;
    for (const Active& a : gone) on_effect_removed(row, a.now);
    refresh_attributes(row);
    if (row < players_.size()) Criteria::effects_changed(*this, row, kNone);
    return true;
}

// LivingEntity.remove(KILLED or DISCARDED) -> triggerOnDeathMobEffects: each effect hears that its
// holder is gone, and then there are none - nobody is told, no modifier is taken off (the entity
// is no more). `killed`: by its death (KILLED), which is what the effects ask.
void Game::effects_of_the_dead(u32 row, bool killed) {
    const u32 slot = ents_.slot[row];
    if (!ents_.effects.any(slot)) return;
    std::vector<Active> gone;
    ents_.effects.take_all(slot, gone);
    ents_.effects.destroy(slot);  // (what its data showed of them is nobody's to be told any more)
    if (killed)
        for (const Active& a : gone) on_mob_removed(row, a.now);
}

// ServerPlayer.restoreFrom(oldPlayer, true), of who comes back from the credits: "for (MobEffectInstance effect :
// oldPlayer.getActiveEffects()) this.addEffect(new MobEffectInstance(effect))" - a copy, which holds nothing of what lay
// under it, given to a new player: one of absorption fills that again (AbsorptionMobEffect.onEffectStarted), and what they
// show is told anew. (What they do to its attributes came along: assignPermanentModifiers. The packet addEffect sends has a
// number no client knows - "player.setId(serverPlayer.getId())" comes behind this - and says nothing to anybody; what an
// omen is heard with is heard at 0 0 0, where the new player is until snapTo: neither is here. But a trigger hears of each of
// them, and who levitates does so from there and from its tick nought on: ServerPlayer.onEffectAdded asks where it is - so that
// whoever comes home from the end like that has come as high as it stands.)
void Game::effects_come_along(u32 pi) {
    const u32 slot = ents_.slot[pi];
    if (!ents_.effects.any(slot)) return;
    std::vector<Active> had;
    ents_.effects.take_all(slot, had);
    ents_.effects.destroy(slot);  // (...what the old one's data showed of them)
    for (const Active& a : had) {
        ents_.effects.put(slot, a.now);
        if (UNLIKELY(a.now.effect == fx::kLevitation)) {
            players_[pi].deeds.levitates_from.put(0.0, 0.0, 0.0);
            players_[pi].deeds.levitates_since = 0;
        }
        Criteria::effects_changed(*this, pi, kNone);
        effect_started(pi, a.now);
    }
    effects_dirty(pi);
}

// LivingEntity.setAbsorptionAmount: "internalSetAbsorptionAmount(Math.clamp(absorption, 0.0f, getMaxAbsorption()))".
void Game::set_absorption(u32 row, float absorption) {
    const float most = static_cast<float>(ents_.attrs.value(ents_.slot[row], attr::kMaxAbsorption));
    ents_.set_absorption(row, base::java_clamp(absorption, 0.0f, most));
}

// MobEffect.applyEffectTick, by the class of the effect. False: the effect is over (and is taken
// off). It may hurt, and so make entities: `row` is found again, kNone if the entity is gone.
bool Game::apply_effect_tick(u32& row, const entity::Effect& e) {
    const entity::Handle self = ents_.handle(row);
    const i32 amplifier = e.amplifier;
    switch (fx::kInfo[e.effect].kind) {
        case fx::kKindPoison:  // "if (mob.getHealth() > 1.0f) mob.hurtServer(level, damageSources().magic(), 1.0f)"
            if (health(row) > 1.0f) hurt(row, entity::damage_of(dmg::kMagic), 1.0f);
            break;
        case fx::kKindWither: hurt(row, entity::damage_of(dmg::kWither), 1.0f); break;
        case fx::kKindRegeneration:  // "if (mob.getHealth() < mob.getMaxHealth()) mob.heal(1.0f)"
            if (health(row) < max_health(row)) heal(row, 1.0f);
            break;
        case fx::kKindHunger:  // "if (mob instanceof Player player) player.causeFoodExhaustion(0.005f * (float) (amplification +
                               // 1))"
            if (row < players_.size()) cause_exhaustion(row, 0.005f * static_cast<float>(amplifier + 1));
            break;
        case fx::kKindAbsorption: return ents_.absorption(row) > 0.0f;
        case fx::kKindFreezing: freeze_for_ticks(row, 1); break;  // FreezingMobEffect: "mob.freezeForTicks(1)"
        case fx::kKindHeal:
        case fx::kKindHarm: {  // HealOrHarmMobEffect.applyEffectTick
            const bool inverted = base::among(fx::kInverted, ents_.type[row]);
            if ((fx::kInfo[e.effect].kind == fx::kKindHarm) == inverted)
                heal(row, static_cast<float>(std::max(java_shl(4, e.amplifier), 0)));
            else
                hurt(row, entity::damage_of(dmg::kMagic), static_cast<float>(java_shl(6, e.amplifier)));
            break;
        }
        case fx::kKindSaturation:  // "if (mob instanceof Player player) player.getFoodData().eat(amplification + 1, 1.0f)"
            if (row < players_.size() && LIKELY(has_.hunger)) food_eat(players_[row].food, amplifier + 1, 1.0f);
            break;
        case fx::kKindBadOmen: {
            // BadOmenMobEffect, of a player who is no spectator, and not in peace: "if (level.isVillage(blockPosition())) { raid
            // = level.getRaidAt(blockPosition()); if (raid == null || raid.getRaidOmenLevel() < raid.getMaxRaidOmenLevel()) {
            // player.addEffect(new MobEffectInstance(MobEffects.RAID_OMEN, 600, amplification));
            // player.setRaidOmenPosition(blockPosition()); return false; } }"
            if (row >= players_.size() || players_[row].spectator() || difficulty_ == Difficulty::kPeaceful) break;
            const BlockPos at{floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])};
            if (LIKELY(!is_village(at))) break;
            if (const Raid* raid = raid_at(at); raid && raid->omen_level >= Raid::kMaxOmenLevel) break;
            add_effect(row, entity::Effect{600, static_cast<u8>(fx::kRaidOmen), e.amplifier});
            players_[row].has_raid_omen_at = true, players_[row].raid_omen_at = at;
            return false;
        }
        case fx::kKindRaidOmen:
            // RaidOmenMobEffect, likewise, in its last tick: a raid where the bad omen ended, if it came of one.
            if (row >= players_.size() || players_[row].spectator() || !players_[row].has_raid_omen_at) break;
            create_or_extend_raid(row, players_[row].raid_omen_at);
            players_[row].has_raid_omen_at = false;
            return false;
        default: break;
    }
    row = ents_.resolve(self);
    return true;
}

// MobEffect.applyInstantaneousEffect(level, source, owner, mob, amplifier, scale): what a potion
// does with an instant effect - at once, and by `scale`. `direct`: the source - what broke, a cloud, who drank it -,
// `owner`: who threw it, or drank it (slots; kNone: there is none).
void Game::apply_instant_effect(u32 row, u32 effect, u32 amplifier, double scale, u32 direct, u32 owner) {
    const u8 kind = fx::kInfo[effect].kind;
    if (kind != fx::kKindHeal && kind != fx::kKindHarm) {  // MobEffect's own: "applyEffectTick(level, mob, amplification)"
        apply_effect_tick(row, entity::Effect{1, static_cast<u8>(effect), static_cast<u8>(amplifier)});
        return;
    }
    const bool inverted = base::among(fx::kInverted, ents_.type[row]);
    if ((kind == fx::kKindHarm) == inverted) {
        const i32 n = static_cast<i32>(scale * static_cast<double>(java_shl(4, amplifier)) + 0.5);
        heal(row, static_cast<float>(n));
    } else {
        const i32 n = static_cast<i32>(scale * static_cast<double>(java_shl(6, amplifier)) + 0.5);
        // "if (source == null) magic() else indirectMagic(source, owner)"
        DamageSource by = entity::damage_of(direct == kNone ? dmg::kMagic : dmg::kIndirectMagic);
        if (direct != kNone) {
            by.direct = direct;
            by.cause = owner == kNone ? entity::kNoEntity : owner;
        }
        hurt(row, by, static_cast<float>(n));
    }
}

// ConsumeEffect.apply of each of a list, in their order: what an item gives its eater
// (Consumable.onConsumeEffects), and a totem its holder (DeathProtection.applyEffects). What the list stands in is the caller's
// to hold on to. A mob may be gone behind it.
void Game::consume_effects(u32 row, item::ConsumeEffects effects) {
    const u32 slot = ents_.slot[row];
    item::ConsumeEffect c;
    std::vector<item::EffectInstance> room;
    while (effects.next(c, room)) {
        if (UNLIKELY((row = ents_.by_slot(slot)) == kNone)) return;
        switch (c.kind) {
            case item::consume_effect::kApplyEffects:
                // ApplyStatusEffectsConsumeEffect: "if (!(user.getRandom().nextFloat() < probability)) return
                // false" - drawn where the chance is one too - then "addEffect(new MobEffectInstance(effect))" of each.
                if (!(random_float() < c.amount)) break;
                for (const item::EffectInstance& i : c.given) add_effect(row, entity::Effect::of(i));
                break;
            case item::consume_effect::kRemoveEffects:  // RemoveStatusEffectsConsumeEffect
                for (u64 left = c.removes; left; left &= left - 1) remove_effect(row, static_cast<u32>(std::countr_zero(left)));
                break;
            case item::consume_effect::kClearAllEffects: remove_all_effects(row); break;
            case item::consume_effect::kTeleportRandomly:
                if (row < players_.size())
                    teleport_randomly(row, c.amount, c.trail);
                else
                    mob_teleports_randomly(slot, c.amount, c.trail);
                break;
            default:  // PlaySoundConsumeEffect: "level.playSound(null, user.blockPosition(), sound, user.getSoundSource(), 1, 1)"
                play_sound(c.sound, row, sound_source(row), static_cast<double>(floor_int(ents_.x[row])) + 0.5,
                           static_cast<double>(floor_int(ents_.y[row])) + 0.5, static_cast<double>(floor_int(ents_.z[row])) + 0.5,
                           1.0f, 1.0f);
                break;
        }
    }
}

// PotionContents.onConsume -> applyToLivingEntity(user, durationScale): the effects of the stack's
// potion, then its custom ones - an instant one at once and in full ("applyInstantaneousEffect(level,
// player, player, entity, amplifier, 1.0)": a player's own draught of harming is magic it did
// itself), any other given for its time by the scale.
void Game::drink_potion(u32 pi, const ItemStack& stack) {
    std::vector<item::EffectInstance> given;
    item::potion_effects(stack, given);
    const float scale = item::potion_duration_scale(stack);
    const u32 self = ents_.slot[pi];
    // ("Player player = user instanceof Player p ? p : null": what a mob drinks is nobody's doing.)
    const u32 by = pi < players_.size() ? self : kNone;
    for (const item::EffectInstance& i : given) {
        const u32 row = ents_.by_slot(self);  // (one of them may be the end of a mob, and what it leaves moves rows)
        if (row == kNone) return;
        const entity::Effect e = entity::Effect::of(i).scaled(scale);
        if (fx::kInfo[e.effect].instantaneous)
            apply_instant_effect(row, e.effect, e.amplifier, 1.0, by, by);
        else
            add_effect(row, e);
    }
}

// LivingEntity.checkTotemDeathProtection: what has a stack with DEATH_PROTECTION in a hand - the
// main one first - does not die of a hit that leaves it nothing: the stack is one less, it has a
// point of health, and what the component gives (a totem: every effect off, then regeneration,
// absorption and fire resistance); everyone sees it (entity event 35). Not of what gets by
// everything (#bypasses_invulnerability: the void, /kill).
bool Game::death_protection(u32 row, const DamageSource& source) {
    if (source.is(dmg::kTagBypassesInvulnerability)) return false;
    item::ConsumeEffects effects;
    u32 hand = item::equip::kCount;
    for (const u32 slot : {item::equip::kMainhand, item::equip::kOffhand})
        if (item::death_protection(equipment(row, slot), effects)) {
            hand = slot;
            break;
        }
    if (hand == item::equip::kCount) return false;
    ItemStack& stack = const_cast<ItemStack&>(equipment(row, hand));  // (the game's own, which nothing else holds)
    const ItemStack used = stack;                                     // "protectionItem = itemStack.copy(); itemStack.shrink(1)"
    stack.shrink(1);
    if (row < players_.size()) {
        touch_inventory(row);
        award_stat(row, stat::used(used.item()));
        Criteria::used_totem(*this, row, used);
        use_vibration(row, used, events::kItemInteractFinish);  // protectionItem.causeUseVibration
    } else {
        worn_pending_.push_back(ents_.handle(row));
    }
    set_health(row, 1.0f);
    consume_effects(row, effects);
    entity_event(row, cb::EntityEvent::kProtectedFromDeath);
    return true;
}

// LivingEntity.tickEffects, with MobEffectInstance.tickServer in it: each effect does what it does
// by the tick, then has a tick less; one at its end gives way to what lay under it, or goes. An
// effect's tick may take the entity's life and more: false, and the entity is gone.
//
// Vanilla walks the map's keys and stops where the map changed under it (it catches the exception), before it takes off the one
// it was at: so a bad omen that became a raid omen is there for a tick more, and what stands behind it - or behind a wither whose
// hit a totem took, which changed all there is - has no tick in that one.
bool Game::tick_effects(u32 row) {
    const entity::Handle self = ents_.handle(row);
    const u32 slot = ents_.slot[row];
    bool attributes = false;
    // Its effects as they are now, in their order: the list changes while it is walked.
    u8 order[fx::kCount];
    u32 n = 0;
    for (const Active& have : ents_.effects.list(slot)) order[n++] = have.now.effect;
    for (u32 i = 0; i < n; ++i) {
        const u32 effect = order[i];
        Active* a = ents_.effects.find(slot, effect);
        if (a == nullptr) continue;  // (gone since: a death)
        bool keep = a->now.remaining(), changed = false;
        if (keep) {
            const i32 count = a->now.infinite() ? tick_count(row) : a->now.duration;
            if (applies_this_tick(fx::kInfo[effect].kind, count, a->now.amplifier)) {
                const entity::Effect now = a->now;
                const u64 there = ents_.effects.mask(slot);
                keep = apply_effect_tick(row, now);
                if (row == kNone) return false;
                changed = ents_.effects.mask(slot) != there;
                a = ents_.effects.find(slot, effect);  // (a hit made entities; the records may have moved)
                if (a == nullptr) break;
            }
        }
        if (keep) {
            a->tick_down();
            if (a->downgrade()) {  // "onEffectUpdate.run()": onEffectUpdated(effect, true, null)
                on_effect_updated(row, a->now, true, kNone);
                a = ents_.effects.find(slot, effect);
            }
            keep = a->now.remaining();
        }
        if (!keep) {
            if (UNLIKELY(changed)) break;
            Active gone;
            ents_.effects.take(slot, effect, gone);
            on_effect_removed(row, gone.now);
            if (row < players_.size()) Criteria::effects_changed(*this, row, kNone);
            attributes = true;
        } else if (a->now.duration % 600 == 0) {
            on_effect_updated(row, a->now, false, kNone);
        }
        if (UNLIKELY(changed)) break;
    }
    if (attributes) refresh_attributes(row);  // onEffectsRemoved: "refreshDirtyAttributes()"
    return ents_.resolve(self) != kNone;
}

// What lives and has no tick here (a player has its own), and effects: they are counted with the entities' tick, from the
// next one on - all it has of them in one turn, so it is queued for one, however many it is given.
void Game::queue_effects(u32 row) {
    const u32 slot = ents_.slot[row];
    if (row < players_.size() || slot >= movers_.size() || movers_[slot].kind != gp::kMoverNone) return;
    if (std::exchange(movers_[slot].effects_queued, true)) return;
    effects_pending_.push_back(ents_.handle(row));
}

// ...and counted, while it has any.
void Game::tick_untickable_effects() {
    if (LIKELY(effects_pending_.empty())) return;
    std::vector<entity::Handle> now;
    now.swap(effects_pending_);
    for (const entity::Handle h : now) {
        u32 row = ents_.resolve(h);
        if (row == kNone) continue;
        movers_[ents_.slot[row]].effects_queued = false;
        if (!ents_.effects.any(ents_.slot[row])) continue;
        if (UNLIKELY(!ticks_where_it_is(row))) {  // (it waits there, as everything does: passed_by)
            ++movers_[ents_.slot[row]].born;
            queue_effects(row);
            continue;
        }
        if (!tick_effects(row)) continue;
        row = ents_.resolve(h);
        if (row != kNone && ents_.effects.any(ents_.slot[row])) queue_effects(row);
    }
}

// LivingEntity.updateDirtyEffects, for every entity whose effects changed since the tracker last
// sent (updateDataBeforeSync): whether it is seen (updateInvisibilityStatus), what its effects
// show (updateSynchronizedMobEffectParticles), whether it glows (updateGlowingStatus).
void Game::update_dirty_effects() {
    if (LIKELY(effects_dirty_.empty())) return;
    namespace ed = proto::gen::entity_data;
    for (const entity::Handle h : effects_dirty_) {
        const u32 row = ents_.resolve(h);
        if (row == kNone) continue;
        const u32 slot = ents_.slot[row];
        const entity::Cold* cold = ents_.cold(row);
        const u16 bits = cold ? cold->bits : 0;
        const bool spectator = row < players_.size() && players_[row].spectator();
        const bool armor_stand = ents_.type[row] == entity_type::kArmorStand;
        const bool any = ents_.effects.any(slot);
        // ArmorStand: "setInvisible(invisible)" and no more. ServerPlayer, a spectator:
        // "removeEffectParticles(); setInvisible(true)". Else, with no effect: the same, and seen.
        const bool shows = any && !spectator && !armor_stand;
        const bool invisible =
            armor_stand ? (bits & entity::cold::kInvisible) != 0 : spectator || ents_.effects.has(slot, fx::kInvisibility);
        ents_.set_shared_flag(row, entity::shared_flag::kInvisible, invisible);
        if (!armor_stand && ents_.effects.update_particles(slot, !shows))
            ents_.dirty[row] |= 1u << ed::living_entity::kEffectParticles;
        if (shows) {  // areAllEffectsAmbient: none that is visible and not ambient
            bool ambient = true;
            for (const Active& a : ents_.effects.list(slot))
                if (a.now.visible() && !a.now.ambient()) ambient = false;
            if (ambient != ((bits & entity::cold::kEffectAmbience) != 0)) {
                ents_.make_cold(row).bits ^= entity::cold::kEffectAmbience;
                ents_.dirty[row] |= 1u << ed::living_entity::kEffectAmbience;
            }
        }
        ents_.effects.drop_if_empty(slot);
        // "isCurrentlyGlowing()": the effect, or what a tag said.
        ents_.set_shared_flag(row, entity::shared_flag::kGlowing,
                              ents_.effects.has(slot, fx::kGlowing) || (bits & entity::cold::kGlowing));
    }
    effects_dirty_.clear();
}

// PlayerList.sendActivePlayerEffects: every effect a player has, to its client - as it joins, as
// it comes back, with nothing fading in.
void Game::send_active_effects(u32 pi) { tell_effects(pi, pi); }

// PlayerList.sendActiveEffects(livingEntity, connection): those of what it gets on, too.
void Game::tell_effects(u32 pi, u32 of) {
    for (const Active& a : ents_.effects.list(ents_.slot[of]))
        send(pi,
             cb::UpdateMobEffect{ents_.net_id(of), a.now.effect, a.now.amplifier, a.now.duration, packet_flags(a.now, false)});
}

// MobEffect.onMobRemoved(level, mob, amplifier, KILLED): what an effect does when its holder's death
// is over. Weaving leaves cobwebs about, wind charged a burst of wind, oozing slimes.
void Game::on_mob_removed(u32 row, const entity::Effect& e) {
    switch (fx::kInfo[e.effect].kind) {
        case fx::kKindWeaving: {
            // WeavingMobEffect: "if (mob instanceof Player || getGameRules().get(MOB_GRIEFING))".
            // Fifteen places drawn in the cube about its feet; of them the first two or three that can be replaced and have
            // something sturdy under them become cobwebs.
            if (!mob_griefing_ && row >= players_.size()) break;
            const u32 wanted = 2 + random_int(2);  // Mth.randomBetweenInclusive(random, 2, 3)
            const BlockPos feet{floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])};
            BlockPos webs[3];
            u32 n = 0;
            for (u32 i = 0; i < 15 && n < wanted; ++i) {  // BlockPos.randomInCube(random, 15, pos, 1): x, y, z, each a draw
                BlockPos at;
                at.x = feet.x - 1 + static_cast<i32>(random_int(3));
                at.y = feet.y - 1 + static_cast<i32>(random_int(3));
                at.z = feet.z - 1 + static_cast<i32>(random_int(3));
                if (std::any_of(webs, webs + n, [&](const BlockPos& w) { return w.x == at.x && w.y == at.y && w.z == at.z; }))
                    continue;
                if (!world::is_replaceable(world_.block(at.x, at.y, at.z)) ||
                    !world::face_sturdy(world_.block(at.x, at.y - 1, at.z), world::kUp))
                    continue;
                webs[n++] = at;
            }
            for (u32 i = 0; i < n; ++i) {  // "level.setBlockAndUpdate(pos, COBWEB); level.levelEvent(3018, pos, 0)"
                set_block(webs[i], static_cast<world::BlockState>(gen::block::kCobweb), kUpdateAll);
                level_event(3018, webs[i], 0);
            }
            break;
        }
        case fx::kKindWindCharged: {
            // WindChargedMobEffect: "level.explode(mob, null, AbstractWindCharge.EXPLOSION_DAMAGE_CALCULATOR, x,
            // y + bbHeight / 2, z, 3.0f + random.nextFloat() * 2.0f, false, TRIGGER, GUST_EMITTER_SMALL,
            // GUST_EMITTER_LARGE, WeightedList.of(), BREEZE_WIND_CHARGE_BURST)" - a burst that hurts nothing,
            // breaks nothing and throws what is about, but for who flies: a breeze's (server/entities/wind_charges.cpp), by
            // whoever dies here.
            const float strength = 3.0f + random_float() * 2.0f;
            Blast wind = wind_blast(1.0f, gen::sound::kEntityBreezeWindBurst);
            wind.by_source = true;
            explode(ents_.x[row], ents_.y[row] + static_cast<double>(size_of(row).height / 2.0f), ents_.z[row], strength,
                    ents_.slot[row], &wind);
            break;
        }
        case fx::kKindOozing: {
            // OozingMobEffect: two slimes of size two - "spawnedCount.applyAsInt(random)" is a two that nothing is drawn for -,
            // but no more than there is room for: "if (maxEntityCramming < 1) return numberRequested; return Mth.clamp(0,
            // maxEntityCramming - nearbySlimes.count(maxEntityCramming), numberRequested)", of the slimes within two blocks of
            // it, itself not among them.
            constexpr i32 kRequested = 2;
            i32 slimes = 0;
            if (max_entity_cramming_ >= 1) {
                std::vector<u32> near;
                entities_in(world::inflated(box_of(row), 2.0, 2.0, 2.0), near);
                const auto about = std::count_if(near.begin(), near.end(), [&](u32 other) {
                    return other != row && ents_.type[other] == gen::entity_type::kSlime;
                });
                slimes = std::min(static_cast<i32>(about), max_entity_cramming_);  // (it stops counting there)
            }
            // (Mth.clamp(value, min, max) with a nought for its value: "min(max(value, min), max)" - the room there is, held to
            // what was asked for.)
            const i32 come =
                max_entity_cramming_ < 1 ? kRequested : std::min(std::max(0, max_entity_cramming_ - slimes), kRequested);
            const double x = ents_.x[row], y = ents_.y[row] + 0.5, z = ents_.z[row];
            for (i32 i = 0; i < come; ++i)
                CubeCode::make(*this, gen::entity_type::kSlime, x, y, z, 2);  // OozingMobEffect.SLIME_SIZE
            break;
        }
        default: break;
    }
}

// MobEffect.onMobHurt, of every effect an entity has, when it took a hit. Infested: one time in
// ten a silverfish or two come out of it - from its middle, thrown the way it looks, turned by a
// right angle at most to either side - and are heard.
void Game::on_mob_hurt(u32 row) {
    const u32 slot = ents_.slot[row];
    if (LIKELY(!ents_.effects.has(slot, fx::kInfested))) return;
    if (random_float() > fx::kInfestedChance) return;  // "if (mob.getRandom().nextFloat() <= chanceToSpawn)"
    const u32 count = 1 + random_int(2);               // Mth.randomBetweenInclusive(random, 1, 2)
    // spawnSilverfish begins "EntityTypes.SILVERFISH.create(level, TRIGGERED)" and returns where that is null - in
    // peace (EntityType.canSpawn), before its draws and its sound: the two above are all that is drawn then.
    if (!can_spawn(entity_type::kSilverfish)) return;
    const entity::Handle self = ents_.handle(row);
    for (u32 i = 0; i < count; ++i) {
        if ((row = ents_.resolve(self)) == kNone || UNLIKELY(ents_.full())) return;
        const double x = ents_.x[row], z = ents_.z[row];
        const double y = ents_.y[row] + static_cast<double>(size_of(row).height) / 2.0;
        // "Mth.randomBetween(random, -1.5707964f, 1.5707964f)"; "mob.getLookAngle().toVector3f().mul(0.3f).mul(1, 1.5f, 1)
        // .rotateY(randomAngle)" - in floats, as JOML has it.
        const float angle = random_float() * (1.5707964f - -1.5707964f) + -1.5707964f;
        const float pitch = ents_.pitch[row] * 0.017453292f, yaw = -ents_.yaw[row] * 0.017453292f;
        const float y_cos = phys::mth_cos(static_cast<double>(yaw)), y_sin = phys::mth_sin(static_cast<double>(yaw));
        const float x_cos = phys::mth_cos(static_cast<double>(pitch)), x_sin = phys::mth_sin(static_cast<double>(pitch));
        const float vx = y_sin * x_cos * 0.3f, vy = -x_sin * 0.3f * 1.5f, vz = y_cos * x_cos * 0.3f;
        const float sin = std::sin(angle), cos = std::cos(angle);
        const float turn = random_float() * 360.0f;  // "silverfish.snapTo(x, y, z, level.getRandom().nextFloat() * 360.0f, 0.0f)"
        const u32 made = summon(entity_type::kSilverfish, x, y, z, turn);
        const u32 fish = ents_.by_slot(made);
        if (fish == kNone) continue;
        ents_.vx[fish] = static_cast<double>(vx * cos + vz * sin);
        ents_.vy[fish] = static_cast<double>(vy);
        ents_.vz[fish] = static_cast<double>(-vx * sin + vz * cos);
        tracker_.created_with_velocity(fish);
        // "silverfish.playSound(SoundEvents.SILVERFISH_HURT)"
        play_sound(gen::sound::kEntitySilverfishHurt, cb::Sound::kSourceHostile, x, y, z, 1.0f, 1.0f);
    }
}

// ---------------------------------------------------------------------------- as a tag, as bytes

// MobEffectInstance.CODEC, written: id, then - of what is not its default - amplifier, duration,
// ambient, show_particles; show_icon always; hidden_effect, the same without an id.
static void write_details(nbt::Writer& w, const entity::Effect& e, std::span<const entity::Effect> hidden) {
    if (e.amplifier != 0) w.put_byte("amplifier", static_cast<i8>(e.amplifier));  // UNSIGNED_BYTE
    if (e.duration != 0) w.put_int("duration", e.duration);
    if (e.ambient()) w.put_byte("ambient", 1);
    if (!e.visible()) w.put_byte("show_particles", 0);
    w.put_byte("show_icon", e.show_icon());
    if (!hidden.empty()) {
        w.begin_compound("hidden_effect");
        write_details(w, hidden.front(), hidden.subspan(1));
        w.end_compound();
    }
}

// ...and read: an entry that names no effect is passed over, a field that is not there is its default.
static bool read_details(nbt::Tag t, entity::Effect& e, std::vector<entity::Effect>& hidden, u32 depth) {
    const auto flag = [&](std::string_view name, bool otherwise) {
        const nbt::Tag f = t.get(name);
        return f.numeric() ? f.as_bool() : otherwise;
    };
    if (const nbt::Tag f = t.get("amplifier"); f.numeric()) e.amplifier = static_cast<u8>(f.as_int());  // UNSIGNED_BYTE
    if (const nbt::Tag f = t.get("duration"); f.numeric()) e.duration = static_cast<i32>(f.as_int());
    const bool visible = flag("show_particles", true);
    e.flags = static_cast<u8>((flag("ambient", false) ? entity::Effect::kAmbient : 0) | (visible ? entity::Effect::kVisible : 0) |
                              (flag("show_icon", visible) ? entity::Effect::kShowIcon : 0));
    if (const nbt::Tag under = t.get("hidden_effect"); under.type == nbt::kCompound && depth < 8) {
        const u8 effect = e.effect;  // (`e` is one of `hidden` from the second on, and may not be where it was behind this)
        entity::Effect& below = hidden.emplace_back();
        below.effect = effect;
        below.duration = 0, below.amplifier = 0;
        return read_details(under, hidden.back(), hidden, depth + 1);
    }
    return true;
}

u32 Game::find_effect(std::string_view name) {
    if (name.find(':') == std::string_view::npos) {  // Identifier.parse: the default namespace
        for (u32 i = 0; i < fx::kCount; ++i)
            if (fx::kInfo[i].name.substr(10) == name) return i;
        return fx::kCount;
    }
    for (u32 i = 0; i < fx::kCount; ++i)
        if (fx::kInfo[i].name == name) return i;
    return fx::kCount;
}

// "active_effects" of a tag (MobEffectInstance.CODEC.listOf()): one of an effect it already read is the later one's.
void Game::read_effects_tag(nbt::Tag list, std::vector<Active>& out) {
    if (!list.collection()) return;
    for (const nbt::Tag t : list.elements()) {
        if (t.type != nbt::kCompound) continue;
        const nbt::Tag id = t.get("id");
        if (id.type != nbt::kString) continue;
        const u32 effect = find_effect(nbt::to_utf8(id.str()));
        if (effect == fx::kCount) continue;
        Active a;
        a.now.effect = static_cast<u8>(effect);
        a.now.duration = 0, a.now.amplifier = 0;
        read_details(t, a.now, a.hidden, 0);
        std::erase_if(out, [&](const Active& have) { return have.now.effect == effect; });  // "activeEffects.put"
        out.push_back(std::move(a));
    }
}

// LivingEntity.readAdditionalSaveData: "activeEffects.clear(); ... activeEffects.put(effect.getEffect(),
// effect); this.effectsDirty = true" - no hook hears of it (the modifiers came with the attributes), and where there is none in
// the tag nothing is dirty: whoever was invisible by one stays so until something else is.
void Game::load_effects(u32 row, std::vector<Active>&& effects) {
    const u32 slot = ents_.slot[row];
    std::vector<Active> had;
    ents_.effects.take_all(slot, had);
    for (Active& a : effects) {
        Active& put = ents_.effects.put(slot, a.now);
        put.hidden = std::move(a.hidden);
    }
    if (!effects.empty()) effects_dirty(row);
    if (row >= players_.size() && !(effects.empty() && had.empty())) {
        queue_effects(row);
        effect_moves(row, 0);
    }
}

// LivingEntity.addAdditionalSaveData: "active_effects", if it has any.
void Game::write_effects_tag(u32 row, nbt::Writer& w) const {
    const std::span<const Active> list = ents_.effects.list(ents_.slot[row]);
    if (list.empty()) return;
    w.begin_list("active_effects", nbt::kCompound, static_cast<u32>(list.size()));
    for (const Active& a : list) {
        w.put_string("id", fx::kInfo[a.now.effect].name);
        write_details(w, a.now, a.hidden);
        w.end_compound();
    }
}

}  // namespace server
