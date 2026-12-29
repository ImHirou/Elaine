// SPDX-License-Identifier: GPL-3.0-or-later
// Entity physics against recordings of a vanilla server, and the collision code against itself.
//
// tests/unit/data/physics_vectors.bin is what tools/vanilla/physics_probe.py recorded on a vanilla
// 26.4 server: some hundreds of scenarios - an item thrown at a wall, a primed TNT on slime, an
// armor stand walking up a slab - each with the blocks it was built of and the state of its
// entities after every tick, read with /data get under /tick step: position, velocity,
// OnGround and fall_distance, as the eight bytes of each double. A scenario is replayed here on
// the same blocks at the same coordinates and compared bit for bit - nothing is "near enough".
// (One bit is not in the recording: the sign of a zero. NBT has a single zero.)
//
// The files' layout: recording.hpp.
#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <limits>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "base/live.hpp"
#include "entity/attributes.hpp"
#include "entity/damage.hpp"
#include "entity/store.hpp"
#include "phys/mth.hpp"
#include "phys/physics.hpp"
#include "proto/frame.hpp"
#include "world/block.hpp"
#include "world/collide.hpp"
#include "world/dimension.hpp"

#include "recording.hpp"
#include "states.hpp"

#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_PHYSICS_HPP

using namespace world;
using namespace recording;
namespace blk = proto::gen::block;
namespace gp = proto::gen::physics;
namespace entity_type = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;

namespace {

constexpr unsigned char kVectors[] = {
#embed "data/physics_vectors.bin"
};
constexpr unsigned char kFallingVectors[] = {
#embed "data/physics_falling.bin"
};
constexpr unsigned char kFluidVectors[] = {
#embed "data/physics_fluids.bin"
};
constexpr unsigned char kAttributeVectors[] = {
#embed "data/physics_attributes.bin"
};
constexpr unsigned char kHurtVectors[] = {
#embed "data/physics_hurt.bin"
};
constexpr unsigned char kEffectVectors[] = {
#embed "data/physics_effects.bin"
};
constexpr unsigned char kBubbleVectors[] = {
#embed "data/physics_bubbles.bin"
};
constexpr unsigned char kSnowVectors[] = {
#embed "data/physics_snow.bin"
};
constexpr unsigned char kCauldronVectors[] = {
#embed "data/physics_cauldrons.bin"
};
constexpr unsigned char kFireVectors[] = {
#embed "data/physics_fire.bin"
};
constexpr unsigned char kOrbVectors[] = {
#embed "data/physics_orbs.bin"
};
constexpr unsigned char kShotVectors[] = {
#embed "data/physics_shots.bin"
};
constexpr unsigned char kRocketVectors[] = {
#embed "data/physics_rockets.bin"
};

phys::Kind kind_of(const Scenario& s) {
    switch (s.kind) {
        case Kind::kItem: return phys::kItem;
        case Kind::kTnt: return phys::kTnt;
        case Kind::kFallingBlock: return phys::kFallingBlock;
        case Kind::kOrb: return phys::kOrb;
        case Kind::kShot:
            switch (s.type) {
                case entity_type::kArrow:
                case entity_type::kSpectralArrow: return phys::kArrow;
                case entity_type::kEnderPearl: return phys::kPearl;
                case entity_type::kSplashPotion:
                case entity_type::kLingeringPotion: return phys::kPotion;
                case entity_type::kExperienceBottle: return phys::kExperienceBottle;
                case entity_type::kFireworkRocket: return phys::kRocket;
                default: return phys::kThrown;
            }
        case Kind::kArmorStand:
        case Kind::kPig:
        case Kind::kLiving: break;
    }
    // What lives, as its type is - but for the attributes the scenario's tag gave it. They go the
    // way a tag's go in the game: into an entity's AttributeMap (AttributeInstance.apply), and
    // what a tick reads is what that answers.
    if (s.step_height < 0 && s.attributes.empty()) return phys::living_kind(s.type);
    entity::Store store;
    entity::Store::Moves moved;
    const u32 slot = store.slot[store.create(s.type, false, Uuid{1, 1}, 0, 0, 0, 0, 0, moved)];
    entity::Attributes& attributes = store.attrs;
    namespace attr = entity::attr;
    if (s.step_height >= 0) attributes.apply(slot, attr::kStepHeight, s.step_height, {});
    for (const auto& [name, base] : s.attributes) {
        const u32 a = entity::find_attribute(name);
        if (a == attr::kCount || !attributes.has(slot, a)) std::abort();
        attributes.apply(slot, a, base, {});
    }
    const auto value = [&](u32 a) { return attributes.value(slot, a); };
    return phys::living_kind(
        s.type, {value(attr::kGravity), value(attr::kStepHeight), value(attr::kFrictionModifier), value(attr::kAirDragModifier),
                 value(attr::kBounciness), value(attr::kWaterMovementEfficiency), value(attr::kMovementEfficiency),
                 value(attr::kBurningTime)});
}

float no_random(void*) {
    ADD_FAILURE() << "a recorded scenario drew from the entity's RandomSource";
    return 0.0f;
}

// What an orb may draw: only in the tick it ends in (lava throws it about, and takes the last of it).
float any_random(void*) { return 0.5f; }

// The whole recording, tick by tick, as the vanilla server ran it: every scenario's blocks in
// one world (what leaves its own platform lands on a neighbour's), every entity ticked in the
// order of its id. `diffs`: per scenario what first differs, empty if nothing does.
//
// `at_rest`: with what lies still not ticked in full (as server/entities/physics.cpp does it): an item
// that phys::item_rests() gets phys::item_rest_tick(), a living entity whose tick changed
// nothing is passed by - until a block within reach is set, or something pushes it. `rested`
// counts the ticks done that way: the recording is the same either way, or the rest is wrong.
void replay(const std::vector<Scenario>& scenarios, const Ticking& ticking, std::vector<std::string>& diffs, bool at_rest = false,
            u64* rested = nullptr) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    phys::Scratch scratch;
    phys::World world{dim, scratch};

    struct Live {
        const Scenario* sc;
        const Entity* ent;
        phys::Kind kind;
        phys::Motion m;
        phys::Body b;
        usize scenario;
        bool gone = false, done = false;
        bool asleep = false;
        phys::ItemRest rest{};
        i32 health = 5;          // ItemEntity.health, ExperienceOrb.health
        bool following = false;  // ExperienceOrb.followingPlayer: the bot, or nobody
        // What lives: its health, the breath it holds, the hits it counts down - as the game
        // keeps them (server/entities/damage.cpp), and deals a tick's hurts out to them (Game::tick_health).
        float life = 0, most = 0;
        i32 air = 300;
        i32 frozen = 0;  // Entity.getTicksFrozen
        entity::Vitals vitals = {};
        std::vector<entity::Active> effects = {};  // LivingEntity.activeEffects
        float rot[2] = {0, 0};                     // what flies: how it is turned, and what an arrow keeps
        phys::Arrow arrow{};
    };
    std::vector<Live> live;
    usize ticks = 0;
    diffs.assign(scenarios.size(), {});
    for (usize si = 0; si < scenarios.size(); ++si) {
        const Scenario& sc = scenarios[si];
        for (const BlockAtPos& b : sc.blocks) put(dim, b);
        for (const Entity& e : sc.entities) {
            Live l{&sc, &e, kind_of(sc), {}, {}, si};
            const State& s0 = e.states[0];
            for (u32 a = 0; a < 3; ++a) l.m.pos[a] = s0.pos[a], l.m.vel[a] = s0.vel[a];
            l.b.on_ground = sc.on_ground;  // OnGround:1b in the summon; what it stands on is not known yet
            // (What it wears is not in the file: the scenarios that put leather boots on it say so by their names.)
            l.b.leather_boots = sc.name.find("boots") != std::string::npos;
            l.b.no_gravity = sc.name.find("no_gravity") != std::string::npos;  // (...and so do those summoned with NoGravity)
            l.b.fire_ticks = s0.fire;                                          // Fire in the summon
            // Entity.fireImmune: the type's - and an item's stack may be one that does not burn.
            l.b.fire_immune = gp::kEntity[sc.type].fire_immune || sc.fireproof;
            l.effects = sc.effects;
            l.rot[0] = s0.rot[0], l.rot[1] = s0.rot[1];
            if (sc.lives) {  // Health and Air in the summon, or what its kind is made with
                l.life = s0.life, l.air = s0.air;
                l.most = static_cast<float>(entity::attr::kBase[entity::attr::kSupplierOf[sc.type]][entity::attr::kMaxHealth]);
            }
            dim.ticking(static_cast<i32>(std::floor(s0.pos[0])) >> 4, static_cast<i32>(std::floor(s0.pos[2])) >> 4);
            ticks = std::max(ticks, e.states.size());
            live.push_back(l);
        }
    }
    std::sort(live.begin(), live.end(), [](const Live& a, const Live& b) { return a.ent->id < b.ent->id; });
    // The ground about the bot: what is drawn to it crosses chunks nothing of the recording stands in.
    if (ticking.has_bot)
        for (i32 dx = -1; dx <= 1; ++dx)
            for (i32 dz = -1; dz <= 1; ++dz)
                dim.ticking((static_cast<i32>(std::floor(ticking.bot[0])) >> 4) + dx,
                            (static_cast<i32>(std::floor(ticking.bot[2])) >> 4) + dz);

    char text[512];
    for (u32 t = 1; t < ticks; ++t) {
        for (const Scenario& sc : scenarios) {
            for (const Event& e : sc.events) {
                if (e.tick != t - 1) continue;
                put(dim, e.block);
                for (Live& l : live)  // Game::wake_near
                    if (l.asleep && phys::block_in_reach(l.m, l.kind.width, l.kind.height, e.block.x, e.block.y, e.block.z))
                        l.asleep = false;
            }
        }
        for (Live& l : live) {
            if (t >= l.ent->states.size() || l.gone || l.done) continue;
            if (!ticking.at(l.m.pos[0], l.m.pos[2])) continue;  // it left the chunks that tick: it hangs where it is
            phys::Fate fate = phys::Fate::kStays;
            if (l.asleep) {
                if (rested) ++*rested;
                if (l.sc->kind == Kind::kItem)
                    phys::item_rest_tick(l.m.vel[0], l.m.vel[1], l.m.vel[2],
                                         static_cast<u32>(static_cast<i32>(t) + l.ent->id) & 3, l.rest);
                continue;
            }
            // Game::tick_living: what its effects say of how it moves, as this tick's turn at them leaves them.
            if (!l.effects.empty() || l.b.levitation || l.b.slow_falling || l.b.dolphins_grace || l.b.weaving) {
                const entity::Moving moving = entity::moving_after_tick(l.effects);
                l.b.levitation = moving.levitation, l.b.slow_falling = moving.slow_falling;
                l.b.dolphins_grace = moving.dolphins_grace, l.b.weaving = moving.weaving;
            }
            const phys::Motion before = l.m;
            const phys::Body body_before = l.b;
            bool pushed = false;
            switch (l.sc->kind) {
                case Kind::kItem:
                    fate = phys::item_tick(world, l.m, l.b, t, l.ent->id, no_random, nullptr);
                    // Game::tick_item: asked after a tick that tried the ground and left it where it was.
                    l.b.needs_sync = l.b.sync_position = false;
                    if (at_rest && fate == phys::Fate::kStays && ((static_cast<i32>(t) + l.ent->id) & 3) == 0 && l.b.on_ground &&
                        before.pos[0] == l.m.pos[0] && before.pos[1] == l.m.pos[1] && before.pos[2] == l.m.pos[2])
                        l.asleep = phys::item_rests(world, l.m, l.b, t, l.ent->id, l.rest);
                    break;
                case Kind::kTnt: phys::tnt_tick(world, l.m, l.b); break;
                case Kind::kOrb: {
                    // Game::orb_follows, of the one player a recording has: the one it follows while that
                    // is within eight blocks, the nearest within eight blocks otherwise.
                    const double dx = ticking.bot[0] - l.m.pos[0], dy = ticking.bot[1] - l.m.pos[1],
                                 dz = ticking.bot[2] - l.m.pos[2];
                    const double d2 = dx * dx + dy * dy + dz * dz;
                    l.following = ticking.has_bot && (l.following ? !(d2 > 64.0) : d2 < 64.0);
                    // "followingPlayer.getY() + (double) followingPlayer.getEyeHeight() / 2.0": a player on its feet
                    const double toward[3] = {ticking.bot[0], ticking.bot[1] + static_cast<double>(1.62f) / 2.0, ticking.bot[2]};
                    fate = phys::orb_tick(world, l.m, l.b, l.following ? toward : nullptr, 0, any_random, nullptr);
                    l.b.needs_sync = l.b.sync_position = false;
                    break;
                }
                case Kind::kShot: {
                    // Game::tick_shot with nobody about. What is thrown is gone where it hits (Snowball.onHit; a
                    // pearl nobody threw) - Projectile.hitTargetOrDeflectSelf: a block that is air by now is no hit.
                    if (l.sc->type == entity_type::kFireworkRocket) {
                        // (Game::tick_rocket, of one with no star in it: what it hits it goes along.)
                        phys::Flight f;
                        fate = phys::rocket_tick(world, l.m, l.b, l.sc->name.starts_with("rocket_shot_"), l.rot, f);
                    } else if (l.kind.width == phys::kArrow.width) {  // (a potion falls as fast as an arrow)
                        fate = phys::arrow_tick(world, l.m, l.b, l.arrow, l.rot, any_random, nullptr);
                    } else {
                        phys::Flight f;
                        fate = phys::throwable_tick(world, l.kind, l.m, l.b, l.rot, f);
                        if (f.block.hit && !is_air(dim.block(f.block.x, f.block.y, f.block.z))) fate = phys::Fate::kGone;
                    }
                    l.b.needs_sync = l.b.sync_position = false;
                    break;
                }
                case Kind::kFallingBlock: {
                    // FallingBlockEntity.tick as Game::tick_falling runs it: on the ground it is a block
                    // again, or broken - gone either way; in the air it is slowed (Entity.getAirDrag).
                    phys::falling_move(world, l.m, l.b);
                    if (l.b.on_ground) {
                        fate = phys::Fate::kGone;
                        break;
                    }
                    const double drag = static_cast<double>(0.98f);
                    for (double& v : l.m.vel) v = v * drag;
                    break;
                }
                case Kind::kArmorStand:
                case Kind::kLiving: fate = phys::living_tick(world, l.kind, l.m, l.b); break;
                case Kind::kPig: {
                    fate = phys::living_tick(world, l.kind, l.m, l.b);
                    // LivingEntity.pushEntities: every other pig whose box touches this one's pushes, and is pushed.
                    const Aabb mine = entity_box(l.m.pos[0], l.m.pos[1], l.m.pos[2], l.kind.width, l.kind.height);
                    for (Live& o : live) {
                        if (&o == &l || o.gone || o.sc != l.sc) continue;
                        if (!intersects(mine, entity_box(o.m.pos[0], o.m.pos[1], o.m.pos[2], o.kind.width, o.kind.height)))
                            continue;
                        double xa, za;
                        if (!phys::push_impulse(o.m.pos, l.m.pos, xa, za)) continue;  // doPush(o): o.push(this)
                        o.m.vel[0] = o.m.vel[0] + -xa, o.m.vel[1] = o.m.vel[1] + 0.0, o.m.vel[2] = o.m.vel[2] + -za;
                        l.m.vel[0] = l.m.vel[0] + xa, l.m.vel[1] = l.m.vel[1] + 0.0, l.m.vel[2] = l.m.vel[2] + za;
                        o.asleep = false;  // Game::push
                        pushed = true;
                    }
                    break;
                }
            }
            // What a tick tells of fire and lava is the game's to act on. An item has five points
            // of health (ItemEntity.hurtServer): a tick of burning takes one, every cell of lava it
            // is in four, and it is gone when none is left.
            // (A block of fire it lies in takes one, of soul fire two - of what burns at all.)
            const auto fire_damage = [&](u32 i) { return (l.b.soul_fire >> i & 1) ? 2 : 1; };
            if (l.sc->kind == Kind::kItem) {
                l.health -= l.b.burned ? 1 : 0;
                for (u32 i = 0; i < l.b.fire_hurts && !l.b.fire_immune; ++i) l.health -= fire_damage(i);
                l.health -= 4 * static_cast<i32>(l.b.lava_hurts);
                if (l.health <= 0) fate = phys::Fate::kGone;
            }
            // ...and so has an orb (ExperienceOrb.hurtServer; Game::tick_orb).
            if (l.sc->kind == Kind::kOrb) {
                l.health -= l.b.burned ? 1 : 0;
                for (u32 i = 0; i < l.b.fire_hurts; ++i) l.health -= fire_damage(i);
                for (u32 i = 0; i < l.b.lava_hurts && l.health > 0; ++i) l.health -= 4;
                if (l.health <= 0) fate = phys::Fate::kGone;
            }
            // (Game::tick_living: what a tick hurt, what counts a hit down, what holds its breath or has lost some, does not
            // rest.)
            const bool hurting =
                l.sc->lives &&
                (l.b.burned || l.b.lava_hurts || l.b.fire_hurts || (l.b.hurts & ~(phys::kEyesInWater | phys::kDry)) ||
                 l.b.landed || !l.vitals.at_rest() || l.b.freezes || l.frozen > 0 ||
                 l.air != static_cast<i32>(proto::gen::damage::kEntity[l.sc->type].max_air) ||
                 ((l.b.hurts & phys::kEyesInWater) &&
                  !(proto::gen::damage::kEntity[l.sc->type].flags & proto::gen::damage::kBreathesWater)));
            if (l.sc->lives && fate == phys::Fate::kStays) {
                // Game::tick_health, of the health alone: the tick's hurts in the order vanilla's tick
                // deals them out - Entity.baseTick (the fire it is on, the void), LivingEntity's (a
                // wall, its breath), its counters, then aiStep (the fall, the floor, the blocks it is
                // in, lava) - each through LivingEntity.hurtServer's arithmetic (entity/damage.hpp).
                namespace dmg = proto::gen::damage;
                const u8 facts = dmg::kEntity[l.sc->type].flags;
                const auto hurt = [&](u32 type, float amount) {
                    const u64 tags = dmg::kTypes[type].tags;
                    if ((tags & dmg::kTagIsFire) && l.b.fire_immune) return;  // Entity.isInvulnerableToBase
                    if ((tags & dmg::kTagIsFall) && (facts & dmg::kFallImmune)) return;
                    if (l.life <= 0.0f) return;  // isDeadOrDying
                    const entity::Taken taken =
                        entity::take_hit(l.vitals, entity::finite_damage(amount), (tags & dmg::kTagBypassesCooldown) != 0);
                    if (taken.hit != entity::Hit::kNone && taken.amount != 0.0f)
                        l.life = std::clamp(l.life - taken.amount, 0.0f, l.most);  // actuallyHurt: setHealth
                };
                const auto fall = [&](double distance, float modifier, u32 type) {  // LivingEntity.causeFallDamage
                    if (facts & dmg::kFallImmune) return;
                    const double* base = entity::attr::kBase[entity::attr::kSupplierOf[l.sc->type]];
                    const i32 damage = entity::fall_damage(distance, modifier, base[entity::attr::kSafeFallDistance],
                                                           base[entity::attr::kFallDamageMultiplier]);
                    if (damage > 0) hurt(type, static_cast<float>(damage));
                };
                if (l.b.burned) hurt(dmg::kOnFire, 1.0f);
                if (l.b.hurts & phys::kHurtBelowWorld) hurt(dmg::kOutOfWorld, 4.0f);
                if (l.life > 0.0f) {
                    if (l.b.hurts & phys::kHurtInWall) hurt(dmg::kInWall, 1.0f);
                    const i32 most_air = dmg::kEntity[l.sc->type].max_air;
                    if ((l.b.hurts & phys::kEyesInWater) &&
                        !(facts & dmg::kBreathesWater)) {  // (no bubble column, no oxygen_bonus)
                        if (--l.air <= -20) {
                            l.air = 0;
                            hurt(dmg::kDrown, 2.0f);
                        }
                    } else if (l.air < most_air) {
                        l.air = std::min(l.air + 4, most_air);
                    }
                }
                if (l.vitals.hurt_time > 0) --l.vitals.hurt_time;  // LivingEntity.baseTick's end
                if (l.vitals.cooldown > 0) --l.vitals.cooldown;
                if (l.b.landed) {  // Block.fallOn
                    const gp::Material& on = gp::kMaterials[gp::kState[l.b.landed_on] >> gp::kMaterialShift];
                    const double far = l.b.landed_distance;
                    switch (on.fall) {
                        case gp::kFallHay:
                        case gp::kFallHoney: fall(far, 0.2f, dmg::kFall); break;
                        case gp::kFallSlime:
                        case gp::kFallPowderSnow: break;
                        case gp::kFallStalagmite: fall(far + 2.5, 2.0f, dmg::kStalagmite); break;
                        default: fall(far * static_cast<double>(1.0f - on.fall_reduction), 1.0f, dmg::kFall);
                    }
                }
                if (l.b.hurts & phys::kHurtHotFloor) hurt(dmg::kHotFloor, 1.0f);
                if (l.b.hurts & phys::kHurtCactus) hurt(dmg::kCactus, 1.0f);
                if (l.b.hurts & phys::kHurtBerries) hurt(dmg::kSweetBerryBush, 1.0f);
                for (u32 i = 0; i < l.b.fire_hurts; ++i) hurt(dmg::kInFire, static_cast<float>(fire_damage(i)));
                for (u32 i = 0; i < l.b.lava_hurts; ++i) hurt(dmg::kLava, 4.0f);
                // Game::tick_frost: a tick of frost for each step in powder snow, two off out of it, and a
                // point every fortieth tick of the life of what is frozen through (a recording begins
                // with its entities' lives).
                const bool can_freeze = !(facts & dmg::kFreezeImmune);
                if (can_freeze) l.frozen = std::min(140, l.frozen + l.b.freezes);
                if (l.b.ignited) l.frozen = 0;
                if (!l.b.in_powder_snow || !can_freeze) l.frozen = std::max(0, l.frozen - 2);
                if (t % 40 == 0 && l.frozen >= 140 && can_freeze) hurt(dmg::kFreeze, 1.0f);
                if (l.life <= 0.0f) fate = phys::Fate::kGone;  // (dying: found by no selector, so by no recording)
            }
            // LivingEntity.tickEffects, of what none of these effects does by the tick: each a tick less,
            // what lay under one that ended in its place, one that is over gone (Game::tick_effects).
            const bool affected = !l.effects.empty();
            for (usize i = 0; i < l.effects.size();) {
                entity::Active& a = l.effects[i];
                bool keep = a.now.remaining();
                if (keep) {
                    a.tick_down();
                    a.downgrade();
                    keep = a.now.remaining();
                }
                if (keep)
                    ++i;
                else
                    l.effects.erase(l.effects.begin() + static_cast<std::ptrdiff_t>(i));
            }
            l.b.burned = l.b.extinguished = false, l.b.splashed = 0, l.b.splash_volume = 0, l.b.lava_hurts = 0;
            l.b.fire_hurts = 0, l.b.soul_fire = 0;
            l.b.hurts = 0, l.b.landed = false;
            l.b.freezes = 0, l.b.ignited = false, l.b.melted = 0;
            l.gone = fate == phys::Fate::kGone;
            // Game::tick_living: a tick that changed nothing, and nobody pushing.
            if (at_rest && !l.gone && l.kind.living && !pushed && body_before.on_ground && before.vel[0] == 0 &&
                before.vel[2] == 0 && phys::same_state(before, body_before, l.m, l.b) && !hurting && !affected)
                l.asleep = true;
        }
        for (Live& l : live) {
            if (t >= l.ent->states.size() || l.done) continue;
            const State& want = l.ent->states[t];
            if (want.gone || l.gone) {
                if (want.gone != l.gone) {
                    std::snprintf(text, sizeof text, "tick %u, entity %d: %s", t, l.ent->id,
                                  want.gone ? "vanilla discarded it" : "discarded here only");
                    if (diffs[l.scenario].empty()) diffs[l.scenario] = text;
                }
                l.done = true;
                continue;
            }
            bool same = l.b.on_ground == want.on_ground && same_double(l.b.fall_distance, want.fall);
            for (u32 a = 0; a < 3; ++a)
                same = same && same_double(l.m.pos[a], want.pos[a]) && same_double(l.m.vel[a], want.vel[a]);
            if (l.sc->burns)
                same = same && l.b.fire_ticks == want.fire &&
                       ((l.sc->kind != Kind::kItem && l.sc->kind != Kind::kOrb) || l.health == want.health);
            if (l.sc->lives && !(l.life == want.life && l.air == want.air && l.vitals.hurt_time == want.hurt_time)) {
                std::snprintf(text, sizeof text,
                              "tick %u, entity %d:\n      vanilla health %.9g air %d hurt time %d\n      here    health %.9g air "
                              "%d hurt time %d",
                              t, l.ent->id, static_cast<double>(want.life), want.air, want.hurt_time, static_cast<double>(l.life),
                              l.air, l.vitals.hurt_time);
                if (diffs[l.scenario].empty()) diffs[l.scenario] = text;
                l.done = true;
                continue;
            }
            if (l.sc->kind == Kind::kShot &&
                !(same && std::bit_cast<u32>(l.rot[0]) == std::bit_cast<u32>(want.rot[0]) &&
                  std::bit_cast<u32>(l.rot[1]) == std::bit_cast<u32>(want.rot[1]) && l.arrow.in_ground == want.in_ground &&
                  l.arrow.shake == want.shake && l.arrow.life == want.arrow_life)) {
                std::snprintf(
                    text, sizeof text,
                    "tick %u, entity %d:\n"
                    "      vanilla pos (%.17g, %.17g, %.17g) vel (%.17g, %.17g, %.17g) rot (%.9g, %.9g) fire %d in ground "
                    "%d shake %d life %d\n"
                    "      here    pos (%.17g, %.17g, %.17g) vel (%.17g, %.17g, %.17g) rot (%.9g, %.9g) fire %d in ground "
                    "%d shake %d life %d",
                    t, l.ent->id, want.pos[0], want.pos[1], want.pos[2], want.vel[0], want.vel[1], want.vel[2],
                    static_cast<double>(want.rot[0]), static_cast<double>(want.rot[1]), want.fire, want.in_ground, want.shake,
                    want.arrow_life, l.m.pos[0], l.m.pos[1], l.m.pos[2], l.m.vel[0], l.m.vel[1], l.m.vel[2],
                    static_cast<double>(l.rot[0]), static_cast<double>(l.rot[1]), l.b.fire_ticks, l.arrow.in_ground,
                    l.arrow.shake, l.arrow.life);
                if (diffs[l.scenario].empty()) diffs[l.scenario] = text;
                l.done = true;
                continue;
            }
            if (same) continue;
            std::snprintf(
                text, sizeof text,
                "tick %u, entity %d:\n"
                "      vanilla pos (%.17g, %.17g, %.17g) vel (%.17g, %.17g, %.17g) ground %d fall %.17g fire %d health %d\n"
                "      here    pos (%.17g, %.17g, %.17g) vel (%.17g, %.17g, %.17g) ground %d fall %.17g fire %d health %d",
                t, l.ent->id, want.pos[0], want.pos[1], want.pos[2], want.vel[0], want.vel[1], want.vel[2], want.on_ground,
                want.fall, want.fire, want.health, l.m.pos[0], l.m.pos[1], l.m.pos[2], l.m.vel[0], l.m.vel[1], l.m.vel[2],
                l.b.on_ground, l.b.fall_distance, l.b.fire_ticks,
                l.sc->kind == Kind::kItem || l.sc->kind == Kind::kOrb ? l.health : 0);
            if (diffs[l.scenario].empty()) diffs[l.scenario] = text;
            l.done = true;  // what follows a difference is not worth reading
        }
    }
}

}  // namespace

