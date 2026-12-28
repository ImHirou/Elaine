// SPDX-License-Identifier: GPL-3.0-or-later
// The world border, as a game has it: its tick, who is told of it, what it does to a player that is outside, whom its coming
// wakes, where the world's spawn is while it leaves that out - and /worldborder.
//
// Ports of vanilla (26.3), read from the jar:
//   ServerLevel (tick: "getWorldBorder().tick()", mayInteract), PlayerList.addWorldborderListener (who is told of what: the
//   players of that level), PlayerList.sendLevelInfo, LivingEntity.baseTick (outside_border), MinecraftServer
//   (updateEffectiveRespawnData), Level.getWorldBorderAdjustedRespawnData, WorldBorderCommand.
//
// The border is a dimension's own, and so this game's alone (docs/conventions/world-border.md, which has the list of who asks
// it). One thing of it reaches the others: a world's spawn that it leaves out is, for as long as that lasts, on top of the
// middle of the border - which every dimension tells its players, and the one it is in alone can know (Setting::kSpawnMoved).
#include "server/world_border.hpp"

#include <algorithm>
#include <cmath>

#include "base/java_number.hpp"

namespace server {

using namespace proto;
using cmd::Invocation;
using text::Text;

// ---------------------------------------------------------------------------- its tick

// WorldBorder.tick, in a game that runs. Its clients have been told where it goes and how fast, and move it by themselves.
void Game::tick_border() {
    if (LIKELY(!world_.border().moves())) return;
    const world::Border was = world_.border();
    world_.border().tick();
    border_moved(was);
}

// The border is not where it `was`: whoever is at rest beside either line has its own tick again. Nothing it reads has changed
// but that, and no block says so - an item that is in the wall by now sinks (ItemEntity.tick: noPhysics), what leaned against it
// goes on. As far off as a tick at rest asks the border at all (Border::close_to), and what it falls in a tick.
void Game::border_moved(const world::Border& was) {
    if (LIKELY(asleep_ == 0)) return;
    const world::Border& now = world_.border();
    for (u32 row = static_cast<u32>(players_.size()); row < ents_.size(); ++row) {
        const u32 slot = ents_.slot[row];
        if (slot >= movers_.size() || !movers_[slot].asleep) continue;
        const double wide = static_cast<double>(size_of(row).width), reach = 2.0 * std::max(wide, 1.0) + wide + 1.0;
        const double x = ents_.x[row], z = ents_.z[row];
        if (std::fabs(now.distance(x, z)) < reach || std::fabs(was.distance(x, z)) < reach) wake(slot);
    }
}

// ---------------------------------------------------------------------------- who is outside

// LivingEntity.baseTick, of a player whose box is not within the border: nought for as far out as the buffer reaches, and from
// there on "Math.max(1, Mth.floor(-dist * damagePerBlock))".
float Game::border_hurts(u32 pi) const {
    const world::Border& border = world_.border();
    if (LIKELY(box_in_border(box_of(pi)))) return 0.0f;
    const double dist = border.distance(ents_.x[pi], ents_.z[pi]) + border.safe_zone;
    if (!(dist < 0) || !(border.damage_per_block > 0)) return 0.0f;
    return static_cast<float>(std::max(1, floor_int(-dist * border.damage_per_block)));
}

// skipAttackInteraction, of what cannot be hit where a player may not interact: an armor stand ("level().mayInteract(player,
// blockPosition())"), and what hangs - which asks for the block it hangs in, and is a lead's knot too.
bool Game::out_of_hand(u32 row) const {
    if (LIKELY(may_interact(block_of_target(row, kNone)))) return false;
    const u32 type = ents_.type[row];
    return type == gen::entity_type::kArmorStand || type == gen::entity_type::kLeashKnot || hangs(row);
}

// Entity.blockPosition() - or that of a dragon's part.
BlockPos Game::block_of_target(u32 row, u32 part) const {
    if (UNLIKELY(part != kNone)) {
        const double* const at = dragon_of(row).body.part[part];
        return {floor_int(at[0]), floor_int(at[1]), floor_int(at[2])};
    }
    return {floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])};
}

// ---------------------------------------------------------------------------- who is told

