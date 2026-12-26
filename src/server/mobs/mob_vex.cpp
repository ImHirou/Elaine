// SPDX-License-Identifier: GPL-3.0-or-later
// The vex (net.minecraft.world.entity.monster.Vex, 26.3), which an evoker calls three of (mob_evoker.cpp), each function named
// for the method it follows:
//   Vex.VexMoveControl            it flies straight at where it wants to be, through whatever is there
//   Vex.VexChargeAttackGoal       now and then at the eyes of whom it is after, and hits as it goes through
//   Vex.VexRandomMoveGoal         else a way about the block it was called to
//   Vex.VexCopyOwnerTargetGoal    whom its owner is after, it is after too
//   Vex.tick                      it falls no more; what was called has half a minute to two, then withers: a point a second
//   Vex.getOwner, setOwner        whose it is, for good: Game::owner_ref, owner_of (tame.cpp)
//   Vex.finalizeSpawn             a sword, which it never leaves
//   Vex.getLightLevelDependentMagicValue
//                                 it is its own light, and so never idle for long (Monster.updateNoActionTime)
// Its goals are rows (tools/mcgen/mobs/vex.py). What is in its way and is not: gen_physics.FLIES. It never flaps where anybody
// hears it: it has no physics while it moves, and Entity.move is over before processFlappingMovement for what has none.
//
// Not as in vanilla: an owner who went to another dimension is nobody here (owner_of), and there somebody still
// (Level.getEntityInAnyDimension). Vexes left behind copy no target of theirs, and are no illager's friends.
#include "ai/control.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/vexes.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP

namespace server {

using namespace proto;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr u32 kCharging = 1;  // FLAG_IS_CHARGING, of DATA_FLAGS_ID

}  // namespace

