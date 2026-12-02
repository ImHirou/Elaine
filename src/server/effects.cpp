// SPDX-License-Identifier: GPL-3.0-or-later
// Mob effects, the game's side of them. What effects an entity has is entity::Effects'
// (ents_.effects: LivingEntity.activeEffects, and MobEffectInstance's own arithmetic); what follows
// from one that comes, changes, ticks and goes is here, and every write goes through here for it -
// a port of LivingEntity.addEffect / removeEffect / removeAllEffects / tickEffects, of
// MobEffectInstance.tickServer and of the classes of net.minecraft.world.effect (the 26.3 jar):
//
//   * its attributes - an effect's modifiers are permanent ones of the id the effect names, their
//     amount times the amplifier and one (MobEffect.addAttributeModifiers), written through
//     change_attribute like every other, and what rests on an attribute is looked at where vanilla
//     looks: at once (refreshDirtyAttributes in onEffectUpdated and onEffectsRemoved);
//   * who is told - the entity's own client, of every effect as it is (update_mob_effect,
//     remove_mob_effect): nobody else. What the others see is its data: the particles of its
//     visible effects, whether it glows, whether it is seen at all - made of the effects when the
//     tracker next sends (updateDirtyEffects), not where they changed;
//   * what an effect does by the tick - poison, wither, regeneration, hunger, the instant ones
//     (apply_effect_tick) - when it begins (absorption), when its holder is hurt (infested) and
//     when it is gone for good (weaving, wind charged).
//
// An effect that has no consequence on this server is kept, ticked, shown and saved all the same:
// the omens (no raid, no trial spawner - and no village for a bad omen to become one in), hero of
// the village, luck (no loot table here has bonus rolls), oozing (a slime has no size here: none
// is made), and what only a client makes something of (night vision, nausea, darkness).
//
// The order of an entity's effects is the order they came in (entity/effects.hpp says why).
#include <algorithm>
#include <cmath>

#include "server/game.hpp"

#include PROTO_GEN_PHYSICS_HPP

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
bool Game::can_be_affected(u32 row, u32 effect) const { return living(row) && !((fx::kImmune[ents_.type[row]] >> effect) & 1); }