// Mth.sin(double): "SIN[(int) ((long) (i * 10430.378350470453 + 0.5) & 65535L)]" of what is not under nought, and "-SIN[...]" of
// "-i" of what is: the nearest step of the table, the same on both sides - of a way a tag turned something by as well, which may
// be any float. (long) of what no long holds is the nearest that one does, and nought of what is no number.
TEST(Physics, TheSineOfAnyNumber) {
    constexpr double kStep = 1.0 / 10430.378350470453;
    EXPECT_EQ(phys::mth_sin(0.0), 0.0f);
    EXPECT_EQ(phys::mth_cos(0.0), 1.0f);
    for (const i32 i : {1, 5000, 16383, 20000, 40000}) {
        const double at = static_cast<double>(i) * kStep;
        EXPECT_EQ(phys::mth_sin(at + 0.49 * kStep), phys::sin_table()[i]) << i;
        EXPECT_EQ(phys::mth_sin(at - 0.49 * kStep), phys::sin_table()[i]) << i;
        EXPECT_EQ(phys::mth_sin(-at - 0.49 * kStep), -phys::sin_table()[i]) << i;
        EXPECT_EQ(phys::mth_cos(at + 0.49 * kStep), phys::sin_table()[(i + 16384) & 65535]) << i;
        EXPECT_EQ(phys::mth_cos(-at + 0.49 * kStep), phys::sin_table()[(i + 16384) & 65535]) << i;
    }
    // A quarter, a half, three quarters of a turn: what a sine is there, and no float beside it.
    EXPECT_EQ(phys::mth_sin(1.5707963267948966), 1.0f);
    EXPECT_EQ(phys::mth_sin(3.141592653589793), 0.0f);
    EXPECT_EQ(phys::mth_cos(1.5707963267948966), 0.0f);
    EXPECT_EQ(phys::mth_sin(4.71238898038469), -1.0f);
    EXPECT_EQ(phys::mth_sin(-1.5707963267948966), -1.0f);
    EXPECT_EQ(phys::mth_sin(1e30), phys::sin_table()[65535]);  // of the largest long all the low bits are ones
    EXPECT_EQ(phys::mth_sin(-1e30), -phys::sin_table()[65535]);
    EXPECT_EQ(phys::mth_cos(1e30), phys::sin_table()[65535]);
    EXPECT_EQ(phys::mth_sin(std::numeric_limits<double>::quiet_NaN()), 0.0f);
    // 2^50 steps of the table: a long holds them, and they are whole turns.
    EXPECT_EQ(phys::mth_sin(0x1.0p50 / 10430.378350470453), phys::sin_table()[0]);
    // The last double a long holds is 1024 short of 2^63, and its low sixteen bits are taken like any other's.
    EXPECT_EQ(phys::sin_index(0x1.0p63 - 1024.0), 65536u - 1024u);
    EXPECT_EQ(phys::sin_index(-(0x1.0p63 - 1024.0)), 1024u);
    EXPECT_EQ(phys::sin_index(0x1.0p63), 65535u);
    EXPECT_EQ(phys::sin_index(-0x1.0p63), 0u);
}

TEST(Physics, WhatLiesStillIsNotTickedAndComesOutTheSame) {
    Ticking ticking;
    const std::vector<Scenario> scenarios = load_vectors(ticking, kVectors);
    std::vector<std::string> diffs;
    u64 rested = 0;
    replay(scenarios, ticking, diffs, true, &rested);
    u32 failed = 0;
    for (usize i = 0; i < scenarios.size(); ++i) {
        if (diffs[i].empty()) continue;
        ++failed;
        ADD_FAILURE() << scenarios[i].name << ": " << diffs[i];
    }
    EXPECT_GT(rested, 2000u) << "nothing came to rest: the test tests nothing";
    std::printf("            %llu ticks of entities at rest, %u scenarios differ\n", static_cast<unsigned long long>(rested),
                failed);
}

TEST(Physics, ReplaysWhatAVanillaServerRecorded) {
    Ticking ticking;
    const std::vector<Scenario> scenarios = load_vectors(ticking, kVectors);
    ASSERT_GT(scenarios.size(), 300u);
    std::vector<std::string> diffs;
    replay(scenarios, ticking, diffs);
    u32 states = 0, failed = 0;
    for (usize i = 0; i < scenarios.size(); ++i) {
        for (const Entity& e : scenarios[i].entities) states += static_cast<u32>(e.states.size());
        if (diffs[i].empty()) continue;
        ++failed;
        ADD_FAILURE() << scenarios[i].name << ": " << diffs[i];
    }
    std::printf("            %zu scenarios, %u recorded states, %u scenarios differ\n", scenarios.size(), states, failed);
}

TEST(Physics, ReplaysTheFallingBlocksAVanillaServerRecorded) {
    Ticking ticking;
    const std::vector<Scenario> scenarios = load_vectors(ticking, kFallingVectors);
    ASSERT_GE(scenarios.size(), 12u);
    std::vector<std::string> diffs;
    replay(scenarios, ticking, diffs);
    u32 states = 0, failed = 0, landed = 0;
    for (usize i = 0; i < scenarios.size(); ++i) {
        for (const Entity& e : scenarios[i].entities) {
            states += static_cast<u32>(e.states.size());
            landed += e.states.back().gone;
        }
        if (diffs[i].empty()) continue;
        ++failed;
        ADD_FAILURE() << scenarios[i].name << ": " << diffs[i];
    }
    EXPECT_GE(landed, 10u) << "hardly any of them came down: the recording is of something else";
    std::printf("            %zu scenarios, %u recorded states, %u scenarios differ\n", scenarios.size(), states, failed);
}

// What a living entity's own attributes make of its tick: gravity of every kind, a step that is
// none or three blocks, friction and drag that count for more or for nothing, one that bounces
// off the ground, a wall and what is overhead, water and soul sand that slow it less, a fire
// that lasts as long as its burning_time says.
TEST(Physics, ReplaysTheAttributesAVanillaServerRecorded) {
    Ticking ticking;
    const std::vector<Scenario> scenarios = load_vectors(ticking, kAttributeVectors);
    ASSERT_GE(scenarios.size(), 50u);
    std::vector<std::string> diffs;
    replay(scenarios, ticking, diffs);
    u32 states = 0, failed = 0;
    for (usize i = 0; i < scenarios.size(); ++i) {
        EXPECT_FALSE(scenarios[i].attributes.empty()) << scenarios[i].name;
        for (const Entity& e : scenarios[i].entities) states += static_cast<u32>(e.states.size());
        if (diffs[i].empty()) continue;
        ++failed;
        ADD_FAILURE() << scenarios[i].name << ": " << diffs[i];
    }
    std::printf("            %zu scenarios, %u recorded states, %u scenarios differ\n", scenarios.size(), states, failed);
    // ...and the same with what lies still passed by.
    std::vector<std::string> rested_diffs;
    u64 rested = 0;
    replay(scenarios, ticking, rested_diffs, true, &rested);
    for (usize i = 0; i < scenarios.size(); ++i)
        if (!rested_diffs[i].empty()) ADD_FAILURE() << scenarios[i].name << " (at rest): " << rested_diffs[i];
    EXPECT_GT(rested, 500u);
}

// What a tick takes of something that has health: a fall from every height onto every kind of
// floor, lava and the fire it leaves, the water over its eyes, a wall around its head, the void,
// magma, a cactus, a berry bush, powder snow - its health, its air and its flinch tick by tick, down to the
// tick it dies in.
// What effects do to how something moves: levitation in the place of falling, slow falling - and
// the fall that is none - dolphin's grace in water, weaving in a cobweb; each for as long as it
// lasts, and what lies under one when it ends.
TEST(Physics, ReplaysTheEffectsAVanillaServerRecorded) {
    Ticking ticking;
    const std::vector<Scenario> scenarios = load_vectors(ticking, kEffectVectors);
    ASSERT_GE(scenarios.size(), 20u);
    std::vector<std::string> diffs;
    replay(scenarios, ticking, diffs);
    u32 states = 0, failed = 0, affected = 0;
    for (usize i = 0; i < scenarios.size(); ++i) {
        affected += !scenarios[i].effects.empty();
        for (const Entity& e : scenarios[i].entities) states += static_cast<u32>(e.states.size());
        if (diffs[i].empty()) continue;
        ++failed;
        ADD_FAILURE() << scenarios[i].name << ": " << diffs[i];
    }
    EXPECT_GE(affected, 20u);
    std::printf("            %zu scenarios, %u recorded states, %u scenarios differ\n", scenarios.size(), states, failed);
    // ...and the same with what lies still passed by: nothing that has an effect does.
    std::vector<std::string> rested_diffs;
    replay(scenarios, ticking, rested_diffs, true, nullptr);
    for (usize i = 0; i < scenarios.size(); ++i)
        if (!rested_diffs[i].empty()) ADD_FAILURE() << scenarios[i].name << " (at rest): " << rested_diffs[i];
}

TEST(Physics, ReplaysTheHurtsAVanillaServerRecorded) {
    Ticking ticking;
    const std::vector<Scenario> scenarios = load_vectors(ticking, kHurtVectors);
    ASSERT_GE(scenarios.size(), 30u);
    std::vector<std::string> diffs;
    replay(scenarios, ticking, diffs);
    u32 states = 0, failed = 0, died = 0, hurt = 0;
    for (usize i = 0; i < scenarios.size(); ++i) {
        EXPECT_TRUE(scenarios[i].lives) << scenarios[i].name;
        for (const Entity& e : scenarios[i].entities) {
            states += static_cast<u32>(e.states.size());
            died += e.states.back().gone;
            hurt += !e.states.back().gone && e.states.back().life < e.states.front().life;
        }
        if (diffs[i].empty()) continue;
        ++failed;
        ADD_FAILURE() << scenarios[i].name << ": " << diffs[i];
    }
    EXPECT_GE(died, 3u) << "nothing died: the recording is of something else";
    EXPECT_GE(hurt, 15u) << "hardly anything was hurt";
    std::printf("            %zu scenarios, %u recorded states, %u scenarios differ\n", scenarios.size(), states, failed);
    // ...and the same with what lies still passed by: what is hurt, or holds its breath, does not rest.
    std::vector<std::string> rested_diffs;
    u64 rested = 0;
    replay(scenarios, ticking, rested_diffs, true, &rested);
    for (usize i = 0; i < scenarios.size(); ++i)
        if (!rested_diffs[i].empty()) ADD_FAILURE() << scenarios[i].name << " (at rest): " << rested_diffs[i];
}

// What is in water and lava, and on fire: sinking, floating up, carried by a current, lifted out
// against a bank, lit and put out - and an item's health, down to the tick it is gone in.
TEST(Physics, ReplaysTheFluidsAVanillaServerRecorded) {
    Ticking ticking;
    const std::vector<Scenario> scenarios = load_vectors(ticking, kFluidVectors);
    ASSERT_GE(scenarios.size(), 40u);
    std::vector<std::string> diffs;
    replay(scenarios, ticking, diffs);
    u32 states = 0, failed = 0, burned = 0;
    for (usize i = 0; i < scenarios.size(); ++i) {
        for (const Entity& e : scenarios[i].entities) {
            states += static_cast<u32>(e.states.size());
            burned += e.states.back().gone;
        }
        if (diffs[i].empty()) continue;
        ++failed;
        ADD_FAILURE() << scenarios[i].name << ": " << diffs[i];
    }
    EXPECT_GE(burned, 3u) << "no item burned: the recording is of something else";
    std::printf("            %zu scenarios, %u recorded states, %u scenarios differ\n", scenarios.size(), states, failed);
}

