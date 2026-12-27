// SPDX-License-Identifier: GPL-3.0-or-later
// TNT: the primed entity, its fuse, and the explosion.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   TntBlock (prime, wasExploded, onPlace / neighborChanged: a redstone signal),
//   SignalGetter.hasNeighborSignal
//   PrimedTnt (constructor, tick, explode) - how it falls and hops is phys::tnt_tick
//   ServerExplosion (calculateExplodedPositions, hurtEntities, getSeenPercent,
//   interactWithBlocks, shouldAffectBlocklikeEntities), ExplosionDamageCalculator, BlockBehaviour.onExplosionHit,
//   Block.popResource, ItemEntity.hurtServer and ignoreExplosion, ArmorStand.ignoreExplosion, Entity.pushFromExplosion,
//   ServerLevel.explode (the packet)
// What a blast takes of what lives - and that it breaks an armor stand - is Game::hurt's.
//
// A client simulates primed TNT too (MoveSimulationType.SERVER_AND_CLIENT), and what the two
// disagree on shows as a jump at the next position update.
//
// What is NOT here:
//   * where a player goes when it is thrown is its client's to say: it is told, and its body here, which has the same
//     velocity, goes nowhere (Game::tick_player_body);
//   * blocks that give experience when blown up by a player's TNT give none (who lit it is known: Game::tnt_owner);
// (Its fire - Explosion.fire: a respawn anchor's - is server/blocks/fire.cpp's, explosion_fire.)
#include <algorithm>
#include <bit>
#include <cmath>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "server/game.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/records/scores.hpp"
#include "server/records/tracks.hpp"

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::Aabb;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;

namespace {

constexpr i32 kFuse = 80;                        // PrimedTnt.DEFAULT_FUSE_TIME
constexpr float kPower = 4.0f;                   // PrimedTnt.DEFAULT_EXPLOSION_POWER
constexpr double kTwoPi = 6.2831854820251465;    // (double) ((float) Math.PI * 2)
constexpr double kLaunch = 0.20000000298023224;  // (double) 0.2f
constexpr double kExplodePacketRange2 = 4096.0;  // ServerLevel.explode: 64 blocks
constexpr i32 kStackCollectorLimit = 16;         // ServerExplosion.StackCollector.tryMerge
constexpr u64 kPopPickupDelay = 10;              // ItemEntity.setDefaultPickUpDelay

using world::entity_box;
using world::intersects;
Aabb tnt_box(const entity::Store& e, u32 row) {
    const auto& info = entity_type::kInfo[entity_type::kTnt];
    return entity_box(e.x[row], e.y[row], e.z[row], info.width, info.height);
}

}  // namespace

// ---------------------------------------------------------------------------- the block

// TntBlock.prime / wasExploded: the block becomes an entity, hopping up in a random direction.
// (The caller takes the block away.)
// False: TNT does not go off (the game rule tnt_explodes), and nothing is done to the block.
bool Game::prime_tnt(BlockPos pos, i32 fuse, bool sound, u32 by, u32 event) {
    if (!tnt_explodes_) return false;
    if (ents_.full()) return true;
    const double x = pos.x + 0.5, y = pos.y, z = pos.z + 0.5;
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    const double rot = random_double() * kTwoPi;
    entity::Store::Moves moved;
    const u32 row = tracker_.spawn(entity_type::kTnt, false, uuid, x, y, z, 0, 0, moved);
    ents_.vx[row] = -std::sin(rot) * 0.02;
    ents_.vy[row] = kLaunch;
    ents_.vz[row] = -std::cos(rot) * 0.02;
    tracker_.created_with_velocity(row);
    ents_.fuse[row] = kFuse;  // what the synchronized value starts at: only another fuse is sent
    ents_.set_fuse(row, fuse);
    tnt_.push_back(ents_.slot[row]);
    if (by != kNone && living(by)) tnt_lit_.make(ents_.slot[row]) = refer_to(by);  // "this.owner = EntityReference.of(owner)"
    start_ticking(ents_.slot[row], proto::gen::physics::kMoverTnt);
    if (!sound) return true;
    play_sound(gen::sound::kEntityTntPrimed, cb::Sound::kSourceBlocks, x, y, z, 1.0f, 1.0f);
    game_event(event, pos, by);
    return true;
}

// PrimedTnt.getOwner: "EntityReference.getLivingEntity(owner, level())".
u32 Game::tnt_owner(u32 slot) {
    entity::Ref* const lit = tnt_lit_.find(slot);
    const u32 row = lit == nullptr ? kNone : referred(*lit);
    return row != kNone && living(row) ? row : kNone;
}

// ---------------------------------------------------------------------------- the entity

