// SPDX-License-Identifier: GPL-3.0-or-later
// The tadpole (net.minecraft.world.entity.animal.frog: Tadpole, TadpoleAi; 26.3): a fish (server/mobs/mob_fish.cpp: how it
// flops on land, its goals) that thinks with a Brain besides - its rows are generated (tools/mcgen/mobs/tadpole.py) -, grows by a
// tick a tick, and is a frog a day after it hatched (server/blocks/eggs.cpp: frogspawn). Each function is named for the method it
// follows:
//   customServerAiStep, TadpoleAi.updateActivity     what it is at
//   aiStep, setAge, ageUp                            its age, and the frog
//   mobInteract, feed, setAgeLockedData              a hand on it: a slime ball, a golden dandelion, a bucket
//   fromBucket                                       that it stays, whoever is about
// How it moves is docs/conventions/physics.md, "What swims"; its age, that it is kept young, its tag and its bucket are
// server/items/mob_buckets.cpp.
#include <algorithm>

#include "server/mobs/class_hooks.hpp"

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace cold = entity::cold;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr i32 kTicksToBeFrog = 24000;  // Tadpole.ticksToBeFrog: "Math.abs(-24000)"
constexpr i32 kAgeLockTicks = 40;      // setAgeLockedData: "ageLockParticleTimer = 40"

}  // namespace

struct Tadpole;
template <>
struct ClassCode<Tadpole> {
    using T = Game::MobTick;

    static bool age_locked(const Game& g, u32 row) {
        const entity::Cold* c = g.ents_.cold(row);
        return c && (c->bits & cold::kAgeLocked);
    }

    // customServerAiStep, behind "getBrain().tick(level, this)": TadpoleAi.updateActivity.
    static void step(T& t) { ai::set_active_to_first_valid(*t.brain, *t.def, {t.def->type->update, t.def->type->update_count}); }

    // aiStep, behind AbstractFish's: "if (!isAgeLocked()) setAge(age + 1)" - and setAge: "if (age >= ticksToBeFrog) ageUp()".
    // (One whose tag, or whose bucket, says that it is old enough is a frog in vanilla as that is read, kept young or not; here
    // with its first tick.) Then whether it is kept young is seen for a while: AgeableMob.makeAgeLockedParticle.
    static bool after(Game& g, u32 slot, u32 row, ai::Mind& m) {
        const i32 was = g.figure(row);
        const i32 age = age_locked(g, row) ? was : java_add(was, 1);  // (the oldest there is wraps: it is asked before, too)
        if (UNLIKELY(was >= kTicksToBeFrog || age >= kTicksToBeFrog) && grow_up(g, slot, row)) return false;
        if (age != was) g.set_figure(row, age);
        if (i32& left = own<TadpoleOwn>(m, mobs::kClassTadpole).age_lock_timer; UNLIKELY(left > 0)) {
            g.show_age_lock(row, left);
            --left;
        }
        return false;  // (it is asked all of this again when it rests: think_at_rest)
    }

    // ageUp: "convertTo(EntityTypes.FROG, ConversionParams.single(this, false, false), frog -> { frog.finalizeSpawn(level,
    // level.getCurrentDifficultyAt(frog.blockPosition()), CONVERSION, null); frog.setPersistenceRequired();
    // frog.fudgePositionAfterSizeChange(getDimensions(getPose())); playSound(SoundEvents.TADPOLE_GROW_UP, 0.15f, 1.0f); })" - of
    // the kind that belongs to the biome it is in. False: there is no room for a frog, and it stays what it is.
    static bool grow_up(Game& g, u32, u32 row) {
        const double x = g.ents_.x[row], y = g.ents_.y[row], z = g.ents_.z[row];
        const PoseSize small = g.size_of(row);
        const entity::Cold* c = g.ents_.cold(row);
        const bool silent = c && (c->bits & cold::kSilent);
        const u32 slot = g.convert_mob(row, entity_type::kFrog, false, false);
        if (slot == kNone) return false;
        g.finalize_spawn(slot, nullptr, SpawnReason::kConversion);
        if (const u32 frog = g.ents_.by_slot(slot); frog != kNone) {
            g.ents_.make_cold(frog).bits |= cold::kPersistent;
            g.grown(frog, small);
            g.tracker_.created_as_it_is(frog);  // (nobody was shown it before it was all of this)
        }
        if (!silent)
            g.play_sound(gen::sound::kEntityTadpoleGrowUp, gen::physics::kEntity[entity_type::kTadpole].sound_source, x, y, z,
                         0.15f, 1.0f);
        return true;
    }

    // "fromBucket() { return true; }": AbstractFish.requiresCustomPersistence, removeWhenFarAway - it never goes for being far.
    static bool persists(const Game&, u32) { return true; }
    static bool stays(const Game&, u32, const ai::Mind&) { return true; }

    // mobInteract: its food, while it grows; a golden dandelion, which keeps it young or lets it grow again, and none for two
    // seconds after it; and then a fish's - a bucket of water takes it up.
    static bool interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) {
        const Game::Player& p = g.players_[pi];
        const ItemStack held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];  // (a copy: it changes)
        const u32 slot = g.ents_.slot[row];
        used = Game::Used::kSuccess;
        if (!held.empty() && is_food(mobs::kMobs[mobs::kMobOf[entity_type::kTadpole]], held.item()) && !age_locked(g, row)) {
            g.consume(pi, hand);  // usePlayerItem: "itemStack.consume(1, player)"
            // feed: "ageUp(AgeableMob.getSpeedUpSecondsWhenFeeding(getTicksLeftUntilAdult()))", a tenth of what it lacks: what it
            // comes to by food alone is never a frog. (Its sparks are its client's.)
            const i32 age = g.figure(row), left = std::max(0, java_sub(kTicksToBeFrog, age));
            g.set_figure(row, java_add(age, static_cast<i32>(static_cast<float>(left / 20) * 0.1f) * 20));
            return true;
        }
        if (ai::Mind* m = g.mind_of(slot); m && own<TadpoleOwn>(*m, mobs::kClassTadpole).age_lock_timer == 0 &&
                                           Game::can_lock_age(entity_type::kTadpole, held.empty() ? 0 : held.item())) {
            own<TadpoleOwn>(*m, mobs::kClassTadpole).age_lock_timer = kAgeLockTicks;
            g.lock_age(pi, row, hand);
            return true;
        }
        used = g.take_into_bucket(pi, row, hand, held);
        return used != Game::Used::kPass;
    }
};

using TadpoleCode = ClassCode<Tadpole>;

constinit const ClassHooks kHooksTadpole = {
    .step = TadpoleCode::step,
    .after = TadpoleCode::after,
    .stays = TadpoleCode::stays,
    .persists = TadpoleCode::persists,
    .interact = TadpoleCode::interact,
};

}  // namespace server