// Columns of bubbles: what is in one is carried up or pulled down, and thrown out or pulled under where air is over
// its cell (BubbleColumnBlock.entityInside) - items, a primed TNT, armor stands, a giant; under a lid; in and out of
// one column sideways.
TEST(Physics, ReplaysTheBubblesAVanillaServerRecorded) {
    Ticking ticking;
    const std::vector<Scenario> scenarios = load_vectors(ticking, kBubbleVectors);
    ASSERT_GE(scenarios.size(), 18u);
    std::vector<std::string> diffs;
    replay(scenarios, ticking, diffs);
    u32 states = 0, failed = 0;
    for (usize i = 0; i < scenarios.size(); ++i) {
        for (const Entity& e : scenarios[i].entities) states += static_cast<u32>(e.states.size());
        if (diffs[i].empty()) continue;
        ++failed;
        ADD_FAILURE() << scenarios[i].name << ": " << diffs[i];
    }
    std::printf("            %zu scenarios, %u recorded states, %u scenarios differ\n", scenarios.size(), states, failed);
}

// Powder snow, to who it is something to (world::Who): what has fallen far lands on nine tenths of it and sinks in
// the tick after, a falling block lands on it, an endermite and an armor stand in leather boots walk on it - and
// everything else sinks, held.
TEST(Physics, ReplaysThePowderSnowAVanillaServerRecorded) {
    for (const bool lazily : {false, true}) {
        Ticking ticking;
        const std::vector<Scenario> scenarios = load_vectors(ticking, kSnowVectors);
        ASSERT_GE(scenarios.size(), 19u);
        std::vector<std::string> diffs;
        u64 rested = 0;
        replay(scenarios, ticking, diffs, lazily, &rested);
        u32 states = 0, failed = 0;
        for (usize i = 0; i < scenarios.size(); ++i) {
            for (const Entity& e : scenarios[i].entities) states += static_cast<u32>(e.states.size());
            if (diffs[i].empty()) continue;
            ++failed;
            ADD_FAILURE() << scenarios[i].name << (lazily ? " (what may rest resting): " : ": ") << diffs[i];
        }
        std::printf("            %zu scenarios, %u recorded states, %u scenarios differ\n", scenarios.size(), states, failed);
    }
}

// A block of fire, of what has no life (BaseFireBlock.entityInside; physics_probe.py: the scenarios named
// block_fire_): an item loses a point of its five for every block of fire it lies in - two for soul fire - and burns
// on behind a fire it fell through; one that no fire hurts lies there; primed TNT. (An armor stand breaks in one:
// the game's, run.py.) Ticked in full, and with what may rest resting: an item that lies in a fire does not.
TEST(Physics, ReplaysTheFireAVanillaServerRecorded) {
    for (const bool lazily : {false, true}) {
        Ticking ticking;
        const std::vector<Scenario> scenarios = load_vectors(ticking, kFireVectors);
        ASSERT_GE(scenarios.size(), 9u);
        std::vector<std::string> diffs;
        u64 rested = 0;
        replay(scenarios, ticking, diffs, lazily, &rested);
        u32 states = 0, failed = 0, burned = 0;
        for (usize i = 0; i < scenarios.size(); ++i) {
            for (const Entity& e : scenarios[i].entities) {
                states += static_cast<u32>(e.states.size());
                burned += e.states.back().gone;
            }
            if (diffs[i].empty()) continue;
            ++failed;
            ADD_FAILURE() << scenarios[i].name << (lazily ? " (what may rest resting): " : ": ") << diffs[i];
        }
        EXPECT_GE(burned, 4u) << "no item burned up: the recording is of something else";
        std::printf("            %zu scenarios, %u recorded states, %u scenarios differ\n", scenarios.size(), states, failed);
    }
}

// Cauldrons, to what is in them (physics_probe.py: the scenarios named block_cauldron_): water and snow put a fire
// out - what is in the cauldron's shape with what it holds, at the first level too - lava lights one and burns an
// item up, and what lies or stands on the rim is in none of it.
TEST(Physics, ReplaysTheCauldronsAVanillaServerRecorded) {
    for (const bool lazily : {false, true}) {
        Ticking ticking;
        const std::vector<Scenario> scenarios = load_vectors(ticking, kCauldronVectors);
        ASSERT_GE(scenarios.size(), 14u);
        std::vector<std::string> diffs;
        u64 rested = 0;
        replay(scenarios, ticking, diffs, lazily, &rested);
        u32 states = 0, failed = 0, gone = 0;
        for (usize i = 0; i < scenarios.size(); ++i) {
            for (const Entity& e : scenarios[i].entities) {
                states += static_cast<u32>(e.states.size());
                gone += e.states.back().gone;
            }
            if (diffs[i].empty()) continue;
            ++failed;
            ADD_FAILURE() << scenarios[i].name << (lazily ? " (what may rest resting): " : ": ") << diffs[i];
        }
        EXPECT_GE(gone, 1u) << "no item burned up in a cauldron of lava: the recording is of something else";
        std::printf("            %zu scenarios, %u recorded states, %u scenarios differ\n", scenarios.size(), states, failed);
    }
}

// Experience orbs (ExperienceOrb.tick): the fall at their own gravity and the bounce at its end, a throw, ice, slime,
// honey, a wall, a cobweb; the way up under water and a current; fire and lava and the five points they take; and
// the pull of a player within eight blocks - on the ground, through the air, into reach and out of it.
TEST(Physics, ReplaysTheOrbsAVanillaServerRecorded) {
    Ticking ticking;
    const std::vector<Scenario> scenarios = load_vectors(ticking, kOrbVectors);
    ASSERT_GE(scenarios.size(), 35u);
    ASSERT_TRUE(ticking.has_bot);
    std::vector<std::string> diffs;
    replay(scenarios, ticking, diffs);
    u32 states = 0, failed = 0, gone = 0, followed = 0;
    for (usize i = 0; i < scenarios.size(); ++i) {
        EXPECT_EQ(scenarios[i].kind, Kind::kOrb) << scenarios[i].name;
        for (const Entity& e : scenarios[i].entities) {
            states += static_cast<u32>(e.states.size());
            gone += e.states.back().gone;
            // Drawn to the bot: nearer to it at the end than at the beginning.
            const auto far = [&](const State& s) {
                return std::hypot(s.pos[0] - ticking.bot[0], s.pos[1] - ticking.bot[1], s.pos[2] - ticking.bot[2]);
            };
            followed += scenarios[i].name.starts_with("orb_follow_") && far(e.states.back()) < far(e.states.front()) - 1.0;
        }
        if (diffs[i].empty()) continue;
        ++failed;
        ADD_FAILURE() << scenarios[i].name << ": " << diffs[i];
    }
    EXPECT_GE(gone, 1u) << "no orb burned up: the recording is of something else";
    EXPECT_GE(followed, 4u) << "hardly any orb was drawn to the bot";
    std::printf("            %zu scenarios, %u recorded states, %u scenarios differ\n", scenarios.size(), states, failed);
}

// What flies (physics_probe.py: the scenarios named shot_): arrows, snowballs, pearls - through the air, water, lava
// and columns of bubbles, into blocks of every shape; what is thrown is gone where it hits, an arrow stays in what it
// hit and falls when that is gone. Position, velocity and fire as everything else, and how each is turned; of an
// arrow whether it is in the ground, how long it shakes and has been there.
TEST(Physics, ReplaysTheShotsAVanillaServerRecorded) {
    Ticking ticking;
    const std::vector<Scenario> scenarios = load_vectors(ticking, kShotVectors);
    ASSERT_GE(scenarios.size(), 60u);
    std::vector<std::string> diffs;
    replay(scenarios, ticking, diffs);
    u32 states = 0, failed = 0, gone = 0, stuck = 0, fell_out = 0;
    for (usize i = 0; i < scenarios.size(); ++i) {
        EXPECT_EQ(scenarios[i].kind, Kind::kShot) << scenarios[i].name;
        for (const Entity& e : scenarios[i].entities) {
            states += static_cast<u32>(e.states.size());
            gone += e.states.back().gone;
            stuck += e.states.back().in_ground;
            bool was = false;
            for (const State& s : e.states) {
                fell_out += was && !s.in_ground && !s.gone;
                was = s.in_ground;
            }
        }
        if (diffs[i].empty()) continue;
        ++failed;
        ADD_FAILURE() << scenarios[i].name << ": " << diffs[i];
    }
    EXPECT_GE(gone, 20u) << "hardly anything that was thrown hit anything: the recording is of something else";
    EXPECT_GE(stuck, 25u) << "hardly any arrow stuck";
    EXPECT_GE(fell_out, 2u) << "no arrow fell out of a block that went";
    std::printf("            %zu scenarios, %u recorded states, %u scenarios differ\n", scenarios.size(), states, failed);
}

// Firework rockets (physics_probe.py: the scenarios named rocket_): up by themselves and shot at an angle, at walls and along
// the ground, through a cobweb, water, lava and columns of bubbles - which leave each as fast as it was.
TEST(Physics, ReplaysTheRocketsAVanillaServerRecorded) {
    Ticking ticking;
    const std::vector<Scenario> scenarios = load_vectors(ticking, kRocketVectors);
    ASSERT_GE(scenarios.size(), 30u);
    std::vector<std::string> diffs;
    replay(scenarios, ticking, diffs);
    u32 states = 0, failed = 0, grounded = 0;
    for (usize i = 0; i < scenarios.size(); ++i) {
        EXPECT_EQ(scenarios[i].type, entity_type::kFireworkRocket) << scenarios[i].name;
        for (const Entity& e : scenarios[i].entities) {
            states += static_cast<u32>(e.states.size());
            for (const State& s : e.states) grounded += s.on_ground;
        }
        if (diffs[i].empty()) continue;
        ++failed;
        ADD_FAILURE() << scenarios[i].name << ": " << diffs[i];
    }
    EXPECT_GE(grounded, 40u) << "hardly any rocket went along the ground: the recording is of something else";
    std::printf("            %zu scenarios, %u recorded states, %u scenarios differ\n", scenarios.size(), states, failed);
}

// Projectile.shoot and shootFromRotation, where what is drawn cancels out (each axis is off by the first of its two
// draws less the second): the direction made a unit, times the power; turned the way it flies; and what its
// thrower moves by added - its fall only where it does not stand.
TEST(Physics, AShotGoesTheWayItIsThrown) {
    const double even[6] = {0.25, 0.25, 0.5, 0.5, 0.75, 0.75};
    phys::Motion m{};
    float rot[2] = {0, 0};
    phys::shoot(m, rot, 3.0, 0.0, 4.0, 1.5f, 6.0f, even);
    EXPECT_EQ(m.vel[0], 3.0 / 5.0 * 1.5);
    EXPECT_EQ(m.vel[1], 0.0);
    EXPECT_EQ(m.vel[2], 4.0 / 5.0 * 1.5);
    EXPECT_NEAR(rot[0], 36.8699f, 0.01f);  // atan2(x, z): east of south
    EXPECT_NEAR(rot[1], 0.0f, 0.01f);
    // ...and off by 0.0172275 times the uncertainty at most, an axis: here x gets all of it, the others none.
    const double off[6] = {1.0, 0.0, 0.5, 0.5, 0.0, 0.0};
    phys::shoot(m, rot, 0.0, 0.0, 1.0, 1.0f, 2.0f, off);
    EXPECT_EQ(m.vel[0], 0.0 + 0.0172275 * 2.0 * 1.0);
    EXPECT_EQ(m.vel[2], 1.0);
    // The way its thrower looks: yaw 0 is south (+z), -90 east; a pitch of -30 is upwards. Sines are Mth's table.
    const double known[3] = {0.1, -0.3, 0.02};
    phys::shoot_from_rotation(m, rot, 0.0f, 0.0f, 0.0f, 1.5f, 1.0f, even, known, true);
    EXPECT_EQ(m.vel[0], 0.0 + 0.1);
    EXPECT_EQ(m.vel[1], 0.0 + 0.0);  // it stands: its fall is not added
    EXPECT_EQ(m.vel[2], 1.5 + 0.02);
    phys::shoot_from_rotation(m, rot, -30.0f, -90.0f, 0.0f, 1.0f, 1.0f, even, known, false);
    EXPECT_NEAR(m.vel[0], 0.8660 + 0.1, 1e-3);
    EXPECT_NEAR(m.vel[1], 0.5 - 0.3, 1e-3);
    EXPECT_NEAR(m.vel[2], 0.0 + 0.02, 1e-3);
    // (How what flies is turned is "atan2(x, z)" and "atan2(y, horizontal)": east is 90 and up is up - both the
    // other way round from who threw it.)
    EXPECT_NEAR(rot[0], 90.0f, 0.05f);
    EXPECT_NEAR(rot[1], 30.0f, 0.05f);
    // ProjectileDeflection.REVERSE at a power of 0.2: a tenth as fast the other way, turned about by 170 + 20 * drawn.
    phys::Motion back{{0, 0, 0}, {1.0, -2.0, 0.5}};
    float turned[2] = {10.0f, 5.0f};
    phys::deflect_reverse(back, turned, 0.2, 0.5f);
    EXPECT_EQ(back.vel[0], 1.0 * (-0.2 * 0.5));
    EXPECT_EQ(back.vel[1], -2.0 * (-0.2 * 0.5));
    EXPECT_EQ(turned[0], 10.0f + 180.0f);
    EXPECT_EQ(turned[1], 5.0f);
    // Projectile.lerpRotation: a fifth of the way, the short way round; Entity.setXRot holds a pitch to a quarter turn.
    EXPECT_EQ(phys::lerp_rotation(0.0f, 100.0f), 20.0f);
    EXPECT_EQ(phys::lerp_rotation(170.0f, -170.0f), -190.0f + 0.2f * (-170.0f - -190.0f));
    EXPECT_EQ(phys::clamp_pitch(100.0f), 90.0f);
    EXPECT_EQ(phys::clamp_pitch(-450.0f), -90.0f);
    EXPECT_EQ(phys::clamp_pitch(370.0f), 10.0f);
}

// A trident's way back (ThrownTrident.tick, of one with loyalty): raised at once by a sixty-seventh of the way for each level,
// faster towards its owner's eyes by a twentieth of a block a tick for each - and one that is without physics goes through the
// block it was stuck in, is not pulled down, and is turned the way it came from. In water it loses a hundredth of its speed a
// tick, where an arrow loses two fifths.
TEST(Physics, ATridentComesBackThroughEverything) {
    phys::Motion m{{0, 60, 0}, {0, 0, 0}};
    const double eye[3] = {3.0, 64.0, 0.0};  // five blocks off: the way there is (0.6, 0.8, 0)
    phys::trident_drawn(m, eye, 3);
    EXPECT_EQ(m.pos[1], 60.0 + 4.0 * 0.015 * 3.0);
    EXPECT_EQ(m.pos[0], 0.0);
    EXPECT_NEAR(m.vel[0], 0.15 * 0.6, 1e-15);
    EXPECT_NEAR(m.vel[1], 0.15 * 0.8, 1e-15);
    phys::trident_drawn(m, eye, 3);
    EXPECT_GT(m.vel[0], 0.15 * 0.6 * 1.9);  // (nineteen twentieths of what it had, and as much again)
    // Where its owner's eyes are it goes nowhere: Vec3.normalize of nothing is nothing.
    phys::Motion there{{3.0, 64.0, 0.0}, {0.2, 0, 0}};
    phys::trident_drawn(there, eye, 1);
    EXPECT_EQ(there.vel[0], 0.2 * 0.95);
    EXPECT_EQ(there.pos[1], 64.0);

    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    dim.set_block(0, -59, 0, state_of("minecraft:stone"));
    float (*const quarter)(void*) = [](void*) { return 0.25f; };
    phys::Scratch scratch;
    // In the stone, still: an arrow is in the ground there, and one without physics is not held.
    for (const bool physics : {true, false}) {
        phys::World w{dim, scratch};
        phys::Motion at{{0.5, -58.5, 0.5}, {0.3, 0.1, 0.0}};
        phys::Body body;
        body.no_physics = !physics;
        phys::Arrow arrow;
        arrow.in_ground = arrow.has_last_state = true, arrow.last_state = state_of("minecraft:stone");
        arrow.in_ground_time = 7;
        float rot[2] = {-90.0f, 0.0f};  // (where one flies that goes west)
        phys::Flight f;
        const phys::ArrowTick tick = phys::arrow_begin(w, at, body, arrow, rot, f, quarter, nullptr);
        EXPECT_EQ(tick, physics ? phys::ArrowTick::kInGround : phys::ArrowTick::kFlies);
        EXPECT_TRUE(arrow.in_ground);  // (IN_GROUND stays as it is)
        if (physics) continue;
        EXPECT_EQ(arrow.in_ground_time, 0);
        EXPECT_FALSE(f.block.hit);
        EXPECT_NEAR(rot[0], -90.0f, 1e-3f);  // "Mth.atan2(-movement.x, -movement.z)": it flies east, and is turned west
        phys::arrow_move(w, at, body, f.from, f.to);
        phys::arrow_end(w, at, body, arrow);
        EXPECT_EQ(at.pos[0], 0.5 + 0.3);
        EXPECT_EQ(at.pos[1], -58.5 + 0.1);
        EXPECT_EQ(at.vel[1], 0.1 * static_cast<double>(0.99f));  // (nothing pulls it down)
    }
    // tickDespawn: one that lies there for good does not count its ticks.
    for (const bool stays : {true, false}) {
        phys::World w{dim, scratch};
        phys::Motion at{{0.5, -58.5, 0.5}, {0, 0, 0}};
        phys::Body body;
        phys::Arrow arrow;
        arrow.in_ground = arrow.has_last_state = true, arrow.last_state = state_of("minecraft:stone");
        arrow.life = 1199, arrow.stays = stays;
        float rot[2] = {0, 0};
        phys::Flight f;
        EXPECT_EQ(phys::arrow_begin(w, at, body, arrow, rot, f, quarter, nullptr),
                  stays ? phys::ArrowTick::kInGround : phys::ArrowTick::kGone);
    }
    // getWaterInertia.
    for (const float inertia : {0.6f, 0.99f}) {
        phys::World w{dim, scratch};
        phys::Motion at{{8.5, -50.0, 8.5}, {1.0, 0, 0}};
        phys::Body body;
        body.in_water = true;
        phys::Arrow arrow;
        arrow.water_inertia = inertia;
        float rot[2] = {90.0f, 0};
        phys::Flight f;
        phys::arrow_begin(w, at, body, arrow, rot, f, quarter, nullptr);
        EXPECT_EQ(at.vel[0], static_cast<double>(inertia));
        EXPECT_EQ(f.to[0], 9.5);  // (this tick's way is the one it had)
    }
    // "if (isInWaterOrRain()) clearFire()", at the head of the tick: the rain puts out one that burns, in the ground and in the
    // air, and nothing is heard of it - what the end of its way asks (applyEffectsFromBlocks, which hisses) finds no fire.
    for (const bool lies : {true, false}) {
        for (const bool rains : {true, false}) {
            phys::World w{dim, scratch};
            if (rains) w.rains_at = [](void*, i32, i32, i32) { return true; };
            phys::Motion at{{0.5, lies ? -58.5 : -50.0, 0.5}, {0, 0, 0}};
            phys::Body body;
            body.fire_ticks = 100;
            phys::Arrow arrow;
            arrow.in_ground = arrow.has_last_state = lies, arrow.last_state = state_of("minecraft:stone");
            float rot[2] = {0, 0};
            phys::arrow_tick(w, at, body, arrow, rot, quarter, nullptr);
            EXPECT_EQ(body.fire_ticks > 0, !rains) << lies;
            EXPECT_FALSE(body.extinguished) << lies << rains;
        }
    }
}