// PrimedTnt.tick: it moves (phys::tnt_tick), its fuse burns - and at its end the explosion, then
// and there, so that what ticks after it already feels it.
void Game::tick_tnt(u32 slot, u32 row) {
    phys::Body& body = movers_[slot].body;
    phys::Motion m = motion_of(row);
    phys::World w = phys_world();
    phys::tnt_tick(w, m, body);
    took_fire(row, body, m.pos, false);  // (it is immune to fire, and has no base tick: nothing to take)
    // setRequiresPrecisePosition(horizontalCollision || verticalCollision): while it touches a
    // block its viewers get its exact position, not steps of 1/4096.
    const bool touching = body.horizontal_collision || body.vertical_collision;
    store_motion(row, m, body);
    ents_.flags[row] =
        static_cast<u16>(touching ? ents_.flags[row] | entity::flag::kPrecise : ents_.flags[row] & ~entity::flag::kPrecise);
    if (UNLIKELY(body.happened | body.stepped)) {  // (before it goes off)
        tell_ticked(slot);
        if ((row = ents_.by_slot(slot)) == kNone) return;
    }
    const i32 fuse = ents_.fuse[row] - 1;
    ents_.set_fuse(row, fuse);
    if (fuse > 0) return;
    // discard(), then explode() a sixteenth of its height up.
    const double x = m.pos[0], z = m.pos[2];
    const double y = m.pos[1] + static_cast<double>(entity_type::kInfo[entity_type::kTnt].height) * 0.0625;
    // (Here the other way round: what it hurts is told what blew up, which is this entity still.
    // It is no part of its own explosion either way - Level.getEntities(source, ...). But of its team it is no more, and spares
    // nobody of it: Scoreboard.entityRemoved.)
    Scores::gone(*this, row);
    if (tnt_explodes_) explode(x, y, z, kPower, slot);
    remove_entity(slot);
}

// ---------------------------------------------------------------------------- the explosion

// ServerExplosion.getSeenPercent: how much of a box the centre of an explosion can see - rays
// from a grid of points on the box, each counted if no block's collision shape is in its way.
float Game::seen_percent(double cx, double cy, double cz, const Aabb& box) const {
    const double xs = 1.0 / ((box.max[0] - box.min[0]) * 2.0 + 1.0);
    const double ys = 1.0 / ((box.max[1] - box.min[1]) * 2.0 + 1.0);
    const double zs = 1.0 / ((box.max[2] - box.min[2]) * 2.0 + 1.0);
    const double x_offset = (1.0 - std::floor(1.0 / xs) * xs) / 2.0;
    const double z_offset = (1.0 - std::floor(1.0 / zs) * zs) / 2.0;
    if (xs < 0 || ys < 0 || zs < 0) return 0;
    const double center[3] = {cx, cy, cz};
    i32 hits = 0, count = 0;
    for (double xx = 0; xx <= 1.0; xx += xs) {
        for (double yy = 0; yy <= 1.0; yy += ys) {
            for (double zz = 0; zz <= 1.0; zz += zs) {
                const double from[3] = {box.min[0] + xx * (box.max[0] - box.min[0]) + x_offset,  // Mth.lerp
                                        box.min[1] + yy * (box.max[1] - box.min[1]),
                                        box.min[2] + zz * (box.max[2] - box.min[2]) + z_offset};
                hits += !world::clip_hits(world_, from, center);
                ++count;
            }
        }
    }
    return static_cast<float>(hits) / static_cast<float>(count);
}

// Level.explode(source, x, y, z, radius, false, ExplosionInteraction.TNT) -> ServerLevel.explode
// -> ServerExplosion.explode: which blocks go, what it does to the entities around, the blocks
// and what they drop, and the packet that makes a client see and feel it.
// `source`: the slot of the entity that blows up (Explosion.getDirectSourceEntity), if one does.
// What TNT's explosion is: the kind every other is told apart from.
Game::Blast Game::tnt_blast() {
    return {1.0f,
            true,
            true,
            false,
            true,
            gen::particle::kExplosion,
            gen::particle::kExplosionEmitter,
            gen::sound::kEntityGenericExplode,
            kNone,
            false};
}

