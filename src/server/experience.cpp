// SPDX-License-Identifier: GPL-3.0-or-later
// Experience: what a player has of it, the orbs it lies about in, and where it comes from.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   ServerPlayer.giveExperiencePoints / giveExperienceLevels / setExperiencePoints /
//   setExperienceLevels, Player.increaseScore, ServerPlayer.doTick (lastSentExp)   ->  a player's
//   ExperienceOrb (constructors, award, tryMergeToExisting, tick, scanForMerges, merge,
//   followNearbyPlayer, playerTouch, repairPlayerItems, hurtServer, unstuckIfPossible),
//   Player.aiStep (the one orb a tick), LivingEntity.take                          ->  the orbs
//   Block.tryDropExperience / popExperience, the classes whose spawnAfterBreak drops it,
//   LivingEntity.dropExperience, Mob.getBaseExperienceReward and the classes with their own,
//   AbstractFurnaceBlockEntity.setRecipeUsed / getRecipesToAwardAndPopExperience /
//   createExperience                                                               ->  where it comes from
//
// What a player has is three numbers and their arithmetic (server/experience.hpp); here is who
// is told: its own client, when what it has in all is another number than it was last told
// (set_experience) - and whoever sees it its score, which is entity data.
//
// An orb is a row of the entity table - its value is the one synchronized number of its kind,
// in the column a primed TNT has its fuse in - with what else ExperienceOrb keeps beside the
// table by slot (Orb), and an entry in a grid of 2-block cells for the questions its tick and
// a player's ask: which orbs lie next to this one, which does this player touch. It moves by
// phys::orb_tick, which is held to recordings of a vanilla server bit for bit; a client moves
// its copy the same way (ExperienceOrb.getMoveSimulationType is SERVER_AND_CLIENT), pull
// included.
//
// An orb is ticked in full every tick it is in a chunk that ticks: it looks for somebody to
// follow each time, and what lies still has no shorter tick here as an item has.
//
// What is NOT here:
//   * the order vanilla's entity sections hand orbs out in: of several an award could go into,
//     and of several a tick merges, which comes first is the grid's;
//   * an orb that follows a player who has gone (vanilla's keeps flying to where that one was:
//     a reference to an entity that is no more) looks for another;
//   * vanilla's own sequence of draws (the game's source for everything);
//   * the rules block_drops, mob_drops and keep_inventory (as they are made), statistics,
//     advancements, the enchanting table and the anvil (which take levels), the recipes a
//     furnace's player is given, the dragon's own experience.
#include <algorithm>
#include <cmath>

#include "item/recipes.hpp"
#include "item/tool.hpp"
#include "nbt/nbt.hpp"
#include "server/game.hpp"

#include PROTO_GEN_EXPERIENCE_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;
namespace gx = proto::gen::experience;