// OwnWay::at, of who has no physics (a spectator): its way by itself ends where it is - what is asked of all between the two (a
// spin, a push) is asked there, and not from there to the middle of the world -, by its tick as by a packet that moves it.
TEST(Physics, WhoWatchesGoesNowhereByItself) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    phys::Scratch scratch;
    phys::World w{dim, scratch};
    const phys::Kind player = phys::living_kind(entity_type::kPlayer);
    phys::Body body;
    body.no_physics = true;
    phys::OwnWay own;
    own.beside = true;
    phys::Motion m{{8.5, -50.0, 9.5}, {3.0, 0, 0}};
    const double known[3] = {0, 0, 0};
    phys::player_tick(w, player, m, body, own, nullptr, 0, known, 0.0f, 0.0f);
    for (u32 a = 0; a < 3; ++a) EXPECT_EQ(own.at[a], m.pos[a]) << a;
    EXPECT_EQ(m.pos[0], 8.5);
    EXPECT_FALSE(own.beside);
    const double from[3] = {8.5, -50.0, 9.5};
    m.pos[0] = 11.5;
    phys::Movement leg;
    phys::Checked check;
    phys::player_moved(w, player, m, body, own, from, false, 0.0f, leg, check);
    for (u32 a = 0; a < 3; ++a) EXPECT_EQ(own.at[a], m.pos[a]) << a;
}

// TridentItem.releaseUsing, of riptide: the way who holds it looks, as far as its strength says, in float - straight up as well.
TEST(Physics, RiptideThrowsTheWayItsHolderLooks) {
    double v[3];
    phys::riptide(0.0f, -90.0f, 3.0f, v);  // level, east
    EXPECT_NEAR(v[0], 3.0, 1e-5);
    EXPECT_NEAR(v[1], 0.0, 1e-5);
    EXPECT_NEAR(v[2], 0.0, 1e-3);
    phys::riptide(-90.0f, 0.0f, 1.5f, v);
    EXPECT_NEAR(v[1], 1.5, 1e-5);
    EXPECT_NEAR(std::hypot(v[0], v[2]), 0.0, 1e-3);
    phys::riptide(-30.0f, 0.0f, 2.25f, v);  // south, thirty degrees up
    EXPECT_NEAR(v[1], 2.25 * 0.5, 1e-3);
    EXPECT_NEAR(v[2], 2.25 * 0.8660254, 1e-3);
    // ThrownTrident.onHitEntity: "deflect(REVERSE, entity, owner, false, new Vec3(0.02, 0.2, 0.02))" - it drops.
    phys::Motion back{{0, 0, 0}, {2.0, -1.0, 0.5}};
    float turned[2] = {0.0f, 0.0f};
    const double power[3] = {0.02, 0.2, 0.02};
    phys::deflect_reverse(back, turned, power, 0.0f);
    EXPECT_EQ(back.vel[0], 2.0 * (-0.02 * 0.5));
    EXPECT_EQ(back.vel[1], -1.0 * (-0.2 * 0.5));
    EXPECT_EQ(back.vel[2], 0.5 * (-0.02 * 0.5));
    EXPECT_EQ(turned[0], 170.0f);
}

// CrossbowItem.shootProjectile: the way its holder looks, turned about what is up to it - to the left first, by a positive
// angle -, whichever way that is; and a mob's (getProjectileShotVector), the way to its target.
TEST(Physics, ACrossbowsWayIsTurnedAboutWhatIsUpToIt) {
    float way[3];
    phys::crossbow_way(0.0f, -90.0f, 0.0f, way);  // straight ahead: east
    EXPECT_NEAR(way[0], 1.0f, 1e-3f);
    EXPECT_NEAR(way[1], 0.0f, 1e-3f);
    EXPECT_NEAR(way[2], 0.0f, 1e-3f);
    phys::crossbow_way(0.0f, -90.0f, 10.0f, way);  // ten degrees to the left of east is north of it
    EXPECT_NEAR(way[0], 0.98481f, 1e-3f);
    EXPECT_NEAR(way[1], 0.0f, 1e-3f);
    EXPECT_NEAR(way[2], -0.17365f, 1e-3f);
    // Whoever looks up or down has them side by side all the same: as far from ahead as the angle says, and as steep but for
    // that.
    const float turn = 0.017453292f;
    for (const float pitch : {-89.0f, -45.0f, 0.0f, 30.0f, 90.0f}) {
        for (const float yaw : {-170.0f, 0.0f, 33.0f}) {
            float ahead[3], up[3];
            phys::crossbow_way(pitch, yaw, 0.0f, ahead);
            phys::crossbow_way(pitch - 90.0f, yaw, 0.0f, up);
            for (const float angle : {-10.0f, 10.0f, 200.0f}) {
                phys::crossbow_way(pitch, yaw, angle, way);
                EXPECT_NEAR(way[0] * ahead[0] + way[1] * ahead[1] + way[2] * ahead[2], std::cos(angle * turn), 2e-3f)
                    << pitch << ' ' << yaw;
                EXPECT_NEAR(way[0] * up[0] + way[1] * up[1] + way[2] * up[2], 0.0f, 2e-3f) << pitch << ' ' << yaw << ' ' << angle;
            }
        }
    }
    const double to[3] = {6.0, 0.0, 0.0}, above[3] = {0.0, 5.0, 0.0};
    phys::crossbow_way_to(to, 0.0f, 0.0f, 0.0f, way);
    EXPECT_NEAR(way[0], 1.0f, 1e-6f);
    phys::crossbow_way_to(to, 0.0f, 0.0f, 10.0f, way);
    EXPECT_NEAR(way[0], 0.98481f, 1e-5f);
    EXPECT_NEAR(way[1], 0.0f, 1e-5f);
    EXPECT_NEAR(std::fabs(way[2]), 0.17365f, 1e-5f);
    phys::crossbow_way_to(above, -90.0f, 0.0f, 10.0f, way);  // (straight up, where it looks: about what is up to it then)
    EXPECT_NEAR(way[1], 0.98481f, 1e-3f);
}

// ...and the same with what may rest resting: nothing in a column of bubbles is skipped that would have moved.
TEST(Physics, WhatIsInBubblesAtRestOrNotComesOutTheSame) {
    Ticking ticking;
    const std::vector<Scenario> scenarios = load_vectors(ticking, kBubbleVectors);
    std::vector<std::string> diffs;
    u64 rested = 0;
    replay(scenarios, ticking, diffs, true, &rested);
    for (usize i = 0; i < scenarios.size(); ++i)
        if (!diffs[i].empty()) ADD_FAILURE() << scenarios[i].name << ": " << diffs[i];
}

TEST(Physics, WhatLiesStillInAFluidIsNotTickedAndComesOutTheSame) {
    Ticking ticking;
    const std::vector<Scenario> scenarios = load_vectors(ticking, kFluidVectors);
    std::vector<std::string> diffs;
    u64 rested = 0;
    replay(scenarios, ticking, diffs, true, &rested);
    u32 failed = 0;
    for (usize i = 0; i < scenarios.size(); ++i) {
        if (diffs[i].empty()) continue;
        ++failed;
        ADD_FAILURE() << scenarios[i].name << ": " << diffs[i];
    }
    EXPECT_GT(rested, 100u) << "nothing came to rest: the test tests nothing";
    std::printf("            %llu ticks of entities at rest, %u scenarios differ\n", static_cast<unsigned long long>(rested),
                failed);
}

// ---------------------------------------------------------------------------- the collision code against itself

namespace {

// A patch of world with every kind of collision shape in it, and boxes thrown at it. Corners
// are put on sixteenths, and a ten-millionth off them, on purpose: 1e-7 is the margin of every
// comparison vanilla makes, and what lies just this side of it has to come out the same.
struct Arena {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    std::mt19937_64 rng{0x26'03};
    static constexpr i32 kX0 = -6, kY0 = -60, kZ0 = 2, kSide = 12, kHeight = 6;
    static constexpr i32 kSeam = -48;  // the first layer of the second section

    explicit Arena(bool with_large) {
        std::vector<std::string> blocks = {"minecraft:stone",
                                           "minecraft:stone",
                                           "minecraft:stone",
                                           "minecraft:chest[facing=east]",
                                           "minecraft:honey_block",
                                           "minecraft:soul_sand",
                                           "minecraft:mud",
                                           "minecraft:cobweb",
                                           "minecraft:stone_slab[type=bottom]",
                                           "minecraft:stone_slab[type=top]",
                                           "minecraft:oak_stairs[facing=east,half=bottom]",
                                           "minecraft:oak_stairs[facing=south,half=top]",
                                           "minecraft:white_carpet",
                                           "minecraft:snow[layers=3]",
                                           "minecraft:cauldron",
                                           "minecraft:anvil",
                                           "minecraft:end_rod[facing=up]",
                                           "minecraft:lantern",
                                           "minecraft:enchanting_table",
                                           "minecraft:daylight_detector",
                                           "minecraft:cake",
                                           "minecraft:slime_block",
                                           "minecraft:bamboo",
                                           "minecraft:ice"};
        if (with_large) {
            for (const char* b : {"minecraft:oak_fence", "minecraft:cobblestone_wall",
                                  "minecraft:oak_fence[north=true,east=true]", "minecraft:oak_fence_gate[facing=north]"})
                blocks.emplace_back(b);
        }
        for (i32 cx = -2; cx <= 1; ++cx)
            for (i32 cz = -1; cz <= 1; ++cz) dim.ticking(cx, cz);
        for (i32 x = kX0; x < kX0 + kSide; ++x)
            for (i32 y = kY0; y < kY0 + kHeight; ++y)
                for (i32 z = kZ0; z < kZ0 + kSide; ++z)
                    if (rng() % 100 < 35) dim.set_block(x, y, z, state_of(blocks[rng() % blocks.size()]));
        // ...and a few where one section of the chunk ends and the next - air and nothing else,
        // but for these - begins: what a query may skip is decided section by section.
        for (i32 x = kX0; x < kX0 + kSide; ++x)
            for (i32 z = kZ0; z < kZ0 + kSide; ++z)
                if (rng() % 100 < 12) dim.set_block(x, rng() % 3 ? kSeam - 1 : kSeam, z, state_of(blocks[rng() % blocks.size()]));
        EXPECT_EQ(dim.has_large_shapes(), with_large);
    }

