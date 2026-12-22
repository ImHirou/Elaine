// SPDX-License-Identifier: GPL-3.0-or-later
// Mob effects: what LivingEntity.activeEffects holds, by entity slot beside the entity table.
//
// Nearly no entity has one, so nothing of this is a column: a slot's effects are a record of its
// own (Own) that exists while it has any, found through one array by slot, and "does it have
// effect X" - what the tick, a hit and a swing ask - is a bit of a word. The records are walked
// only for the entities that have them.
//
// An effect is a MobEffectInstance: how long it lasts, how strong it is, how it is shown - and,
// under it, the weaker ones that will outlast it (hiddenEffect, a chain: a potion of strength II
// for a minute over one of strength I for eight leaves strength I when it ends). The functions
// here are that class's, expression for expression (the 26.3 jar): the game calls them
// (server/entities/effects.cpp) and decides what follows - whose attributes change, who is told.
//
// The order of an entity's effects is the order they came in. Vanilla's is that of a HashMap of
// objects that hash by where the JVM put them: another every run, for the tick, the tag, the
// particles and the packets alike.
//
// Tick thread only.
#pragma once

#include <span>
#include <vector>

#include "base/types.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_EFFECTS_HPP

namespace entity {

namespace fx = proto::gen::effect;

// MobEffectInstance without its chain. `flags` are fx::Instance's: 1 ambient, 2 visible, 4 show_icon.
struct Effect {
    static constexpr i32 kInfinite = -1;  // MobEffectInstance.INFINITE_DURATION
    static constexpr u8 kAmbient = 1, kVisible = 2, kShowIcon = 4;
    i32 duration = 0;  // ticks left
    u8 effect = 0;     // fx::k*
    u8 amplifier = 0;  // 0..255: level - 1
    u8 flags = kVisible | kShowIcon;

    bool infinite() const { return duration == kInfinite; }
    bool remaining() const { return infinite() || duration > 0; }                   // hasRemainingDuration
    bool ends_within(i32 ticks) const { return !infinite() && duration <= ticks; }  // endsWithin
    bool shorter_than(const Effect& o) const {                                      // isShorterDurationThan
        return !infinite() && (duration < o.duration || o.infinite());
    }
    bool ambient() const { return flags & kAmbient; }
    bool visible() const { return flags & kVisible; }
    bool show_icon() const { return flags & kShowIcon; }
    // setDetailsFrom: all of it but which effect it is.
    void details_from(const Effect& o) { duration = o.duration, amplifier = o.amplifier, flags = o.flags; }
    // withScaledDuration: "mapDuration(d -> Math.max(Mth.floor(d * scale), 1))" - an infinite one and one of no ticks stay.
    Effect scaled(float scale) const;
    static Effect of(const fx::Instance& i) { return {i.duration, i.effect, i.amplifier, i.flags}; }
    bool operator==(const Effect&) const = default;
};

// An effect an entity has, with what lies under it: hidden[0] is its hiddenEffect, hidden[1] that one's.
struct Active {
    Effect now;
    std::vector<Effect> hidden;

    // MobEffectInstance.update(takeOver): another of the same effect is given. True: what the
    // entity has of it is another now (and its clients are told, its modifiers made anew).
    bool update(const Effect& take_over);
    // tickDownDuration: the chain first, then this one - none of them below nought, none that lasts for ever.
    void tick_down();
    // downgradeToHiddenEffect: at its end, what lay under it comes up. True: it did.
    bool downgrade();
};

// What an entity's effects say of how it moves, for the tick that moves it (phys::Body has the
// same five): levitation as its level - the amplifier and one, 0 for none - slow falling,
// dolphin's grace, weaving (which a cobweb asks about), and jump boost as its level (what jumps asks).
struct Moving {
    u16 levitation = 0;
    bool slow_falling = false, dolphins_grace = false, weaving = false;
    u16 jump_boost = 0;
};
inline constexpr u64 kMovingEffects = (1ull << fx::kLevitation) | (1ull << fx::kSlowFalling) | (1ull << fx::kDolphinsGrace) |
                                      (1ull << fx::kWeaving) | (1ull << fx::kJumpBoost);
// ...as they will be when this tick's tickEffects has run. An entity's effects are ticked before
// it moves (LivingEntity.baseTick, then aiStep): one in its last tick moves nothing any more, and
// what comes up from under it moves by its own strength. The game ticks the effects after the
// move (with the tick's other hurts, in their order: Game::tick_health), so the move asks ahead -
// but where they have had their turn already (`ticked`: a player that uses something).
Moving moving_after_tick(std::span<const Active> effects, bool ticked = false);

// DATA_EFFECT_PARTICLES, an element: the particle type, and the colour of the one that has one (ARGB).
struct EffectParticle {
    u32 type;
    u32 argb;
    bool operator==(const EffectParticle&) const = default;
};

class Effects {
  public:
    // ---- read
    u64 mask(u32 slot) const { return slot < of_slot_.size() && of_slot_[slot] ? own_[of_slot_[slot] - 1].mask : 0; }
    bool any(u32 slot) const { return mask(slot) != 0; }
    bool has(u32 slot, u32 effect) const { return (mask(slot) >> effect) & 1; }  // hasEffect
    const Active* get(u32 slot, u32 effect) const;                               // getEffect
    // Its amplifier, -1 for one it has not: what nearly every reader of an effect wants.
    i32 amplifier(u32 slot, u32 effect) const {
        const Active* a = has(slot, effect) ? get(slot, effect) : nullptr;
        return a ? a->now.amplifier : -1;
    }
    std::span<const Active> list(u32 slot) const;  // in the order they came
    // What the entity's data shows of them, as update_particles left it.
    std::span<const EffectParticle> particles(u32 slot) const;

    // ---- written: by the game alone (server/entities/effects.cpp), which is where what follows from it follows
    Active* find(u32 slot, u32 effect);
    Active& put(u32 slot, const Effect& e);             // activeEffects.put of one it has not
    bool take(u32 slot, u32 effect, Active& out);       // activeEffects.remove; false: it had none
    void take_all(u32 slot, std::vector<Active>& out);  // ...of all, in their order
    // The particles of its visible effects as they are now (updateSynchronizedMobEffectParticles).
    // True: whoever sees the entity is to be told of them.
    bool update_particles(u32 slot, bool none_shown);
    // An entity is gone (Store::destroy), or has none left and nothing to show: its record is free.
    void destroy(u32 slot);
    void drop_if_empty(u32 slot);

  private:
    struct Own {
        u64 mask = 0;
        std::vector<Active> list;
        std::vector<EffectParticle> shown;
    };
    Own& own(u32 slot);

    std::vector<u32> of_slot_;  // slot -> index into own_ + 1, 0 for none
    std::vector<Own> own_;
    std::vector<u32> free_;
};

// MobEffect.createParticleOptions of an effect an entity has.
EffectParticle particle_of(const Effect& e);

}  // namespace entity
