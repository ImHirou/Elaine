// SPDX-License-Identifier: GPL-3.0-or-later
// The dragon of the end: EnderDragon (26.3), its parts and what is done to them. What it is about - its phases - is
// server/end/dragon_phases.cpp's, how it flies src/phys/dragon.*'s, the fight it is part of server/end/fight.cpp's
// (docs/conventions/end.md: who asks whom for what).
//
//   Mob.baseTick / LivingEntity.tick, as far as they reach a dragon; EnderDragon.aiStep   ->  tick_dragon(), dragon_ai()
//   checkCrystals, knockBack, hurt(level, entities), checkWalls      ->  dragon_mends(), dragon_strikes(), dragon_breaks()
//   hurt(level, part, source, damage), EnderDragonPart.hurtServer    ->  hurt_dragon(), hurt_part()
//   handleKillingBlow, tickDeath, kill                               ->  dragon_dying(), dragon_tick_death(), kill_dragon()
//   onCrystalDestroyed                                               ->  dragon_lost_crystal()
//
// A dragon is a living entity whose tick is its own from aiStep on: none of LivingEntity.aiStep is run of it - no travel, no
// frost, no pushing -, and so none of Mob.serverAiStep. It is noPhysics: it is moved through everything, no block does anything
// to it (Entity.isAffectedByBlocks), nobody pushes it (Entity.push); water that runs carries it all the same.
//
// What a client does by itself is not sent: the flap of its wings, its growl (level.isClientSide), what falls off it as it
// dies, the beam of a crystal that mends it.
#include <algorithm>
#include <cmath>

#include "ai/control.hpp"
#include "phys/mth.hpp"
#include "server/end/dragon_phases.hpp"
#include "server/game.hpp"

#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace dmg = proto::gen::damage;
namespace gp = proto::gen::physics;
namespace mobs = proto::gen::mobs;
namespace flag = entity::flag;

namespace {

constexpr u32 kEventDragonDeath = 1028;   // LevelEvent.SOUND_DRAGON_DEATH
constexpr u32 kEventDragonBreaks = 2008;  // LevelEvent.PARTICLES_DRAGON_BLOCK_BREAK
constexpr i32 kAmbientInterval = 80;      // Mob.getAmbientSoundInterval
constexpr i32 kMaxHeadY = 75;             // Mob.getMaxHeadYRot

static_assert(phys::kDragonParts == dragon_part::kCount && entity::kDragonParts == dragon_part::kCount);

bool one_of(std::span<const unsigned short> blocks, world::BlockState state) {
    return std::binary_search(blocks.begin(), blocks.end(), static_cast<unsigned short>(world::block_of(state)));
}

}  // namespace

// ---------------------------------------------------------------------------- made, and gone

// EnderDragon's constructor, of one that begins to tick (start_ticking): it hovers, and is stopped by nothing.
void Game::dragon_made(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    movers_[slot].body.no_physics = true;
    ents_.fuse[row] = static_cast<i32>(dragons_.size());  // (the column a primed TNT has its fuse in: where it is among them)
    dragons_.push_back(std::make_unique<Dragon>());
    dragons_.back()->slot = slot;
    ents_.make_cold(row).state = dragon_phase::kHovering + 1;  // (EnderDragon.DATA_PHASE as every client has it of a new one)
}

// ...of one that ticks no more, while it still has its row: it is dead, or its chunk is unloaded.
void Game::dragon_gone(u32 slot) {
    const u32 at = static_cast<u32>(ents_.fuse[ents_.by_slot(slot)]);
    if (at + 1 != dragons_.size()) {
        dragons_[at] = std::move(dragons_.back());
        ents_.fuse[ents_.by_slot(dragons_[at]->slot)] = static_cast<i32>(at);
    }
    dragons_.pop_back();
}

// EnderDragonFight.createNewDragon, and DragonRespawnStage's: EntityTypes.ENDER_DRAGON.create, the phase it begins in, snapTo,
// addFreshEntity.
u32 Game::spawn_dragon(double x, double y, double z, float yaw, u8 phase) {
    if (ents_.full()) return kNone;
    const u32 slot = summon(entity_type::kEnderDragon, x, y, z, yaw);
    const u32 row = ents_.by_slot(slot);
    // snapTo turns its body. Its head is as LivingEntity's constructor left it - "setYRot(random.nextFloat() * 6.2831855f);
    // yHeadRot = getYRot()", which are degrees all the same -, until its body turns it (tick_dragon).
    ents_.head_yaw[row] = random_float() * 6.2831855f;
    DragonPhases::set(*this, dragon_of(row), phase);
    return row;
}