    double uniform(double lo, double hi) { return lo + (hi - lo) * (static_cast<double>(rng() >> 11) * 0x1.0p-53); }
    // A coordinate inside the arena along an axis that starts at `origin`: anywhere, or on a
    // sixteenth and within a few margins of it.
    double coordinate(i32 origin, i32 extent) {
        if (rng() % 3 == 0) return uniform(origin - 1.0, origin + extent + 1.0);
        static constexpr double kOff[] = {0.0,     1.0e-7, -1.0e-7, 5.0e-8,      -5.0e-8,     2.0e-7,
                                          -2.0e-7, 1.0e-6, -1.0e-6, 9.999999e-8, 1.0000001e-7};
        const double grid = static_cast<double>(origin) + static_cast<double>(rng() % static_cast<u64>(extent * 16 + 1)) / 16.0;
        return grid + kOff[rng() % std::size(kOff)];
    }
    Aabb box() {
        static constexpr float kSizes[][2] = {{0.25f, 0.25f}, {0.98f, 0.98f}, {0.5f, 1.975f},
                                              {0.9f, 0.9f},   {0.6f, 1.8f},   {1.4f, 0.9f}};
        const auto& size = kSizes[rng() % std::size(kSizes)];
        const double y = rng() % 6 == 0    ? coordinate(kSeam - 2, 5)
                         : rng() % 40 == 0 ? uniform(0.0, 40.0)
                                           : coordinate(kY0, kHeight);
        Aabb b = entity_box(coordinate(kX0, kSide), y, coordinate(kZ0, kSide), size[0], size[1]);
        if (rng() % 4 == 0) {  // ...or one whose faces themselves are on the grid
            const u32 a = static_cast<u32>(rng() % 3);
            const double shift = coordinate(a == 0 ? kX0 : a == 1 ? kY0 : kZ0, a == 1 ? kHeight : kSide) - b.min[a];
            b.min[a] += shift, b.max[a] += shift;
        }
        return b;
    }
    double component() {
        switch (rng() % 8) {
            case 0: return 0.0;
            case 1: return uniform(-2.0e-7, 2.0e-7);
            case 2: return uniform(-1.0e-4, 1.0e-4);
            case 3: return uniform(-2.5, 2.5);
            case 4: return rng() % 2 ? -0.0784000015258789 : -0.04;
            default: return uniform(-0.6, 0.6);
        }
    }
};

void against_the_long_way(bool with_large, u32 rounds) {
    Arena a(with_large);
    CollideScratch scratch;
    u32 collided = 0, stepped = 0, blocked = 0, supported = 0, landed = 0, walled = 0;
    for (u32 i = 0; i < rounds; ++i) {
        const Aabb box = a.box();
        const double move[3] = {a.component(), a.component(), a.component()};
        static constexpr float kSteps[] = {0.0f, 0.0f, 0.6f, 0.6f, 1.0f, 1.5f};
        const float step = kSteps[a.rng() % std::size(kSteps)];
        const bool on_ground = a.rng() % 2;
        double fast[3], slow_out[3];
        collide(a.dim, box, move, step, on_ground, fast, scratch);
        slow::collide(a.dim, box, move, step, on_ground, slow_out);
        for (u32 k = 0; k < 3; ++k) {
            ASSERT_EQ(bits(fast[k]), bits(slow_out[k]))
                << "round " << i << " axis " << k << ": " << fast[k] << " against " << slow_out[k] << "; box min (" << box.min[0]
                << ", " << box.min[1] << ", " << box.min[2] << ") move (" << move[0] << ", " << move[1] << ", " << move[2]
                << ") step " << step;
        }
        collided += fast[0] != move[0] || fast[1] != move[1] || fast[2] != move[2];
        stepped += fast[1] > 0 && move[1] <= 0;
        // ...and with one or two about it who are walls themselves, of any size.
        if (a.rng() % 3 == 0) {
            const auto beside = [&] {
                const Aabb w = a.box();
                double by[3];
                for (u32 k = 0; k < 3; ++k) by[k] = box.min[k] + a.uniform(-1.5, 1.5) - w.min[k];
                return moved(w, by[0], by[1], by[2]);
            };
            const Aabb about[2] = {beside(), beside()};
            const std::span<const Aabb> walls(about, 1 + a.rng() % 2);
            const double without[3] = {fast[0], fast[1], fast[2]};
            collide(a.dim, box, move, step, on_ground, fast, scratch, kAskSections, {}, walls);
            slow::collide(a.dim, box, move, step, on_ground, slow_out, walls);
            for (u32 k = 0; k < 3; ++k)
                ASSERT_EQ(bits(fast[k]), bits(slow_out[k]))
                    << "round " << i << " axis " << k << ", with " << walls.size() << " walls";
            walled += fast[0] != without[0] || fast[1] != without[1] || fast[2] != without[2];
        }

        const bool free = no_collision(a.dim, box);
        ASSERT_EQ(free, slow::no_collision(a.dim, box)) << "round " << i;
        blocked += !free;

        Aabb feet = box;
        feet.max[1] = feet.min[1];
        feet.min[1] -= 1.0e-6;
        const double x = (box.min[0] + box.max[0]) / 2, z = (box.min[2] + box.max[2]) / 2;
        i32 p[3] = {0, 0, 0}, q[3] = {0, 0, 0};
        const bool found = supporting_block(a.dim, feet, x, box.min[1], z, p);
        ASSERT_EQ(found, slow::supporting_block(a.dim, feet, x, box.min[1], z, q)) << "round " << i;
        if (found) {
            ASSERT_TRUE(p[0] == q[0] && p[1] == q[1] && p[2] == q[2]) << "round " << i;
        }
        supported += found;

        // EntityType.getYOffset at a cell of the arena: where a spawn egg's mob of one of these
        // sizes stands, put into that cell or on top of the one under it.
        static constexpr float kBodies[][2] = {{0.9f, 0.9f}, {1.4f, 2.7f}, {0.6f, 1.95f}, {1.95f, 2.2f}, {0.25f, 0.25f}};
        const auto& body = kBodies[a.rng() % std::size(kBodies)];
        const i32 cx = Arena::kX0 + static_cast<i32>(a.rng() % Arena::kSide);
        const i32 cy = Arena::kY0 - 1 + static_cast<i32>(a.rng() % (Arena::kHeight + 2));
        const i32 cz = Arena::kZ0 + static_cast<i32>(a.rng() % Arena::kSide);
        const bool up = a.rng() % 2;
        const Aabb spawned = entity_box(cx + 0.5, static_cast<double>(cy + 1), cz + 0.5, body[0], body[1]);
        const double offset = spawn_offset(a.dim, cx, cy, cz, up, spawned, scratch);
        ASSERT_EQ(bits(offset), bits(slow::spawn_offset(a.dim, cx, cy, cz, up, spawned)))
            << "round " << i << " cell (" << cx << ", " << cy << ", " << cz << ") moved up " << up;
        landed += offset != (up ? -1.0 : 0.0);
    }
    // The rounds have to have met something, or the comparison says nothing.
    EXPECT_GT(collided, rounds / 4);
    EXPECT_GT(stepped, rounds / 400);
    EXPECT_GT(blocked, rounds / 4);
    EXPECT_GT(supported, rounds / 20);
    EXPECT_GT(landed, rounds / 10);
    EXPECT_GT(walled, rounds / 400);
}

// Who is a wall himself, as the game says of its shulkers and boats (Game::walls_in).
struct Walls {
    struct One {
        Aabb box{};
        u32 who = 0;
        bool there = false;
    };
    One all[4];
    mutable u32 asked = 0;
    static void in(void* level, const Aabb& area, u32 mover, std::vector<Aabb>& out) {
        const Walls& me = *static_cast<const Walls*>(level);
        ++me.asked;
        const Aabb wide = inflated(area, 1.0e-7, 1.0e-7, 1.0e-7);
        for (const One& w : me.all)
            if (w.there && w.who != mover && intersects(wide, w.box)) out.push_back(w.box);
    }
    // A shulker in the cell (x, y, z), its lid `open` high.
    void put(u32 i, i32 x, i32 y, i32 z, double open = 0.0) {
        const double lo[3] = {static_cast<double>(x), static_cast<double>(y), static_cast<double>(z)};
        all[i] = {{{lo[0], lo[1], lo[2]}, {lo[0] + 1.0, lo[1] + 1.0 + open, lo[2] + 1.0}}, 100 + i, true};
    }
    void ask(phys::World& w) { w.level = this, w.walls_in = &Walls::in; }
};

}  // namespace

// Things thrown into a patch of world that keeps changing, each ticked twice: in full, and
// as the server does it - at rest when it lies still, woken when a block within reach is set.
// The two have to agree to the bit after every tick: that is what makes "at rest" a way of
// computing the same thing and not another behaviour. It fails if phys::item_rests() calls
// something at rest that is not, or if phys::block_in_reach() misses a block that matters.
float a_quarter(void*) { return 0.25f; }  // RandomSource.nextFloat for an item a block was put on: any number, the same twice

// `with_walls`: and with shulkers about, which come - under somebody, and whoever is within reach is woken
// (Game::wake_at_wall) -, draw their lids in and go, and of that nobody is told: what one of them holds up or stops must not
// be at rest.
void at_rest_or_not(bool with_walls) {
    Arena a(true);
    phys::Scratch scratch;
    phys::World world{a.dim, scratch};
    Walls walls;
    if (with_walls) walls.ask(world);
    u32 stood_on_one = 0;
    const phys::Kind kCow = phys::living_kind(entity_type::kCow);
    const phys::Kind kStand = phys::living_kind(entity_type::kArmorStand);
    struct Thing {
        const phys::Kind* kind;
        phys::Motion full, lazy;  // ticked in full every tick; with rest
        phys::Body full_body, lazy_body;
        bool asleep = false;
        phys::ItemRest rest;
    };
    std::vector<Thing> things;
    for (u32 i = 0; i < 260; ++i) {
        Thing t;
        t.kind = i % 4 == 3 ? &kCow : i % 9 == 4 ? &kStand : &phys::kItem;
        t.full = {{a.uniform(Arena::kX0 - 1.0, Arena::kX0 + Arena::kSide + 1.0), a.uniform(-54.0, -50.0),
                   a.uniform(Arena::kZ0 - 1.0, Arena::kZ0 + Arena::kSide + 1.0)},
                  {a.uniform(-0.2, 0.2), a.uniform(-0.1, 0.2), a.uniform(-0.2, 0.2)}};
        t.lazy = t.full;
        things.push_back(t);
    }
    const std::vector<std::string> blocks = {"minecraft:air",
                                             "minecraft:air",
                                             "minecraft:air",
                                             "minecraft:stone",
                                             "minecraft:stone",
                                             "minecraft:oak_fence",
                                             "minecraft:cobblestone_wall",
                                             "minecraft:slime_block",
                                             "minecraft:honey_block",
                                             "minecraft:cobweb",
                                             "minecraft:stone_slab[type=bottom]",
                                             "minecraft:oak_stairs[facing=east,half=bottom]",
                                             "minecraft:ice",
                                             "minecraft:soul_sand",
                                             "minecraft:white_carpet",
                                             "minecraft:chest[facing=east]",
                                             "minecraft:water",
                                             "minecraft:water[level=3]",
                                             "minecraft:water[level=8]",
                                             "minecraft:lava",
                                             "minecraft:lava[level=4]",
                                             "minecraft:stone_slab[type=bottom,waterlogged=true]"};
    u64 rested = 0, woken = 0, asked = 0;
    for (u32 tick = 1; tick <= 900; ++tick) {
        // The world changes: a block somewhere in the patch, and often right where something lies.
        if (tick % 3 == 0) {
            i32 x = Arena::kX0 + static_cast<i32>(a.rng() % Arena::kSide),
                y = Arena::kY0 - 1 + static_cast<i32>(a.rng() % (Arena::kHeight + 1)),
                z = Arena::kZ0 + static_cast<i32>(a.rng() % Arena::kSide);
            if (a.rng() % 2) {
                const Thing& near = things[a.rng() % things.size()];
                x = static_cast<i32>(std::floor(near.full.pos[0])) + static_cast<i32>(a.rng() % 5) - 2;
                y = static_cast<i32>(std::floor(near.full.pos[1])) + static_cast<i32>(a.rng() % 5) - 3;
                z = static_cast<i32>(std::floor(near.full.pos[2])) + static_cast<i32>(a.rng() % 5) - 2;
            }
            a.dim.ticking(x >> 4, z >> 4);
            if (a.dim.set_block(x, y, z, state_of(blocks[a.rng() % blocks.size()]))) {
                for (Thing& t : things) {
                    if (!t.asleep || !phys::block_in_reach(t.lazy, t.kind->width, t.kind->height, x, y, z)) continue;
                    t.asleep = false;
                    ++woken;
                }
            }
            a.dim.update_light();
            a.dim.end_tick();
        }
        if (with_walls) {
            for (Walls::One& w : walls.all) w.box.max[1] = std::max(w.box.min[1] + 1.0, w.box.max[1] - 0.05);
            if (tick % 5 == 0) {
                const u32 which = static_cast<u32>(a.rng() % std::size(walls.all));
                walls.all[which].there = false;
                if (a.rng() % 3) {
                    Thing& who = things[a.rng() % things.size()];
                    const i32 x = static_cast<i32>(std::floor(who.full.pos[0])),
                              z = static_cast<i32>(std::floor(who.full.pos[2]));
                    const i32 y = static_cast<i32>(std::floor(who.full.pos[1])) - static_cast<i32>(a.rng() % 2);
                    walls.put(which, x, y, z, a.rng() % 2 ? 1.0 : 0.0);
                    who.full.pos[1] = who.lazy.pos[1] = walls.all[which].box.max[1];  // (it stands on the lid)
                    who.asleep = false;
                    for (Thing& t : things)
                        if (t.asleep && phys::block_in_reach(t.lazy, t.kind->width, t.kind->height, x, y, z)) t.asleep = false;
                }
            }
        }
        for (u32 i = 0; i < things.size(); ++i) {
            Thing& t = things[i];
            const i32 id = static_cast<i32>(i) + 1;
            const bool item = t.kind == &phys::kItem;
            // In full.
            if (item)
                phys::item_tick(world, t.full, t.full_body, tick, id, a_quarter, nullptr);
            else
                phys::living_tick(world, *t.kind, t.full, t.full_body);
            // With rest.
            world.walled = false;  // (the game has a World a tick)
            if (t.asleep) {
                ++rested;
                t.lazy_body.needs_sync = item && phys::item_rest_tick(t.lazy.vel[0], t.lazy.vel[1], t.lazy.vel[2],
                                                                      static_cast<u32>(static_cast<i32>(tick) + id) & 3, t.rest);
            } else if (item) {
                const phys::Motion before = t.lazy;
                phys::item_tick(world, t.lazy, t.lazy_body, tick, id, a_quarter, nullptr);
                const bool needs_sync = t.lazy_body.needs_sync;
                t.lazy_body.needs_sync = false;
                if (((static_cast<i32>(tick) + id) & 3) == 0 && t.lazy_body.on_ground && before.pos[0] == t.lazy.pos[0] &&
                    before.pos[1] == t.lazy.pos[1] && before.pos[2] == t.lazy.pos[2]) {
                    ++asked;
                    t.asleep = phys::item_rests(world, t.lazy, t.lazy_body, tick, id, t.rest);
                }
                t.lazy_body.needs_sync = needs_sync;
            } else {
                const phys::Motion before = t.lazy;
                const phys::Body body_before = t.lazy_body;
                phys::living_tick(world, *t.kind, t.lazy, t.lazy_body);
                t.asleep = body_before.on_ground && before.vel[0] == 0 && before.vel[2] == 0 && !world.walled &&
                           phys::same_state(before, body_before, t.lazy, t.lazy_body);
            }
            stood_on_one += world.walled && t.lazy_body.on_ground && t.lazy_body.on_ground_no_blocks;
            ASSERT_TRUE(phys::same_state(t.full, t.full_body, t.lazy, t.lazy_body))
                << "tick " << tick << ", thing " << i << (item ? " (an item)" : " (alive)") << (t.asleep ? ", at rest" : "")
                << ": in full at (" << t.full.pos[0] << ", " << t.full.pos[1] << ", " << t.full.pos[2] << ") moving ("
                << t.full.vel[0] << ", " << t.full.vel[1] << ", " << t.full.vel[2] << "), with rest at (" << t.lazy.pos[0] << ", "
                << t.lazy.pos[1] << ", " << t.lazy.pos[2] << ") moving (" << t.lazy.vel[0] << ", " << t.lazy.vel[1] << ", "
                << t.lazy.vel[2] << ")";
            t.full_body.needs_sync = t.lazy_body.needs_sync = false;  // (whoever tells the viewers takes it)
            t.full_body.sync_position = t.lazy_body.sync_position = false;
            for (phys::Body* b : {&t.full_body, &t.lazy_body}) {  // (...and whoever keeps its health)
                b->burned = b->extinguished = false, b->splashed = 0, b->splash_volume = 0, b->lava_hurts = 0;
                b->fire_hurts = 0, b->soul_fire = 0;
            }
        }
    }
    EXPECT_GT(rested, 50000u);
    EXPECT_GT(woken, 200u);
    std::printf("            %llu ticks at rest, %llu times woken by a block, asked %llu times\n",
                static_cast<unsigned long long>(rested), static_cast<unsigned long long>(woken),
                static_cast<unsigned long long>(asked));
    if (with_walls) {
        EXPECT_GT(stood_on_one, 100u) << "nothing stood on a wall that lives: the test tests nothing";
    }
}

TEST(Physics, AtRestOrNotItIsTheSameTick) { at_rest_or_not(false); }
TEST(Physics, AtRestOrNotItIsTheSameTickWhereShulkersComeAndGo) { at_rest_or_not(true); }

TEST(Collide, TheShortcutsAnswerAsTheLongWayDoes) { against_the_long_way(false, 150000); }
TEST(Collide, TheSameWithFencesAndWallsAbout) { against_the_long_way(true, 150000); }

// BlockGetter.clip with ClipContext.Block.OUTLINE: what a look is stopped by - an outline where
// nothing collides (a torch), not the air over half a block, a fluid if that is asked for.
TEST(Collide, ALookIsStoppedByWhatItMeets) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    const auto put = [&](i32 x, i32 y, i32 z, std::string_view spec) {
        ASSERT_TRUE(dim.set_block(x, y, z, state_of(spec))) << spec;
    };
    const auto look = [&](double x, double y, double z, double tx, double ty, double tz, ClipFluid fluid = ClipFluid::kNone) {
        const double from[3] = {x, y, z}, to[3] = {tx, ty, tz};
        return clip_outline(dim, from, to, fluid);
    };
    // Down at the ground (its top is -60): the side that is met is the top.
    ClipHit h = look(3.5, -57.0, 3.5, 3.5, -62.0, 3.5);
    EXPECT_TRUE(h.hit && !h.inside);
    EXPECT_EQ(std::tie(h.x, h.y, h.z), std::tuple(3, -61, 3));
    EXPECT_EQ(h.face, kUp);
    EXPECT_EQ(h.at[1], -60.0);
    // Along the ground, into nothing.
    EXPECT_FALSE(look(3.5, -59.0, 3.5, 8.5, -59.0, 3.5).hit);
    EXPECT_FALSE(look(3.5, -59.0, 3.5, 3.5, -59.0, 3.5).hit);  // (nowhere)
    // A stone in the way: its west side. From inside it: at once, facing back.
    put(6, -60, 3, "minecraft:stone");
    h = look(3.5, -59.5, 3.5, 8.5, -59.5, 3.5);
    EXPECT_TRUE(h.hit);
    EXPECT_EQ(std::tie(h.x, h.y, h.z, h.face), std::tuple(6, -60, 3, static_cast<u8>(kWest)));
    EXPECT_EQ(h.at[0], 6.0);
    h = look(6.5, -59.5, 3.5, 8.5, -59.5, 3.5);
    EXPECT_TRUE(h.hit && h.inside);
    EXPECT_EQ(std::tie(h.x, h.face), std::tuple(6, static_cast<u8>(kWest)));  // (it looks east: the opposite)
    // A torch stops no body and stops a look; over a slab's lower half the look goes on.
    put(5, -60, 5, "minecraft:torch");
    put(6, -60, 5, "minecraft:stone");
    h = look(3.5, -59.8, 5.5, 8.5, -59.8, 5.5);
    EXPECT_EQ(std::tie(h.hit, h.x), std::tuple(true, 5));
    put(5, -60, 5, "minecraft:stone_slab[type=bottom]");
    h = look(3.5, -59.3, 5.5, 8.5, -59.3, 5.5);
    EXPECT_EQ(std::tie(h.hit, h.x), std::tuple(true, 6));
    h = look(3.5, -59.8, 5.5, 8.5, -59.8, 5.5);
    EXPECT_EQ(std::tie(h.hit, h.x, h.face), std::tuple(true, 5, static_cast<u8>(kWest)));
    // Water: nothing to a look that asks for no fluid, the nearer thing to one that does - a
    // source as high as it stands, what flows only if any fluid is asked for.
    put(5, -60, 8, "minecraft:water");
    put(6, -60, 8, "minecraft:water[level=3]");
    EXPECT_EQ(look(5.5, -57.0, 8.5, 5.5, -62.0, 8.5).y, -61);  // through it, to the ground
    h = look(5.5, -57.0, 8.5, 5.5, -62.0, 8.5, ClipFluid::kSourceOnly);
    EXPECT_EQ(std::tie(h.hit, h.y, h.face), std::tuple(true, -60, static_cast<u8>(kUp)));
    EXPECT_EQ(h.at[1], -60.0 + static_cast<double>(8.0f / 9.0f));
    EXPECT_EQ(look(6.5, -57.0, 8.5, 6.5, -62.0, 8.5, ClipFluid::kSourceOnly).y, -61);
    EXPECT_EQ(look(6.5, -57.0, 8.5, 6.5, -62.0, 8.5, ClipFluid::kAny).y, -60);
    EXPECT_EQ(look(6.5, -57.0, 8.5, 6.5, -62.0, 8.5, ClipFluid::kWater).y, -60);
    put(6, -60, 8, "minecraft:lava");
    EXPECT_EQ(look(6.5, -57.0, 8.5, 6.5, -62.0, 8.5, ClipFluid::kWater).y, -61);
    EXPECT_EQ(look(6.5, -57.0, 8.5, 6.5, -62.0, 8.5, ClipFluid::kSourceOnly).y, -60);
    // A slab with water in it, from above: the water stands over the slab, so that is met -
    // and under more water a cell is full of it.
    put(8, -60, 8, "minecraft:stone_slab[type=bottom,waterlogged=true]");
    h = look(8.5, -57.0, 8.5, 8.5, -62.0, 8.5, ClipFluid::kSourceOnly);
    EXPECT_EQ(h.at[1], -60.0 + static_cast<double>(8.0f / 9.0f));
    EXPECT_EQ(look(8.5, -57.0, 8.5, 8.5, -62.0, 8.5).at[1], -59.5);  // (no fluid asked for: the slab's top)
    put(8, -59, 8, "minecraft:water");
    h = look(7.5, -59.05, 8.5, 9.5, -59.05, 8.5, ClipFluid::kSourceOnly);  // level, through the top ninth of the lower cell
    EXPECT_EQ(std::tie(h.hit, h.x, h.y, h.face), std::tuple(true, 8, -60, static_cast<u8>(kWest)));

    // A flower's outline is not in the middle of its cell: BlockState.getOffset moves it, by
    // where the block stands (these are what a 26.3 server answers: mcgen gamedata, `offset`).
    double off[3];
    ASSERT_TRUE(outline_offset(state_of("minecraft:poppy"), 1, 0, off));
    EXPECT_EQ(std::tuple(off[0], off[1], off[2]), std::tuple(0.11666667461395264, 0.0, -0.01666666567325592));
    ASSERT_TRUE(outline_offset(state_of("minecraft:poppy"), -30000000, 29999999, off));
    EXPECT_EQ(std::tuple(off[0], off[1], off[2]), std::tuple(-0.25, 0.0, 0.15000000596046448));
    ASSERT_TRUE(outline_offset(state_of("minecraft:pointed_dripstone"), 5, 11, off));
    EXPECT_EQ(std::tuple(off[0], off[1], off[2]), std::tuple(0.0833333432674408, 0.0, -0.125));  // (an eighth at the most)
    EXPECT_FALSE(outline_offset(state_of("minecraft:torch"), 5, 11, off));
    EXPECT_FALSE(outline_offset(state_of("minecraft:short_grass"), 5, 11, off));  // (its picture moves, its outline does not)
    // ...so a look along the west edge of the cell meets the poppy at (0, 0), which stands a
    // quarter of a block west and north of the middle, and not the one at (1, 0).
    put(0, -60, 0, "minecraft:poppy");
    put(1, -60, 0, "minecraft:poppy");
    ASSERT_TRUE(outline_offset(state_of("minecraft:poppy"), 0, 0, off));
    EXPECT_EQ(std::tuple(off[0], off[2]), std::tuple(-0.25, -0.25));
    EXPECT_TRUE(look(0.25, -57.0, 0.25, 0.25, -59.9, 0.25).y == -60);  // through where the moved outline is
    EXPECT_TRUE(look(0.5, -57.0, 0.5, 0.5, -59.9, 0.5).hit == false);  // the middle of the cell is free
    EXPECT_TRUE(look(1.5, -57.0, 0.5, 1.5, -59.9, 0.5).y == -60);      // (1, 0): a tenth east of the middle, still under the look
}

// A line is looked along for kFarthestLook blocks and no further, however long it is: a shot comes on by the step of who
// shot it, and that is whatever a client says it is.
TEST(Collide, ALookAcrossTheWorldEnds) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    constexpr i32 kNear = static_cast<i32>(kFarthestLook) - 40, kFar = static_cast<i32>(kFarthestLook) + 40;
    dim.ticking(kNear >> 4, 0);
    dim.ticking(kFar >> 4, 0);
    ASSERT_TRUE(dim.set_block(kNear, -58, 3, state_of("minecraft:stone")));
    ASSERT_TRUE(dim.set_block(kFar, -58, 3, state_of("minecraft:stone")));
    const auto look = [&](double x, double z, double tx, double tz) {
        const double from[3] = {x, -57.5, z}, to[3] = {tx, -57.5, tz};
        return clip(dim, from, to, ClipBlock::kCollider, ClipFluid::kNone);
    };
    // Further than any step an unmodified client takes, a block in the way is met...
    ClipHit h = look(0.5, 3.5, 3.0e7, 3.5);
    EXPECT_EQ(std::tie(h.hit, h.x, h.y, h.z, h.face), std::tuple(true, kNear, -58, 3, static_cast<u8>(kWest)));
    ASSERT_TRUE(dim.set_block(kNear, -58, 3, state_of("minecraft:air")));
    // ...and the look is over before the one behind it; from there on it is met again.
    EXPECT_FALSE(look(0.5, 3.5, 3.0e7, 3.5).hit);
    EXPECT_EQ(look(200.5, 3.5, 3.0e7, 3.5).x, kFar);
    // From corner to corner of the world.
    EXPECT_FALSE(look(-3.0e7, -3.0e7, 3.0e7, 3.0e7).hit);
}

TEST(Collide, AFenceIsMetFromTheCellAbove) {
    // A fence post is 1.5 blocks tall: a box that stands in the cell above it, a quarter of a
    // block over the post's top, comes down on that top - the cell the fence is in is not
    // one the box reaches into. That is what the cells beside a query are read for.
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    EXPECT_FALSE(dim.has_large_shapes());
    ASSERT_TRUE(dim.set_block(8, -60, 8, state_of("minecraft:oak_fence")));
    EXPECT_TRUE(dim.has_large_shapes());
    CollideScratch scratch;
    const Aabb box = entity_box(8.5, -58.25, 8.5, 0.25f, 0.25f);
    const double fall[3] = {0.0, -0.5, 0.0};
    double out[3];
    collide(dim, box, fall, 0.0f, false, out, scratch);
    EXPECT_EQ(out[1], -0.25);
    i32 pos[3];
    Aabb feet = entity_box(8.5, -58.5, 8.5, 0.25f, 0.25f);
    feet.max[1] = feet.min[1];
    feet.min[1] -= 1.0e-6;
    ASSERT_TRUE(supporting_block(dim, feet, 8.5, -58.5, 8.5, pos));
    EXPECT_EQ(pos[1], -60);
}

