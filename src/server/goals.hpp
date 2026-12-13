// SPDX-License-Identifier: GPL-3.0-or-later
// A mob's goals: a kind of goal (a class of net.minecraft.world.entity.ai.goal) as plain functions over a
// tick of its mob and a state of its own. docs/conventions/mob-ai.md, "Goals are rows", is the rule of this
// file: a mob type's goals are generated rows (gen::mobs::kRows), a kind is entered once here (kGoalOps), and
// the selector (ai/selector.hpp) does not know who entered a row.
//
// The functions are vanilla's methods: can_use (canUse - asked last, because it draws), can_continue
// (canContinueToUse; none: can_use), start, stop, tick. `state`: the goal object's fields, a POD that is
// zeroed when the mind is made. A goal does through the game what anything does through the game
// (mob-ai.md, "What a goal may do"), and after what may make or remove an entity asks for its row again.
#pragma once

#include "ai/navigation.hpp"
#include "ai/random_pos.hpp"
#include "ai/selector.hpp"
#include "server/game.hpp"

#include PROTO_GEN_MOBS_HPP

namespace server {

namespace mobs = proto::gen::mobs;

// One mob's tick, to its mind: the game, whose mind it is, and what it reads of its body (ai::Self).
struct Game::MobTick {
    Game& g;
    u32 slot;
    u32 row;  // of this tick's entity: rows move (after anything that may create or remove an entity: by_slot again)
    ai::Mind& mind;
    const mobs::Mob& type;
    ai::Self self;
    ai::NavEnv env;
    // RandomSource of the mob: the game's generator, in the form vanilla draws.
    u32 next_int(u32 bound) { return g.random_int(bound); }
    float next_float() { return g.random_float(); }
    double next_double() { return g.random_double(); }
    ai::Random random() {
        return {&g, [](void* game, u32 bound) { return static_cast<Game*>(game)->random_int(bound); },
                [](void* game) { return static_cast<Game*>(game)->random_float(); },
                [](void* game) { return static_cast<Game*>(game)->random_double(); }};
    }
};

// EntityGetter.getNearestPlayer(conditions, mob, x, y, z): of the players `selector` takes and the conditions
// allow, the nearest to (x, y, z) - the first of two as near. kNone: there is none.
template <class Selector>
u32 Game::nearest_player(const MobTick& t, const Targeting& how, double x, double y, double z, Selector&& selector) {
    u32 found = kNone;
    double best = -1.0;
    const auto look = [&](u32 pi) {
        // (The selector first, as TargetingConditions has it: it is the cheap question here too.)
        if (!selector(pi) || !can_target(t, pi, how)) return;
        const double dx = ents_.x[pi] - x, dy = ents_.y[pi] - y, dz = ents_.z[pi] - z;
        const double d = dx * dx + dy * dy + dz * dz;
        if (best == -1.0 || d < best) best = d, found = pi;
    };
    // Within a range of 32 blocks or less, whoever may be taken is among the players near the mob's chunk.
    if (how.range > 0.0 && how.range <= 32.0) {
        for (const u32 pi : players_near(chunk_of(t.self.x), chunk_of(t.self.z)).players) look(pi);
    } else {
        const u32 np = static_cast<u32>(players_.size());
        for (u32 pi = 0; pi < np; ++pi) look(pi);
    }
    return found;
}
// ---- what a mob's classes keep beside its goals (Animal.inLove, Chicken.eggTime): plain data behind the mind,
// before the states of its rows, in the order of kOwnStates for the ported classes of its type's chain. Zeroed
// with the mind; what a class makes of it then is Game::mob_made.
struct AgeableOwn {       // AgeableMob
    u8 forced_age_timer;  // forcedAgeTimer: the forty ticks a baby that was fed sparkles for
    u8 age_lock_timer;    // ageLockParticleTimer: ...and one a golden dandelion was used on (and its cooldown)
};
struct AnimalOwn {    // Animal
    u64 love_until;   // inLove, as the pass over the entities in which it is over (the mind's kInLove says: look)
    Uuid love_cause;  // loveCause: the player whose hand it was
    bool has_cause;
};
struct ChickenOwn {  // Chicken
    u64 egg_at;      // eggTime, as the pass over the entities in which it lays; kNever while it is not counted (a baby)
    i32 egg_time;    // ...and what was left of it when the count stopped
};
struct OwnState {
    u32 cls;  // gen::mobs::kClass*
    u16 size;
};
inline constexpr OwnState kOwnStates[] = {{mobs::kClassAgeableMob, sizeof(AgeableOwn)},
                                          {mobs::kClassAnimal, sizeof(AnimalOwn)},
                                          {mobs::kClassChicken, sizeof(ChickenOwn)}};
// Where a class's state is behind a mind of a type of these classes; with no class: where the rows' states begin.
constexpr u32 own_offset(u32 classes, u32 cls = 0) {
    u32 at = 0;
    for (const OwnState& s : kOwnStates) {
        if (s.cls == cls) return at;
        if (classes & s.cls) at += (s.size + 7u) & ~7u;
    }
    return at;
}
template <class T>
ALWAYS_INLINE T& own(ai::Mind& mind, u32 cls) {
    return *reinterpret_cast<T*>(mind.state() + own_offset(mobs::kMobs[mobs::kMobOf[mind.type]].classes, cls));
}
template <class T>
ALWAYS_INLINE const T& own(const ai::Mind& mind, u32 cls) {
    return own<T>(const_cast<ai::Mind&>(mind), cls);
}
// Whether a mind is one of a type that has this class in its chain.
ALWAYS_INLINE bool is_a(const ai::Mind& mind, u32 cls) { return (mobs::kMobs[mobs::kMobOf[mind.type]].classes & cls) != 0; }

struct GoalOps {
    using Row = mobs::GoalRow;
    bool (*can_use)(Game::MobTick& t, const Row& row, void* state) = nullptr;
    bool (*can_continue)(Game::MobTick& t, const Row& row, void* state) = nullptr;  // none: can_use
    void (*start)(Game::MobTick& t, const Row& row, void* state) = nullptr;
    void (*stop)(Game::MobTick& t, const Row& row, void* state) = nullptr;
    void (*tick)(Game::MobTick& t, const Row& row, void* state) = nullptr;
    u16 state_size = 0;
    // What making the goal does to its mob (a FloatGoal: "mob.getNavigation().setCanFloat(true)").
    void (*made)(ai::Mind& mind, const Row& row) = nullptr;
};
// By kind (gen::mobs::kGoal*). A kind that is left out has no functions, and its rows never run.
extern const GoalOps kGoalOps[mobs::kGoalKinds];

// The goals, by family (a friend of the game: what a goal reads is the game's).
struct Goals {
    using Row = mobs::GoalRow;
    using T = Game::MobTick;
    static float walk_value(void* ctx, proto::BlockPos pos);
    static ai::PosAsk pos_ask(T& t);
    // ---- goals_idle.cpp: what a mob does that is after nothing
    static bool float_can_use(T& t, const Row& row, void* state);
    static void float_tick(T& t, const Row& row, void* state);
    static void float_made(ai::Mind& mind, const Row& row);
    static bool panic_can_use(T& t, const Row& row, void* state);
    static bool panic_can_continue(T& t, const Row& row, void* state);
    static void panic_start(T& t, const Row& row, void* state);
    static void panic_stop(T& t, const Row& row, void* state);
    static bool tempt_can_use(T& t, const Row& row, void* state);
    static void tempt_start(T& t, const Row& row, void* state);
    static void tempt_stop(T& t, const Row& row, void* state);
    static void tempt_tick(T& t, const Row& row, void* state);
    static bool stroll_can_use(T& t, const Row& row, void* state);
    static bool stroll_can_continue(T& t, const Row& row, void* state);
    static void stroll_start(T& t, const Row& row, void* state);
    static void stroll_stop(T& t, const Row& row, void* state);
    static bool look_at_player_can_use(T& t, const Row& row, void* state);
    static bool look_at_player_can_continue(T& t, const Row& row, void* state);
    static void look_at_player_start(T& t, const Row& row, void* state);
    static void look_at_player_stop(T& t, const Row& row, void* state);
    static void look_at_player_tick(T& t, const Row& row, void* state);
    static bool look_around_can_use(T& t, const Row& row, void* state);
    static bool look_around_can_continue(T& t, const Row& row, void* state);
    static void look_around_start(T& t, const Row& row, void* state);
    static void look_around_tick(T& t, const Row& row, void* state);
    // ---- goals_animals.cpp: what an animal does for being one
    static bool breed_can_use(T& t, const Row& row, void* state);
    static bool breed_can_continue(T& t, const Row& row, void* state);
    static void breed_stop(T& t, const Row& row, void* state);
    static void breed_tick(T& t, const Row& row, void* state);
    static bool follow_parent_can_use(T& t, const Row& row, void* state);
    static bool follow_parent_can_continue(T& t, const Row& row, void* state);
    static void follow_parent_start(T& t, const Row& row, void* state);
    static void follow_parent_stop(T& t, const Row& row, void* state);
    static void follow_parent_tick(T& t, const Row& row, void* state);
    static bool eat_block_can_use(T& t, const Row& row, void* state);
    static bool eat_block_can_continue(T& t, const Row& row, void* state);
    static void eat_block_start(T& t, const Row& row, void* state);
    static void eat_block_stop(T& t, const Row& row, void* state);
    static void eat_block_tick(T& t, const Row& row, void* state);
    static const u16 kBreedState, kFollowParentState, kEatBlockState;  // the sizes of their states (kGoalOps)
};

}  // namespace server