// EnderDragon.readAdditionalSaveData, behind its classes': "input.getInt("DragonPhase").ifPresent(id ->
// phaseManager.setPhase(EnderDragonPhase.getById(id)))" - one that is none is the first of them -, "DragonDeathTime",
// "sitting_damage_received".
void Game::dragon_loaded(u32 row, const DragonTag& tag) {
    Dragon& d = dragon_of(row);
    ents_.make_cold(row).state = static_cast<u8>(d.phase + 1);  // (what a tag said is a Cold of its own)
    if (tag.has_phase)
        DragonPhases::set(*this, d, tag.phase >= 0 && tag.phase < dragon_phase::kCount ? static_cast<u8>(tag.phase) : u8{0});
    d.death_time = tag.death_time;
    d.sitting_damage = tag.sitting_damage;
}

// EnderDragon.addAdditionalSaveData. (All three whatever they are: a dragon in a chunk's bytes says what it is about.)
void Game::write_dragon_tag(u32 row, nbt::Writer& w) const {
    if (ents_.type[row] != entity_type::kEnderDragon) return;
    const Dragon& d = dragon_of(row);
    w.put_int("DragonPhase", d.phase);
    w.put_int("DragonDeathTime", d.death_time);
    w.put_float("sitting_damage_received", d.sitting_damage);
}

// ---------------------------------------------------------------------------- what is asked of it

// "getDragonFight() == null ? 0 : getDragonFight().aliveCrystals()"
i32 Game::dragon_crystals(u32 row) const { return fights_with(row) ? alive_crystals() : 0; }

world::Aabb Game::dragon_part_box(u32 row, u32 part) const { return phys::dragon_part_box(dragon_of(row).body, part); }

// LivingEntity.hasLineOfSight(target), of eyes at `to`.
bool Game::dragon_has_line_of_sight(u32 row, const double (&to)[3]) const {
    const double from[3] = {ents_.x[row], ents_.y[row] + static_cast<double>(entity_type::kInfo[ents_.type[row]].eye_height),
                            ents_.z[row]};
    const double dx = to[0] - from[0], dy = to[1] - from[1], dz = to[2] - from[2];
    if (std::sqrt(dx * dx + dy * dy + dz * dz) > 128.0) return false;
    return !world::clip(world_, from, to, world::ClipBlock::kCollider, world::ClipFluid::kNone).hit;
}

// ---------------------------------------------------------------------------- its tick

void Game::tick_dragon(u32 slot, u32 row) {
    Mover& mv = movers_[slot];
    phys::Kind own;
    if (UNLIKELY(mv.own_physics)) own = phys::living_kind(ents_.type[row], physics_values(slot));
    const phys::Kind& kind = UNLIKELY(mv.own_physics) ? own : phys::living_kind(ents_.type[row]);
    const float eye_height = kind.eye_height;
    // Entity.baseTick: the fluids it is in - it splashes, and what runs carries it -, its fire, the void.
    phys::Motion m = motion_of(row);
    phys::World w = phys_world(slot);
    const double before[3] = {m.pos[0], m.pos[1], m.pos[2]};
    phys::player_base_tick(w, kind, m, mv.body);
    store_motion(row, m, mv.body);
    const Burnt burnt = took_fire(row, mv.body, before, true);
    // LivingEntity.baseTick: what of that would hurt it - and does not, for whoever is behind it is no player (hurt_dragon) -,
    // its breath, what its hits left behind, its death.
    const u8 hurts = std::exchange(mv.body.hurts, u8{0});
    if (!tick_base_health(row, hurts, burnt.burned, m.pos[1] + static_cast<double>(eye_height))) return;
    if ((row = ents_.by_slot(slot)) == kNone) return;
    Dragon& d = dragon_of(row);
    // Mob.baseTick: now and then it is heard, over eighty blocks (getSoundVolume: five).
    if (alive(row) && static_cast<i32>(random_int(1000)) < d.mob.ambient_sound_time++) {
        d.mob.ambient_sound_time = -kAmbientInterval;
        make_sound(row, gen::sound::kEntityEnderDragonAmbient);
    }
    if (!dragon_ai(slot, row, d)) return;
    if ((row = ents_.by_slot(slot)) == kNone) return;
    // Mob.tickHeadTurn: its head after its body.
    ai::Self self{};
    self.x = ents_.x[row], self.z = ents_.z[row];
    self.yaw = ents_.yaw[row], self.head_yaw = ents_.head_yaw[row];
    self.max_head_y = kMaxHeadY;
    ai::body_rotation(d.mob, self, before[0], before[2]);
    ents_.head_yaw[row] = self.head_yaw;
    move_in_push_grid(slot, ents_.x[row], ents_.z[row]);
    if (UNLIKELY(movers_[slot].attr_update)) refresh_attributes(row);
}