TEST(Collide, BambooStandsWhereItsPlacePutsIt) {
    // BambooStalkBlock.getCollisionShape: "SHAPE_COLLISION.move(state.getOffset(pos))" - a column three
    // sixteenths wide, moved by up to a quarter of a block by where the block is. What falls onto the
    // column where it stands comes down on its top; what falls where it would stand unmoved falls past.
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    const world::BlockState bamboo = state_of("minecraft:bamboo");
    i32 x = 0;
    double off[3] = {0, 0, 0};
    for (x = 1; x < 15; ++x) {  // a place that moves it far enough from the middle of its cell
        ASSERT_TRUE(world::outline_offset(bamboo, x, 8, off));
        if (std::abs(off[0]) > 0.15) break;
    }
    ASSERT_LT(x, 15);
    ASSERT_TRUE(dim.set_block(x, -60, 8, bamboo));
    CollideScratch scratch;
    const double fall[3] = {0.0, -0.5, 0.0};
    double out[3];
    collide(dim, entity_box(x + 0.5 + off[0], -58.75, 8.5 + off[2], 0.0625f, 0.25f), fall, 0.0f, false, out, scratch);
    EXPECT_EQ(out[1], -0.25);
    collide(dim, entity_box(x + 0.5, -58.75, 8.5 + off[2], 0.0625f, 0.25f), fall, 0.0f, false, out, scratch);
    EXPECT_EQ(out[1], -0.5);
    EXPECT_FALSE(no_collision(dim, entity_box(x + 0.5 + off[0], -59.5, 8.5 + off[2], 0.0625f, 0.25f)));
    EXPECT_TRUE(no_collision(dim, entity_box(x + 0.5, -59.5, 8.5 + off[2], 0.0625f, 0.25f)));
}

// ...and is met there by a look at what stops a body, by one that asks what is in the way of seeing, and by what flies: a
// dripstone was nothing to an arrow once.
TEST(Collide, ALookMeetsADripstoneWhereItsPlacePutsIt) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    // A tip that stands: six sixteenths wide, eleven high - and here a twelfth of a block east and an eighth north of the middle.
    const world::BlockState tip = state_of("minecraft:pointed_dripstone[vertical_direction=up]");
    double off[3];
    ASSERT_TRUE(outline_offset(tip, 5, 11, off));
    ASSERT_TRUE(dim.set_block(5, -60, 11, tip));
    const double west = 5.0 + (0.3125 + off[0]);
    for (const world::ClipBlock kind : {world::ClipBlock::kCollider, world::ClipBlock::kVisual}) {
        const double from[3] = {3.5, -59.7, 11.375}, to[3] = {7.5, -59.7, 11.375};
        const ClipHit h = world::clip(dim, from, to, kind, ClipFluid::kNone);
        ASSERT_TRUE(h.hit);
        EXPECT_EQ(std::tie(h.x, h.y, h.z, h.face), std::tuple(5, -60, 11, static_cast<u8>(kWest)));
        EXPECT_NEAR(h.at[0], west, 1e-12);
        EXPECT_TRUE(world::clip_hits(dim, from, to));
        // Beside it, where it would be in the middle of its cell; and over it.
        const double beside[3] = {3.5, -59.7, 11.625}, past[3] = {7.5, -59.7, 11.625};
        EXPECT_FALSE(world::clip(dim, beside, past, kind, ClipFluid::kNone).hit);
        EXPECT_FALSE(world::clip_hits(dim, beside, past));
        const double over[3] = {3.5, -59.3, 11.375}, there[3] = {7.5, -59.3, 11.375};
        EXPECT_FALSE(world::clip(dim, over, there, kind, ClipFluid::kNone).hit);
    }
    // An arrow stays in it, and stays there.
    phys::Scratch scratch;
    phys::Motion m{{3.5, -59.7, 11.375}, {1.0, 0, 0}};
    phys::Body body;
    body.no_gravity = true;
    phys::Arrow arrow;
    float rot[2] = {90.0f, 0.0f};
    for (u32 i = 0; i < 10; ++i) {
        phys::World w{dim, scratch};
        phys::arrow_tick(w, m, body, arrow, rot, [](void*) { return 0.25f; }, nullptr);
    }
    EXPECT_TRUE(arrow.in_ground);
    EXPECT_NEAR(m.pos[0], west - 0.05, 1e-6);
}

TEST(Collide, AShapeThatIsItsBlockEntitysIsAskedFor) {
    // A shulker box and what a piston is moving: the shape is their block entity's (Dimension::moving_shape).
    // With nobody to answer - or the answer "the table's" - a shulker box is a whole block and a block on its
    // way is nothing; with one, the boxes it gives are what a query meets - from the cell above too, and, of the
    // moving piston alone, from a cell on the edge of the query's range.
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    const world::BlockState box = state_of("minecraft:shulker_box"), moving = state_of("minecraft:moving_piston");
    ASSERT_TRUE(dim.set_block(8, -60, 8, box));
    ASSERT_TRUE(dim.set_block(12, -60, 8, moving));
    EXPECT_TRUE(dim.has_large_shapes());
    CollideScratch scratch;
    const double fall[3] = {0.0, -1.0, 0.0};
    double out[3];
    collide(dim, entity_box(8.5, -58.25, 8.5, 0.25f, 0.25f), fall, 0.0f, false, out, scratch);
    EXPECT_EQ(out[1], -0.75);  // shut: onto the block
    collide(dim, entity_box(12.5, -58.25, 8.5, 0.25f, 0.25f), fall, 0.0f, false, out, scratch);
    EXPECT_EQ(out[1], -1.0);  // through what is on its way, as far as the ground under it lets it

    struct Shapes {
        i32 asked = 0;
        bool lid_up = true;
    } shapes;
    dim.set_moving_shapes(
        [](const void* user, i32 x, i32 y, i32 z, world::BlockState s, double boxes[][6]) -> i32 {
            Shapes& me = *const_cast<Shapes*>(static_cast<const Shapes*>(user));
            ++me.asked;
            const bool shulker = s == state_of("minecraft:shulker_box");
            if (shulker && !me.lid_up) return Dimension::kTableShape;
            // The box with its lid half a block up; the block on its way half a block east of its place.
            const double lo[3] = {x + (shulker ? 0.0 : 0.5), static_cast<double>(y), static_cast<double>(z)};
            for (u32 a = 0; a < 3; ++a) boxes[0][a] = lo[a], boxes[0][3 + a] = lo[a] + 1.0;
            if (shulker) boxes[0][4] += 0.5;
            return 1;
        },
        &shapes);
    collide(dim, entity_box(8.5, -58.25, 8.5, 0.25f, 0.25f), fall, 0.0f, false, out, scratch);
    EXPECT_EQ(out[1], -0.25);  // the lid, met from the cell above the box's
    EXPECT_FALSE(no_collision(dim, entity_box(8.5, -58.75, 8.5, 0.25f, 0.25f)));
    collide(dim, entity_box(13.25, -58.25, 8.5, 0.25f, 0.25f), fall, 0.0f, false, out, scratch);
    EXPECT_EQ(out[1], -0.75);  // the half of the block that is in the next cell
    collide(dim, entity_box(12.25, -58.25, 8.5, 0.25f, 0.25f), fall, 0.0f, false, out, scratch);
    EXPECT_EQ(out[1], -1.0);  // ...and where it was, nothing
    EXPECT_GT(shapes.asked, 0);
    // ...and so does a line: onto the lid, whether it is looked at or something flies (an arrow over it would fall through to the
    // box), stopped at once where it begins under it; and the block on its way stops what flies, and is not looked at.
    const double over[3] = {8.5, -57.5, 8.5}, under[3] = {8.5, -58.75, 8.5}, ground[3] = {8.5, -61.5, 8.5};
    const double west[3] = {11.5, -59.5, 8.5}, east[3] = {12.9, -59.5, 8.5};
    for (const ClipBlock how : {ClipBlock::kOutline, ClipBlock::kCollider, ClipBlock::kVisual}) {
        const ClipHit onto = clip(dim, over, ground, how, ClipFluid::kNone);
        EXPECT_TRUE(onto.hit && !onto.inside && onto.y == -60);
        EXPECT_EQ(onto.at[1], -58.5);
        const ClipHit within = clip(dim, under, ground, how, ClipFluid::kNone);
        EXPECT_TRUE(within.hit && within.inside);
        EXPECT_NEAR(within.at[1], -58.75, 0.01);
        const ClipHit moved = clip(dim, west, east, how, ClipFluid::kNone);
        EXPECT_EQ(moved.hit, how != ClipBlock::kOutline);
        if (moved.hit) EXPECT_EQ(moved.at[0], 12.5);
    }
    // clip_hits asks the same (by its table a block on its way has no shape at all) - of the cells the line goes through, as
    // BlockGetter.traverseBlocks does: one that ends in the lid, but above the box's own cell, meets nothing.
    EXPECT_TRUE(clip_hits(dim, west, east));
    EXPECT_FALSE(clip_hits(dim, over, under));
    EXPECT_FALSE(clip(dim, over, under, ClipBlock::kCollider, ClipFluid::kNone).hit);
    // A query whose range has the block on an edge - one cell north and one cell up of the box - still asks
    // for the moving piston, and for nothing else there.
    shapes.asked = 0;
    EXPECT_TRUE(no_collision(dim, entity_box(12.5, -58.5, 9.5, 0.25f, 0.25f)));
    EXPECT_EQ(shapes.asked, 1);
    shapes.asked = 0;
    EXPECT_TRUE(no_collision(dim, entity_box(8.5, -58.5, 9.5, 0.25f, 0.25f)));
    EXPECT_EQ(shapes.asked, 0);
    shapes.lid_up = false;
    collide(dim, entity_box(8.5, -58.25, 8.5, 0.25f, 0.25f), fall, 0.0f, false, out, scratch);
    EXPECT_EQ(out[1], -0.75);
}