void Game::explode(double x, double y, double z, float radius, u32 source, const Blast* how) {
    const u64 began = base::now_ns();
    Blast kind = how ? *how : tnt_blast();
    // ServerLevel.explode: "case MOB -> getGameRules().get(MOB_GRIEFING) ? getDestroyType(MOB_EXPLOSION_DROP_DECAY) : KEEP"
    if (kind.interaction == Blast::kMob && !mob_griefing_) kind.keeps_blocks = true;
    const bool decays = kind.interaction == Blast::kBlock ? block_explosion_drop_decay_
                        : kind.interaction == Blast::kMob ? mob_explosion_drop_decay_
                                                          : tnt_explosion_drop_decay_;
    game_event(events::kExplode, x, y, z, source == kNone ? kNone : ents_.by_slot(source));
    // ---- calculateExplodedPositions (world::blast_positions): the rays, each with a strength
    // drawn here; then Util.shuffle. (A HashSet's order, shuffled, is a random order: so is this.)
    float strengths[world::kBlastRays];
    for (float& strength : strengths) strength = random_float();
    Blast::Walked walked;
    blown_.clear();
    if (LIKELY(!kind.spares_blocks))  // (else every ray ends where it begins)
        walked.points =
            world::blast_positions(world_, x, y, z, radius, strengths, blast_scratch_, blown_,
                                   kind.of_a_pack        ? (kind.immune ? world::BlastRule::kListed : world::BlastRule::kPlain)
                                   : !kind.breaks        ? world::BlastRule::kWind
                                   : kind.spares_rails   ? world::BlastRule::kSparesRails
                                   : kind.spares_portals ? world::BlastRule::kSparesPortals
                                   : kind.blue_skull     ? world::BlastRule::kBlueSkull
                                                         : world::BlastRule::kPlain,
                                   kind.immune ? std::span<const u64>(*kind.immune) : std::span<const u64>{});
    for (usize i = blown_.size(); i > 1; --i) std::swap(blown_[i - 1], blown_[random_int(static_cast<u32>(i))]);

    walked.reached = static_cast<u32>(blown_.size());
    const u64 rays_done = base::now_ns();

    // ---- hurtEntities: everything within twice the radius, by how much of it the centre sees.
    const double reach = static_cast<double>(radius * 2.0f);
    const Aabb area{{std::floor(x - reach - 1.0), std::floor(y - reach - 1.0), std::floor(z - reach - 1.0)},
                    {std::floor(x + reach + 1.0), std::floor(y + reach + 1.0), std::floor(z + reach + 1.0)}};
    struct Hit {
        bool in_reach = false;
        double power = 0, dir[3] = {0, 0, 0};
        float exposure = 0;
        float damage = 0;  // ExplosionDamageCalculator.getEntityDamageAmount
    };
    // Explosion.getIndirectSourceEntity, of what blew up and not of its damage: a TNT's owner, itself of what lives, a shot's
    // owner; of an end crystal and a cart of TNT nobody, whoever set it off.
    const u32 blew_up = source == kNone ? kNone : ents_.by_slot(source);
    const bool is_tnt = blew_up != kNone && ents_.type[blew_up] == entity_type::kTnt;
    const u32 culprit = blew_up == kNone  ? kNone
                        : is_tnt          ? tnt_owner(source)
                        : living(blew_up) ? blew_up
                        : is_shot(source) ? shot_owner(source)
                                          : kNone;
    const entity::Handle whose = culprit == kNone ? 0 : ents_.handle(culprit);
    // Explosion.getDefaultDamageSource: DamageSources.explosion(source, getIndirectSourceEntity(source)) - a player_explosion
    // where there is one. (Of all but a TNT whoever makes the blast says so: by_source, cause.)
    if (is_tnt && culprit != kNone) kind.cause = ents_.slot[culprit];
    entity::DamageSource blast = entity::damage_of(kind.damage_type == kNone ? gen::damage::kExplosion : kind.damage_type);
    blast.direct = source == kNone ? entity::kNoEntity : source;
    if (kind.by_source && source != kNone) blast.type = gen::damage::kPlayerExplosion, blast.cause = source;
    if (kind.cause != kNone && source != kNone) blast.type = gen::damage::kPlayerExplosion, blast.cause = kind.cause;
    if (kind.from_centre) blast.has_position = true, blast.pos[0] = x, blast.pos[1] = y, blast.pos[2] = z;
    if (UNLIKELY(kind.hurts_as != nullptr)) blast = *kind.hurts_as;
    // ServerExplosion.shouldAffectBlocklikeEntities: false of a wind charge that bursts (WIND_CHARGE, BREEZE_WIND_CHARGE), true
    // of all else - a mace's burst of wind and a dying mob's too: it is asked of what blew up, and of the BlockInteraction only
    // with the game rule mob_griefing off: "shouldAffectBlocklikeEntities" of DESTROY and DESTROY_WITH_DECAY alone. Where it is
    // false, armor stands and items are passed by (their ignoreExplosion).
    const entity::Cold* const its = blew_up == kNone ? nullptr : ents_.cold(blew_up);
    const bool silent = its && (its->bits & entity::cold::kSilent);
    const bool players_charge = blew_up != kNone && ents_.type[blew_up] == entity_type::kWindCharge;
    const bool breezes = blew_up != kNone && ents_.type[blew_up] == entity_type::kBreezeWindCharge;
    const bool blocklike = !breezes && !players_charge && (mob_griefing_ || (kind.breaks && !kind.keeps_blocks));
    // ServerExplosion.canTriggerBlocks: of a breeze's charge, the rule's to say.
    const bool triggers = mob_griefing_ || !breezes;
    // VehicleEntity.ignoreExplosion: "explosion.getIndirectSourceEntity() instanceof Mob && !getGameRules().get(MOB_GRIEFING)"
    const bool spares_hulls = spared_by_rule(culprit);
    // "source == null || source.doTeamsAllowDamage(entity)": whom it does not hurt, for they are of the team of what blew up, and
    // that lets its own be - and pushes all the same. (0: everybody is hurt.)
    const u32 side = blew_up != kNone && teams_spare(blew_up, blew_up) ? team_of(blew_up) : 0;
    const auto spared = [&](u32 row) { return UNLIKELY(side != 0) && team_of(row) == side; };
    // What lives is hurt when everything has been thrown: a hit may drop things, and what an
    // explosion finds is what was there when it began (the list of Level.getEntities).
    auto& struck = blast_struck_;
    struck.clear();
    // What ServerExplosion computes for one entity: `origin` is where the push is aimed at
    // (the eyes; the feet for a primed TNT).
    const auto hit = [&](const Aabb& box, double ex, double ey, double ez, double origin_y, double resistance = 0.0) {
        Hit h;
        if (radius < 1.0e-5f || !intersects(box, area)) return h;  // hurtEntities: "if (this.radius < 1.0E-5f) return"
        const double dx = ex - x, dy = ey - y, dz = ez - z;
        const double dist = std::sqrt(dx * dx + dy * dy + dz * dz) / reach;  // Entity.distanceToSqr: from its feet
        if (dist > 1.0) return h;
        h.in_reach = true;
        const double ox = ex - x, oy = origin_y - y, oz = ez - z;
        const double len = std::sqrt(ox * ox + oy * oy + oz * oz);
        if (len >= 1.0e-5) h.dir[0] = ox / len, h.dir[1] = oy / len, h.dir[2] = oz / len;  // Vec3.normalize
        h.exposure = seen_percent(x, y, z, box);
        if (UNLIKELY(kind.walked != nullptr)) {
            const auto lines = [](double size) { return static_cast<u64>(std::min(size, 1000.0) * 2.0) + 2; };
            walked.sight += lines(box.max[0] - box.min[0]) * lines(box.max[1] - box.min[1]) * lines(box.max[2] - box.min[2]) *
                            (static_cast<u64>(dist * reach) + 4);
        }
        // "(1 - dist) * exposure * knockbackMultiplier * (1 - knockbackResistance)": a multiplier of
        // one, and what lives resists by its explosion_knockback_resistance.
        const double pow = (1.0 - dist) * static_cast<double>(h.exposure);
        h.damage = static_cast<float>((pow * pow + pow) / 2.0 * 7.0 * reach + 1.0);
        h.power = (1.0 - dist) * static_cast<double>(h.exposure) * static_cast<double>(kind.knockback) * (1.0 - resistance);
        return h;
    };

    // Players: hurt (Game::hurt knows who cannot be), and pushed - which goes into the packet below too, for
    // those who are not flying (ServerExplosion.hitPlayers). Not who is a spectator, or dead and gone.
    const u32 np = static_cast<u32>(players_.size());
    knock_.assign(np, Knock{});
    for (u32 pi = 0; pi < np; ++pi) {
        if (UNLIKELY(ents_.slot[pi] == source)) continue;  // "level.getEntities(this.source, ..)": all but what blew up
        const PoseSize size = pose_size(ents_.pose[pi]);
        Hit h = hit(entity_box(ents_.x[pi], ents_.y[pi], ents_.z[pi], size.width, size.height), ents_.x[pi], ents_.y[pi],
                    ents_.z[pi], ents_.y[pi] + static_cast<double>(size.eyes),
                    ents_.attrs.value(ents_.slot[pi], entity::attr::kExplosionKnockbackResistance));
        if (!h.in_reach || players_[pi].spectator() || (ents_.flags[pi] & entity::flag::kGone))
            continue;  // (Level.getEntities: NO_SPECTATORS)
        if (kind.damages) struck.emplace_back(ents_.handle(pi), h.damage);
        // ServerPlayer.onExplosionHit: "setIgnoreFallDamageFromCurrentImpulse(explosionCausedBy != null &&
        // explosionCausedBy.is(WIND_CHARGE), position())" - from where a player's or a dispenser's charge throws it, it falls as
        // from nowhere; of any other blast the grace an impulse had is over.
        if (players_charge)
            begin_impulse(pi, ents_.x[pi], ents_.y[pi], ents_.z[pi]);
        else
            players_[pi].impulse_grace = 0;
        Tracks::thrown(*this, pi, source);
        if (kind.flying_unmoved && players_[pi].flying) h.power = 0.0;
        // "if (!player.isSpectator() && (!player.isCreative() || !player.getAbilities().flying)) hitPlayers.put(player,
        // knockback)"
        const bool told = !(players_[pi].flying && players_[pi].mode == GameType::kCreative);
        knock_[pi] = {true, told, {h.dir[0] * h.power, h.dir[1] * h.power, h.dir[2] * h.power}};
    }
    // Primed TNT: never hurt, pushed (Entity.pushFromExplosion: the velocity, and viewers hear it at once).
    for (const u32 slot : tnt_) {
        if (slot == source) continue;
        const u32 row = ents_.by_slot(slot);
        const Hit h = hit(tnt_box(ents_, row), ents_.x[row], ents_.y[row], ents_.z[row], ents_.y[row]);
        if (h.in_reach) push(row, h.dir[0] * h.power, h.dir[1] * h.power, h.dir[2] * h.power);
    }
    // Falling blocks: thrown from where their eyes are, and their viewers hear of it at once
    // (FallingBlockEntity.hurtServer: markHurt, no more).
    for (const u32 slot : falling_slots_) {
        const u32 row = ents_.by_slot(slot);
        const entity_type::Info& info = entity_type::kInfo[entity_type::kFallingBlock];
        const Hit h = hit(entity_box(ents_.x[row], ents_.y[row], ents_.z[row], info.width, info.height), ents_.x[row],
                          ents_.y[row], ents_.z[row], ents_.y[row] + static_cast<double>(info.eye_height));
        if (!h.in_reach) continue;
        push(row, h.dir[0] * h.power, h.dir[1] * h.power, h.dir[2] * h.power);
        if (!spared(row)) ents_.flags[row] |= entity::flag::kSyncVelocity;
    }
    // What flies, but the charge that bursts: thrown likewise - but an arrow that is in the ground (AbstractArrow.push), and a
    // wind charge (Game::push) - and nothing is taken of it (Projectile.hurtServer: markHurt, no more;
    // AbstractHurtingProjectile's: not even that). What is thrown back is from now on of who is behind the blast, or nobody's: of
    // what is in EntityTypeTags.REDIRECTABLE_PROJECTILE and a Projectile, "projectile.setOwner(this.damageSource.getEntity())".
    shots_near(area, [&](u32 slot) {
        if (UNLIKELY(slot == source)) return;
        const u32 row = ents_.by_slot(slot);
        const Hit h = hit(box_of(row), ents_.x[row], ents_.y[row], ents_.z[row],
                          ents_.y[row] + static_cast<double>(entity_type::kInfo[ents_.type[row]].eye_height));
        if (!h.in_reach) return;
        const u8 flies = shots_[slot].kind;
        if (!shots_[slot].arrow.in_ground) push(row, h.dir[0] * h.power, h.dir[1] * h.power, h.dir[2] * h.power);
        // (EyeOfEnder.hurtServer: "return false", no markHurt)
        if (kind.damages && !hurting_kind(flies) && flies != kShotEye && !spared(row))
            ents_.flags[row] |= entity::flag::kSyncVelocity;
        if (UNLIKELY(redirectable(ents_.type[row]))) {
            const u32 behind = blast.cause == entity::kNoEntity ? kNone : ents_.by_slot(blast.cause);
            own_shot(slot, behind == kNone ? entity::Ref{} : refer_to(behind));
        }
    });
    // Clouds: thrown as anything is, which takes them nowhere (AreaEffectCloud.hurtServer: nothing is taken of one).
    for (const Cloud& c : clouds_) {
        const u32 row = ents_.by_slot(c.slot);
        const Hit h =
            hit(box_of(row), ents_.x[row], ents_.y[row], ents_.z[row], ents_.y[row] + static_cast<double>(size_of(row).eyes));
        if (h.in_reach) push(row, h.dir[0] * h.power, h.dir[1] * h.power, h.dir[2] * h.power);
    }
    // What hangs over a trial spawner's players: likewise (OminousItemSpawner.hurtServer: nothing is taken of one).
    for (const ItemSpawner& s : item_spawners_) {
        const u32 row = ents_.by_slot(s.slot);
        const Hit h = hit(box_of(row), ents_.x[row], ents_.y[row], ents_.z[row],
                          ents_.y[row] + static_cast<double>(entity_type::kInfo[ents_.type[row]].eye_height));
        if (h.in_reach) push(row, h.dir[0] * h.power, h.dir[1] * h.power, h.dir[2] * h.power);
    }
    // Items: ItemEntity.hurtServer - five points of health, and an explosion this close takes
    // more (what resists explosions stays: the nether star) - and what is left is thrown.
    if (blocklike && !item_slot_.empty()) {
        item_scratch_.clear();
        item_grid_.for_each(item_cell_of(area.min[0] - 0.125), item_cell_of(area.min[2] - 0.125),
                            item_cell_of(area.max[0] + 0.125), item_cell_of(area.max[2] + 0.125),
                            [&](u32 slot) { item_scratch_.push_back(slot); });
        for (const u32 slot : item_scratch_) {
            const u32 row = ents_.by_slot(slot);
            const ItemStack& stack = ents_.item[row];
            if (stack.empty()) continue;
            const Hit h = hit(entity_box(ents_.x[row], ents_.y[row], ents_.z[row], 0.25f, 0.25f), ents_.x[row], ents_.y[row],
                              ents_.z[row], ents_.y[row] + static_cast<double>(0.25f * 0.85f));
            if (!h.in_reach) continue;
            push(row, h.dir[0] * h.power, h.dir[1] * h.power, h.dir[2] * h.power);
            if (kind.damages && !spared(row)) hurt(row, blast, h.damage);
        }
    }
    // Experience orbs: thrown likewise, and hurt (ExperienceOrb.hurtServer: five points of health, and gone with them).
    if (orb_count_ != 0) {
        const entity_type::Info& info = entity_type::kInfo[entity_type::kExperienceOrb];
        const double half = static_cast<double>(info.width / 2.0f);
        orb_scratch_.clear();
        orb_grid_.for_each(item_cell_of(area.min[0] - half), item_cell_of(area.min[2] - half), item_cell_of(area.max[0] + half),
                           item_cell_of(area.max[2] + half), [&](u32 slot) { orb_scratch_.push_back(slot); });
        for (usize i = 0; i < orb_scratch_.size(); ++i) {  // (by index, and by slot: one that is gone moves rows)
            const u32 row = ents_.by_slot(orb_scratch_[i]);
            const Hit h = hit(entity_box(ents_.x[row], ents_.y[row], ents_.z[row], info.width, info.height), ents_.x[row],
                              ents_.y[row], ents_.z[row], ents_.y[row] + static_cast<double>(info.eye_height));
            if (!h.in_reach) continue;
            push(row, h.dir[0] * h.power, h.dir[1] * h.power, h.dir[2] * h.power);
            if (kind.damages && !spared(row)) hurt_orb(row, blast, h.damage);
        }
    }
    // The living: thrown from where their eyes are, and hurt below - an armor stand is broken by it there
    // (Game::hurt_armor_stand), whether or not the centre can see it. What nothing here moves is hurt like the rest, and stays
    // where it is (Game::push). A boat and a cart are thrown and hurt as well: a near blast breaks one.
    std::vector<entity::Handle> swept;  // what hangs, and is pushed behind the hit (nothing, nearly always)
    if (push_grid_.size() + still_grid_.size() > np) {
        gather_near(area);
        for (const u32 slot : push_scratch_) {
            const u32 row = ents_.by_slot(slot);
            // What hangs - and a lead's knot - is taken down wherever the blast reaches it: whether or not the centre can see it,
            // and however little is left of the blast there (BlockAttachedEntity.hurtServer asks no number). Not by one that
            // begins in water, or that leaves the like of blocks alone (ignoreExplosion). And what is hurt or not - by a burst of
            // wind nobody is, and what is invulnerable never - is pushed (pushFromExplosion), which takes it down too, if the
            // centre sees any of it.
            if (UNLIKELY(row >= np && attached(row))) {
                if (!blocklike || (source != kNone && source < movers_.size() && movers_[source].body.in_water)) continue;
                const float eyes = entity_type::kInfo[ents_.type[row]].eye_height;
                const Hit h =
                    hit(box_of(row), ents_.x[row], ents_.y[row], ents_.z[row], ents_.y[row] + static_cast<double>(eyes));
                if (!h.in_reach) continue;
                if (kind.damages) struck.emplace_back(ents_.handle(row), h.damage);
                const double p[3] = {h.dir[0] * h.power, h.dir[1] * h.power, h.dir[2] * h.power};
                if (p[0] * p[0] + p[1] * p[1] + p[2] * p[2] > 0.0) swept.push_back(ents_.handle(row));
                continue;
            }
            // An end crystal within reach is destroyed, whether or not the centre can see it (hurtServer: whatever the damage) -
            // but the one that blows up, which is no part of its own blast.
            if (UNLIKELY(ents_.type[row] == entity_type::kEndCrystal) && slot != source && kind.damages) {
                const float eyes = entity_type::kInfo[entity_type::kEndCrystal].eye_height;
                if (const Hit h =
                        hit(box_of(row), ents_.x[row], ents_.y[row], ents_.z[row], ents_.y[row] + static_cast<double>(eyes));
                    h.in_reach)
                    struck.emplace_back(ents_.handle(row), h.damage);
                continue;
            }
            if (UNLIKELY(entity::is_hull(ents_.type[row]))) {
                if (UNLIKELY(spares_hulls)) continue;
                const PoseSize size = size_of(row);
                const Hit h = hit(box_of(row, size), ents_.x[row], ents_.y[row], ents_.z[row],
                                  ents_.y[row] + static_cast<double>(size.eyes));
                if (!h.in_reach || slot == source) continue;  // (a cart of TNT is no part of its own)
                push(row, h.dir[0] * h.power, h.dir[1] * h.power, h.dir[2] * h.power);
                if (kind.damages) struck.emplace_back(ents_.handle(row), h.damage);
                continue;
            }
            // (Players: above. And who blows up and lives on - a wither - is neither hurt nor thrown by it: getEntities, again.)
            if (row < np || slot == source || !living(row) || out_of_sections(row, area)) continue;
            // ArmorStand.ignoreExplosion: "explosion.shouldAffectBlocklikeEntities() ? isInvisible() : true"
            if (UNLIKELY(ents_.type[row] == entity_type::kArmorStand) &&
                (!blocklike || ((ents_.shared_flags[row] >> entity::shared_flag::kInvisible) & 1)))
                continue;
            if (const auto fn = hooks_of(ents_.type[row]).ignores_explosion; UNLIKELY(fn != nullptr) && fn(*this, row)) continue;
            const PoseSize size = size_of(row);  // (as large as it is now: less of a calf is seen, and its eyes are lower)
            const Hit h =
                hit(box_of(row, size), ents_.x[row], ents_.y[row], ents_.z[row], ents_.y[row] + static_cast<double>(size.eyes),
                    ents_.attrs.value(slot, entity::attr::kExplosionKnockbackResistance));
            if (!h.in_reach) continue;
            push(row, h.dir[0] * h.power, h.dir[1] * h.power, h.dir[2] * h.power);
            if (kind.damages) struck.emplace_back(ents_.handle(row), h.damage);
        }
    }
    // (Asked here: a cube that is killed below hands its team on, and the teams are counted anew.)
    if (UNLIKELY(side != 0))
        std::erase_if(struck, [&](const auto& who) {
            const u32 row = ents_.resolve(who.first);
            return row != kNone && spared(row);
        });
    // ...and a dragon once more for each of its parts that are there (Level.getEntities: they are entities too): of all these
    // hits its cooldown leaves the hardest. (What a part is thrown by moves nobody. And no part is of a team, whatever its
    // dragon is of.)
    const usize whole = struck.size();
    if (UNLIKELY(!dragons_.empty()) && kind.damages) {
        parts_in(area, [&](u32 row, u32 part) {
            const double (&at)[3] = dragon_of(row).body.part[part];
            const double eyes = static_cast<double>(phys::kDragonPart[part].height * 0.85f);  // EntityDimensions.scalable
            const Hit h = hit(dragon_part_box(row, part), at[0], at[1], at[2], at[1] + eyes);
            if (h.in_reach) struck.emplace_back(ents_.handle(row), h.damage), blast_parts_.push_back(static_cast<u8>(part));
        });
    }
    const std::vector<u8> parts = std::exchange(blast_parts_, {});
    for (usize i = 0; i < struck.size(); ++i)  // (by index: an explosion a hit sets off would use the list)
        if (const u32 row = ents_.resolve(struck[i].first); row != kNone)
            hurt_part(row, i < whole ? kNone : parts[i - whole], blast, struck[i].second);
    for (const entity::Handle h : swept)
        if (const u32 row = ents_.resolve(h); row != kNone) knock_off(row);
    // A player is pushed behind its hit, as everything is there (Entity.pushFromExplosion): who slept rises by the hit, which
    // leaves it no velocity. It is in its velocity as well as in the packet below - or what it is told next, for it was hurt,
    // would take the packet's push off it again.
    for (u32 pi = 0; pi < np; ++pi)
        if (UNLIKELY(knock_[pi].pushed)) push(pi, knock_[pi].v[0], knock_[pi].v[1], knock_[pi].v[2]);

    const u64 entities_done = base::now_ns();

    // ---- interactWithBlocks: every block drops what its loot table gives without a tool (TNT
    // does not: it goes off), stacks of one kind are gathered up to 16, and the block is gone.
    collected_.clear();
    for (const world::BlockAt at :
         kind.keeps_blocks ? std::span<const world::BlockAt>{} : std::span<const world::BlockAt>{blown_}) {
        const BlockPos pos{at.x, at.y, at.z};
        const BlockState state = world_.block(pos.x, pos.y, pos.z);
        if (!kind.breaks) {  // TRIGGER_BLOCK: what opens is opened and shut, a button pressed, a bell rung, a candle put out
            if (LIKELY(triggers))
                explosion_hit(state, pos);
            else if (world::block_info_of(state).kind == block_kind::kBeehive)
                anger_bees_near(pos);  // (BeehiveBlock.onExplosionHit does not ask canTriggerBlocks)
            continue;
        }
        if (state == world::kAir || world::is_air(state)) continue;
        ++walked.broken;
        const world::BlockInfo& info = world::block_info_of(state);
        if (UNLIKELY(info.kind == block_kind::kCreakingHeart)) heart_blown_up(pos, state, blast);  // (before Block's)
        if (info.kind != block_kind::kTnt) {
            // BlockBehaviour.onExplosionHit: spawnAfterBreak, then getDrops - for no tool, and with
            // what set the explosion off as the entity that broke the block. ("doDropExperienceHack =
            // explosion.getIndirectSourceEntity() instanceof Player": not asked here, so an ore gives none.)
            spawn_after_break(state, pos, ItemStack(), kNone, false);
            if (info.kind == block_kind::kBeehive)
                hive_broken_by(pos, state, source);  // BeehiveBlock.getDrops (server/blocks/hives.cpp)
            drops_.clear();
            block_drops(state, pos, ItemStack(), true, drops_, 0, decays ? &radius : nullptr,
                        source == kNone ? kNone : ents_.by_slot(source));  // "THIS_ENTITY, explosion.getDirectSourceEntity()"
            for (ItemStack& stack : drops_) {
                // addOrAppendStack: ItemEntity.areMergable / merge(.., 16) against every stack so far.
                for (Collected& c : collected_) {
                    if (stack.count() + c.stack.count() > stack.max_stack() || !item::same_item_same_components(c.stack, stack))
                        continue;
                    const i32 have = static_cast<i32>(c.stack.count());
                    const i32 delta = std::min(std::min(static_cast<i32>(c.stack.max_stack()), kStackCollectorLimit) - have,
                                               static_cast<i32>(stack.count()));
                    c.stack.set_count(static_cast<u32>(have + delta));
                    stack.shrink(static_cast<u32>(std::max(delta, 0)));
                    if (stack.empty()) break;
                }
                if (!stack.empty()) collected_.push_back({pos, std::move(stack)});
            }
        }
        set_block(pos, world::kAir);  // setBlockAndUpdate: a chest spills, the neighbours hear of it
        if (UNLIKELY(info.kind == block_kind::kBeehive)) anger_bees_near(pos);  // BeehiveBlock.onExplosionHit, behind Block's
        // TntBlock.wasExploded: a short fuse, 10 to 29 ticks, and whoever is behind this blast is behind its own.
        if (info.kind == block_kind::kTnt)
            prime_tnt(pos, static_cast<i32>(random_int(static_cast<u32>(std::max(1, kFuse / 4)))) + kFuse / 8, false,
                      whose == 0 ? kNone : ents_.resolve(whose));
    }
    for (Collected& c : collected_) {  // Block.popResource: near the middle of the block
        const double px = c.pos.x + 0.5 + (random_double() * 0.5 - 0.25);
        const double py = c.pos.y + 0.5 + (random_double() * 0.5 - 0.25) - 0.125;
        const double pz = c.pos.z + 0.5 + (random_double() * 0.5 - 0.25);
        if (block_drops_) spawn_item(std::move(c.stack), px, py, pz, kPopPickupDelay);
    }
    collected_.clear();
    if (kind.fire) explosion_fire();  // createFire (server/blocks/fire.cpp)

    // ---- ServerLevel.explode: the packet, to everyone within 64 blocks.
    static constexpr cb::ExplosionParticle kBlockParticles[] = {
        // Level.DEFAULT_EXPLOSION_BLOCK_PARTICLES
        {gen::particle::kPoof, 0.5f, 1.0f, 1},
        {gen::particle::kSmoke, 1.0f, 1.0f, 1},
    };
    cb::Explode pkt{};
    pkt.x = x, pkt.y = y, pkt.z = z;
    pkt.radius = radius;
    pkt.block_count = static_cast<i32>(blown_.size());
    // ServerExplosion.isSmall: a radius under 2 (or one that leaves the blocks alone).
    const bool small = radius < 2.0f || kind.keeps_blocks;
    pkt.particle = small ? kind.small_particle : kind.large_particle;
    pkt.made = small ? kind.small_made : kind.large_made;
    pkt.sound = kind.sound;
    pkt.block_particles = kind.block_particles ? std::span<const cb::ExplosionParticle>(kBlockParticles) : kind.rises;
    pkt.play_sound = !silent;  // "source == null || !source.isSilent()"
    scratch_.clear();
    write_packet(scratch_, s_.compression_threshold, pkt);  // the same for everyone it does not push
    walked.bytes = scratch_.len;
    for (u32 pi = 0; pi < np; ++pi) {
        const double dx = ents_.x[pi] - x, dy = ents_.y[pi] - y, dz = ents_.z[pi] - z;
        if (dx * dx + dy * dy + dz * dz >= kExplodePacketRange2) continue;
        ++walked.told;
        if (!knock_[pi].told) {
            out(pi).append(scratch_.data, scratch_.len);
            continue;
        }
        cb::Explode own = pkt;
        own.knocked = true;
        own.kx = knock_[pi].v[0], own.ky = knock_[pi].v[1], own.kz = knock_[pi].v[2];
        send(pi, own);
    }
    if (kind.walked) *kind.walked = walked;
    const u64 done = base::now_ns();
    LOG_DEBUG("explosion at (%.1f, %.1f, %.1f): %zu blocks in reach; %.3f ms (rays %.3f, entities %.3f, blocks %.3f)", x, y, z,
              blown_.size(), static_cast<double>(done - began) / 1e6, static_cast<double>(rays_done - began) / 1e6,
              static_cast<double>(entities_done - rays_done) / 1e6, static_cast<double>(done - entities_done) / 1e6);
}

}  // namespace server