// PlayerList.sendLevelInfo begins with it.
void Game::send_border(u32 pi) {
    const world::Border& b = world_.border();
    send(pi, cb::InitializeBorder{b.center_x, b.center_z, b.size(), b.lerp_target(), b.lerp_time(),
                                  static_cast<u32>(world::Border::kAbsoluteMaxSize), static_cast<u32>(b.warning_blocks),
                                  static_cast<u32>(b.warning_time)});
}

// ---------------------------------------------------------------------------- the world's spawn

BlockPos Game::spawn_now() const {
    if (LIKELY(spawn_moved_.moved == 0)) return world_begins();
    return {spawn_moved_.pos[0], spawn_moved_.pos[1], spawn_moved_.pos[2]};
}

// MinecraftServer.updateEffectiveRespawnData, once a tick ahead of the levels and as the spawn is set; Level.
// getWorldBorderAdjustedRespawnData: a spawn outside of the border is, until it is within it again, over the ground in the
// middle of that ("getHeightmapPos(MOTION_BLOCKING, BlockPos.containing(getCenterX(), 0.0, getCenterZ()))" - of a chunk that is
// not in the world the lowest there is: Level.getHeight). By the game of the dimension it is in; the others are told.
void Game::tend_world_spawn() {
    if (world_spawn_.dimension != dimension_) return;
    SpawnMoved now;
    now.dimension = static_cast<u8>(dimension_);
    if (UNLIKELY(!in_border(world_begins()))) {
        const i32 x = floor_int(world_.border().center_x), z = floor_int(world_.border().center_z);
        const world::Chunk* c = world_.find(x >> 4, z >> 4);
        const u32 top = c ? c->motion_blocking_at(static_cast<u32>(x & 15) + static_cast<u32>(z & 15) * 16) : 0;
        now.moved = 1;
        now.pos[0] = x, now.pos[1] = world_.min_y() + static_cast<i32>(top), now.pos[2] = z;
    }
    if (LIKELY(now.moved == spawn_moved_.moved && std::equal(now.pos, now.pos + 3, spawn_moved_.pos))) return;
    const bool elsewhere =
        now.moved && !(spawn_moved_.moved && now.pos[0] == spawn_moved_.pos[0] && now.pos[2] == spawn_moved_.pos[2]);
    spawn_moved_ = now;
    if (elsewhere) world_.load(now.pos[0] >> 4, now.pos[2] >> 4), read_brought();  // (its ground is known with the next tick)
    tell_hub(Setting::kSpawnMoved, {reinterpret_cast<const u8*>(&now), sizeof now});
}

// ---------------------------------------------------------------------------- /worldborder

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }
// formatTicksToSeconds: "String.format(Locale.ROOT, "%.2f", ticks / 20.0)"
std::string seconds(i64 ticks) { return base::java_format_fixed(static_cast<double>(ticks) / 20.0, 2); }

}  // namespace

// setSize(source, distance, ticks): there at once, or in so many ticks.
i32 Game::Borders::set_size(Invocation& in, double distance, i64 ticks) {
    Game& g = in.game;
    world::Border& border = g.world_.border();
    const double current = border.size();
    if (current == distance) return in.fail(tr("commands.worldborder.set.failed.nochange"));
    if (distance < 1.0) return in.fail(tr("commands.worldborder.set.failed.small"));
    if (distance > world::Border::kMaxSize)
        return in.fail(tr("commands.worldborder.set.failed.big").arg(world::Border::kMaxSize));
    const std::string size = base::java_format_fixed(distance, 1);
    const world::Border was = border;
    if (ticks > 0) {
        border.lerp_size(current, distance, ticks);
        g.broadcast(cb::SetBorderLerpSize{border.size(), border.lerp_target(), border.lerp_time()});
        in.success(tr(distance > current ? "commands.worldborder.set.grow" : "commands.worldborder.set.shrink")
                       .arg(size)
                       .arg(seconds(ticks)));
    } else {
        border.set_size(distance);
        g.broadcast(cb::SetBorderSize{border.lerp_target()});
        in.success(tr("commands.worldborder.set.immediate").arg(size));
    }
    g.border_moved(was);
    return java_int(distance - current);
}

i32 Game::Borders::set(Invocation& in) { return set_size(in, in.number("distance"), in.integer("time", 0)); }

