// SPDX-License-Identifier: GPL-3.0-or-later
// Conduits: a block entity that, in water and inside a frame of prismarine, gives the players around it conduit
// power and hunts what is hostile.
//
// From the 26.3 jar: ConduitBlockEntity (serverTick, updateShape, applyEffects, updateAndAttackTarget,
// updateDestroyTarget, selectNewTarget, getUpdateTag), ConduitBlock, EntityReference.
//
// Every fortieth tick of the game it looks around: the three by three by three blocks about it - its own among
// them - must all hold water, and of the three rings a block further out, one about each axis, the blocks of
// #conduit_effect_block are counted. Sixteen make it active: heard to wake, and to hum while it is; players
// within sixteen blocks for every seven of the frame, and in water, are given conduit power for thirteen seconds.
// Forty-two make it hunt: something hostile in water within eight blocks is its target - until that is dead or
// gone further - and takes four points of magic every look, heard to. Whom it hunts is what a client is told of
// it (its update tag: `Target`), and what it saves.
//
// What is NOT here: rain (isInWaterOrRain: only the water is asked - Game::raining_at is not); its particles (the client's own,
// animationTick).
#include "server/game.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace dmg = proto::gen::damage;
namespace fx = proto::gen::effect;

namespace {

constexpr u32 kMinActive = 16, kMinKill = 42;  // MIN_ACTIVE_SIZE, MIN_KILL_SIZE
constexpr i32 kKillRange = 8;                  // KILL_RANGE

// Vec3i.closerThan(pos, distance), of two blocks.
bool closer_than(const Conduit& c, i32 x, i32 y, i32 z, double distance) {
    const double dx = static_cast<double>(c.x - x), dy = static_cast<double>(c.y - y), dz = static_cast<double>(c.z - z);
    return dx * dx + dy * dy + dz * dz < distance * distance;
}

i32 floor_i(double v) {  // Mth.floor
    const i32 i = static_cast<i32>(v);
    return v < static_cast<double>(i) ? i - 1 : i;
}

}  // namespace

u32 Game::new_conduit(BlockPos pos) {
    u32 data;
    if (!conduit_free_.empty()) {
        data = conduit_free_.back();
        conduit_free_.pop_back();
    } else {
        data = static_cast<u32>(conduits_.size());
        conduits_.emplace_back();
    }
    conduits_[data] = {};
    conduits_[data].alive = true;
    conduits_[data].x = pos.x, conduits_[data].y = pos.y, conduits_[data].z = pos.z;
    return data;
}

// ConduitBlockEntity.updateShape: how many blocks its frame has - 0 where the water about it is not whole.
u32 Game::conduit_frame(const Conduit& c) const {
    for (i32 ox = -1; ox <= 1; ++ox)
        for (i32 oy = -1; oy <= 1; ++oy)
            for (i32 oz = -1; oz <= 1; ++oz)
                if (!world::holds_water(state_for_client({c.x + ox, c.y + oy, c.z + oz}))) return 0;  // Level.isWaterAt
    u32 found = 0;
    for (i32 ox = -2; ox <= 2; ++ox) {
        for (i32 oy = -2; oy <= 2; ++oy) {
            for (i32 oz = -2; oz <= 2; ++oz) {
                const i32 ax = std::abs(ox), ay = std::abs(oy), az = std::abs(oz);
                if (ax <= 1 && ay <= 1 && az <= 1) continue;
                if (!((ox == 0 && (ay == 2 || az == 2)) || (oy == 0 && (ax == 2 || az == 2)) ||
                      (oz == 0 && (ax == 2 || ay == 2))))
                    continue;
                const u32 block = world::block_of(state_for_client({c.x + ox, c.y + oy, c.z + oz}));
                for (const u16 b : gen::conduit::kFrame) found += b == block;
            }
        }
    }
    return found;
}

// ConduitBlockEntity.applyEffects: conduit power - thirteen seconds of it, ambient - to the players within
// sixteen blocks for every seven of the frame that are in water. (getEntitiesOfClass(Player): no spectators.)
void Game::conduit_effects(const Conduit& c, u32 frame) {
    const double range = static_cast<double>(frame / 7 * 16);
    const u32 n = static_cast<u32>(players_.size());
    for (u32 pi = 0; pi < n; ++pi) {
        const Player& p = players_[pi];
        if (p.spectator() || !p.in_water) continue;
        if (!closer_than(c, floor_i(ents_.x[pi]), floor_i(ents_.y[pi]), floor_i(ents_.z[pi]), range)) continue;
        // "new MobEffectInstance(MobEffects.CONDUIT_POWER, 260, 0, true, true)"
        add_effect(pi, {260, static_cast<u8>(fx::kConduitPower), 0,
                        static_cast<u8>(entity::Effect::kAmbient | entity::Effect::kVisible | entity::Effect::kShowIcon)});
    }
}

