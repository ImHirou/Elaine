// SPDX-License-Identifier: GPL-3.0-or-later
// The bat (net.minecraft.world.entity.ambient.Bat, 26.3): it hangs from a whole block until somebody comes near, that block goes
// or something hurts it, and flies about until it finds another. It has no goals: customServerAiStep is all it thinks. What is
// its class's own, behind its hooks (docs/conventions/mob-ai.md, "A class's hooks"): that, isResting and setResting,
// getAmbientSound, hurtServer, add / readAdditionalSaveData, its constructor. The arithmetic of its flight is
// server/mobs/bats.hpp; what its tick does to its body, and that nobody pushes it, physics (docs/conventions/physics.md, "What
// flies": phys::Body::hangs is what this sets); how loud and how high it is heard, gen_damage; where it comes by itself,
// gen_spawning.
#include "server/mobs/bats.hpp"
#include "server/mobs/class_hooks.hpp"

#include "nbt/nbt.hpp"
#include "server/save/tag_values.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_SPAWNING_HPP

namespace server {

using namespace proto;
namespace ed = proto::gen::entity_data;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr i64 kResting = 1;                  // FLAG_RESTING, of DATA_ID_FLAGS
constexpr u32 kLevelEventBatLiftoff = 1025;  // LevelEvent.SOUND_BAT_LIFTOFF

// BlockState.isRedstoneConductor.
bool holds_a_bat(world::BlockState s) { return (gen::spawning::kState[s] & gen::spawning::kConductor) != 0; }

}  // namespace

struct Bat;
template <>
struct ClassCode<Bat> {
    static bool resting(const Game& g, u32 row) { return (g.ents_.shown(row, ed::bat::kIdFlags) & kResting) != 0; }
    // What its body goes by, whenever the flag is another. (Its tick, and its thought at rest, go on from here: a bat that hangs
    // is at rest, and one that lets go is not.)
    static void hang(Game& g, u32 row) {
        const u32 slot = g.ents_.slot[row];
        g.movers_[slot].body.hangs = resting(g, row);
        g.wake(slot);
    }
    static void set_resting(Game& g, u32 row, bool on) {
        if (g.ents_.set_shown_flag(row, ed::bat::kIdFlags, kResting, on)) hang(g, row);
    }

    // "if (!level.isClientSide()) setResting(true)": whatever is made of no tag begins so - a tag without `BatFlags` says that it
    // flies.
    static void made(Game& g, ai::Mind& m) { set_resting(g, g.ents_.by_slot(m.slot), true); }
    static void loaded(Game& g, u32 row, ai::Mind&, const nbt::Tag& tag) {
        g.ents_.set_shown(row, ed::bat::kIdFlags, static_cast<i8>(byte_or(tag, "BatFlags", 0)));
        hang(g, row);
    }
    static void write(const Game& g, u32 row, const ai::Mind&, nbt::Writer& w, bool all) {
        if (const i64 flags = g.ents_.shown(row, ed::bat::kIdFlags); all || flags != 0)
            w.put_byte("BatFlags", static_cast<i8>(flags));
    }

    // customServerAiStep. (Its "zza = 0.5f" is not here: MoveControl.tick, which comes behind it and has nowhere to go, says
    // "setZza(0)" before anything reads it.)
    static void step(Game::MobTick& t) {
        Game& g = t.g;
        const BlockPos pos{floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)};
        const bool roof = holds_a_bat(g.world_.block(pos.x, pos.y + 1, pos.z));
        if (resting(g, t.row)) {
            if (roof) {
                if (t.next_int(200) == 0) t.self.head_yaw = static_cast<float>(t.next_int(360));
                // "level.getNearestPlayer(BAT_RESTING_TARGETING, this)": forNonCombat().range(4.0)
                if (g.nearest_player(t, {.range = 4.0}, t.self.x, t.self.y, t.self.z, [](u32) { return true; }) == kNone) return;
            }
            set_resting(g, t.row, false);
            const entity::Cold* c = g.ents_.cold(t.row);
            if (!(c && (c->bits & entity::cold::kSilent))) g.level_event(kLevelEventBatLiftoff, pos, 0);
            return;
        }
        BatOwn& o = own<BatOwn>(t.mind, mobs::kClassBat);
        if (o.has_target &&
            (!world::is_air(g.world_.block(o.target.x, o.target.y, o.target.z)) || o.target.y <= g.world_.min_y()))
            o.has_target = false;
        const double at[3] = {t.self.x, t.self.y, t.self.z};
        if (!o.has_target || t.next_int(30) == 0 || bats::there(o.target, at)) {
            // "BlockPos.containing(getX() + random.nextInt(7) - random.nextInt(7), getY() + random.nextInt(6) - 2.0, getZ() +
            // random.nextInt(7) - random.nextInt(7))"
            const auto draw = [&](u32 bound) { return static_cast<double>(t.next_int(bound)); };
            double x = at[0] + draw(7);
            x = x - draw(7);
            const double y = at[1] + draw(6) - 2.0;
            double z = at[2] + draw(7);
            z = z - draw(7);
            o.target = {floor_int(x), floor_int(y), floor_int(z)};
            o.has_target = true;
        }
        double vel[3] = {g.ents_.vx[t.row], g.ents_.vy[t.row], g.ents_.vz[t.row]};
        bats::fly(at, vel, o.target);
        g.ents_.vx[t.row] = vel[0], g.ents_.vy[t.row] = vel[1], g.ents_.vz[t.row] = vel[2];
        t.self.yaw = bats::turned(t.self.yaw, vel);
        if (t.next_int(100) == 0 && roof) set_resting(g, t.row, true);
    }

    // getAmbientSound: "if (isResting() && random.nextInt(4) != 0) return null"
    static u32 ambient(Game& g, u32 row, const ai::Mind&, u32 sound) {
        return resting(g, row) && g.random_int(4) != 0 ? u32{mobs::kNoSound} : sound;
    }

    // hurtServer: what hurts it wakes it - and nothing that does not (isInvulnerableTo, which is asked first).
    static bool hurt(Game& g, u32 row, const entity::DamageSource& source, float damage) {
        if (g.invulnerable_to_base(row, source) || g.immune_to(row, source)) return false;
        if (resting(g, row)) set_resting(g, row, false);
        return g.hurt_living(row, source, damage);
    }
};

constinit const ClassHooks kHooksBat = {.step = ClassCode<Bat>::step,
                                        .ambient = ClassCode<Bat>::ambient,
                                        .hurt = ClassCode<Bat>::hurt,
                                        .made = ClassCode<Bat>::made,
                                        .loaded = ClassCode<Bat>::loaded,
                                        .write = ClassCode<Bat>::write};

}  // namespace server
