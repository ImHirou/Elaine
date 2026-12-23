// SPDX-License-Identifier: GPL-3.0-or-later
// The ravager (net.minecraft.world.entity.monster.Ravager, 26.3): what is its class's own beside its goals (tools/mcgen/mobs/
// raiders.py), each function named for the method it follows:
//   Ravager.aiStep                         how fast it is; the leaves it breaks, or it jumps; its three counts
//   Ravager.isImmobile, hasLineOfSight     having struck, stunned, or gathering its breath it stands - and in the last two
//                                          it sees nobody
//   Ravager.doHurtTarget, getAttackBoundingBox    its blow
//   Ravager.blockedByItem                  a shield that stopped one: it is stunned, or throws who holds it
//   Ravager.roar                           whoever is within four blocks is hurt and thrown
//   Ravager.updateControlFlags             a raider that rides it leaves it its own mind
//   Ravager.add / readAdditionalSaveData
//   CropBlock.entityInside, PitcherCropBlock.entityInside    what grows where it goes is broken
// Elsewhere: that it walks through leaves as if none were there (its malus of PathType.LEAVES: gen_mobs.MALUS), who rides one of
// a raid (Game::spawn_wave), that it stands in no liquid where it spawns (gen_spawning.OBSTRUCTION). A player is thrown by the
// roar on its own client (entity event 69: applyRoarKnockbackClient), and the dizziness of one that is stunned is a client's
// (stunEffect: its draws make a particle, which a server's level drops).
#include <algorithm>
#include <vector>

#include "server/mobs/class_hooks.hpp"
#include "server/mobs/jockeys.hpp"

#include "base/among.hpp"
#include "phys/physics.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace block_kind = proto::gen::block_kind;
namespace dmg = proto::gen::damage;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr double kBaseSpeed = 0.3, kAttackSpeed = 0.35;         // BASE_MOVEMENT_SPEED, ATTACK_MOVEMENT_SPEED
constexpr i32 kAttackDuration = 10, kStunDuration = 40;         // ATTACK_DURATION, STUN_DURATION
constexpr i32 kBreath = 20, kRoarsAt = 10;                      // "roarTick = 20"; "if (roarTick == 10) roar()"
constexpr u8 kStartAttacking = 4, kStunned = 39, kRoared = 69;  // EntityEvent.*, RAVAGER_STUNNED, RAVAGER_ROARED

}  // namespace

struct Ravager;
template <>
struct ClassCode<Ravager> {
    static RavagerOwn& of(ai::Mind& m) { return own<RavagerOwn>(m, mobs::kClassRavager); }
    static const RavagerOwn& of(const ai::Mind& m) { return own<RavagerOwn>(m, mobs::kClassRavager); }

    // isImmobile: "super.isImmobile() || attackTick > 0 || stunnedTick > 0 || roarTick > 0"
    static bool immobile(const Game& g, u32 row) {
        if (g.dead_or_dying(row)) return true;
        const ai::Mind* m = g.mind_of(g.ents_.slot[row]);
        return m && (of(*m).attack_tick > 0 || of(*m).stunned_tick > 0 || of(*m).roar_tick > 0);
    }

    // hasLineOfSight: "stunnedTick > 0 || roarTick > 0 ? false : super.hasLineOfSight(target)"
    static bool sees(const Game& g, u32 row) {
        const ai::Mind* m = g.mind_of(g.ents_.slot[row]);
        return !m || !(of(*m).stunned_tick > 0 || of(*m).roar_tick > 0);
    }

    // updateControlFlags: "noController = !(getControllingPassenger() instanceof Mob) || getControllingPassenger().is(
    // EntityTypeTags.RAIDERS)" - and beside Mob's three flags TARGET, which no goal of its goalSelector has.
    static u8 controls(const Game& g, u32, u32 by, bool in_boat) {
        const u32 type = by == kNone ? 0 : g.ents_.type[by];
        const bool steered = by != kNone && gen::entity_type::kInfo[type].mob && !base::among(mobs::raiders::kRaidersTag, type);
        return static_cast<u8>(jockeys::flags_denied(steered, in_boat) | (steered ? ai::kFlagTarget : 0));
    }

    // doHurtTarget: "attackTick = 10; level.broadcastEntityEvent(this, 4); playSound(RAVAGER_ATTACK, 1.0f, 1.0f); return
    // super.doHurtTarget(level, target)"
    static bool attack(Game::MobTick& t, u32 target) {
        of(t.mind).attack_tick = kAttackDuration;
        t.g.entity_event(t.row, kStartAttacking);
        t.g.mob_play_sound(t.row, gen::sound::kEntityRavagerAttack, 1.0f, 1.0f);
        return t.g.hurt_target(t, target);
    }