// ConduitBlockEntity.updateAndAttackTarget: whom it hunts now - nobody unless its frame is large enough; the one
// it hunted while that lives within eight blocks; else, where it hunted nobody, one of what is hostile and in
// water in the eight blocks around it (a new one is chosen at the next look, not at the one that lost the last) -
// and what it hunts is hurt. A change of prey is told (Level.sendBlockUpdated: the update tag).
void Game::conduit_hunt(Conduit& c, bool may_hunt) {
    const bool hunted = c.hunting;
    const Uuid old = c.target;
    u32 prey = kNone;
    const u32 n = static_cast<u32>(ents_.size());
    if (!may_hunt) {
        c.hunting = false;
    } else if (!c.hunting) {
        // selectNewTarget: "getEntitiesOfClass(LivingEntity.class, new AABB(pos).inflate(8), e -> e instanceof Enemy &&
        // e.isInWaterOrRain())", and one of them by chance.
        const world::Aabb reach{
            {static_cast<double>(c.x - kKillRange), static_cast<double>(c.y - kKillRange), static_cast<double>(c.z - kKillRange)},
            {static_cast<double>(c.x + 1 + kKillRange), static_cast<double>(c.y + 1 + kKillRange),
             static_cast<double>(c.z + 1 + kKillRange)}};
        u32 found = 0;
        for (u32 row = static_cast<u32>(players_.size()); row < n; ++row) {
            const entity_type::Info& info = entity_type::kInfo[ents_.type[row]];
            if (!info.enemy || !movers_[ents_.slot[row]].body.in_water) continue;
            if (!world::intersects(world::entity_box(ents_.x[row], ents_.y[row], ents_.z[row], info.width, info.height), reach))
                continue;
            if (random_int(++found) == 0) prey = row;  // (one of them, each as likely: Util.getRandom)
        }
        if (prey != kNone) c.hunting = true, c.target = ents_.uuid[prey];
    } else {
        // updateDestroyTarget: "targetEntity != null && targetEntity.isAlive() && pos.closerThan(blockPosition, 8)"
        for (u32 row = static_cast<u32>(players_.size()); row < n && prey == kNone; ++row)
            if (ents_.uuid[row] == c.target) prey = row;
        if (prey == kNone || !living(prey) || dead_or_dying(prey) ||
            !closer_than(c, floor_i(ents_.x[prey]), floor_i(ents_.y[prey]), floor_i(ents_.z[prey]),
                         static_cast<double>(kKillRange)))
            c.hunting = false, prey = kNone;
    }
    if (prey != kNone) {
        play_sound(gen::sound::kBlockConduitAttackTarget, cb::Sound::kSourceBlocks, ents_.x[prey], ents_.y[prey], ents_.z[prey],
                   1.0f, 1.0f);
        hurt(prey, entity::damage_of(dmg::kMagic), 4.0f);
    }
    if (c.hunting != hunted || (c.hunting && !(c.target == old))) {
        show_conduit(static_cast<u32>(&c - conduits_.data()));
        world_.block_changed(c.x, c.y, c.z);
        world_.mark_dirty(c.x, c.z);
    }
}

// ConduitBlockEntity.getUpdateTag (saveCustomOnly): `Target`, of one that hunts. (One that hunts nobody any more
// shows the empty tag a client needs to forget whom it hunted.)
void Game::show_conduit(u32 data) {
    const Conduit& c = conduits_[data];
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    if (c.hunting) {  // UUIDUtil.CODEC: four ints, the most significant first
        const i32 parts[4] = {static_cast<i32>(c.target.hi >> 32), static_cast<i32>(c.target.hi),
                              static_cast<i32>(c.target.lo >> 32), static_cast<i32>(c.target.lo)};
        w.put_int_array("Target", parts);
    }
    w.end_compound();
    world_.set_block_entity_tag(c.x, c.y, c.z, {tag.data, tag.len});
}

// ConduitBlockEntity.serverTick for every conduit, where vanilla ticks block entities: after the entities.
void Game::tick_conduits() {
    const i64 now = static_cast<i64>(time_);
    const bool looks = now % 40 == 0;
    for (Conduit& c : conduits_) {
        if (!c.alive) continue;
        if (!looks && !c.active) continue;
        // Level.shouldTickBlocksAt: block entities tick where chunks do.
        const world::Chunk* chunk = world_.find(c.x >> 4, c.z >> 4);
        if (UNLIKELY(!chunk || !chunk->ticking)) continue;
        const double x = c.x + 0.5, y = c.y + 0.5, z = c.z + 0.5;
        if (looks) {
            const u32 frame = conduit_frame(c);
            const bool active = frame >= kMinActive;
            if (active != c.active)
                play_sound(active ? gen::sound::kBlockConduitActivate : gen::sound::kBlockConduitDeactivate,
                           cb::Sound::kSourceBlocks, x, y, z, 1.0f, 1.0f);
            c.active = active;
            if (active) {
                conduit_effects(c, frame);
                conduit_hunt(c, frame >= kMinKill);
            }
        }
        if (!c.active) continue;
        if (now % 80 == 0) play_sound(gen::sound::kBlockConduitAmbient, cb::Sound::kSourceBlocks, x, y, z, 1.0f, 1.0f);
        if (now > c.next_ambient) {
            c.next_ambient = now + 60 + static_cast<i64>(random_int(40));
            play_sound(gen::sound::kBlockConduitAmbientShort, cb::Sound::kSourceBlocks, x, y, z, 1.0f, 1.0f);
        }
    }
}

}  // namespace server