struct Vex;
template <>
struct ClassCode<Vex> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;

    static VexOwn& own_of(ai::Mind& m) { return own<VexOwn>(m, mobs::kClassVex); }

    static bool charging(const Game& g, u32 row) { return g.ents_.shown_flag(row, ed::vex::kFlags, kCharging); }
    static void set_charging(Game& g, u32 row, bool on) { g.ents_.set_shown_flag(row, ed::vex::kFlags, kCharging, on); }

    // "setWantedPosition(eyes.x, eyes.y, eyes.z, 1.0)", of its own control
    static void go_for(T& t, u32 target) {
        const Game& g = t.g;
        const double eyes =
            target < g.players_.size() ? g.eye_y(target) : g.ents_.y[target] + static_cast<double>(g.size_of(target).eyes);
        ai::set_wanted_position(t.mind, g.ents_.x[target], eyes, g.ents_.z[target], 1.0);
    }

    // ---- VexMoveControl.tick: a twentieth of a block a tick faster, by its speed, the way it wants to go; and nearer to it than
    // it is large - the mean of its three sides - it is there, and half as fast. It is turned to whom it is after, or the way it
    // goes.
    static void move_control(T& t) {
        ai::Mind& m = t.mind;
        if (m.move_op != ai::kMoveTo) return;
        Game& g = t.g;
        const world::Aabb box = world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height);
        const double size =
            ((box.max[0] - box.min[0]) + (box.max[1] - box.min[1]) + (box.max[2] - box.min[2])) / 3.0;  // AABB.getSize
        const double pos[3] = {t.self.x, t.self.y, t.self.z};
        double vel[3] = {g.ents_.vx[t.row], g.ents_.vy[t.row], g.ents_.vz[t.row]};
        const bool goes = vexes::steer(pos, m.wanted, m.speed_modifier, size, vel);
        g.ents_.vx[t.row] = vel[0], g.ents_.vy[t.row] = vel[1], g.ents_.vz[t.row] = vel[2];
        if (!goes) {
            m.move_op = ai::kMoveWait;
            return;
        }
        const u32 target = g.target_of(t.row, m);
        const float yaw = target == kNone ? vexes::towards(vel[0], vel[2])
                                          : vexes::towards(g.ents_.x[target] - t.self.x, g.ents_.z[target] - t.self.z);
        if (std::isfinite(yaw)) t.self.yaw = yaw;  // Entity.setYRot
        m.body_yaw = t.self.yaw;
    }

    // ---- VexChargeAttackGoal

    static bool charge_can_use(T& t, const Row&, void*) {
        Game& g = t.g;
        const u32 target = g.target_of(t.row, t.mind);
        if (target == kNone || t.way().move_op == ai::kMoveTo) return false;  // hasWanted
        if (t.next_int(static_cast<u32>(ai::reduced_tick_delay(7))) != 0) return false;
        return t.distance_sqr(target) > 4.0;
    }
    static bool charge_can_continue(T& t, const Row&, void*) {
        return t.way().move_op == ai::kMoveTo && charging(t.g, t.row) && t.g.target_of(t.row, t.mind) != kNone;
    }
    static void charge_start(T& t, const Row&, void*) {
        Game& g = t.g;
        if (const u32 target = g.target_of(t.row, t.mind); target != kNone) go_for(t, target);
        set_charging(g, t.row, true);
        if (!g.silent(t.row))
            g.play_sound(gen::sound::kEntityVexCharge, gp::kEntity[entity_type::kVex].sound_source, t.self.x, t.self.y, t.self.z,
                         1.0f, 1.0f);
    }
    static void charge_stop(T& t, const Row&, void*) { set_charging(t.g, t.row, false); }
    static void charge_tick(T& t, const Row&, void*) {
        Game& g = t.g;
        const u32 target = g.target_of(t.row, t.mind);
        if (target == kNone) return;
        const world::Aabb box = world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height);
        if (world::intersects(box, g.box_of(target))) {
            g.mob_attack(t, target);
            if (t.row != kNone) set_charging(g, t.row, false);
        } else if (t.distance_sqr(target) < 9.0) {
            go_for(t, target);
        }
    }

    // ---- VexRandomMoveGoal

    static bool move_can_use(T& t, const Row&, void*) {
        return t.way().move_op != ai::kMoveTo && t.next_int(static_cast<u32>(ai::reduced_tick_delay(7))) == 0;
    }
    static bool move_can_continue(T&, const Row&, void*) { return false; }
    // Of three blocks about the one it was called to - or the one it is in - the first with nothing in it, seven away at the most
    // and five up or down.
    static void move_tick(T& t, const Row&, void*) {
        const VexOwn& o = own_of(t.mind);
        const BlockPos from = o.has_bound ? o.bound : BlockPos{floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)};
        for (u32 attempt = 0; attempt < 3; ++attempt) {
            BlockPos at;
            at.x = java_add(from.x, static_cast<i32>(t.next_int(15)) - 7);
            at.y = java_add(from.y, static_cast<i32>(t.next_int(11)) - 5);
            at.z = java_add(from.z, static_cast<i32>(t.next_int(15)) - 7);
            // isEmptyBlock (over and under the world there is nothing; `bound_pos` may be any three numbers)
            const world::Dimension& w = t.g.world_;
            if (at.y >= w.min_y() && at.y <= w.max_y() && !world::is_air(w.block(at.x, at.y, at.z))) continue;
            const double x = static_cast<double>(at.x) + 0.5, y = static_cast<double>(at.y) + 0.5,
                         z = static_cast<double>(at.z) + 0.5;
            ai::set_wanted_position(t.mind, x, y, z, 0.25);
            if (t.g.target_of(t.row, t.mind) == kNone) ai::set_look_at(t.mind, x, y, z, 180.0f, 20.0f);
            return;
        }
    }

    // ---- VexCopyOwnerTargetGoal

    // "getOwner() instanceof Targeting owner && owner.getTarget() != null": whom a mob is after - a player is after nobody.
    static u32 owners_target(T& t) {
        Game& g = t.g;
        const u32 owner = own_of(t.mind).owner.some ? g.owner_of(t.row) : kNone;
        const ai::Mind* its = owner == kNone ? nullptr : g.mind_of(g.ents_.slot[owner]);
        return its ? g.target_of(owner, *its) : kNone;
    }
    // "canAttack(owner.getTarget(), copyOwnerTargeting)": forNonCombat().ignoreLineOfSight().ignoreInvisibilityTesting(), and
    // "mob.isWithinHome(target.blockPosition())".
    static bool copy_can_use(T& t, const Row&, void*) {
        const u32 target = owners_target(t);
        if (LIKELY(target == kNone)) return false;
        Game::Targeting how;
        how.line_of_sight = false, how.test_invisible = false;
        const entity::Store& e = t.g.ents_;
        return t.g.can_target(t, target, how) &&
               t.self.within_home(BlockPos{floor_int(e.x[target]), floor_int(e.y[target]), floor_int(e.z[target])});
    }
    static void copy_start(T& t, const Row&, void* state) {
        t.g.set_target(t.row, t.mind, owners_target(t));
        static_cast<TargetState*>(state)->unseen_ticks = 0;  // TargetGoal.start
    }

    // ---- its tick, its light, how it is made

    // Behind "super.tick()": "setNoGravity(true); if (hasLimitedLife && --limitedLifeTicks <= 0) { limitedLifeTicks = 20;
    // hurt(damageSources().starve(), 1.0f); }". (What it counts is counted of one that hangs still, too.)
    static bool after(Game& g, u32, u32 row, ai::Mind& m) {
        if (UNLIKELY(!g.movers_[m.slot].body.no_gravity)) g.set_no_gravity(row, true);
        VexOwn& o = own_of(m);
        if (vexes::withers(o.limited, o.life)) g.hurt(row, entity::damage_of(dmg::kStarve), 1.0f);
        return false;
    }
    static bool under_way(const Game&, u32, const ai::Mind& m) { return own<VexOwn>(m, mobs::kClassVex).limited; }
    static void goes_on(T& t) { after(t.g, t.slot, t.row, t.mind); }

    static float brightness(const Game&, u32) { return 1.0f; }

    // "populateDefaultEquipmentSlots(random, difficulty); populateDefaultEquipmentEnchantments(level, random, difficulty); return
    // super.finalizeSpawn(...)": before Mob's.
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        const u32 row = g.ents_.by_slot(slot);
        const mobs::ClassMask classes = mobs::kMobs[mobs::kMobOf[entity_type::kVex]].classes;
        const float special =
            g.special_multiplier({floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])});
        if (g.populate_equipment(slot, classes, special) && g.enchant_spawn_equipment(slot, classes, special))
            g.finalize_shared(slot, group, reason);
    }
    // "setItemSlot(EquipmentSlot.MAINHAND, new ItemStack(Items.IRON_SWORD)); setDropChance(EquipmentSlot.MAINHAND, 0.0f)"
    static bool equip(Game& g, u32 slot, float) {
        g.set_mob_item(g.ents_.by_slot(slot), item::equip::kMainhand, ItemStack(gen::item::kIronSword, 1));
        const u32 row = g.ents_.by_slot(slot);
        if (row == kNone) return false;
        g.ents_.make_cold(row).drop_chance[item::equip::kMainhand] = 0.0f;
        return true;
    }

    // ---- what is kept of it

    // "boundOrigin = input.read("bound_pos", BlockPos.CODEC).orElse(null); input.getInt("life_ticks").ifPresentOrElse(
    // this::setLimitedLife, () -> hasLimitedLife = false); owner = EntityReference.read(input, "owner")"
    static void loaded(Game&, u32, ai::Mind& m, const nbt::Tag& tag) {
        VexOwn& o = own_of(m);
        i32 at[3];
        o.has_bound = three_ints(tag.get("bound_pos"), at);
        if (o.has_bound) o.bound = {at[0], at[1], at[2]};
        const nbt::Tag life = tag.get("life_ticks");
        o.limited = life.numeric();
        if (o.limited) o.life = life.int_value();
        o.owner = {};
        o.owner.some = uuid_of(tag.get("owner"), o.owner.id);
    }
    static void write(const Game&, u32, const ai::Mind& m, nbt::Writer& w, bool) {
        const VexOwn& o = own<VexOwn>(m, mobs::kClassVex);
        if (o.has_bound) {
            const i32 at[3] = {o.bound.x, o.bound.y, o.bound.z};
            w.put_int_array("bound_pos", at);
        }
        if (o.limited) w.put_int("life_ticks", o.life);
        if (o.owner.some) put_uuid(w, "owner", o.owner.id);
    }
};
using VexCode = ClassCode<Vex>;

constinit const ClassHooks kHooksVex = {.move_control = VexCode::move_control,
                                        .after = VexCode::after,
                                        .under_way = VexCode::under_way,
                                        .goes_on = VexCode::goes_on,
                                        .brightness = VexCode::brightness,
                                        .finalize = VexCode::finalize,
                                        .equip = VexCode::equip,
                                        .loaded = VexCode::loaded,
                                        .write = VexCode::write};
constinit const GoalOps kGoalOpsVexChargeAttack = {.can_use = VexCode::charge_can_use,
                                                   .can_continue = VexCode::charge_can_continue,
                                                   .start = VexCode::charge_start,
                                                   .stop = VexCode::charge_stop,
                                                   .tick = VexCode::charge_tick};
constinit const GoalOps kGoalOpsVexRandomMove = {
    .can_use = VexCode::move_can_use, .can_continue = VexCode::move_can_continue, .tick = VexCode::move_tick};
constinit const GoalOps kGoalOpsVexCopyOwnerTarget = {.can_use = VexCode::copy_can_use,
                                                      .can_continue = Goals::target_can_continue,
                                                      .start = VexCode::copy_start,
                                                      .stop = Goals::target_stop,
                                                      .state_size = sizeof(TargetState)};

}  // namespace server
