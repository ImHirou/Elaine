// SPDX-License-Identifier: GPL-3.0-or-later
// What an evoker and an illusioner are for being SpellcasterIllagers (net.minecraft.world.entity.monster.illager, 26.3): the
// time a spell takes, and the goal that casts one - SpellcasterUseSpellGoal, of which every spell is a class. Its functions are
// in mob_evoker.cpp; a spell is a `Spell` of numbers and a function that does it.
//
// A spell goes so: its goal begins (`begin`), which says for how long the mob casts and which spell its client shows; in the
// tenth of its selector's looks, the one it began in counted - a goal is ticked in the look it is started in -, it is done
// (`due`) and heard (`cast`), and that goal is over: eighteen ticks later for a warmup of twenty, thirty-eight for one of forty.
// The casting goal, which has the mob stand and look on, goes on until the time is up (customServerAiStep) and then puts the
// hands down again.
#pragma once

#include "server/mobs/class_hooks.hpp"

namespace server {

// SpellcasterIllager.IllagerSpell, by its id: what DATA_SPELL_CASTING_ID says and a client colours the sparks by.
enum class IllagerSpell : u8 { kNone, kSummonVex, kFangs, kWololo, kDisappear, kBlindness };

// SpellcasterUseSpellGoal's getCastWarmupTime, getCastingTime, getCastingInterval, getSpellPrepareSound, getSpell - and its mob's
// getCastingSoundEvent.
struct Spell {
    IllagerSpell id;
    i32 warmup, casting, interval;
    u32 prepare_sound, cast_sound;
};
struct SpellState {
    i32 warmup;       // attackWarmupDelay
    i32 next_attack;  // nextAttackTickCount: not before its mob has lived so many ticks
};

struct SpellcasterIllager;
template <>
struct ClassCode<SpellcasterIllager> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;

    static bool casts(const ai::Mind& m) { return own<SpellcasterOwn>(m, mobs::kClassSpellcasterIllager).casts_for > 0; }
    static void show(Game& g, u32 row, IllagerSpell spell);  // setIsCastingSpell
    static void play(Game& g, u32 row, u32 sound);           // Entity.playSound(sound, 1.0f, 1.0f)
    static void step(T& t);
    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag);
    static void write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all);

    // SpellcasterCastingSpellGoal
    static bool casting_can_use(T& t, const Row& row, void* state);
    static void casting_start(T& t, const Row& row, void* state);
    static void casting_stop(T& t, const Row& row, void* state);
    static void casting_tick(T& t, const Row& row, void* state);
    static void look_at(T& t, u32 at);  // "getLookControl().setLookAt(at, getMaxHeadYRot(), getMaxHeadXRot())"

    // SpellcasterUseSpellGoal: canUse, canContinueToUse, start; and tick in two - whether the spell is done now, and what is
    // heard of it once it is (nothing, where its mob is gone).
    static bool ready(const T& t, const SpellState& s) { return !casts(t.mind) && t.g.tick_count(t.row) >= s.next_attack; }
    static bool spell_can_use(T& t, const SpellState& s) { return t.g.target_of(t.row, t.mind) != entity::kNone && ready(t, s); }
    static bool spell_can_continue(T& t, const Row& row, void* state);
    static void begin(T& t, SpellState& s, const Spell& spell);
    static bool due(SpellState& s) { return (s.warmup = java_sub(s.warmup, 1)) == 0; }
    static void cast(T& t, const Spell& spell);
};
using Spellcaster = ClassCode<SpellcasterIllager>;

}  // namespace server