namespace {

constexpr i32 kLifetime = 6000;          // ExperienceOrb.LIFETIME: the age at which it is discarded
constexpr i32 kOrbHealth = 5;            // DEFAULT_HEALTH
constexpr double kFollowDistance = 8.0;  // MAX_FOLLOW_DIST
constexpr i32 kOrbGroups = 40;           // ORB_GROUPS_PER_AREA: orbs merge with those whose id is theirs modulo this
constexpr u32 kScanPeriod = 20;          // ENTITY_SCAN_PERIOD
constexpr u8 kTakeDelay = 2;             // Player.takeXpDelay as playerTouch sets it
constexpr double kOrbHalfWidth = 0.25, kOrbHeight = 0.5;  // EntityTypes.EXPERIENCE_ORB: 0.5 x 0.5 (exact in float and double)
constexpr u32 kPlayersSource = 7;                         // SoundSource.PLAYERS, by ordinal (Player.getSoundSource)
// Above this many players an orb asks the grid who is near, not everybody. (Chosen without a measurement.)
constexpr u32 kAskEveryPlayer = 16;

world::Aabb orb_box(const entity::Store& e, u32 row) {  // EntityDimensions.makeBoundingBox
    return {{e.x[row] - kOrbHalfWidth, e.y[row], e.z[row] - kOrbHalfWidth},
            {e.x[row] + kOrbHalfWidth, e.y[row] + kOrbHeight, e.z[row] + kOrbHalfWidth}};
}

Uuid insecure_uuid(u64 hi, u64 lo) {  // Mth.createInsecureUUID
    return {(hi & ~0xF000ull) | 0x4000ull, (lo & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
}

// Mth.floor of a float, and Mth.frac: "value - (float) Mth.floor(value)".
i32 floor_of(float v) {
    const i32 i = static_cast<i32>(v);
    return v < static_cast<float>(i) ? i - 1 : i;
}

}  // namespace

// ---------------------------------------------------------------------------- a player's

// Player.giveExperienceLevels plays it where it is ("level().playSound(null, ...)": everyone near, itself too).
void Game::level_up_sound(u32 pi, const LevelUp& heard) {
    if (!heard.play) return;
    play_sound(gen::sound::kEntityPlayerLevelup, kPlayersSource, ents_.x[pi], ents_.y[pi], ents_.z[pi], heard.volume, 1.0f);
}

// ServerPlayer.giveExperiencePoints: "if (i == 0) return; super.giveExperiencePoints(i); lastSentExp = -1" -
// and Player's begins with its score, which whoever sees it is told (increaseScore).
void Game::give_experience_points(u32 pi, i32 points) {
    if (points == 0) return;
    Player& p = players_[pi];
    ents_.set_score(pi, static_cast<i32>(static_cast<u32>(ents_.score(pi)) + static_cast<u32>(points)));
    LevelUp heard;
    xp_give_points(p.xp, points, static_cast<i32>(p.ticks), heard);
    p.sent_xp = Player::kXpUnsent;
    level_up_sound(pi, heard);
}

// ServerPlayer.giveExperienceLevels
void Game::give_experience_levels(u32 pi, i32 levels) {
    if (levels == 0) return;
    Player& p = players_[pi];
    LevelUp heard;
    xp_give_levels(p.xp, levels, static_cast<i32>(p.ticks), heard);
    p.sent_xp = Player::kXpUnsent;
    level_up_sound(pi, heard);
}

// ServerPlayer.setExperiencePoints / setExperienceLevels: its client hears of it if anything changed.
void Game::set_experience_points(u32 pi, i32 points) {
    if (xp_set_points(players_[pi].xp, points)) players_[pi].sent_xp = Player::kXpUnsent;
}
void Game::set_experience_levels(u32 pi, i32 levels) {
    if (xp_set_levels(players_[pi].xp, levels)) players_[pi].sent_xp = Player::kXpUnsent;
}

// ServerPlayer.doTick: "if (totalExperience != lastSentExp) { lastSentExp = totalExperience; send(...) }".
void Game::send_experience(u32 pi) {
    Player& p = players_[pi];
    p.sent_xp = p.xp.total;
    send(pi, cb::SetExperience{p.xp.progress, p.xp.total, p.xp.level});
}

// ---------------------------------------------------------------------------- orbs

// ExperienceOrb.award(level, pos, amount): the points as orbs of the eleven sizes there are, the
// largest first - each into an orb that lies there already, if one of its kind does.
void Game::award_experience(double x, double y, double z, i32 amount) {
    while (amount > 0) {
        const i32 value = orb_value(amount);
        amount -= value;
        if (!merge_into_orb(x, y, z, value)) spawn_orb(x, y, z, value);
    }
}

// ExperienceOrb.tryMergeToExisting: an orb of that value within half a block of the place, whose
// id is - modulo forty - a number that is drawn, is one more of itself and as new.
bool Game::merge_into_orb(double x, double y, double z, i32 value) {
    const i32 id = static_cast<i32>(random_int(kOrbGroups));
    if (LIKELY(orb_count_ == 0)) return false;
    const world::Aabb box{{x - 0.5, y - 0.5, z - 0.5}, {x + 0.5, y + 0.5, z + 0.5}};  // AABB.ofSize(pos, 1, 1, 1)
    u32 found = kNone;
    // The cells are by where an orb stands; its box reaches half its width further.
    orb_grid_.for_each(item_cell_of(box.min[0] - kOrbHalfWidth), item_cell_of(box.min[2] - kOrbHalfWidth),
                       item_cell_of(box.max[0] + kOrbHalfWidth), item_cell_of(box.max[2] + kOrbHalfWidth), [&](u32 slot) {
                           const u32 row = ents_.by_slot(slot);
                           if (found == kNone && (ents_.net_id(row) - id) % kOrbGroups == 0 && ents_.fuse[row] == value &&
                               world::intersects(box, orb_box(ents_, row)))
                               found = slot;
                       });
    if (found == kNone) return false;
    ++orbs_[found].count;
    orbs_[found].age = 0;
    return true;
}

// new ExperienceOrb(level, pos, Vec3.ZERO, value) + Level.addFreshEntity: turned a way that is
// drawn, with a hop of up to two fifths of a block a tick upwards and half that sideways - and
// moved out of a block it would begin in, if there is room within a quarter of a block.
void Game::spawn_orb(double x, double y, double z, i32 value) {
    if (ents_.size() >= entity::kMaxEntities) return;
    const u64 hi = random(), lo = random();
    const float yaw = random_float() * 360.0f;
    const double vx = (random_double() * 0.2 - 0.1) * 2.0;
    const double vy = random_double() * 0.2 * 2.0;
    const double vz = (random_double() * 0.2 - 0.1) * 2.0;
    const u32 slot = add_orb(insecure_uuid(hi, lo), yaw, x, y, z, vx, vy, vz, value, 1, 0, kOrbHealth);
    const u32 row = ents_.by_slot(slot);
    if (!world::no_collision(world_, orb_box(ents_, row))) unstuck_orb(slot);
}

// An orb with everything about it said: a new one (spawn_orb), one out of a tag, or one that
// comes back with its chunk (server/persist.cpp). Returns its slot.
u32 Game::add_orb(Uuid uuid, float yaw, double x, double y, double z, double vx, double vy, double vz, i32 value, i32 count,
                  i32 age, i32 health) {
    entity::Store::Moves moved;
    const u32 row = tracker_.spawn(entity_type::kExperienceOrb, false, uuid, x, y, z, yaw, 0, moved);
    ents_.set_orb_value(row, value);
    ents_.vx[row] = vx, ents_.vy[row] = vy, ents_.vz[row] = vz;
    tracker_.created_with_velocity(row);
    const u32 slot = ents_.slot[row];
    if (slot >= orbs_.size()) orbs_.resize(std::max<usize>(ents_.slot_count(), slot + 1));
    Orb& o = orbs_[slot];
    o = {};
    o.count = count, o.age = age, o.health = static_cast<i16>(std::clamp(health, -32768, 32767));
    o.alive = true;
    o.cell = orb_grid_.add(item_cell_of(x), item_cell_of(z), slot);
    ++orb_count_;
    start_ticking(slot, gp::kMoverOrb);
    return slot;
}

// Entity.discard: whoever sees it is told at once, then the entity is gone.
void Game::remove_orb(u32 slot) {
    Orb& o = orbs_[slot];
    DCHECK(o.alive);
    const u32 row = ents_.by_slot(slot);
    // Out of its cell; the cell's last orb takes its place there.
    const u32 filler = orb_grid_.remove(item_cell_of(ents_.x[row]), item_cell_of(ents_.z[row]), o.cell);
    if (filler != ~0u) orbs_[filler].cell = o.cell;
    o = {};
    --orb_count_;
    stop_ticking(slot);
    entity::Store::Moves moved;
    tracker_.despawn(row, out_.data(), moved);
}

// An orb was moved: the grid keeps it in the cell it stands in.
void Game::move_orb_cell(u32 slot, double old_x, double old_z) {
    const u32 row = ents_.by_slot(slot);
    Orb& o = orbs_[slot];
    const i32 ox = item_cell_of(old_x), oz = item_cell_of(old_z), nx = item_cell_of(ents_.x[row]),
              nz = item_cell_of(ents_.z[row]);
    if (LIKELY(ox == nx && oz == nz)) return;
    const u32 filler = orb_grid_.remove(ox, oz, o.cell);
    if (filler != ~0u) orbs_[filler].cell = o.cell;
    o.cell = orb_grid_.add(nx, nz, slot);
}

// ExperienceOrb.unstuckIfPossible -> CollisionGetter.findFreePosition: of the places its middle
// may be - within a quarter of a block of where it is, each way - the one nearest to that where
// its box is in no block's collision shape; none: it stays.
//
// Vanilla cuts the cube of those places by every collision box about, each grown by half the
// orb, and asks the shape that is left for its nearest point (VoxelShape.closestPointTo). Here
// the same cube is cut along the same planes into cells, and the nearest point of the free ones
// taken - the same place, but where two are as near: then it is the first in x, y, z.
void Game::unstuck_orb(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    const double centre[3] = {ents_.x[row], ents_.y[row] + kOrbHeight / 2.0, ents_.z[row]};
    const double reach = 0.5 / 2.0;  // AABB.ofSize(center, maxDistance, ...): half of it each way
    double lo[3], hi[3];
    for (u32 a = 0; a < 3; ++a) lo[a] = centre[a] - reach, hi[a] = centre[a] + reach;
    // The collision boxes within reach of them ("allowedCenters.bounds().inflate(sizeX, sizeY, sizeZ)"), each grown by
    // half the orb: a middle inside one of these is an orb inside the block.
    struct Grown {
        double min[3], max[3];
    };
    std::vector<Grown> solid;
    std::vector<double> cuts[3];
    for (u32 a = 0; a < 3; ++a) cuts[a] = {lo[a], hi[a]};
    const double half[3] = {kOrbHalfWidth, kOrbHeight / 2.0, kOrbHalfWidth};
    for (i32 bx = floor_int(lo[0] - 0.5) - 1; bx <= floor_int(hi[0] + 0.5) + 1; ++bx) {
        for (i32 by = floor_int(lo[1] - 0.5) - 1; by <= floor_int(hi[1] + 0.5) + 1; ++by) {
            for (i32 bz = floor_int(lo[2] - 0.5) - 1; bz <= floor_int(hi[2] + 0.5) + 1; ++bz) {
                const world::BlockState s = world_.block(bx, by, bz);
                if (LIKELY(world::is_air(s))) continue;
                bool dynamic = false;
                const double origin[3] = {static_cast<double>(bx), static_cast<double>(by), static_cast<double>(bz)};
                for (const world::Box& box : world::collision_boxes(s, dynamic)) {
                    Grown g;
                    bool near = true;
                    for (u32 a = 0; a < 3; ++a) {
                        g.min[a] = origin[a] + box.min[a] - half[a];
                        g.max[a] = origin[a] + box.max[a] + half[a];
                        near &= g.min[a] < hi[a] && g.max[a] > lo[a];
                    }
                    if (!near) continue;
                    solid.push_back(g);
                    for (u32 a = 0; a < 3; ++a) {
                        if (g.min[a] > lo[a] && g.min[a] < hi[a]) cuts[a].push_back(g.min[a]);
                        if (g.max[a] > lo[a] && g.max[a] < hi[a]) cuts[a].push_back(g.max[a]);
                    }
                }
            }
        }
    }
    for (std::vector<double>& c : cuts) {
        std::sort(c.begin(), c.end());
        c.erase(std::unique(c.begin(), c.end()), c.end());
    }
    bool found = false;
    double best = 0, to[3] = {0, 0, 0};
    for (usize i = 0; i + 1 < cuts[0].size(); ++i) {
        for (usize j = 0; j + 1 < cuts[1].size(); ++j) {
            for (usize k = 0; k + 1 < cuts[2].size(); ++k) {
                const double cell_lo[3] = {cuts[0][i], cuts[1][j], cuts[2][k]};
                const double cell_hi[3] = {cuts[0][i + 1], cuts[1][j + 1], cuts[2][k + 1]};
                const double mid[3] = {(cell_lo[0] + cell_hi[0]) / 2.0, (cell_lo[1] + cell_hi[1]) / 2.0,
                                       (cell_lo[2] + cell_hi[2]) / 2.0};
                bool free = true;
                for (const Grown& g : solid)
                    free &= !(mid[0] > g.min[0] && mid[0] < g.max[0] && mid[1] > g.min[1] && mid[1] < g.max[1] &&
                              mid[2] > g.min[2] && mid[2] < g.max[2]);
                if (!free) continue;
                double at[3], d2 = 0;  // "Mth.clamp(point, min, max)" on each axis
                for (u32 a = 0; a < 3; ++a) {
                    at[a] = std::clamp(centre[a], cell_lo[a], cell_hi[a]);
                    d2 += (at[a] - centre[a]) * (at[a] - centre[a]);
                }
                if (found && !(d2 < best)) continue;
                found = true, best = d2;
                to[0] = at[0], to[1] = at[1], to[2] = at[2];
            }
        }
    }
    if (!found) return;
    const double old_x = ents_.x[row], old_z = ents_.z[row];
    ents_.x[row] = to[0], ents_.y[row] = to[1] + -kOrbHeight / 2.0,
    ents_.z[row] = to[2];  // "pos.add(0, -getBbHeight() / 2.0, 0)"
    move_orb_cell(slot, old_x, old_z);
}

// ExperienceOrb.followNearbyPlayer, the choice: whom it follows this tick - a player's row, or
// kNone. The one it followed, while that one is no spectator and within eight blocks; else the
// player nearest to it within eight blocks who is no spectator - if that one is not dead.
u32 Game::orb_follows(u32 slot, u32 row) {
    Orb& o = orbs_[slot];
    const u32 np = static_cast<u32>(players_.size());
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    const auto distance2 = [&](u32 pi) {  // Entity.distanceToSqr
        const double dx = ents_.x[pi] - x, dy = ents_.y[pi] - y, dz = ents_.z[pi] - z;
        return dx * dx + dy * dy + dz * dz;
    };
    if (o.following) {
        const u32 pi = ents_.resolve(o.following);
        if (pi != kNone && pi < np && !players_[pi].spectator() && !(distance2(pi) > kFollowDistance * kFollowDistance))
            return pi;
    }
    o.following = 0;
    if (np == 0) return kNone;
    // Level.getNearestPlayer(this, 8.0): of everyone in the level who is no spectator (EntitySelector.NO_SPECTATORS:
    // the overload with "filterOutCreative" false) - one that lies dying too.
    u32 nearest = kNone;
    double best = -1.0;
    const auto ask = [&](u32 pi) {
        if (ents_.flags[pi] & entity::flag::kGone) return;  // (out of the level: dead, and its death over)
        if (players_[pi].spectator()) return;
        const double d2 = distance2(pi);
        if (!(d2 < kFollowDistance * kFollowDistance) || !(best == -1.0 || d2 < best)) return;
        best = d2, nearest = pi;
    };
    if (np <= kAskEveryPlayer) {
        for (u32 pi = 0; pi < np; ++pi) ask(pi);
    } else {
        push_grid_.for_each(push_cell_of(x - kFollowDistance), push_cell_of(z - kFollowDistance),
                            push_cell_of(x + kFollowDistance), push_cell_of(z + kFollowDistance), [&](u32 other) {
                                if (const u32 pi = ents_.by_slot(other); pi < np) ask(pi);
                            });
    }
    // "nearestPlayer != null && !nearestPlayer.isSpectator() && !nearestPlayer.isDeadOrDying()"
    if (nearest == kNone || dead_or_dying(nearest)) return kNone;
    o.following = ents_.handle(nearest);
    return nearest;
}

// ExperienceOrb.scanForMerges: the orbs within half a block of its box that are of its value and
// its group - their ids its own, modulo forty - go into it: it is as many more, and as young as
// the youngest.
void Game::scan_orb_merges(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    const world::Aabb box = world::inflated(orb_box(ents_, row), 0.5, 0.5, 0.5);
    const i32 id = ents_.net_id(row), value = ents_.fuse[row];
    orb_scratch_.clear();
    orb_grid_.for_each(item_cell_of(box.min[0] - kOrbHalfWidth), item_cell_of(box.min[2] - kOrbHalfWidth),
                       item_cell_of(box.max[0] + kOrbHalfWidth), item_cell_of(box.max[2] + kOrbHalfWidth), [&](u32 other) {
                           const u32 r = ents_.by_slot(other);
                           if (other != slot && (ents_.net_id(r) - id) % kOrbGroups == 0 && ents_.fuse[r] == value &&
                               world::intersects(box, orb_box(ents_, r)))
                               orb_scratch_.push_back(other);
                       });
    for (const u32 other : orb_scratch_) {  // by slot: a removal moves rows
        Orb& o = orbs_[slot];
        o.count += orbs_[other].count;
        o.age = std::min(o.age, orbs_[other].age);
        remove_orb(other);
    }
}

// ExperienceOrb.tick: every twentieth tick it takes its like into itself; it is drawn to whom it
// follows and moves (phys::orb_tick); fire and lava take of its five points of health; it ages,
// and at five minutes it is gone.
void Game::tick_orb(u32 slot, u32 row) {
    // (The merges are vanilla's before it moves, and take others out of the table: rows move.)
    if (UNLIKELY(++orbs_[slot].ticks % kScanPeriod == 1) && orb_count_ > 1) {
        scan_orb_merges(slot);
        row = ents_.by_slot(slot);
    }
    const u32 whom = orb_follows(slot, row);
    double toward[3];
    if (whom != kNone) {
        // "followingPlayer.getY() + (double) followingPlayer.getEyeHeight() / 2.0"
        toward[0] = ents_.x[whom];
        toward[1] = ents_.y[whom] + static_cast<double>(pose_size(ents_.pose[whom]).eyes) / 2.0;
        toward[2] = ents_.z[whom];
    }
    const double began[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
    phys::Motion m = motion_of(row);
    phys::World w = phys_world();
    phys::Body& body = movers_[slot].body;
    if (UNLIKELY(phys::orb_tick(w, m, body, whom != kNone ? toward : nullptr, &random_float_of, this) == phys::Fate::kGone))
        return remove_orb(slot);  // it fell out of the world
    store_motion(row, m, body);
    move_orb_cell(slot, began[0], began[2]);
    body.splashed = 0;  // ExperienceOrb.doWaterSplashEffect: nothing
    Orb& o = orbs_[slot];
    // ExperienceOrb.hurtServer, for what the tick says of fire: a tick of burning takes one point of
    // its five (Entity.baseTick), each cell of lava it was in four (Entity.lavaHurt, which is heard) -
    // and with none left it is gone, as it would be in the middle of vanilla's tick.
    if (const Burnt burnt = took_fire(row, body, began, false); UNLIKELY(burnt.burned || burnt.lava != 0)) {
        namespace dmg = gen::damage;
        i32 health = o.health;
        bool hurt = false;
        if (burnt.burned && !invulnerable_to_base(row, entity::damage_of(dmg::kOnFire))) --health, hurt = true;
        const entity::Cold* cold = ents_.cold(row);
        const bool silent = cold && (cold->bits & entity::cold::kSilent);
        for (u32 i = 0; i < burnt.lava && health > 0 && !invulnerable_to_base(row, entity::damage_of(dmg::kLava)); ++i) {
            health -= 4, hurt = true;
            if (!silent)
                play_sound(gen::sound::kEntityGenericBurn, gp::kEntity[entity_type::kExperienceOrb].sound_source, m.pos[0],
                           m.pos[1], m.pos[2], 0.4f, 2.0f + random_float() * 0.4f);
        }
        o.health = static_cast<i16>(health);
        if (hurt) ents_.flags[row] |= entity::flag::kSyncVelocity;  // markHurt
        if (health <= 0) return remove_orb(slot);
    }
    // "age++; if (age >= 6000) discard()"
    if (UNLIKELY(++o.age >= kLifetime)) remove_orb(slot);
}

// ExperienceOrb.hurtServer: what hurts it - an explosion, a command - takes of its five points.
bool Game::hurt_orb(u32 row, const DamageSource& source, float damage) {
    const u32 slot = ents_.slot[row];
    if (slot >= orbs_.size() || !orbs_[slot].alive || invulnerable_to_base(row, source)) return false;
    ents_.flags[row] |= entity::flag::kSyncVelocity;  // markHurt
    Orb& o = orbs_[slot];
    // "health = (int) ((float) health - damage)"
    o.health = static_cast<i16>(std::clamp(java_int(static_cast<double>(static_cast<float>(o.health) - damage)), -32768, 32767));
    if (o.health <= 0) remove_orb(slot);
    return true;
}

// Player.aiStep: of the orbs that touch the player's box, grown by 1 sideways and 0.5 up and
// down, one - any of them - is touched a tick.
void Game::pick_up_orbs(u32 pi) {
    if (UNLIKELY(players_[pi].spectator())) return;
    const PoseSize size = pose_size(ents_.pose[pi]);
    const double height = static_cast<double>(size.height);
    const double half = static_cast<double>(size.width / 2.0f);
    const world::Aabb area{{ents_.x[pi] - half - 1.0, ents_.y[pi] - 0.5, ents_.z[pi] - half - 1.0},
                           {ents_.x[pi] + half + 1.0, ents_.y[pi] + height + 0.5, ents_.z[pi] + half + 1.0}};
    orb_scratch_.clear();
    orb_grid_.for_each(item_cell_of(area.min[0] - kOrbHalfWidth), item_cell_of(area.min[2] - kOrbHalfWidth),
                       item_cell_of(area.max[0] + kOrbHalfWidth), item_cell_of(area.max[2] + kOrbHalfWidth), [&](u32 slot) {
                           if (world::intersects(area, orb_box(ents_, ents_.by_slot(slot)))) orb_scratch_.push_back(slot);
                       });
    if (LIKELY(orb_scratch_.empty())) return;
    touch_orb(pi, orb_scratch_[random_int(static_cast<u32>(orb_scratch_.size()))]);  // Util.getRandom(orbs, random)
}

// ExperienceOrb.playerTouch: every other tick a player takes one orb of it - seen and heard by
// whoever sees the orb - which mends what the player has that mends by it, and is the player's
// with what that leaves; the last of it taken, it is gone.
void Game::touch_orb(u32 pi, u32 slot) {
    Player& p = players_[pi];
    if (p.take_xp_delay != 0) return;
    p.take_xp_delay = kTakeDelay;
    const u32 row = ents_.by_slot(slot);
    // LivingEntity.take(orb, 1): the collect animation - a client makes the sound of it, and
    // leaves the orb where it is (it is removed when the server says so).
    scratch_.clear();
    write_packet(scratch_, s_.compression_threshold, cb::TakeItemEntity{ents_.net_id(row), ents_.net_id(pi), 1});
    tracker_.broadcast(row, {scratch_.data, scratch_.len}, out_.data());
    // ServerPlayer.take: ...and the menu is synchronised at once.
    p.menu.send_changes(out(pi), p.threshold, containers(p));
    const i32 remaining = repair_player_items(pi, ents_.fuse[row]);
    if (remaining > 0) give_experience_points(pi, remaining);
    if (--orbs_[slot].count == 0) remove_orb(slot);
}

// ExperienceOrb.repairPlayerItems: one of the damaged things the player holds or wears that mend
// by experience - any of them (EnchantmentHelper.getRandomItemWith) - is mended by what the
// points are worth to it (modifyDurabilityToRepairFromXp: twice their number), and what that
// did not use goes on to the next. What is left when nothing more is to be mended is the
// player's.
i32 Game::repair_player_items(u32 pi, i32 amount) {
    for (;;) {  // (vanilla's recursion, as a loop)
        u8 slots[32];
        u32 n = 0;
        for (u32 slot = 0; slot < item::equip::kCount; ++slot) {  // EquipmentSlot.VALUES, in its order
            const ItemStack& stack = equipment(pi, slot);
            if (LIKELY(stack.empty() || !stack.damaged())) continue;  // ItemStack.isDamaged
            // ...once for each of its enchantments that has the effect and is for this slot.
            for (u32 k = item::repairs_with_xp(stack, slot); k > 0 && n < std::size(slots); --k)
                slots[n++] = static_cast<u8>(slot);
        }
        if (LIKELY(n == 0)) return amount;
        const u32 slot = slots[random_int(n)];  // Util.getRandomSafe
        const ItemStack& stack = equipment(pi, slot);
        const i32 to_repair = item::durability_from_xp(stack, amount);
        const i32 damage = item::damage_value(stack);
        const i32 repair = std::min(to_repair, damage);
        set_damage(pi, slot, damage - repair);
        if (repair <= 0) return 0;
        // "remaining = amount - repair * amount / toRepairFromXpAmount" (an int's product)
        const i32 remaining = amount - static_cast<i32>(static_cast<u32>(repair) * static_cast<u32>(amount)) / to_repair;
        if (remaining <= 0) return 0;
        amount = remaining;
    }
}

// ---------------------------------------------------------------------------- where it comes from

// Block.popExperience: orbs out of the middle of the block. (The rule block_drops as it is made.)
void Game::pop_experience(BlockPos pos, i32 amount) { award_experience(pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, amount); }

// BlockState.spawnAfterBreak of the classes that drop experience (gen_experience.XP_BLOCKS):
// Block.tryDropExperience - a number drawn from the block's range, and what the tool's
// enchantments make of it (silk touch: nothing) - or, of a spawner, a sum of its own.
void Game::drop_block_experience(world::BlockState state, BlockPos pos, const ItemStack& tool) {
    const u32 block = world::block_of(state);
    const gx::Block* found = nullptr;
    for (const gx::Block& b : gx::kBlocks)
        if (b.block == block) found = &b;
    if (!found) return;
    if (found->kind == gx::kSpawner) {
        const i32 first = static_cast<i32>(random_int(15));
        return pop_experience(pos, 15 + first + static_cast<i32>(random_int(15)));
    }
    // UniformInt.sample: "Mth.randomBetweenInclusive(random, min, max)"; ConstantInt draws nothing.
    const i32 sample = found->min == found->max
                           ? found->min
                           : found->min + static_cast<i32>(random_int(static_cast<u32>(found->max - found->min + 1)));
    const i32 experience = item::block_experience(tool, sample);  // EnchantmentHelper.processBlockExperience
    if (experience > 0) pop_experience(pos, experience);
}

// LivingEntity.getBaseExperienceReward, of the classes that have one (gen_experience.REWARD_METHOD).
i32 Game::experience_reward(u32 row) {
    const gx::Reward reward = gx::kReward[ents_.type[row]];
    switch (reward.kind) {
        case gx::kFixed: {
            // Mob's: one to three more for each thing it still wears or holds that it might have
            // dropped ("dropChances.byEquipment(slot) <= 1": the chance of everything here) - not a saddle.
            i32 result = reward.amount;
            if (const entity::Cold* cold = ents_.cold(row))
                for (u32 slot = 0; slot < item::equip::kCount; ++slot)  // EquipmentSlot.VALUES, in its order
                    if (slot != item::equip::kSaddle && !cold->worn[slot].empty()) result += 1 + static_cast<i32>(random_int(3));
            return result;
        }
        case gx::kPlain: return reward.amount;
        case gx::kAnimal: return 1 + static_cast<i32>(random_int(3));
        case gx::kCube: return 1 + static_cast<i32>(random_int(2));
        default: return 0;
    }
}

// LivingEntity.dropExperience, of a mob: if a player's hit is remembered ("lastHurtByPlayerMemoryTime
// > 0") it leaves what its kind does, where it died. (shouldDropExperience - nothing here is a baby -
// and the rule mob_drops as it is made; no enchantment changes a mob's experience. A player's own
// is Game::player_dies's: isAlwaysExperienceDropper.)
void Game::drop_experience(u32 row) {
    if (row < players_.size() || !(vitals_of(row).by_player_time > 0)) return;
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    award_experience(x, y, z, experience_reward(row));
}

// AbstractFurnaceBlockEntity.setRecipeUsed: one more of this recipe among those the furnace has
// used - "RecipesUsed", which is kept beside it as the tag it saves as (Furnace::keep).
void Game::furnace_used_recipe(Furnace& f, u32 recipe) {
    const std::string_view name = item::cooking_name(recipe);
    base::ByteBuf rest;
    nbt::Writer w(rest);
    w.root(nbt::kCompound);
    nbt::Doc doc;
    const bool has = f.keep != kNone && doc.parse(opaque_[f.keep], nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone;
    i32 count = 1;
    if (has) {
        for (const nbt::Tag e : doc.root().entries())
            if (e.name() != "RecipesUsed") w.put_raw(e.name(), e.type, e.bytes());
    }
    w.begin_compound("RecipesUsed");
    if (const nbt::Tag used = has ? doc.root().get("RecipesUsed") : nbt::Tag{}; used.type == nbt::kCompound) {
        for (const nbt::Tag e : used.entries()) {
            if (e.name() == name) {
                // Reference2IntOpenHashMap.addTo: an int's sum
                if (e.numeric()) count = static_cast<i32>(static_cast<u32>(e.as_int()) + 1u);
            } else {
                w.put_raw(e.name(), e.type, e.bytes());
            }
        }
    }
    w.put_int(name, count);
    w.end_compound();
    w.end_compound();
    drop_kept(f.keep);
    f.keep = keep_tag({rest.data, rest.len});
    world_.mark_dirty(f.x, f.z);
}

// AbstractFurnaceBlockEntity.getRecipesToAwardAndPopExperience, and "recipesUsed.clear()": what
// the recipes it has used are worth lies at this place as orbs - each recipe its experience
// times how often it was used, a fraction of a point by chance (createExperience) - and the
// furnace owes nothing more. (A recipe this server does not have gives none, as one a vanilla
// server does not have.)
void Game::pop_furnace_experience(Furnace& f, double x, double y, double z) {
    nbt::Doc doc;
    const nbt::Tag used = kept_entry(f.keep, "RecipesUsed", doc);
    if (used.type != nbt::kCompound) return;
    // (What is awarded makes entities, and nothing of the tag is read after: the numbers first.)
    struct Owed {
        i32 count;
        float experience;
    };
    std::vector<Owed> owed;
    for (const nbt::Tag e : used.entries()) {
        const float experience = item::cooking_experience(nbt::to_utf8(e.name()));
        if (e.numeric() && experience >= 0.0f) owed.push_back({e.as_int(), experience});
    }
    base::ByteBuf rest;
    nbt::Writer w(rest);
    w.root(nbt::kCompound);
    u32 entries = 0;
    for (const nbt::Tag e : doc.root().entries()) {
        if (e.name() == "RecipesUsed") continue;
        w.put_raw(e.name(), e.type, e.bytes());
        ++entries;
    }
    w.end_compound();
    drop_kept(f.keep);
    if (entries) f.keep = keep_tag({rest.data, rest.len});
    world_.mark_dirty(f.x, f.z);
    for (const Owed& o : owed) {
        const float worth = static_cast<float>(o.count) * o.experience;
        i32 reward = floor_of(worth);
        const float fraction = worth - static_cast<float>(reward);  // Mth.frac
        if (fraction != 0.0f && random_float() < fraction) ++reward;
        award_experience(x, y, z, reward);
    }
}

}  // namespace server