// Entity.tickCount as an effect that lasts for ever counts by it.
i32 Game::tick_count(u32 row) const {
    if (row < players_.size()) return static_cast<i32>(players_[row].ticks);
    const u32 slot = ents_.slot[row];
    return slot < movers_.size() ? static_cast<i32>(entity_tick_ - movers_[slot].born + 1) : 0;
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

// LivingEntity.onEffectAdded (ServerPlayer's: its client is told, and shown the effect coming).
void Game::on_effect_added(u32 row, const entity::Effect& e) {
    effects_dirty(row);
    effect_modifiers(row, e.effect, e.amplifier);
    if (row < players_.size())
        send(row, cb::UpdateMobEffect{ents_.net_id(row), e.effect, e.amplifier, e.duration, packet_flags(e, true)});
    effect_moves(row, e.effect);
}

// LivingEntity.onEffectUpdated(effect, doRefreshAttributes, source).
void Game::on_effect_updated(u32 row, const entity::Effect& e, bool refresh) {
    effects_dirty(row);
    if (refresh) {
        effect_modifiers(row, e.effect, -1);
        effect_modifiers(row, e.effect, e.amplifier);
        refresh_attributes(row);
        effect_moves(row, e.effect);
    }
    if (row < players_.size())
        send(row, cb::UpdateMobEffect{ents_.net_id(row), e.effect, e.amplifier, e.duration, packet_flags(e, false)});
}

// LivingEntity.onEffectsRemoved, of one.
void Game::on_effect_removed(u32 row, const entity::Effect& e) {
    effects_dirty(row);
    effect_modifiers(row, e.effect, -1);
    if (row < players_.size()) send(row, cb::RemoveMobEffect{ents_.net_id(row), e.effect});
    effect_moves(row, e.effect);
}

// What moves an entity is read by its tick: one that rested has another tick to make of it.
void Game::effect_moves(u32 row, u32 effect) {
    (void)effect;
    if (row >= players_.size()) wake(ents_.slot[row]);
}

// LivingEntity.addEffect(newEffect, source). True: what the entity has is another now.
bool Game::add_effect(u32 row, entity::Effect e, u32 source_slot) {
    (void)source_slot;  // (the advancement trigger's alone)
    if (!can_be_affected(row, e.effect)) return false;
    const u32 slot = ents_.slot[row];
    bool changed = false;
    if (Active* have = ents_.effects.find(slot, e.effect); have == nullptr) {
        ents_.effects.put(slot, e);
        on_effect_added(row, e);
        changed = true;
        // MobEffectInstance.onEffectAdded -> MobEffect.onEffectAdded: the sound it comes with, for everyone.
        if (const u32 sound = fx::kInfo[e.effect].sound; sound != fx::kNone)
            play_sound(sound, gp::kEntity[ents_.type[row]].sound_source, ents_.x[row], ents_.y[row], ents_.z[row], 1.0f, 1.0f);
        if (row >= players_.size() && slot < movers_.size() && movers_[slot].kind == gp::kMoverNone)
            effects_pending_.push_back(ents_.handle(row));  // nothing ticks it: its effects are counted with the entities' tick
    } else if (have->update(e)) {
        on_effect_updated(row, have->now, true);
        changed = true;
    }
    // "newEffect.onEffectStarted(this)": always, and with what was given - not with what it became.
    if (fx::kInfo[e.effect].kind == fx::kKindAbsorption)  // AbsorptionMobEffect.onEffectStarted
        set_absorption(row, std::max(ents_.absorption(row), static_cast<float>(4 * (1 + static_cast<i32>(e.amplifier)))));
    return changed;
}

// LivingEntity.removeEffect.
bool Game::remove_effect(u32 row, u32 effect) {
    Active gone;
    if (!ents_.effects.take(ents_.slot[row], effect, gone)) return false;
    on_effect_removed(row, gone.now);
    refresh_attributes(row);
    return true;
}

// LivingEntity.removeAllEffects.
bool Game::remove_all_effects(u32 row) {
    std::vector<Active> gone;
    ents_.effects.take_all(ents_.slot[row], gone);
    if (gone.empty()) return false;
    for (const Active& a : gone) on_effect_removed(row, a.now);
    refresh_attributes(row);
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

// LivingEntity.setAbsorptionAmount: "internalSetAbsorptionAmount(Mth.clamp(absorption, 0.0f, getMaxAbsorption()))".
void Game::set_absorption(u32 row, float absorption) {
    const float most = static_cast<float>(ents_.attrs.value(ents_.slot[row], attr::kMaxAbsorption));
    ents_.set_absorption(row, absorption < 0.0f ? 0.0f : std::min(absorption, most));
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
        case fx::kKindHeal:
        case fx::kKindHarm: {  // HealOrHarmMobEffect.applyEffectTick
            const bool inverted = (fx::kInverted[ents_.type[row] >> 6] >> (ents_.type[row] & 63)) & 1;
            if ((fx::kInfo[e.effect].kind == fx::kKindHarm) == inverted)
                heal(row, static_cast<float>(std::max(java_shl(4, e.amplifier), 0)));
            else
                hurt(row, entity::damage_of(dmg::kMagic), static_cast<float>(java_shl(6, e.amplifier)));
            break;
        }
        case fx::kKindSaturation:  // "if (mob instanceof Player player) player.getFoodData().eat(amplification + 1, 1.0f)"
            if (row < players_.size()) food_eat(players_[row].food, amplifier + 1, 1.0f);
            break;
        // BadOmenMobEffect: a raid omen where its holder stands in a village - and there is no
        // village here to stand in (ServerLevel.isVillage: no points of interest). RaidOmenMobEffect:
        // a raid at the place a bad omen left, which nothing left.
        default: break;
    }
    row = ents_.resolve(self);
    return true;
}

// MobEffect.applyInstantaneousEffect(level, source, owner, mob, amplifier, scale): what a potion
// does with an instant effect - at once, and by `scale`. `owner`: who drank or threw it (a slot).
void Game::apply_instant_effect(u32 row, u32 effect, u32 amplifier, double scale, u32 owner_slot) {
    const u8 kind = fx::kInfo[effect].kind;
    if (kind != fx::kKindHeal && kind != fx::kKindHarm) {  // MobEffect's own: "applyEffectTick(level, mob, amplification)"
        apply_effect_tick(row, entity::Effect{1, static_cast<u8>(effect), static_cast<u8>(amplifier)});
        return;
    }
    const bool inverted = (fx::kInverted[ents_.type[row] >> 6] >> (ents_.type[row] & 63)) & 1;
    if ((kind == fx::kKindHarm) == inverted) {
        const i32 n = static_cast<i32>(scale * static_cast<double>(java_shl(4, amplifier)) + 0.5);
        heal(row, static_cast<float>(n));
    } else {
        const i32 n = static_cast<i32>(scale * static_cast<double>(java_shl(6, amplifier)) + 0.5);
        // "if (source == null) magic() else indirectMagic(source, owner)"
        DamageSource by = entity::damage_of(owner_slot == kNone ? dmg::kMagic : dmg::kIndirectMagic);
        if (owner_slot != kNone) by.cause = by.direct = owner_slot;
        hurt(row, by, static_cast<float>(n));
    }
}

// LivingEntity.tickEffects, with MobEffectInstance.tickServer in it: each effect does what it does
// by the tick, then has a tick less; one at its end gives way to what lay under it, or goes. An
// effect's tick may take the entity's life and more: false, and the entity is gone.
//
// Vanilla walks the map's keys and stops where the map changed under it (it catches the
// exception): nothing an effect of this server does by the tick adds an effect, so it walks them all.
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
        bool keep = a->now.remaining();
        if (keep) {
            const i32 count = a->now.infinite() ? tick_count(row) : a->now.duration;
            if (applies_this_tick(fx::kInfo[effect].kind, count, a->now.amplifier)) {
                const entity::Effect now = a->now;
                keep = apply_effect_tick(row, now);
                if (row == kNone) return false;
                a = ents_.effects.find(slot, effect);  // (a hit made entities; the records may have moved)
                if (a == nullptr) continue;
            }
        }
        if (keep) {
            a->tick_down();
            if (a->downgrade()) {  // "onEffectUpdate.run()": onEffectUpdated(effect, true, null)
                on_effect_updated(row, a->now, true);
                a = ents_.effects.find(slot, effect);
            }
            keep = a->now.remaining();
        }
        if (!keep) {
            Active gone;
            ents_.effects.take(slot, effect, gone);
            on_effect_removed(row, gone.now);
            attributes = true;
        } else if (a->now.duration % 600 == 0) {
            on_effect_updated(row, a->now, false);
        }
    }
    if (attributes) refresh_attributes(row);  // onEffectsRemoved: "refreshDirtyAttributes()"
    return ents_.resolve(self) != kNone;
}