    // getAttackBoundingBox: "super.getAttackBoundingBox(horizontalExpansion).deflate(0.05, 0.0, 0.05)"
    static void attack_box(const Game&, u32, world::Aabb& box) { box = world::inflated(box, -0.05, -0.0, -0.05); }

    // strongKnockback: four blocks a tick over how far off that one is, and a little up
    static void throw_off(Game& g, u32 row, u32 who) {
        const double xd = g.ents_.x[who] - g.ents_.x[row], zd = g.ents_.z[who] - g.ents_.z[row];
        const double dd = std::max(xd * xd + zd * zd, 0.001);
        g.push(who, xd / dd * 4.0, 0.2, zd / dd * 4.0);
    }

    // blockedByItem: "if (roarTick == 0)" - by a coin it is stunned, and the two are pushed apart, or the defender is thrown;
    // "defender.syncVelocity = true" either way.
    static void blocked_by_item(Game& g, u32 row, u32 defender, const entity::DamageSource&, float, bool) {
        ai::Mind* m = g.mind_of(g.ents_.slot[row]);
        if (!m || of(*m).roar_tick != 0) return;
        if (g.random_double() < 0.5) {
            of(*m).stunned_tick = kStunDuration;
            g.mob_play_sound(row, gen::sound::kEntityRavagerStunned, 1.0f, 1.0f);
            g.entity_event(row, kStunned);
            g.push_by(defender, row);
        } else {
            throw_off(g, row, defender);
        }
        g.mark_hurt(defender);
    }

    // roar: everybody that lives about it, but another ravager - and, where mobs may not grieve, an armor stand: six points for
    // who is no illager, and thrown, whoever it is. (A player is, by its own client.)
    static void roar(Game& g, u32 slot) {
        u32 row = g.ents_.by_slot(slot);
        if (!g.alive(row)) return;
        std::vector<entity::Handle> about;
        g.living_in(world::inflated(g.box_of(row), 4.0, 4.0, 4.0), about);
        entity::DamageSource source;  // damageSources().mobAttack(this)
        source.type = dmg::kMobAttack;
        source.cause = source.direct = slot;
        for (const entity::Handle h : about) {
            u32 who = g.ents_.resolve(h);
            if (who == kNone || !g.alive(who)) continue;
            const u32 type = g.ents_.type[who];
            if (type == gen::entity_type::kRavager || (type == gen::entity_type::kArmorStand && !g.mob_griefing_)) continue;
            if (!listed(mobs::kIllagers, type)) {
                g.hurt(who, source, 6.0f);
                who = g.ents_.resolve(h);
                if ((row = g.ents_.by_slot(slot)) == kNone) return;
            }
            if (who != kNone && who >= g.players_.size()) throw_off(g, row, who);
        }
        g.game_event_of(events::kEntityAction, row);
        g.entity_event(row, kRoared);
    }

    // CropBlock.entityInside, PitcherCropBlock.entityInside: "entity instanceof Ravager && mob_griefing -> destroyBlock(pos,
    // true, entity)", of every such block its box was in on the way of this tick. (No other class of mob is asked: phys tells the
    // blocks of nobody that they do not mind.) False: it is gone.
    static bool tramples(Game& g, u32 slot) {
        const auto grows = [&](BlockPos at) {
            const u8 kind = world::block_info_of(g.world_.block(at.x, at.y, at.z)).kind;
            return kind == block_kind::kCrop || kind == block_kind::kPitcherCrop;
        };
        // (Which of them are crops is asked of all of them first: what breaks one may ask physics for something else, whose
        // scratch the cells are in.)
        std::vector<BlockPos> crops;
        phys::World w = g.phys_world(slot);
        for (const auto& [x, y, z] : phys::cells_passed(w, g.kind_of(slot, g.ents_.by_slot(slot)), g.movers_[slot].body))
            if (UNLIKELY(grows({x, y, z}))) crops.push_back({x, y, z});
        for (const BlockPos at : crops) {
            if (!grows(at)) continue;  // (the other half of a pitcher crop went with the first)
            g.break_block(at, true, Game::kUpdateLimit, g.ents_.by_slot(slot));
            if (g.ents_.by_slot(slot) == kNone) return false;
        }
        return true;
    }