TEST(Collide, WhoIsAWallIsInTheWayAsABlockOfThatSize) {
    // Entity.collide has the boxes of who is a wall and the shapes of the blocks in one list
    // (collectCollidersIgnoringWorldBorder): a shulker that is shut stops, holds up and is stepped onto as a stone in its place
    // is - to the bit.
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension stones(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    Dimension empty(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    for (Dimension* d : {&stones, &empty}) d->ticking(0, 0);
    ASSERT_TRUE(stones.set_block(8, -40, 8, state_of("minecraft:stone")));  // (nothing else about: the ground is at -60)
    const Aabb stone{{8.0, -40.0, 8.0}, {9.0, -39.0, 9.0}};
    std::mt19937_64 rng{0x51'0B};
    const auto uniform = [&](double lo, double hi) { return lo + (hi - lo) * (static_cast<double>(rng() >> 11) * 0x1.0p-53); };
    CollideScratch scratch;
    u32 stopped = 0, stepped = 0, stood = 0;
    for (u32 i = 0; i < 60000; ++i) {
        static constexpr float kSizes[][2] = {{0.25f, 0.25f}, {0.9f, 1.4f}, {0.6f, 1.95f}, {1.4f, 0.9f}};
        const auto& size = kSizes[rng() % std::size(kSizes)];
        // (Often right on top of it, or on its floor.)
        const double y = rng() % 3 == 0 ? -39.0 : rng() % 3 == 0 ? -40.0 : uniform(-41.5, -38.0);
        const Aabb box = entity_box(uniform(6.5, 10.5), y, uniform(6.5, 10.5), size[0], size[1]);
        const double move[3] = {rng() % 4 ? uniform(-0.8, 0.8) : 0.0, rng() % 2 ? -0.0784000015258789 : uniform(-0.8, 0.8),
                                rng() % 4 ? uniform(-0.8, 0.8) : 0.0};
        const float step = rng() % 2 ? 1.0f : 0.6f;
        const bool on_ground = rng() % 2;
        double by_stone[3], by_wall[3];
        collide(stones, box, move, step, on_ground, by_stone, scratch);
        // (What Entity.collide asks for: the way and the step up.)
        const Aabb way = expand_towards(expand_towards(box, move[0], move[1], move[2]), 0.0, static_cast<double>(step), 0.0);
        const std::span<const Aabb> walls(&stone, intersects(way, stone) ? 1 : 0);
        collide(empty, box, move, step, on_ground, by_wall, scratch, kAskSections, {}, walls);
        for (u32 k = 0; k < 3; ++k)
            ASSERT_EQ(bits(by_stone[k]), bits(by_wall[k])) << "round " << i << " axis " << k << ": a stone leaves " << by_stone[k]
                                                           << ", a wall " << by_wall[k] << " of " << move[k];
        stopped += by_wall[0] != move[0] || by_wall[2] != move[2];
        stepped += move[1] <= 0 && by_wall[1] > 0;
        stood += move[1] < 0 && by_wall[1] == 0;
    }
    EXPECT_GT(stopped, 1000u);
    EXPECT_GT(stepped, 100u);
    EXPECT_GT(stood, 1000u);
    // ...and a spawn egg's mob comes to rest on one (EntityType.getYOffset: "level.getCollisions(null, aabb)").
    const Aabb pig = entity_box(8.5, -38.0, 8.5, 0.9f, 0.9f);
    EXPECT_EQ(spawn_offset(stones, 8, -39, 8, true, pig, scratch), 0.0);
    EXPECT_EQ(spawn_offset(empty, 8, -39, 8, true, pig, scratch, {&stone, 1}), 0.0);
    EXPECT_EQ(spawn_offset(empty, 8, -39, 8, true, pig, scratch), -1.0);
}

TEST(Collide, AnEggsMobComesToRestOnWhatIsUnderIt) {
    // EntityType.getYOffset: put at the middle of a cell one block up, it comes down on what that
    // cell holds - and, when it was put on top of the block that was clicked, on that block -
    // falling one block at most, two when moved up. On grass, whose top is at -60.
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    ASSERT_TRUE(dim.set_block(8, -60, 9, state_of("minecraft:stone_slab[type=bottom]")));
    ASSERT_TRUE(dim.set_block(8, -60, 10, state_of("minecraft:white_carpet")));
    ASSERT_TRUE(dim.set_block(8, -60, 11, state_of("minecraft:oak_fence")));
    ASSERT_TRUE(dim.set_block(8, -60, 13, state_of("minecraft:short_grass")));
    ASSERT_TRUE(dim.set_block(9, -60, 14, state_of("minecraft:stone")));  // beside the cell, as tall as a golem's knees
    ASSERT_TRUE(dim.set_block(9, -59, 14, state_of("minecraft:stone")));
    CollideScratch scratch;
    const auto offset = [&](i32 x, i32 y, i32 z, bool moved_up, float width, float height) {
        const Aabb box = entity_box(x + 0.5, static_cast<double>(y + 1), z + 0.5, width, height);
        const double fast = spawn_offset(dim, x, y, z, moved_up, box, scratch);
        EXPECT_EQ(bits(fast), bits(slow::spawn_offset(dim, x, y, z, moved_up, box)));
        return fast;
    };
    EXPECT_EQ(offset(8, -60, 8, true, 0.9f, 0.9f), 0.0);       // on top of the grass that was clicked
    EXPECT_EQ(offset(8, -59, 9, true, 0.9f, 0.9f), -0.5);      // ...of a bottom slab
    EXPECT_EQ(offset(8, -59, 10, true, 0.9f, 0.9f), -0.9375);  // ...of a carpet
    EXPECT_EQ(offset(8, -59, 11, true, 0.9f, 0.9f), 0.5);      // ...of a fence, which is 1.5 tall
    EXPECT_EQ(offset(8, -58, 12, false, 0.9f, 0.9f), 0.0);     // beside a block, air under it: it stays (and falls later)
    EXPECT_EQ(offset(8, -60, 13, false, 0.9f, 0.9f), 0.0);     // into a plant, which stops nothing
    EXPECT_EQ(offset(8, -60, 14, true, 1.4f, 2.7f), 0.0);      // wide: only its own column counts, not the stone beside it
}

TEST(Collide, TwoBlocksAsNearTheLaterOneIsStoodOn) {
    // Level.findSupportingBlock on a seam: of two blocks as near, the one Vec3i.compareTo puts
    // last - recorded on a vanilla server as the friction of an item sliding along such a seam
    // (the scenarios item_seam_* and item_corner_tie_*).
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    Aabb feet = entity_box(8.0, -60.0, 8.0, 0.25f, 0.25f);  // on the corner of four blocks
    feet.max[1] = feet.min[1];
    feet.min[1] -= 1.0e-6;
    i32 pos[3];
    ASSERT_TRUE(supporting_block(dim, feet, 8.0, -60.0, 8.0, pos));
    EXPECT_EQ(pos[0], 8);
    EXPECT_EQ(pos[1], -61);
    EXPECT_EQ(pos[2], 8);
}

TEST(Physics, ASpiderGoesUpWhatItRanInto) {
    // Spider.onClimbable is a flag of its own - "setClimbing(horizontalCollision)" behind every tick - and
    // LivingEntity.travel with it: no faster than 0.15 a tick sideways (handleOnClimbable), and 0.2 up where it runs
    // into something, of which gravity and the air leave (0.2 - 0.08) * 0.98 a tick. That rise is what a vanilla
    // server's spider was recorded going up a wall with (tools/vanilla/mob_probe.py, part fight: "it rises by").
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    for (i32 y = -60; y < -54; ++y)
        for (i32 z = 2; z < 9; ++z) dim.set_block(8, y, z, state_of("minecraft:stone"));
    dim.update_light();
    dim.end_tick();
    phys::Scratch scratch;
    phys::World world{dim, scratch};
    const phys::Kind kind = phys::living_kind(entity_type::kSpider);
    ASSERT_TRUE(kind.wall_climber);
    phys::Motion m{{6.5, -60.0, 5.5}, {0, 0, 0}};
    phys::Body b;
    phys::Steer steer;
    steer.zza = steer.speed = 0.3f;  // (walking east: yaw -90)
    double rises = 0;
    u32 risen = 0;
    for (u32 tick = 0; tick < 40; ++tick) {
        const double y = m.pos[1];
        ASSERT_EQ(phys::living_begin(world, kind, m, b), phys::Fate::kStays);
        phys::living_move(world, kind, m, b, steer, -90.0f);
        b.climbs = b.horizontal_collision;  // Spider.tick, behind LivingEntity's
        if (b.climbs && m.pos[1] > y) rises = m.pos[1] - y, ++risen;
    }
    EXPECT_GT(risen, 20u);
    EXPECT_NEAR(rises, 0.11760000228881837, 1e-12);
    EXPECT_EQ(m.vel[1], 0.11760000228881837);
    EXPECT_GT(m.pos[1], -58.0);
    EXPECT_EQ(b.fall_distance, 0.0);
    // A zombie that runs into the same wall stays on the ground.
    const phys::Kind zombie = phys::living_kind(entity_type::kZombie);
    phys::Motion zm{{6.5, -60.0, 5.5}, {0, 0, 0}};
    phys::Body zb;
    for (u32 tick = 0; tick < 40; ++tick) {
        ASSERT_EQ(phys::living_begin(world, zombie, zm, zb), phys::Fate::kStays);
        phys::living_move(world, zombie, zm, zb, steer, -90.0f);
        zb.climbs = zb.horizontal_collision;  // (were it asked: Kind::wall_climber says whose flag it is)
    }
    EXPECT_EQ(zm.pos[1], -60.0);
}

TEST(Physics, ABodyOfAnotherSizeHasItsOwnEyesAndShallows) {
    // Entity.getFluidJumpThreshold: "(double) getEyeHeight() < 0.4 ? 0.0 : 0.4" - as the generated rows were read, of every
    // type but the Breeze, whose is "(double) getEyeHeight()".
    for (u32 type = 0; type < entity_type::kCount; ++type) {
        EXPECT_EQ(gp::kEntity[type].shallow_to_eyes, type == entity_type::kBreeze) << type;
        EXPECT_EQ(phys::fluid_jump_threshold(entity_type::kInfo[type].eye_height, gp::kEntity[type].shallow_to_eyes),
                  gp::kEntity[type].jump_threshold)
            << type;
    }
    EXPECT_EQ(phys::living_kind(entity_type::kBreeze).jump_threshold, static_cast<double>(1.3452f));
    // (...and one of half its size, by its `scale`, has its shallows half as deep.)
    phys::Kind half = phys::living_kind(entity_type::kBreeze);
    phys::resize(half, 0.3f, 0.885f, 0.6726f);
    EXPECT_EQ(half.jump_threshold, static_cast<double>(0.6726f));
    EXPECT_EQ(phys::fluid_jump_threshold(0.4f), 0.4);  // (a fox: as a double that float is a hair over 0.4)
    EXPECT_EQ(phys::fluid_jump_threshold(std::nextafter(0.4f, 0.0f)), 0.0);
    // Chicken.BABY_DIMENSIONS: "EntityDimensions.scalable(0.3f, 0.4f).withEyeHeight(0.28125f)" - and what a chick is but for
    // its size is a chicken.
    const float* const baby = mobs::kMobs[mobs::kMobOf[entity_type::kChicken]].baby;
    const phys::Kind& hen = phys::living_kind(entity_type::kChicken);
    phys::Kind chick = hen;
    phys::resize(chick, baby[0], baby[1], baby[2]);
    EXPECT_EQ(chick.width, 0.3f);
    EXPECT_EQ(chick.height, 0.4f);
    EXPECT_EQ(chick.eye_height, 0.28125f);
    EXPECT_EQ(chick.jump_threshold, 0.0);
    EXPECT_EQ(hen.jump_threshold, 0.4);
    EXPECT_EQ(chick.gravity, hen.gravity);
    EXPECT_EQ(chick.fall_kept, hen.fall_kept);
    EXPECT_EQ(chick.max_up_step, hen.max_up_step);
    // ...and back: one that grew up is what its type is.
    const entity_type::Info& grown = entity_type::kInfo[entity_type::kChicken];
    phys::resize(chick, grown.width, grown.height, grown.eye_height);
    EXPECT_EQ(chick.width, hen.width);
    EXPECT_EQ(chick.height, hen.height);
    EXPECT_EQ(chick.eye_height, hen.eye_height);
    EXPECT_EQ(chick.jump_threshold, hen.jump_threshold);
}

TEST(Physics, WhatIsNowhereIsInNoFluid) {
    // Entity.updateFluidInteraction asks the cells its box is in - of a box that is no number, or of which one end is as far
    // off as cells are counted, every cell there would be. (A click's place in its block may be a NaN: Game::use_rocket_on.)
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    dim.set_block(8, -60, 8, state_of("minecraft:water"));
    dim.update_light();
    dim.end_tick();
    phys::Scratch scratch;
    const auto wet_at = [&](double x, double y, double z) {
        phys::World world{dim, scratch};
        phys::Motion m{{x, y, z}, {0, 0, 0}};
        phys::Body b;
        EXPECT_EQ(phys::shot_base_tick(world, phys::kRocket, m, b), phys::Fate::kStays);
        return b.in_water;
    };
    EXPECT_TRUE(wet_at(8.5, -60.0, 8.5));
    const double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
    for (const double none : {nan, -inf, inf, -3.0e9, 3.0e9}) {
        EXPECT_FALSE(wet_at(none, -60.0, 8.5)) << none;
        EXPECT_FALSE(wet_at(8.5, -60.0, none)) << none;
    }
    EXPECT_FALSE(wet_at(8.5, nan, 8.5));
}

TEST(Physics, NothingSlowsAWindCharge) {
    // AbstractWindCharge: getInertia 1, getLiquidInertia that, accelerationPower 0 of one that was thrown - and 0.1 of one that
    // was hit back (AbstractHurtingProjectile.onDeflection). A small fireball in the same water has 0.8 of its speed left a tick.
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    for (i32 x = 5; x < 12; ++x)  // (as deep all about: no current)
        for (i32 z = 5; z < 12; ++z) dim.set_block(x, -60, z, state_of("minecraft:water"));
    dim.update_light();
    dim.end_tick();
    phys::Scratch scratch;
    phys::World world{dim, scratch};
    const auto tick = [&](const phys::Kind& kind, phys::Motion& m, phys::Body& b, double power) {
        float rot[2] = {0, 0};
        phys::Flight f;
        phys::hurting_begin(world, kind, m, b, power, f);
        EXPECT_FALSE(f.block.hit);
        const double from[3] = {f.from[0], f.from[1], f.from[2]};
        phys::hurting_move(world, kind, m, b, from, f.to, rot);
        EXPECT_EQ(phys::shot_base_tick(world, kind, m, b), phys::Fate::kStays);
    };
    phys::Motion m{{8.5, 0.0, 8.5}, {0.3, 0.2, 0.5}};
    phys::Body b;
    double z = 8.5;
    for (u32 i = 0; i < 10; ++i) tick(phys::kWindCharge, m, b, 0.0), z += 0.5;
    EXPECT_EQ(m.vel[0], 0.3);
    EXPECT_EQ(m.vel[1], 0.2);
    EXPECT_EQ(m.vel[2], 0.5);
    EXPECT_EQ(m.pos[2], z);
    m = {{8.5, 0.0, 8.5}, {0.0, 0.0, 1.0}};
    tick(phys::kWindCharge, m, b, 0.1);
    EXPECT_EQ(m.vel[2], 1.1);
    phys::Motion charge{{8.5, -59.6, 8.2}, {0.0, 0.0, 0.05}}, ball = charge;
    phys::Body its, other;
    for (u32 i = 0; i < 2; ++i) tick(phys::kWindCharge, charge, its, 0.0), tick(phys::kHurting, ball, other, 0.0);
    EXPECT_TRUE(its.in_water);
    EXPECT_TRUE(other.in_water);
    EXPECT_EQ(charge.vel[2], 0.05);
    EXPECT_LT(ball.vel[2], 0.04);
    // AbstractWindCharge.makeBoundingBox: from 0.15 under where it is. Over water that stands eight ninths high it is in it where
    // a fireball, whose box begins where that is, is not.
    charge = ball = {{8.5, -59.05, 8.5}, {0.0, 0.0, 0.0}};
    its = other = {};
    tick(phys::kWindCharge, charge, its, 0.0);
    tick(phys::kHurting, ball, other, 0.0);
    EXPECT_TRUE(its.in_water);
    EXPECT_FALSE(other.in_water);
}

TEST(Physics, AChickIsLiftedByWaterItsMotherStandsIn) {
    // LivingEntity.aiStep, of one that wants to jump: "if (inWaterAndHasFluidHeight && (!onGround() || fluidHeight >
    // fluidJumpThreshold)) jumpInLiquid(FluidTags.WATER)" - 0.04 up a tick, of one that floats - and else, on the ground,
    // jumpFromGround: 0.42 up. Water of three eighths (FlowingFluid.getOwnHeight: amount / 9.0f) is a third of a block deep:
    // shallow to a hen, whose threshold is 0.4, and to no chick, whose is nought. Of four it is 0.444: shallow to neither.
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    phys::Scratch scratch;
    phys::World world{dim, scratch};
    const phys::Kind& hen = phys::living_kind(entity_type::kChicken);
    const float* const baby = mobs::kMobs[mobs::kMobOf[entity_type::kChicken]].baby;
    phys::Kind chick = hen;
    phys::resize(chick, baby[0], baby[1], baby[2]);
    const auto rises = [&](const phys::Kind& kind, std::string_view water) {
        for (i32 x = 6; x < 11; ++x)  // (as deep all about: no current)
            for (i32 z = 6; z < 11; ++z) dim.set_block(x, -60, z, state_of(water));
        dim.update_light();
        dim.end_tick();
        phys::Motion m{{8.5, -60.0, 8.5}, {0, 0, 0}};
        phys::Body b;
        phys::Steer steer;
        steer.floats = true;
        const auto tick = [&] {
            EXPECT_EQ(phys::living_begin(world, kind, m, b), phys::Fate::kStays);
            phys::living_move(world, kind, m, b, steer, 0.0f);
        };
        for (u32 i = 0; i < 4; ++i) tick();  // (it comes to stand: a body that was just made is in the air)
        EXPECT_TRUE(b.on_ground);
        EXPECT_TRUE(b.in_water);
        EXPECT_EQ(m.pos[1], -60.0);
        steer.jumping = true;
        tick();
        return m.pos[1] - -60.0;
    };
    // (Water pulls down what stands in it by a sixteenth of its gravity, 0.005 a tick: of the 0.04 there is 0.035 left. A
    // jump is as high as it is: "Math.max((double) jumpPower, movement.y)".)
    EXPECT_NEAR(rises(chick, "minecraft:water[level=5]"), 0.035, 1.0e-6);
    EXPECT_NEAR(rises(hen, "minecraft:water[level=5]"), 0.42, 1.0e-6);
    EXPECT_NEAR(rises(chick, "minecraft:water[level=4]"), 0.035, 1.0e-6);
    EXPECT_NEAR(rises(hen, "minecraft:water[level=4]"), 0.035, 1.0e-6);
}

TEST(Physics, ACloudIsInWaterAndNoCurrentPushesIt) {
    // AreaEffectCloud's base tick: it is in water, and half its fall is nobody's concern - but the way each cell runs is not
    // asked (phys::kCloud says why). An item in the same water is carried.
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    for (i32 x = 5; x < 12; ++x)
        for (i32 z = 5; z < 12; ++z) dim.set_block(x, -60, z, state_of("minecraft:water[level=" + std::to_string(x - 5) + "]"));
    dim.update_light();
    dim.end_tick();
    phys::Scratch scratch;
    phys::World world{dim, scratch};
    phys::Motion cloud{{8.5, -60.0, 8.5}, {0, 0, 0}}, item = cloud;
    phys::Body b, other;
    for (u32 i = 0; i < 3; ++i) {
        EXPECT_EQ(phys::still_tick(world, phys::kCloud, cloud, b), phys::Fate::kStays);
        phys::still_tick(world, phys::kItem, item, other);
    }
    EXPECT_TRUE(b.in_water);
    EXPECT_GT(b.water_height, 0.0);
    EXPECT_EQ(cloud.vel[0], 0.0);
    EXPECT_EQ(cloud.vel[2], 0.0);
    EXPECT_GT(item.vel[0], 0.0);
}

TEST(Physics, ACamelThatLiesHoldsStill) {
    // Camel.travel: "if (refuseToMove() && onGround()) { setDeltaMovement(getDeltaMovement().multiply(0, 1, 0)); input =
    // input.multiply(0, 1, 0); }" - what it wants and what pushed it are nothing on the ground, and are what they are in
    // the air. It steps up by a block and a half (its STEP_HEIGHT).
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    dim.update_light();
    dim.end_tick();
    phys::Scratch scratch;
    phys::World world{dim, scratch};
    const phys::Kind kind = phys::living_kind(entity_type::kCamel);
    EXPECT_EQ(kind.max_up_step, 1.5f);
    phys::Steer steer;
    steer.zza = steer.speed = 0.2f;  // (walking east: yaw -90)
    const auto walk = [&](phys::Motion& m, phys::Body& b, u32 ticks) {
        for (u32 tick = 0; tick < ticks; ++tick) {
            ASSERT_EQ(phys::living_begin(world, kind, m, b), phys::Fate::kStays);
            phys::living_move(world, kind, m, b, steer, -90.0f);
        }
    };
    phys::Motion m{{4.5, -60.0, 8.5}, {0, 0, 0}};
    phys::Body b;
    b.holds_still = true;
    walk(m, b, 2);  // (it comes to stand: a body that was just made is in the air for its first tick)
    ASSERT_TRUE(b.on_ground);
    const double at = m.pos[0];
    m.vel[0] = 0.5, m.vel[2] = -0.5;  // pushed
    walk(m, b, 10);
    EXPECT_EQ(m.pos[0], at);
    EXPECT_EQ(m.pos[2], 8.5);
    EXPECT_EQ(m.pos[1], -60.0);
    b.holds_still = false;
    walk(m, b, 10);
    EXPECT_GT(m.pos[0], at + 0.5);
    // In the air it goes where it was thrown.
    phys::Motion thrown{{4.5, -55.0, 8.5}, {0.3, 0.2, 0}};
    phys::Body tb;
    tb.holds_still = true;
    walk(thrown, tb, 4);
    EXPECT_FALSE(tb.on_ground);
    EXPECT_GT(thrown.pos[0], 5.0);
}

TEST(Physics, ASnifferPushesOffAsItJumps) {
    // Sniffer.jumpFromGround, behind LivingEntity's: one that walks somewhere (Steer::pushes_off) and is all but still -
    // a tenth of a block a tick sideways, squared - is moved ahead by "moveRelative(0.1f, new Vec3(0.0, 0.0, 1.0))".
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    phys::Scratch scratch;
    phys::World world{dim, scratch};
    const phys::Kind kind = phys::living_kind(entity_type::kSniffer);
    // How far south (its yaw is nought) and up the tick of its jump takes one that goes south with `had`.
    const auto jumps = [&](bool pushes_off, double had) {
        phys::Motion m{{8.5, -60.0, 8.5}, {0, 0, 0}};
        phys::Body b;
        phys::Steer steer;
        for (u32 tick = 0; tick < 3; ++tick) {  // (it stands)
            EXPECT_EQ(phys::living_begin(world, kind, m, b), phys::Fate::kStays);
            phys::living_move(world, kind, m, b, steer, 0.0f);
        }
        EXPECT_TRUE(b.on_ground);
        m.pos[2] = 8.5, m.vel[2] = had;
        steer.jumping = true, steer.pushes_off = pushes_off;
        EXPECT_EQ(phys::living_begin(world, kind, m, b), phys::Fate::kStays);
        phys::living_move(world, kind, m, b, steer, 0.0f);
        EXPECT_EQ(m.pos[0], 8.5);
        return std::pair{m.pos[2] - 8.5, m.pos[1] + 60.0};
    };
    const auto [ahead, up] = jumps(true, 0.0);
    EXPECT_NEAR(ahead, 0.10000000149011612, 1e-12);
    EXPECT_NEAR(up, 0.41999998688697815, 1e-12);
    EXPECT_EQ(jumps(false, 0.0).first, 0.0);
    // Just under a tenth of a block a tick it is pushed, at more than that it is not.
    EXPECT_NEAR(jumps(true, 0.09).first, 0.09 + 0.10000000149011612, 1e-12);
    EXPECT_NEAR(jumps(true, 0.2).first, 0.2, 1e-12);
}

TEST(Physics, ARabbitJumpsAsHighAsItWantsTo) {
    // Rabbit.getJumpPower: "super.getJumpPower(baseJumpPower / 0.42f)" - its JUMP_STRENGTH, 0.42f, times that -, of a base of
    // 0.2, 0.3 or 0.5 (Steer::jump_tenths); and Rabbit.jumpFromGround, behind it: "moveRelative(0.1f, new Vec3(0.0, isBaby() ?
    // 0.5 : 1.5, 1.0))" - a way that is longer than one, so of length one before it is scaled (Steer::pushes_up, in halves).
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    phys::Scratch scratch;
    phys::World world{dim, scratch};
    const phys::Kind kind = phys::living_kind(entity_type::kRabbit);
    const auto jumps = [&](u8 tenths, bool pushes_off, u8 up) {
        phys::Motion m{{8.5, -60.0, 8.5}, {0, 0, 0}};
        phys::Body b;
        phys::Steer steer;
        for (u32 tick = 0; tick < 3; ++tick) {  // (it stands)
            EXPECT_EQ(phys::living_begin(world, kind, m, b), phys::Fate::kStays);
            phys::living_move(world, kind, m, b, steer, 0.0f);
        }
        EXPECT_TRUE(b.on_ground);
        steer.jumping = true, steer.jump_tenths = tenths, steer.pushes_off = pushes_off, steer.pushes_up = up;
        EXPECT_EQ(phys::living_begin(world, kind, m, b), phys::Fate::kStays);
        phys::living_move(world, kind, m, b, steer, 0.0f);
        EXPECT_EQ(steer.no_jump_delay, 10) << "what a game asks whether it jumped by";
        return std::pair{m.pos[1] + 60.0, m.pos[2] - 8.5};
    };
    EXPECT_NEAR(jumps(0, false, 0).first, 0.42, 1e-7);
    EXPECT_NEAR(jumps(2, false, 0).first, 0.2, 1e-7);
    EXPECT_NEAR(jumps(3, false, 0).first, 0.3, 1e-7);
    EXPECT_NEAR(jumps(5, false, 0).first, 0.5, 1e-7);
    const auto [high, far] = jumps(3, true, 3);
    EXPECT_NEAR(high, 0.3 + 0.1 * 1.5 / std::sqrt(3.25), 1e-7);
    EXPECT_NEAR(far, 0.1 / std::sqrt(3.25), 1e-7);
    const auto [low, near] = jumps(3, true, 1);
    EXPECT_NEAR(low, 0.3 + 0.1 * 0.5 / std::sqrt(1.25), 1e-7);
    EXPECT_NEAR(near, 0.1 / std::sqrt(1.25), 1e-7);
}

TEST(Physics, AShulkerIsAWallToWhateverMoves) {
    // Entity.collide, "level().getEntityCollisions(this, ...)", and the noCollision of ItemEntity.tick, ExperienceOrb.tick,
    // AbstractArrow.shouldFall: one that stands at (8, -60, 8), open by a half - its top is at -58.5.
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    dim.update_light();
    dim.end_tick();
    phys::Scratch scratch;
    Walls walls;
    walls.put(0, 8, -60, 8, 0.5);
    const auto world = [&] {  // (the game makes one a tick)
        phys::World w{dim, scratch};
        walls.ask(w);
        return w;
    };

    // An item comes to lie on its lid, on no block, and does not rest there; when it is gone the item lies on the grass, and
    // does.
    phys::Motion m{{8.5, -56.0, 8.5}, {0, 0, 0}};
    phys::Body b;
    phys::ItemRest rest;
    u32 tick = 0;
    const auto falls = [&](u32 ticks) {
        bool rests = false;
        for (u32 i = 0; i < ticks; ++i) {
            phys::World w = world();
            phys::item_tick(w, m, b, ++tick, 1, a_quarter, nullptr);
            if (((tick + 1) & 3) == 0 && b.on_ground) rests = phys::item_rests(w, m, b, tick, 1, rest);
        }
        return rests;
    };
    EXPECT_FALSE(falls(60));
    EXPECT_EQ(m.pos[1], -58.5);
    EXPECT_TRUE(b.on_ground);
    EXPECT_FALSE(b.has_support);
    EXPECT_TRUE(b.on_ground_no_blocks);
    walls.all[0].there = false;
    EXPECT_TRUE(falls(60));
    EXPECT_EQ(m.pos[1], -60.0);
    EXPECT_TRUE(b.has_support);
    // It comes to stand where the item lies: that is in it, and is shot out through the nearest side - of four as near, the
    // north: moveTowardsClosestSpace, "random.nextFloat() * 0.2f + 0.1f" fast.
    walls.all[0].there = true;
    falls(1);
    EXPECT_TRUE(b.no_physics);
    EXPECT_NEAR(m.pos[2], 8.5 - 0.15, 1.0e-6);

    // In the open air, where no block is near and none is looked at, as well.
    walls.put(1, 8, 20, 8);
    m = {{8.5, 23.0, 8.5}, {0, 0, 0}}, b = {};
    falls(40);
    EXPECT_EQ(m.pos[1], 21.0);
    EXPECT_TRUE(b.on_ground);

    // A cow walks into its side, and is where that is with half its 0.9; a block that is as low as a boat it steps up onto.
    const phys::Kind cow = phys::living_kind(entity_type::kCow);
    phys::Steer steer;
    steer.zza = steer.speed = 0.2f;  // (east: yaw -90)
    const auto walks = [&](double z) {
        phys::Motion at{{6.5, -60.0, z}, {0, 0, 0}};
        phys::Body body;
        for (u32 i = 0; i < 40; ++i) {  // (0.088 a tick, once it has come to stand and set off)
            phys::World w = world();
            EXPECT_EQ(phys::living_begin(w, cow, at, body), phys::Fate::kStays);
            phys::living_move(w, cow, at, body, steer, -90.0f);
        }
        return std::pair{at, body};
    };
    const auto [stopped, its] = walks(8.5);
    EXPECT_NEAR(stopped.pos[0], 8.0 - 0.45, 1.0e-6);
    EXPECT_EQ(stopped.pos[1], -60.0);
    EXPECT_TRUE(its.horizontal_collision);
    walls.all[2] = {{{8.0, -60.0, 11.5}, {30.0, -59.4375, 13.5}}, 102, true};
    const auto [stepped, on_it] = walks(12.5);
    EXPECT_GT(stepped.pos[0], 8.0);
    EXPECT_EQ(stepped.pos[1], -59.4375);
    EXPECT_TRUE(on_it.on_ground);

    // Who is the wall is none to itself: it goes where it is moved, and another does not.
    const phys::Kind shulker = phys::living_kind(entity_type::kShulker);
    for (const bool itself : {true, false}) {
        phys::World w = world();
        w.mover = itself ? walls.all[0].who : 1;
        phys::Motion at{{8.5, -60.0, itself ? 8.5 : 7.4}, {0, 0, 0}};
        phys::Body body;
        phys::move(w, shulker, at, body, 0.0, 0.0, 0.5);
        EXPECT_NEAR(at.pos[2], itself ? 9.0 : 7.5, 1.0e-9) << itself;
    }

    // An orb that is in it does not fall (`colliding`), and an arrow whose block is gone beside it stays where it is stuck.
    for (const bool there : {true, false}) {
        walls.all[0].there = there;
        phys::World w = world();
        phys::Motion orb{{8.5, -59.5, 8.5}, {0, 0, 0}};
        phys::Body orb_body;
        phys::orb_tick(w, orb, orb_body, nullptr, 0, a_quarter, nullptr);
        EXPECT_EQ(orb_body.needs_sync, there);  // (shot out: moveTowardsClosestSpace)
        phys::Motion stuck{{7.97, -59.5, 8.5}, {0, 0, 0}};
        phys::Body arrow_body;
        phys::Arrow arrow;
        arrow.in_ground = arrow.has_last_state = true, arrow.last_state = state_of("minecraft:stone");
        float rot[2] = {0, 0};
        phys::Flight flight;
        phys::World again = world();
        phys::arrow_begin(again, stuck, arrow_body, arrow, rot, flight, a_quarter, nullptr);
        EXPECT_EQ(arrow.in_ground, there);
    }

    // And a world without one asks nobody.
    const u32 asked = walls.asked;
    phys::World alone{dim, scratch};
    phys::Motion past{{8.5, -57.0, 8.5}, {0, 0, 0}};
    phys::Body past_body;
    walls.all[0].there = true;
    for (u32 i = 1; i <= 40; ++i) phys::item_tick(alone, past, past_body, i, 1, a_quarter, nullptr);
    EXPECT_EQ(past.pos[1], -60.0);
    EXPECT_EQ(walls.asked, asked);
    EXPECT_FALSE(alone.walled);
}

TEST(Physics, ADirectionIsMadeOfTwoAngles) {
    // Vec3.directionFromRotation: south at a yaw of nought, west at 90; straight down at a pitch of 90.
    double d[3];
    phys::direction_from_rotation(0.0f, 0.0f, d);
    EXPECT_NEAR(d[0], 0.0, 1e-6);
    EXPECT_NEAR(d[1], 0.0, 1e-6);
    EXPECT_NEAR(d[2], 1.0, 1e-6);
    phys::direction_from_rotation(0.0f, 90.0f, d);
    EXPECT_NEAR(d[0], -1.0, 1e-6);
    EXPECT_NEAR(d[2], 0.0, 2e-4);  // (the table's step)
    phys::direction_from_rotation(90.0f, 0.0f, d);
    EXPECT_NEAR(d[1], -1.0, 1e-6);
    EXPECT_NEAR(d[2], 0.0, 2e-4);
}

TEST(Physics, TheSineTableIsTheJvms) {
    // Mth.SIN: 65536 floats of (float) Math.sin(i / 10430.378350470453). The checksum (FNV-1a
    // over the floats' bytes) is what a JVM computes - Java 25, Math.sin and StrictMath.sin alike. (Four of them are written over
    // with what a sine is there.)
    u64 h = 0xcbf29ce484222325ull;
    for (u32 i = 0; i < 65536; ++i) {
        const u32 b = std::bit_cast<u32>(static_cast<float>(std::sin(static_cast<double>(i) / 10430.378350470453)));
        for (u32 k = 0; k < 4; ++k) {
            h ^= (b >> (8 * k)) & 0xFF;
            h *= 0x100000001b3ull;
        }
    }
    EXPECT_EQ(h, 0x115b15b6ad9d2006ull);
    const float* const table = phys::sin_table();
    constexpr float kQuarters[4] = {0.0f, 1.0f, 0.0f, -1.0f};
    for (u32 i = 0; i < 65536; ++i) {
        const float sine = static_cast<float>(std::sin(static_cast<double>(i) / 10430.378350470453));
        ASSERT_EQ(table[i], i % 16384 ? sine : kQuarters[i / 16384]) << i;
    }
}

TEST(Physics, WhatIsWaterToABodyIsTheFluid) {
    // Entity.isInWater: "fluidInteraction.isInFluid(FluidIds.WATER)", isInLava likewise - the fluid itself, whatever a pack puts
    // into #water. What vanilla asks by a tag (getFluidHeight, isEyeInFluid of a FluidTags) is that tag's to say.
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    dim.set_block(4, -60, 4, state_of("minecraft:water"));
    dim.set_block(12, -60, 12, state_of("minecraft:lava"));
    dim.update_light();
    dim.end_tick();
    phys::Scratch scratch;
    struct Is {
        bool water, lava, of_water, of_lava, eyes_of_water, swims;
        bool operator==(const Is&) const = default;
    };
    const auto in = [&](double at) {
        phys::World world{dim, scratch};
        phys::Motion m{{at, -60.0, at}, {0, 0, 0}};
        phys::Body b;
        phys::shot_base_tick(world, phys::kOrb, m, b);
        return Is{b.in_water,
                  phys::is_in_lava(b),
                  phys::fluid_height_of(b, fluid::kInWater) > 0.5,
                  phys::fluid_height_of(b, fluid::kInLava) > 0.5,
                  phys::eyes_in_fluid(b, fluid::kInWater),
                  phys::fluid_height_of(b, fluid::kSwimmable) > 0};
    };
    EXPECT_EQ(in(4.5), (Is{true, false, true, false, true, true}));
    EXPECT_EQ(in(12.5), (Is{false, true, false, true, false, false}));
    EXPECT_EQ(in(8.5), Is{});
    base::LiveRows rows;
    for (u32 f = 1; f < fluid::kStateCount; ++f) {  // (lava is #water and #swimmable, and water nothing)
        const bool lava = fluid_family(static_cast<FluidState>(f)) == fluid::kLavaFamily;
        const u8 other = static_cast<u8>((fluid::kFlags[f] & ~(fluid::kInWater | fluid::kInLava | fluid::kSwimmable)) |
                                         (lava ? fluid::kInWater | fluid::kSwimmable : 0));
        rows.set(fluid::kFlags[f], other);
    }
    {
        base::LiveTables tables;
        tables.apply(rows.patches());
        EXPECT_EQ(in(4.5), (Is{true, false, false, false, false, false}));
        EXPECT_EQ(in(12.5), (Is{false, true, true, false, true, true}));
    }
    EXPECT_EQ(in(4.5), (Is{true, false, true, false, true, true}));
}

namespace {

// A flat world - grass at y = -61 - whose blocks a test sets, and a tick of whoever is in it.
struct Ground {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    phys::Scratch scratch;

    Ground() { dim.ticking(0, 0); }
    void fill(i32 y, std::string_view block) {  // (as deep all about: no current)
        for (i32 x = 4; x < 13; ++x)
            for (i32 z = 4; z < 13; ++z) dim.set_block(x, y, z, state_of(block));
    }
    phys::World world() { return {dim, scratch}; }
    void tick(const phys::Kind& kind, phys::Motion& m, phys::Body& b, phys::Steer& steer) {
        phys::World w = world();
        EXPECT_EQ(phys::living_begin(w, kind, m, b), phys::Fate::kStays);
        phys::living_move(w, kind, m, b, steer, 0.0f);
    }
};

}  // namespace

TEST(Physics, AFallIsCountedBehindTheBlocksAndByTheFluids) {
    // Entity.updateFallDistanceAndCheckFallDamage: "if (movementY < 0.0) fallDistance -= movementY; fallDistance *=
    // fluidInteraction.getFallDistanceMultiplier()" - no more in floats -, at the end of applyEffectsFromBlocks.
    Ground g;
    const phys::Kind& pig = phys::living_kind(entity_type::kPig);
    const auto falls = [&](std::string_view block, double from, double by, double x = 8.5) {
        g.dim.set_block(8, -44, 8, state_of(block));
        phys::Motion m{{x, from, 8.5}, {0, by, 0}};
        phys::Body b;
        b.first_tick = false, b.fall_distance = 20.0;
        phys::World w = g.world();
        phys::living_tick(w, pig, m, b);
        g.dim.set_block(8, -44, 8, kAir);
        return b.fall_distance;
    };
    EXPECT_EQ(falls("minecraft:air", -43.3, -0.3), 20.0 + (-43.3 - (-43.3 - 0.3)));
    // A ladder ends what it fell before, where the middle of its feet goes through it - and this tick's way counts behind that.
    EXPECT_EQ(falls("minecraft:ladder", -43.5, -0.75), 0.75);
    EXPECT_EQ(falls("minecraft:ladder", -43.5, -0.75, 9.2), 20.75) << "only its side is in it";
    EXPECT_EQ(falls("minecraft:ladder", -40.0, -0.75), 20.75);
    // Water that its way led through leaves nothing, though it was in none as its tick began; lava, by what that found.
    EXPECT_EQ(falls("minecraft:water", -42.5, -1.0), 0.0);
    EXPECT_EQ(falls("minecraft:lava", -42.5, -1.0), 21.0);
    EXPECT_EQ(falls("minecraft:lava", -43.5, 0.0), 10.0);
}

TEST(Physics, AClientsFallIsCountedWhereAllIsThere) {
    // updateFallDistanceAndCheckFallDamageForClientControlledEntity: "if (touchingUnloadedChunk()) return" - of its box, and a
    // block about it.
    Ground g;
    i32 beyond = 1;
    while (g.dim.find(beyond, 0)) ++beyond;
    const double edge = beyond * 16.0;  // from here on there is nothing
    const phys::Kind& player = phys::living_kind(entity_type::kPlayer);
    const auto falls = [&](double x) {
        phys::Body b;
        phys::OwnWay own;
        phys::Movement leg;
        phys::Checked check;
        phys::Motion m{{x, -46.0, 8.5}, {0, 0, 0}};
        const double from[3] = {x, -43.0, 8.5};
        phys::World w = g.world();
        phys::player_moved(w, player, m, b, own, from, false, 0.0f, leg, check);
        return b.fall_distance;
    };
    EXPECT_EQ(falls(8.5), 3.0);
    EXPECT_EQ(falls(edge - 2.5), 3.0);
    EXPECT_EQ(falls(edge - 1.2), 0.0) << "a tenth of a block of what is about it is in a chunk that is not there";
    EXPECT_EQ(falls(edge - 1.5), 0.0) << "(its far side is rounded up: Mth.ceil)";
    EXPECT_EQ(falls(edge + 4.5), 0.0);
}

TEST(Physics, WhatFliesFallsAndNoGroundEndsIt) {
    // Ghast.checkFallDamage: nothing - but how far it fell is Entity's to count, and that is final.
    Ground g;
    phys::Body b;
    const auto tick = [&](u32 type, double from) {
        phys::Motion m{{8.5, from, 8.5}, {0, -0.5, 0}};
        b.on_ground = false;
        phys::World w = g.world();
        phys::living_tick(w, phys::living_kind(type), m, b);
    };
    tick(entity_type::kGhast, -40.0);
    EXPECT_EQ(b.fall_distance, 0.5);
    b.fall_distance = 7.0;
    tick(entity_type::kGhast, -60.0);
    EXPECT_TRUE(b.on_ground);
    EXPECT_EQ(b.fall_distance, 7.0);
    EXPECT_FALSE(b.landed);
    tick(entity_type::kPig, -60.0);  // ...and a pig there comes down
    EXPECT_EQ(b.fall_distance, 0.0);
    EXPECT_TRUE(b.landed);
    EXPECT_EQ(b.landed_distance, 7.0);
}

TEST(Physics, WhatFellFarIsStoppedByPowderSnow) {
    // PowderSnowBlock.getCollisionShape, of a look for a shot: nothing, but nine tenths of the block to what has fallen more than
    // two and a half blocks - which an arrow has, for its way counts as anybody's (Entity.applyEffectsFromBlocks).
    Ground g;
    g.dim.set_block(8, -50, 8, state_of("minecraft:powder_snow"));
    const auto shot = [&](double from) {
        phys::Motion m{{8.5, from, 8.5}, {0, -1.0, 0}};
        phys::Body b;
        phys::Arrow a;
        float rot[2] = {0, 0};
        for (u32 i = 0; i < 30 && !a.in_ground; ++i) {
            phys::World w = g.world();
            EXPECT_EQ(phys::arrow_tick(w, m, b, a, rot, a_quarter, nullptr), phys::Fate::kStays);
        }
        EXPECT_TRUE(a.in_ground);
        return m.pos[1];
    };
    EXPECT_NEAR(shot(-44.5), -50.0 + 0.8999999761581421 + 0.05000000074505806, 1.0e-9);
    EXPECT_NEAR(shot(-48.5), -60.0 + 0.05000000074505806, 1.0e-9) << "it had not fallen so far as it came to the snow";
}

TEST(Physics, OnlyWhoWantsOutIsLiftedOutAtAWall) {
    // LivingEntity.jumpOutOfFluid: "if (isJumping() || isSwimming() || hasControllingPassenger())", at a wall with room over it:
    // 0.3 up.
    Ground g;
    for (const i32 y : {-60, -59}) g.fill(y, "minecraft:water");
    for (const i32 y : {-60, -59})
        for (i32 z = 4; z < 13; ++z) g.dim.set_block(9, y, z, state_of("minecraft:stone"));
    const auto goes_up = [&](bool jumps, bool swims, bool driven) {
        phys::Kind cow = phys::living_kind(entity_type::kCow);
        cow.driven = driven;
        phys::Motion m{{8.55, -58.5, 8.5}, {0.2, 0, 0}};  // (a third of a block deep, its top over the wall's)
        phys::Body b;
        b.first_tick = false;
        phys::Steer steer;
        steer.floats = true, steer.jumping = jumps;
        phys::World w = g.world();
        phys::living_begin(w, cow, m, b);
        EXPECT_TRUE(b.in_water);
        b.swimming = swims;
        phys::living_move(w, cow, m, b, steer, 0.0f);
        EXPECT_TRUE(b.horizontal_collision);
        return m.vel[1] == 0.30000001192092896;
    };
    EXPECT_FALSE(goes_up(false, false, false));
    EXPECT_TRUE(goes_up(true, false, false));
    EXPECT_TRUE(goes_up(false, true, false));
    EXPECT_TRUE(goes_up(false, false, true));
}

TEST(Physics, WhatFliesIsSlowedByTheFluidItIsIn) {
    // LivingEntity.travelFlying: "scale(fluidDrag.orElse(0.9100000262260437))" - of two that of the thicker (getDrag: the least).
    Ground g;
    const phys::Kind& ghast = phys::living_kind(entity_type::kGhast);
    const auto keeps = [&](bool water, bool lava) {
        phys::Motion m{{8.5, -30.0, 8.5}, {0.5, 0, 0}};
        phys::Body b;
        b.in_water = water, b.water_height = water ? 1.0 : 0.0, b.lava_height = lava ? 1.0 : 0.0;
        phys::Steer still;
        phys::World w = g.world();
        phys::living_move(w, ghast, m, b, still, 0.0f);
        return m.vel[0] / 0.5;
    };
    EXPECT_EQ(keeps(false, false), 0.9100000262260437);
    EXPECT_EQ(keeps(true, false), 0.800000011920929);
    EXPECT_EQ(keeps(false, true), 0.5);
    EXPECT_EQ(keeps(true, true), 0.5);
}

TEST(Physics, WhatIsOnFireDoesNotFreeze) {
    // Entity.canFreeze: "!isOnFire()" - asked in each step before powder snow puts the fire out (InsideBlockEffectType: FREEZE is
    // the first of them, EXTINGUISH the last).
    Ground g;
    g.fill(-60, "minecraft:powder_snow");
    const auto frozen = [&](i32 fire) {
        phys::Motion m{{8.5, -60.0, 8.5}, {0, 0, 0}};
        phys::Body b;
        b.first_tick = false, b.fire_ticks = fire;
        phys::World w = g.world();
        phys::living_stay(w, phys::living_kind(entity_type::kCow), m, b);
        EXPECT_EQ(b.fire_ticks, 0);
        EXPECT_TRUE(b.in_powder_snow);
        return b.freezes;
    };
    EXPECT_EQ(frozen(0), 1);
    EXPECT_EQ(frozen(100), 0);
}

TEST(Physics, LavaThrowsAnOrbByWhatItsClientsDrawToo) {
    // ExperienceOrb.tick: "setSynchronizedRandomSeed(synchronizedRandom)" - a java.util.Random of that seed - and four floats of
    // it; "needsSync = true". (Of the seed 42 the first four nextFloat() are 0.7275637, 0.05466521, 0.6832234, 0.0479393.)
    Ground g;
    g.fill(-60, "minecraft:lava");
    phys::Motion m{{8.5, -59.8, 8.5}, {0, 0, 0}};
    phys::Body b;
    b.fire_immune = true;
    phys::World w = g.world();
    phys::orb_tick(w, m, b, nullptr, 42, any_random, nullptr);
    EXPECT_NEAR(m.pos[0] - 8.5, (0.7275636792182922 - 0.054665207862854004) * 0.2, 1.0e-7);
    EXPECT_NEAR(m.pos[1] - -59.8, 0.2, 1.0e-7);
    EXPECT_NEAR(m.pos[2] - 8.5, (0.6832234263420105 - 0.047939300537109375) * 0.2, 1.0e-7);
    EXPECT_TRUE(b.needs_sync);
}