// "getSize() + distance", and of one that moves "getLerpTime() + time" - where a time is given: without one it is there at once.
i32 Game::Borders::add(Invocation& in) {
    const world::Border& border = in.game.world_.border();
    const i64 ticks = in.has("time") ? java_add(border.lerp_time(), i64{in.integer("time")}) : 0;
    return set_size(in, border.size() + in.number("distance"), ticks);
}

i32 Game::Borders::center(Invocation& in) {
    Game& g = in.game;
    world::Border& border = g.world_.border();
    // Vec2Argument.getVec2: "new Vec2((float) vec3.x, (float) vec3.z)", of WorldCoordinates.getPosition
    const cmd::Coordinates& at = in.value("pos")->coords;
    const float x = static_cast<float>(at.c[0].relative ? at.c[0].value + in.source.x : at.c[0].value);
    const float z = static_cast<float>(at.c[2].relative ? at.c[2].value + in.source.z : at.c[2].value);
    if (border.center_x == static_cast<double>(x) && border.center_z == static_cast<double>(z))
        return in.fail(tr("commands.worldborder.center.failed"));
    if (!(static_cast<double>(std::fabs(x)) <= world::Border::kMaxCenter &&
          static_cast<double>(std::fabs(z)) <= world::Border::kMaxCenter))
        return in.fail(tr("commands.worldborder.set.failed.far").arg(world::Border::kMaxCenter));
    const world::Border was = border;
    border.set_center(static_cast<double>(x), static_cast<double>(z));
    g.broadcast(cb::SetBorderCenter{border.center_x, border.center_z});
    in.success(tr("commands.worldborder.center.success")
                   .arg(base::java_format_fixed(static_cast<double>(x), 2))
                   .arg(base::java_format_fixed(static_cast<double>(z), 2)));
    g.border_moved(was);
    return 0;
}

// (What it costs to be outside no client is told.)
i32 Game::Borders::damage_amount(Invocation& in) {
    world::Border& border = in.game.world_.border();
    const float amount = static_cast<float>(in.number("damagePerBlock"));
    if (border.damage_per_block == static_cast<double>(amount)) return in.fail(tr("commands.worldborder.damage.amount.failed"));
    border.damage_per_block = static_cast<double>(amount);
    in.success(tr("commands.worldborder.damage.amount.success").arg(base::java_format_fixed(static_cast<double>(amount), 2)));
    return java_int(static_cast<double>(amount));
}
i32 Game::Borders::damage_buffer(Invocation& in) {
    world::Border& border = in.game.world_.border();
    const float distance = static_cast<float>(in.number("distance"));
    if (border.safe_zone == static_cast<double>(distance)) return in.fail(tr("commands.worldborder.damage.buffer.failed"));
    border.safe_zone = static_cast<double>(distance);
    in.success(tr("commands.worldborder.damage.buffer.success").arg(base::java_format_fixed(static_cast<double>(distance), 2)));
    return java_int(static_cast<double>(distance));
}

i32 Game::Borders::get(Invocation& in) {
    const double size = in.game.world_.border().size();
    in.success(tr("commands.worldborder.get").arg(base::java_format_fixed(size, 0)), false);
    return floor_int(size + 0.5);
}

i32 Game::Borders::warning_distance(Invocation& in) {
    world::Border& border = in.game.world_.border();
    const i32 distance = in.integer("distance");
    if (border.warning_blocks == distance) return in.fail(tr("commands.worldborder.warning.distance.failed"));
    border.warning_blocks = distance;
    in.game.broadcast(cb::SetBorderWarningDistance{static_cast<u32>(distance)});
    in.success(tr("commands.worldborder.warning.distance.success").arg(distance));
    return distance;
}
i32 Game::Borders::warning_time(Invocation& in) {
    world::Border& border = in.game.world_.border();
    const i32 ticks = in.integer("time");
    if (border.warning_time == ticks) return in.fail(tr("commands.worldborder.warning.time.failed"));
    border.warning_time = ticks;
    in.game.broadcast(cb::SetBorderWarningDelay{static_cast<u32>(ticks)});
    in.success(tr("commands.worldborder.warning.time.success").arg(seconds(ticks)));
    return ticks;
}

}  // namespace server