    // What stands in its way: "bb = getBoundingBox().inflate(0.2)", every block of leaves in it broken - and where none was, it
    // jumps, if it stands. False: it is gone. `jumped`: it did.
    static bool breaks_through(Game& g, u32 slot, bool& jumped) {
        u32 row = g.ents_.by_slot(slot);
        const world::Aabb bb = world::inflated(g.box_of(row), 0.2, 0.2, 0.2);
        const i32 lo[3] = {floor_int(bb.min[0]), floor_int(bb.min[1]), floor_int(bb.min[2])};
        const i32 hi[3] = {floor_int(bb.max[0]), floor_int(bb.max[1]), floor_int(bb.max[2])};
        bool destroyed = false;
        for (i32 z = lo[2]; z <= hi[2]; ++z)
            for (i32 y = lo[1]; y <= hi[1]; ++y)
                for (i32 x = lo[0]; x <= hi[0]; ++x) {
                    if (world::block_info_of(g.world_.block(x, y, z)).kind != block_kind::kLeaves) continue;
                    destroyed |= g.break_block({x, y, z}, true, Game::kUpdateLimit, g.ents_.by_slot(slot));
                    if (g.ents_.by_slot(slot) == kNone) return false;
                }
        phys::Body& body = g.movers_[slot].body;
        if (destroyed || !body.on_ground) return true;
        row = g.ents_.by_slot(slot);
        phys::Motion m = g.motion_of(row);
        phys::jump_from_ground(g.phys_world(slot), g.kind_of(slot, row), m, body);
        g.store_motion(row, m, body);
        return jumped = true;
    }

    // aiStep, behind "super.aiStep()" - whose applyEffectsFromBlocks tells the crops. Its speed goes a tenth of the way a tick to
    // what it should be, and is nought at once while it may not move: written where that makes it another alone.
    static bool after(Game& g, u32 slot, u32 row, ai::Mind& m) {
        if (g.dead_or_dying(row)) return false;  // (no block is told of one that is not alive: Entity.checkInsideBlocks)
        const bool griefs = g.mob_griefing_;
        const bool moved = !g.movers_[slot].asleep;  // (what rests where it was has nothing new about it: a block wakes it)
        if (griefs && moved && !tramples(g, slot)) return false;
        row = g.ents_.by_slot(slot);
        if (g.dead_or_dying(row)) return false;
        RavagerOwn& o = of(m);
        bool busy = o.attack_tick > 0 || o.stunned_tick > 0 || o.roar_tick > 0;
        const double base = g.ents_.attrs.base(slot, attr::kMovementSpeed);
        // "Mth.lerp(0.1, baseValue, maxSpeed)"
        const double speed = busy ? 0.0 : base + 0.1 * ((g.target_of(row, m) != kNone ? kAttackSpeed : kBaseSpeed) - base);
        if (UNLIKELY(speed != base)) {
            g.change_attribute(row, attr::kMovementSpeed,
                               [&](entity::Attributes& at, u32 s) { at.set_base(s, attr::kMovementSpeed, speed); });
            busy = true;
        }
        if (UNLIKELY(moved && griefs && g.movers_[slot].body.horizontal_collision) && !breaks_through(g, slot, busy))
            return false;
        if (o.roar_tick > 0 && --o.roar_tick == kRoarsAt) {
            roar(g, slot);
            if (g.ents_.by_slot(slot) == kNone) return false;
        }
        if (o.attack_tick > 0) --o.attack_tick;
        if (o.stunned_tick > 0 && --o.stunned_tick == 0) {
            g.mob_play_sound(g.ents_.by_slot(slot), gen::sound::kEntityRavagerRoar, 1.0f, 1.0f);
            o.roar_tick = kBreath;
        }
        return busy;
    }

    // Ravager.registerGoals, of the villagers it is after: "(target, level) -> !target.isBaby()"
    static bool is_prey(const Game& g, u32 who) { return g.age_of(who) >= 0; }

    static void loaded(Game&, u32, ai::Mind& m, const nbt::Tag& tag) {
        RavagerOwn& o = of(m);
        o.attack_tick = int_or(tag, "AttackTick", 0);
        o.stunned_tick = int_or(tag, "StunTick", 0);
        o.roar_tick = int_or(tag, "RoarTick", 0);
    }
    static void write(const Game&, u32, const ai::Mind& m, nbt::Writer& w, bool all) {
        const RavagerOwn& o = of(m);
        if (all || o.attack_tick != 0) w.put_int("AttackTick", o.attack_tick);
        if (all || o.stunned_tick != 0) w.put_int("StunTick", o.stunned_tick);
        if (all || o.roar_tick != 0) w.put_int("RoarTick", o.roar_tick);
    }
};

constinit const ClassHooks kHooksRavager = {
    .immobile = ClassCode<Ravager>::immobile,
    .controls = ClassCode<Ravager>::controls,
    .after = ClassCode<Ravager>::after,
    .sees = ClassCode<Ravager>::sees,
    .attack = ClassCode<Ravager>::attack,
    .attack_box = ClassCode<Ravager>::attack_box,
    .blocked_by_item = ClassCode<Ravager>::blocked_by_item,
    .loaded = ClassCode<Ravager>::loaded,
    .write = ClassCode<Ravager>::write,
};

bool kSelectFnRavagerPrey(const Game::MobTick& t, u32 who) { return ClassCode<Ravager>::is_prey(t.g, who); }

}  // namespace server