// What lives and has no tick here, and effects: counted with the entities' tick, while it has any.
void Game::tick_untickable_effects() {
    if (LIKELY(effects_pending_.empty())) return;
    std::vector<entity::Handle> now;
    now.swap(effects_pending_);
    for (const entity::Handle h : now) {
        u32 row = ents_.resolve(h);
        if (row == kNone || !ents_.effects.any(ents_.slot[row])) continue;
        if (!tick_effects(row)) continue;
        row = ents_.resolve(h);
        if (row != kNone && ents_.effects.any(ents_.slot[row])) effects_pending_.push_back(h);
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
void Game::send_active_effects(u32 pi) {
    for (const Active& a : ents_.effects.list(ents_.slot[pi]))
        send(pi,
             cb::UpdateMobEffect{ents_.net_id(pi), a.now.effect, a.now.amplifier, a.now.duration, packet_flags(a.now, false)});
}

// MobEffect.onMobRemoved(level, mob, KILLED): what an effect does when its holder's death is over.
void Game::on_mob_removed(u32 row, const entity::Effect& e) {
    (void)row;
    (void)e;
}

// MobEffect.onMobHurt: what an effect does when its holder took a hit.
void Game::on_mob_hurt(u32 row) { (void)row; }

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
        return f.numeric() ? f.as_int() != 0 : otherwise;
    };
    if (const nbt::Tag f = t.get("amplifier"); f.numeric()) e.amplifier = static_cast<u8>(f.as_int());  // UNSIGNED_BYTE
    if (const nbt::Tag f = t.get("duration"); f.numeric()) e.duration = static_cast<i32>(f.as_int());
    const bool visible = flag("show_particles", true);
    e.flags = static_cast<u8>((flag("ambient", false) ? entity::Effect::kAmbient : 0) | (visible ? entity::Effect::kVisible : 0) |
                              (flag("show_icon", visible) ? entity::Effect::kShowIcon : 0));
    if (const nbt::Tag under = t.get("hidden_effect"); under.type == nbt::kCompound && depth < 8) {
        entity::Effect& below = hidden.emplace_back();
        below.effect = e.effect;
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
// effect)" - no hook hears of it (the modifiers came with the attributes); effectsDirty.
void Game::load_effects(u32 row, std::vector<Active>&& effects) {
    const u32 slot = ents_.slot[row];
    std::vector<Active> had;
    ents_.effects.take_all(slot, had);
    for (Active& a : effects) {
        Active& put = ents_.effects.put(slot, a.now);
        put.hidden = std::move(a.hidden);
    }
    effects_dirty(row);
    if (row >= players_.size() && !effects.empty()) {
        if (slot < movers_.size() && movers_[slot].kind == gp::kMoverNone) effects_pending_.push_back(ents_.handle(row));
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