namespace {

// ...how far its wings go in a tick: slower the faster it flies, faster as it climbs; as they do while it sits.
float flap_speed(const Dragon& d, double vx, double vy, double vz) {
    if (d.sits()) return 0.1f;
    float speed = 0.2f / (static_cast<float>(std::sqrt(vx * vx + vz * vz)) * 10.0f + 1.0f);  // Vec3.horizontalDistance
    speed = speed * static_cast<float>(std::pow(2.0, vy));
    return d.body.in_wall ? speed * 0.5f : speed;
}

}  // namespace

// EnderDragon.aiStep. False: it is gone (what it struck struck back).
bool Game::dragon_ai(u32 slot, u32 row, Dragon& d) {
    // Entity.processFlappingMovement, isFlapping: "oldFlap <= -0.3f && flap >= -0.3f", of the cosines of a turn of its wings.
    const auto wings = [](float time) { return phys::mth_cos(static_cast<double>(time * 6.2831855f)); };
    if (UNLIKELY(listeners_.any()) && wings(d.flap_was) <= -0.3f && wings(d.flap) >= -0.3f) game_event_of(events::kFlap, row);
    d.flap_was = d.flap;
    if (dead_or_dying(row)) return true;  // (what falls off it is its client's)
    dragon_mends(row, d);
    d.flap = d.flap + flap_speed(d, ents_.vx[row], ents_.vy[row], ents_.vz[row]);
    ents_.yaw[row] = ai::wrap_degrees(ents_.yaw[row]);
    if (UNLIKELY(no_ai(row))) {
        d.flap = 0.5f;
        return true;  // (its parts are where they were)
    }
    d.body.history.record(ents_.y[row], ents_.yaw[row]);
    // "currentPhase.doServerTick(level); if (getCurrentPhase() != currentPhase) {...}": the one it has come to has its tick in
    // the same - and it is by that one that it flies, though its tick should end it, too.
    u8 phase = d.phase;
    DragonPhases::tick(*this, d);
    if (d.phase != phase) {
        phase = d.phase;
        DragonPhases::tick(*this, d);
    }
    row = ents_.by_slot(slot);
    if (const Dragon::Phase& p = d.phases[phase]; p.has_target) {
        phys::Motion m = motion_of(row);
        phys::dragon_fly(m, ents_.yaw[row], d.body, p.target, DragonPhases::fly_speed(phase), DragonPhases::turn(phase));
        store_motion(row, m, movers_[slot].body);
    }
    d.mob.body_yaw = ents_.yaw[row];
    double pos[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
    phys::dragon_place_wings(pos, ents_.yaw[row], d.body);
    // One that was hurt within half a second strikes nobody.
    const entity::Handle self = ents_.handle(row);
    if (vitals_of(row).hurt_time <= 0) {
        for (const u32 wing : {dragon_part::kWing1, dragon_part::kWing2}) {
            // "wing.getBoundingBox().inflate(4.0, 2.0, 4.0).move(0.0, -2.0, 0.0)"
            world::Aabb area = world::inflated(phys::dragon_part_box(d.body, wing), 4.0, 2.0, 4.0);
            area.min[1] += -2.0, area.max[1] += -2.0;
            dragon_strikes(self, area, true);
        }
        for (const u32 part : {dragon_part::kHead, dragon_part::kNeck})
            dragon_strikes(self, world::inflated(phys::dragon_part_box(d.body, part), 1.0, 1.0, 1.0), false);
        if ((row = ents_.resolve(self)) == kNone) return false;
    }
    phys::dragon_place_rest(pos, ents_.yaw[row], d.body, d.sits());
    // "inWall = checkWalls(head) | checkWalls(neck) | checkWalls(body)": each of the three, whatever the others said.
    bool in_wall = false;
    for (const u32 part : {dragon_part::kHead, dragon_part::kNeck, dragon_part::kBody})
        in_wall |= dragon_breaks(phys::dragon_part_box(d.body, part));
    d.body.in_wall = in_wall;
    if ((row = ents_.resolve(self)) == kNone) return false;
    if (fights_with(row)) fight_sees_dragon(row);
    return true;
}

// checkCrystals: the crystal it has mends it by a point every ten ticks, and one tick in ten it looks for the nearest within 32
// blocks of it.
void Game::dragon_mends(u32 row, Dragon& d) {
    if (d.crystal != 0) {
        if (ents_.resolve(d.crystal) == kNone)
            d.crystal = 0;
        else if (tick_count(row) % 10 == 0 && health(row) < max_health(row))
            set_health(row, health(row) + 1.0f);
    }
    if (random_int(10) != 0) return;
    std::vector<u32>& near = dragon_scratch_;
    crystals_in(world::inflated(box_of(row), 32.0, 32.0, 32.0), near);
    double best = 1.7976931348623157E308;
    d.crystal = 0;
    for (const u32 crystal : near) {
        const double x = ents_.x[crystal] - ents_.x[row], y = ents_.y[crystal] - ents_.y[row],
                     z = ents_.z[crystal] - ents_.z[row];
        if (const double dist = x * x + y * y + z * z; dist < best) best = dist, d.crystal = ents_.handle(crystal);
    }
}

// knockBack (`wings`), and hurt, of whoever lives and is in `area` - but who may do as they like, and who watches
// (EntitySelector.NO_CREATIVE_OR_SPECTATOR). Its wings throw everybody away from its middle, and hurt by five whom nothing that
// lives has hurt in the last two ticks - while it does not sit -, its head and its neck by ten. Nobody of its team, where that
// lets its own not be hurt ("doTeamsAllowDamage(target)").
void Game::dragon_strikes(entity::Handle self, const world::Aabb& area, bool wings) {
    std::vector<entity::Handle>& struck = dragon_struck_;
    living_in(area, struck);
    if (LIKELY(struck.empty())) return;
    const u32 dragon = ents_.resolve(self);
    if (dragon == kNone) return;
    const world::Aabb body = dragon_part_box(dragon, dragon_part::kBody);
    const double xm = (body.min[0] + body.max[0]) / 2.0, zm = (body.min[2] + body.max[2]) / 2.0;
    // "getLastHurtByMobTimestamp() >= tickCount - 2": something that lives hurt it just now - or did so a hundred ticks before
    // that, for as it is forgotten the time of it is set anew (LivingEntity.baseTick: "setLastHurtByMob(null)"; nothing counts
    // that here: Game::last_hurt_by_mob). (Of one whose assailant has died since, vanilla has that three ticks behind the death.)
    const auto hurt_just_now = [&](u32 row) {
        entity::Vitals& v = vitals_of(row);
        const i32 now = tick_count(row), ago = java_sub(now, v.by_mob_tick);
        if (v.by_mob_tick >= java_sub(now, 2)) return true;
        if (LIKELY(!v.by_mob.some || ago <= 100 || ago > 103)) return false;
        const u32 by = referred(v.by_mob, true);
        return by != kNone && living(by) && health(by) > 0.0f;
    };
    for (usize i = 0; i < struck.size(); ++i) {
        const entity::Handle who = struck[i];
        const u32 row = ents_.resolve(who), by = ents_.resolve(self);
        if (by == kNone) return;
        if (row == kNone || row == by || (row < players_.size() && players_[row].mode == GameType::kCreative)) continue;
        if (wings) {
            const double xd = ents_.x[row] - xm, zd = ents_.z[row] - zm;
            const double dd = std::max(xd * xd + zd * zd, 0.1);
            push(row, xd / dd * 4.0, 0.20000000298023224, zd / dd * 4.0);
            if (dragon_of(by).sits() || hurt_just_now(row)) continue;
        }
        if (teams_spare(by, row)) continue;
        DamageSource source;
        source.type = dmg::kMobAttack;
        source.cause = source.direct = ents_.slot[by];
        hurt(row, source, wings ? 5.0f : 10.0f);
        // "EnchantmentHelper.doPostAttackEffects(level, entity, source)": what it wears that hurts back, whether or not it hurt
        const u32 now = ents_.resolve(self);
        if (now == kNone) return;
        const ItemStack held = equipment(now, item::equip::kMainhand);  // (a copy: what the effects do may move what holds it)
        post_attack_effects(who, source, &held);
    }
}

// checkWalls: what is in the way of a part of it goes, without a drop - and what it cannot take away slows it. True: there was
// some of that. Without the game rule mob_griefing it takes nothing away.
bool Game::dragon_breaks(const world::Aabb& box) {
    const i32 x0 = floor_int(box.min[0]), y0 = floor_int(box.min[1]), z0 = floor_int(box.min[2]);
    const i32 x1 = floor_int(box.max[0]), y1 = floor_int(box.max[1]), z1 = floor_int(box.max[2]);
    bool hit_wall = false, destroyed = false;
    for (i32 x = x0; x <= x1; ++x) {
        for (i32 y = y0; y <= y1; ++y) {
            for (i32 z = z0; z <= z1; ++z) {
                const world::BlockState state = world_.block(x, y, z);
                if (LIKELY(world::is_air(state)) || one_of(mobs::kDragonTransparent, state)) continue;
                if (!mob_griefing_ || one_of(mobs::kDragonImmune, state))
                    hit_wall = true;
                else
                    destroyed |= remove_block({x, y, z});
            }
        }
    }
    if (destroyed) {
        const auto within = [&](i32 from, i32 to) {
            return from + static_cast<i32>(random_int(static_cast<u32>(to - from + 1)));
        };
        const i32 x = within(x0, x1), y = within(y0, y1), z = within(z0, z1);  // (each its draw, in this order)
        level_event(kEventDragonBreaks, {x, y, z}, 0);
    }
    return hit_wall;
}

// ---------------------------------------------------------------------------- what is done to it

// EnderDragonPart.hurtServer: "isInvulnerableToBase(source) ? false : parentMob.hurt(level, this, source, damage)" - of a part,
// which is of a dragon's type (no fire hurts it) and which nothing else makes invulnerable.
bool Game::hurt_part(u32 row, u32 part, const DamageSource& source, float damage) {
    if (part == kNone) return hurt(row, source, damage);
    if (source.is(dmg::kTagIsFire) && gp::kEntity[entity_type::kEnderDragon].fire_immune) return false;
    if (source.is(dmg::kTagIsFall) && (dmg::kEntity[entity_type::kEnderDragon].flags & dmg::kFallImmune)) return false;
    return hurt_dragon(row, part, source, damage);
}

// EnderDragon.hurt(level, part, source, damage). It says that it was hurt by whatever is not nothing - and only a player's
// hit, and a blast, takes anything of it.
bool Game::hurt_dragon(u32 row, u32 part, const DamageSource& source, float damage) {
    const u32 slot = ents_.slot[row];
    if (dragon_of(row).phase == dragon_phase::kDying) return false;
    damage = DragonPhases::on_hurt(*this, dragon_of(row), source, damage);
    if (part != dragon_part::kHead && part != dragon_part::kNeck) damage = damage / 4.0f + std::min(damage, 1.0f);
    if (damage < 0.01f) return false;
    const u32 by = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
    const bool by_player = by != kNone && by < players_.size();
    if (!by_player && !source.is(dmg::kTagAlwaysHurtsEnderDragons)) return true;
    const float before = health(row);
    const u8 cooldown = vitals_of(row).cooldown;
    const bool was_hurt = hurt_living(row, source, damage);  // reallyHurt: "super.hurtServer(level, source, damage)"
    if ((row = ents_.by_slot(slot)) == kNone) return true;
    Dragon& d = dragon_of(row);
    // Mob.playHurtSound: "resetAmbientSoundTime()" - of a hit in full that it lives after
    if (was_hurt && cooldown <= 10 && !dead_or_dying(row)) d.mob.ambient_sound_time = -kAmbientInterval;
    if (d.sits()) {
        // A quarter of its health while it sits, and it is off.
        d.sitting_damage = d.sitting_damage + before - health(row);
        if (d.sitting_damage > 0.25f * max_health(row)) {
            d.sitting_damage = 0.0f;
            DragonPhases::set(*this, d, dragon_phase::kTakeoff);
        }
    }
    return true;
}

// handleKillingBlow: one that flies has a point of health left, and goes to the middle to die; one that sits is dead where it is.
void Game::dragon_dying(u32 row) {
    Dragon& d = dragon_of(row);
    if (d.sits()) return;
    set_health(row, 1.0f);
    DragonPhases::set(*this, d, dragon_phase::kDying);
}

// EnderDragon.tickDeath: ten seconds in which it rises, by a tenth of a block a tick; from the hundred and fiftieth tick on its
// experience comes in ten lots of eight hundredths, and a fifth at the end - twelve thousand for the first dragon of its fight,
// five hundred for any other - none without the game rule mob_drops. False: it is gone. `row` is where it is afterwards:
// orbs are entities.
bool Game::dragon_tick_death(u32& row) {
    const entity::Handle self = ents_.handle(row);
    Dragon& d = dragon_of(row);
    const bool fights = fights_with(row);
    if (fights) fight_sees_dragon(row);
    d.death_time = java_add(d.death_time, 1);
    const float whole = static_cast<float>(fights && !dragon_was_killed_before() ? 12000 : 500);
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    if (d.death_time > 150 && d.death_time % 5 == 0 && mob_drops_) award_experience(x, y, z, floor_int(whole * 0.08f));
    if (d.death_time == 1 && !silent(ents_.resolve(self)))
        global_level_event(kEventDragonDeath, {floor_int(x), floor_int(y), floor_int(z)}, 0);
    if ((row = ents_.resolve(self)) == kNone) return false;
    ents_.y[row] = y + 0.10000000149011612;  // "move(MoverType.SELF, new Vec3(0.0, 0.1f, 0.0))"
    for (double (&part)[3] : d.body.part) part[1] = part[1] + 0.10000000149011612;
    if (d.death_time < 200) return true;
    if (mob_drops_) award_experience(x, ents_.y[row], z, floor_int(whole * 0.2f));
    if ((row = ents_.resolve(self)) == kNone) return false;
    if (fights) fight_dragon_killed(row);
    if ((row = ents_.resolve(self)) != kNone) kill_entity(row, kNone);  // "remove(KILLED); gameEvent(ENTITY_DIE)"
    return false;
}

// EnderDragon.kill, of `/kill`: no death at all - it is gone, and its fight is over. (Vanilla takes it out of the level first,
// and tells the fight of it then: which reads nothing of that.)
void Game::kill_dragon(u32 row) {
    const entity::Handle self = ents_.handle(row);
    game_event_of(events::kEntityDie, row);
    if ((row = ents_.resolve(self)) == kNone) return;
    if (fights_with(row)) {
        fight_sees_dragon(row);
        if ((row = ents_.resolve(self)) != kNone) fight_dragon_killed(row);
    }
    if ((row = ents_.resolve(self)) != kNone) remove_entity(ents_.slot[row]);
}

// EnderDragon.onCrystalDestroyed: the crystal that mended it hurts its head as it goes; and whoever took it - or, if that was
// nobody, whoever is nearest to where it stood - has its attention.
void Game::dragon_lost_crystal(u32 row, entity::Handle crystal, BlockPos at, const DamageSource& source) {
    const u32 slot = ents_.slot[row];
    const u32 np = static_cast<u32>(players_.size());
    u32 player = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
    if (player == kNone || player >= np) {
        // "level.getNearestPlayer(CRYSTAL_DESTROY_TARGETING, x, y, z)": with nobody who asks its range is not looked at - any
        // that can be seen as an enemy, in a world that is not at peace.
        player = kNone;
        double best = -1.0;
        for (u32 pi = 0; pi < np && difficulty_ != Difficulty::kPeaceful; ++pi) {
            if (!DragonPhases::may_be_attacked(*this, pi)) continue;
            const double x = ents_.x[pi] - at.x, y = ents_.y[pi] - at.y, z = ents_.z[pi] - at.z;
            if (const double dist = x * x + y * y + z * z; best == -1.0 || dist < best) best = dist, player = pi;
        }
    }
    const entity::Handle who = player == kNone ? 0 : ents_.handle(player);
    if (Dragon& d = dragon_of(row); d.crystal == crystal && crystal != 0) {
        // "damageSources().explosion(crystal, player)": the crystal hit, though it is out of the level by now - and it is from
        // where it stood that the dragon is thrown.
        DamageSource blast;
        blast.type = player == kNone ? dmg::kExplosion : dmg::kPlayerExplosion;
        blast.cause = player == kNone ? entity::kNoEntity : ents_.slot[player];
        blast.direct = static_cast<u32>(crystal) & entity::kMaxEntities;
        blast.direct_gone = true;
        blast.pos[0] = at.x + 0.5, blast.pos[1] = at.y, blast.pos[2] = at.z + 0.5;
        if (const u32 there = ents_.resolve(crystal); there != kNone)  // (/kill tells the fight before it takes it away)
            blast.pos[0] = ents_.x[there], blast.pos[1] = ents_.y[there], blast.pos[2] = ents_.z[there];
        hurt_dragon(row, dragon_part::kHead, blast, 10.0f);
        if ((row = ents_.by_slot(slot)) == kNone) return;
    }
    DragonPhases::crystal_destroyed(*this, dragon_of(row), who == 0 ? kNone : ents_.resolve(who));
}

}  // namespace server
