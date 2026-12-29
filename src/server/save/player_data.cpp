// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/save/player_data.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "entity/attributes.hpp"
#include "nbt/nbt.hpp"
#include "nbt/upgrade/upgrade.hpp"
#include "proto/identifier.hpp"
#include "proto/wire.hpp"
#include "server/dimensions.hpp"
#include "world/older.hpp"

namespace server {

namespace older = world::older;

namespace {
constexpr double kMaxHorizontal = 3.0E7, kMaxVertical = 2.0E7;  // where handleMovePlayer clamps a player to

// Where an entity can be, moving as one can (Entity.load: no more than ten blocks a tick). False for a NaN.
bool can_fly(const PlayerData::Pearl& pearl) {
    bool can = std::isfinite(pearl.yaw) && std::isfinite(pearl.pitch);
    for (u32 a = 0; a < 3; ++a)
        can = can && std::abs(pearl.pos[a]) <= (a == 1 ? kMaxVertical : kMaxHorizontal) && std::abs(pearl.velocity[a]) <= 10.0;
    return can;
}

// Where a player stood: nowhere farther out than one can be.
bool inside(const proto::BlockPos& at) {
    constexpr i32 kFar = static_cast<i32>(kMaxHorizontal), kDeep = static_cast<i32>(kMaxVertical);
    return at.x >= -kFar - 1 && at.x <= kFar && at.z >= -kFar - 1 && at.z <= kFar && at.y >= -kDeep - 1 && at.y <= kDeep;
}

}  // namespace

// Whatever is written here read_player has to take: a file it refuses is a player who has lost everything. What may be more than
// it takes is left out - a pearl that a blast threw faster than one may be loaded with, a tag that is too long, whoever gave it.
void write_player(base::ByteBuf& out, const PlayerData& d) {
    u8* p = out.reserve(7 + 24 + 8 + 1 + proto::kVarIntMaxBytes);
    p = proto::put_u8(p, record::kPlayerVersion);
    p = proto::put_u8(p, dimension_in_file(d.dimension));
    p = proto::put_be16(p, static_cast<u16>(proto::gen::kWorldVersion));
    p = proto::put_u8(p, static_cast<u8>((d.on_ground ? record::kPlayerOnGround : 0) | (d.flying ? record::kPlayerFlying : 0) |
                                         (d.glides ? record::kPlayerGlides : 0)));
    p = proto::put_u8(p, static_cast<u8>(d.mode < 0 ? 0 : d.mode));
    p = proto::put_u8(p, static_cast<u8>(d.prev_mode + 1));
    p = proto::put_f64(p, d.x);
    p = proto::put_f64(p, d.y);
    p = proto::put_f64(p, d.z);
    p = proto::put_f32(p, d.yaw);
    p = proto::put_f32(p, d.pitch);
    p = proto::put_u8(p, d.selected);
    out.commit(proto::put_varint(p, inv::kSize));
    for (const ItemStack& s : d.items) item::write_kept(out, s);
    p = out.reserve(proto::kVarIntMaxBytes + d.attributes.size() + 4 + 2 + 2 + 8 + 4 + 16);
    p = proto::put_varint(p, static_cast<u32>(d.attributes.size()));
    if (!d.attributes.empty()) p = proto::put_bytes(p, d.attributes.data(), d.attributes.size());
    p = proto::put_f32(p, d.health < 0.0f ? 0.0f : d.health);
    p = proto::put_be16(p, static_cast<u16>(d.air));
    p = proto::put_be16(p, static_cast<u16>(d.fire));
    p = proto::put_f64(p, d.fall_distance);
    p = proto::put_be32(p, static_cast<u32>(d.frozen));
    p = proto::put_be32(p, static_cast<u32>(d.food.level));
    p = proto::put_f32(p, d.food.saturation);
    p = proto::put_f32(p, d.food.exhaustion);
    p = proto::put_be32(p, static_cast<u32>(d.food.timer));
    p = proto::put_f32(p, d.absorption);
    out.commit(proto::put_u8(p, static_cast<u8>(d.effects.size())));
    for (const entity::Active& a : d.effects) {
        const u32 hidden = std::min<u32>(static_cast<u32>(a.hidden.size()), record::kPlayerHiddenEffects);
        p = out.reserve(8 + hidden * 6);
        p = proto::put_u8(proto::put_u8(proto::put_u8(p, a.now.effect), a.now.amplifier), a.now.flags);
        p = proto::put_u8(proto::put_be32(p, static_cast<u32>(a.now.duration)), static_cast<u8>(hidden));
        for (u32 i = 0; i < hidden; ++i)
            p = proto::put_be32(proto::put_u8(proto::put_u8(p, a.hidden[i].amplifier), a.hidden[i].flags),
                                static_cast<u32>(a.hidden[i].duration));
        out.commit(p);
    }
    p = out.reserve(3 + 12 + 8 + 16);
    p = proto::put_u8(p, d.sleep_counter);
    p = proto::put_u8(
        p,
        static_cast<u8>(!d.respawn_set ? 0 : record::kPlayerRespawnSet | (d.respawn_forced ? record::kPlayerRespawnForced : 0)));
    if (d.respawn_set) {
        p = proto::put_u8(p, dimension_in_file(d.respawn_dimension));
        for (const i32 v : d.respawn_pos) p = proto::put_be32(p, static_cast<u32>(v));
        p = proto::put_f32(proto::put_f32(p, d.respawn_yaw), d.respawn_pitch);
    }
    p = proto::put_be32(p, static_cast<u32>(d.xp_level));
    p = proto::put_f32(p, d.xp_progress);
    p = proto::put_be32(p, static_cast<u32>(d.xp_total));
    p = proto::put_be32(p, static_cast<u32>(d.score));
    u32 pearls = std::min<u32>(static_cast<u32>(std::count_if(d.pearls.begin(), d.pearls.end(), can_fly)), record::kPlayerPearls);
    out.commit(proto::put_u8(p, static_cast<u8>(pearls)));
    for (const PlayerData::Pearl& pearl : d.pearls) {
        if (!can_fly(pearl)) continue;
        if (pearls-- == 0) break;
        p = out.reserve(16 + 48 + 8 + 1);
        p = proto::put_uuid(p, pearl.uuid);
        for (const double v : pearl.pos) p = proto::put_f64(p, v);
        for (const double v : pearl.velocity) p = proto::put_f64(p, v);
        p = proto::put_f32(proto::put_f32(p, pearl.yaw), pearl.pitch);
        out.commit(proto::put_u8(p, pearl.flags));
        item::write_kept(out, pearl.item);
    }
    for (const ItemStack& s : d.ender) item::write_kept(out, s);
    p = proto::put_be32(out.reserve(4 + 1 + 4 + 1 + 2 * (16 + 4) + 3 * 4), static_cast<u32>(d.enchant_seed));
    p = proto::put_be32(proto::put_u8(p, d.seen_credits ? 1 : 0), static_cast<u32>(d.portal_cooldown));
    p = proto::put_u8(p, static_cast<u8>((d.hurt_by_player.some ? record::kPlayerHurtByPlayer : 0) |
                                         (d.hurt_by_mob.some ? record::kPlayerHurtByMob : 0)));
    if (d.hurt_by_player.some)
        p = proto::put_be32(proto::put_uuid(p, d.hurt_by_player.id), static_cast<u32>(d.hurt_by_player_time));
    if (d.hurt_by_mob.some) p = proto::put_be32(proto::put_uuid(p, d.hurt_by_mob.id), static_cast<u32>(d.hurt_by_mob_ago));
    for (const i32 v : {d.warnings.since, d.warnings.level, d.warnings.cooldown}) p = proto::put_be32(p, static_cast<u32>(v));
    out.commit(p);
    p = proto::put_varint(out.reserve(proto::kVarIntMaxBytes + d.vehicle.size()), static_cast<u32>(d.vehicle.size()));
    if (!d.vehicle.empty()) p = proto::put_bytes(p, d.vehicle.data(), d.vehicle.size());
    out.commit(p);
    p = proto::put_u8(out.reserve(1 + 3 * 4), d.has_raid_omen_at ? 1 : 0);
    if (d.has_raid_omen_at)
        for (const i32 v : {d.raid_omen_at.x, d.raid_omen_at.y, d.raid_omen_at.z}) p = proto::put_be32(p, static_cast<u32>(v));
    out.commit(p);
    for (const std::vector<u8>& who : d.shoulders) {
        p = proto::put_varint(out.reserve(proto::kVarIntMaxBytes + who.size()), static_cast<u32>(who.size()));
        if (!who.empty()) p = proto::put_bytes(p, who.data(), who.size());
        out.commit(p);
    }
    out.commit(proto::put_be32(out.reserve(4), static_cast<u32>(d.since_rest)));
    for (const std::vector<u8>* kept : {&d.stats, &d.advancements, &d.recipes}) {
        p = proto::put_varint(out.reserve(proto::kVarIntMaxBytes + kept->size()), static_cast<u32>(kept->size()));
        if (!kept->empty()) p = proto::put_bytes(p, kept->data(), kept->size());
        out.commit(p);
    }
    p = proto::put_u8(out.reserve(1 + 3 * 24 + 1), static_cast<u8>((d.left_for_nether.set ? record::kPlayerLeftForNether : 0) |
                                                                   (d.thrown_at.set ? record::kPlayerThrown : 0) |
                                                                   (d.impulse.set ? record::kPlayerImpulse : 0)));
    for (const Deeds::Place* place : {&d.left_for_nether, &d.thrown_at, &d.impulse})
        if (place->set)
            for (const double v : place->at) p = proto::put_f64(p, v);
    out.commit(proto::put_u8(p, d.impulse_grace));
    const auto short_enough = [](const std::string& tag) { return tag.size() <= record::kPlayerTagBytes; };
    u32 tags = std::min(static_cast<u32>(std::count_if(d.tags.begin(), d.tags.end(), short_enough)), record::kPlayerTags);
    out.commit(proto::put_varint(out.reserve(proto::kVarIntMaxBytes), tags));
    for (const std::string& tag : d.tags) {
        if (!short_enough(tag)) continue;
        if (tags-- == 0) break;
        p = proto::put_varint(out.reserve(proto::kVarIntMaxBytes + tag.size()), static_cast<u32>(tag.size()));
        if (!tag.empty()) p = proto::put_bytes(p, reinterpret_cast<const u8*>(tag.data()), tag.size());
        out.commit(p);
    }
    out.commit(proto::put_varint(out.reserve(proto::kVarIntMaxBytes), static_cast<u32>(d.post_effects.size())));
    for (const std::string& e : d.post_effects) out.commit(proto::put_str(out.reserve(proto::str_bound(e)), e));
    const entity::WaypointIcon& icon = d.icon;
    p = out.reserve(1 + proto::str_bound(icon.style) + 4);
    p = proto::put_u8(p, static_cast<u8>((icon.style.empty() ? 0 : record::kPlayerIconStyle) |
                                         (icon.has_color ? record::kPlayerIconColor : 0)));
    if (!icon.style.empty()) p = proto::put_str(p, icon.style);
    if (icon.has_color) p = proto::put_be32(p, static_cast<u32>(icon.color));
    out.commit(p);
    p = proto::put_u8(out.reserve(2 + 3 * 4), d.died ? 1 : 0);
    if (d.died) {
        p = proto::put_u8(p, dimension_in_file(d.death_dimension));
        for (const i32 v : {d.death_at.x, d.death_at.y, d.death_at.z}) p = proto::put_be32(p, static_cast<u32>(v));
    }
    out.commit(p);
}

bool read_player(std::span<const u8> bytes, PlayerData& out) {
    proto::Reader r(bytes);
    const u8 version = r.u8v();
    if (version < 1 || version > record::kPlayerVersion) return false;
    // (Before there was more than one: the overworld. One that the world knows nothing of is none, as one that is gone: it comes
    // to the world's spawn - Game::begin_at_spawn.)
    out.dimension = version >= 12 ? static_cast<u8>(dimension_from_file(r.u8v())) : 0;
    const older::Numbers* old = nullptr;
    if (!(version >= 23 ? older::numbers_of(r.be16(), old) : older::numbers_unsaid(old))) return false;
    const u8 flags = r.u8v();
    if (flags & ~(record::kPlayerOnGround | record::kPlayerFlying | (version >= 14 ? record::kPlayerGlides : 0))) return false;
    out.on_ground = flags & record::kPlayerOnGround;
    out.flying = flags & record::kPlayerFlying;
    out.glides = flags & record::kPlayerGlides;
    out.mode = out.prev_mode = -1;
    if (version >= 2) {
        const u8 mode = r.u8v(), prev = r.u8v();
        if (mode > 3 || prev > 4) return false;
        out.mode = static_cast<i8>(mode);
        out.prev_mode = static_cast<i8>(prev) - 1;
    }
    out.x = r.f64();
    out.y = r.f64();
    out.z = r.f64();
    out.yaw = r.f32();
    out.pitch = r.f32();
    out.selected = r.u8v();
    const u32 n = r.varint();
    if (!r.ok || n > inv::kSize || out.selected >= inv::kHotbarSize) return false;
    // (The comparisons are false for a NaN.)
    if (!(std::abs(out.x) <= kMaxHorizontal && std::abs(out.z) <= kMaxHorizontal && std::abs(out.y) <= kMaxVertical))
        return false;
    if (!std::isfinite(out.yaw) || !(out.pitch >= -90.0f && out.pitch <= 90.0f)) return false;
    for (u32 i = 0; i < n; ++i) {
        const item::Verdict v = item::read_kept(r, out.items[i], old);
        if (v == item::Verdict::kMalformed) return false;
        if (v == item::Verdict::kUnsupported) out.items[i] = {};
    }
    for (u32 i = n; i < inv::kSize; ++i) out.items[i] = {};
    out.attributes.clear();
    if (version >= 3) {
        std::span<const u8> attributes = r.byte_array(record::kPlayerAttributeBytes);
        base::ByteBuf now;
        if (UNLIKELY(r.ok && old) && entity::Attributes::now(attributes, *old, now)) attributes = {now.data, now.len};
        if (!r.ok || (!attributes.empty() && !entity::Attributes::readable(attributes))) return false;
        out.attributes.assign(attributes.begin(), attributes.end());
    }
    out.health = -1.0f, out.air = 300, out.fire = 0, out.fall_distance = 0, out.frozen = 0;
    if (version >= 4) {
        out.health = r.f32();
        out.air = static_cast<i16>(r.be16());
        out.fire = static_cast<i16>(r.be16());
        out.fall_distance = r.f64();
        out.frozen = static_cast<i32>(r.be32());
        // (The comparisons are false for a NaN.)
        if (!(out.health >= 0.0f && out.health <= 1024.0f) || !(out.fall_distance >= 0.0 && out.fall_distance <= 1.0e9) ||
            out.frozen < 0)
            return false;
    }
    out.food = {};
    if (version >= 5) {
        out.food.level = static_cast<i32>(r.be32());
        out.food.saturation = r.f32();
        out.food.exhaustion = r.f32();
        out.food.timer = static_cast<i32>(r.be32());
        // What FoodData can come to hold by itself, and no more. (The comparisons are false for a NaN.)
        if (out.food.level < 0 || out.food.level > 20 || !(out.food.saturation >= 0.0f && out.food.saturation <= 20.0f) ||
            !(out.food.exhaustion >= 0.0f && out.food.exhaustion <= 40.0f) || out.food.timer < 0 || out.food.timer > 80)
            return false;
    }
    out.absorption = 0.0f;
    out.effects.clear();
    if (version >= 6) {
        out.absorption = r.f32();
        const u32 k = r.u8v();
        if (!r.ok || k > (old ? old->count(older::Kind::kEffect) : u32{entity::fx::kCount}) ||
            !(out.absorption >= 0.0f && out.absorption <= 2048.0f))
            return false;
        u64 seen = 0;
        const auto shown = [](u8 how) {
            return (how & ~(entity::Effect::kAmbient | entity::Effect::kVisible | entity::Effect::kShowIcon)) == 0;
        };
        for (u32 i = 0; i < k; ++i) {
            entity::Active a;
            const u32 number = r.u8v(), effect = older::now(old, older::Kind::kEffect, number);
            const bool gone = effect == older::kGone && old->had(older::Kind::kEffect, number);  // (it is over, then)
            a.now.effect = static_cast<u8>(gone ? 0 : std::min(effect, 0xffu));
            a.now.amplifier = r.u8v();
            a.now.flags = r.u8v();
            a.now.duration = static_cast<i32>(r.be32());
            const u32 hidden = r.u8v();
            // An effect there is, once, shown as an effect can be - for whatever time, as MobEffectInstance's codec has it: one
            // of less than none (a potion's custom one, a spectral arrow's) is there until its bearer's next tick, and a file
            // written in between is a file.
            if (!r.ok || a.now.effect >= entity::fx::kCount || (!gone && ((seen >> a.now.effect) & 1)) || !shown(a.now.flags) ||
                hidden > record::kPlayerHiddenEffects)
                return false;
            if (!gone) seen |= 1ull << a.now.effect;
            for (u32 h = 0; h < hidden; ++h) {
                entity::Effect& below = a.hidden.emplace_back();
                below.effect = a.now.effect;
                below.amplifier = r.u8v();
                below.flags = r.u8v();
                below.duration = static_cast<i32>(r.be32());
                if (!r.ok || !shown(below.flags)) return false;
            }
            if (LIKELY(!gone)) out.effects.push_back(std::move(a));
        }
    }
    out.sleep_counter = 0;
    out.respawn_set = out.respawn_forced = false;
    if (version >= 7) {
        out.sleep_counter = r.u8v();
        const u8 respawn = r.u8v();
        if (!r.ok || out.sleep_counter > 110 || respawn == record::kPlayerRespawnForced || respawn > 3) return false;
        if (respawn) {
            out.respawn_set = true;
            out.respawn_forced = respawn & record::kPlayerRespawnForced;
            out.respawn_dimension = version >= 12 ? static_cast<u8>(dimension_from_file(r.u8v())) : 0;
            for (i32& v : out.respawn_pos) v = static_cast<i32>(r.be32());
            out.respawn_yaw = r.f32();
            out.respawn_pitch = r.f32();
            // RespawnData's codec: a yaw within half a turn, a pitch within a quarter. (False for a NaN.)
            if (!(out.respawn_yaw >= -180.0f && out.respawn_yaw <= 180.0f) ||
                !(out.respawn_pitch >= -90.0f && out.respawn_pitch <= 90.0f))
                return false;
            if (UNLIKELY(out.respawn_dimension == kNoDimension)) out.respawn_set = out.respawn_forced = false;  // (nowhere)
        }
    }
    out.xp_level = out.xp_total = out.score = 0;
    out.xp_progress = 0.0f;
    if (version >= 8) {
        out.xp_level = static_cast<i32>(r.be32());
        out.xp_progress = r.f32();
        out.xp_total = static_cast<i32>(r.be32());
        out.score = static_cast<i32>(r.be32());
        // What Player's arithmetic can come to hold, and no more: a level and a total that are no less than
        // nothing, a part of a level. (The comparison is false for a NaN.)
        if (out.xp_level < 0 || out.xp_total < 0 || !(out.xp_progress >= 0.0f && out.xp_progress <= 1.0f)) return false;
    }
    out.pearls.clear();
    if (version >= 9) {
        const u32 pearls = r.u8v();
        if (!r.ok || pearls > record::kPlayerPearls) return false;
        for (u32 i = 0; i < pearls; ++i) {
            PlayerData::Pearl pearl;
            pearl.uuid = r.uuid();
            for (double& v : pearl.pos) v = r.f64();
            for (double& v : pearl.velocity) v = r.f64();
            pearl.yaw = r.f32(), pearl.pitch = r.f32();
            pearl.flags = r.u8v();
            const item::Verdict v = item::read_kept(r, pearl.item, old);
            if (!r.ok || v == item::Verdict::kMalformed) return false;
            if ((pearl.flags & ~(record::kPearlLeftOwner | record::kPearlHasBeenShot | record::kPearlNoGravity)) ||
                !can_fly(pearl))
                return false;
            // Entity.load: "setRot(getYRot(), getXRot())" - what whole turns leave. (Not of the player, which PrepareSpawnTask
            // turns as its file has it: "player.snapTo(spawnPosition, spawnAngle.x, spawnAngle.y)".)
            pearl.yaw = std::fmod(pearl.yaw, 360.0f);
            if (v == item::Verdict::kOk && !pearl.item.empty())
                out.pearls.push_back(std::move(pearl));  // (one that is nothing: left out)
        }
    }
    for (ItemStack& s : out.ender) s = {};
    if (version >= 10) {
        for (ItemStack& s : out.ender) {
            const item::Verdict v = item::read_kept(r, s, old);
            if (!r.ok || v == item::Verdict::kMalformed) return false;
            if (v == item::Verdict::kUnsupported) s = {};
        }
    }
    out.enchant_seed = version >= 11 ? static_cast<i32>(r.be32()) : 0;
    out.seen_credits = false, out.portal_cooldown = 0;
    if (version >= 13) {
        const u8 seen = r.u8v();
        out.portal_cooldown = static_cast<i32>(r.be32());
        if (!r.ok || seen > 1 || out.portal_cooldown < 0) return false;
        out.seen_credits = seen != 0;
    }
    out.hurt_by_player = out.hurt_by_mob = {};
    out.hurt_by_player_time = out.hurt_by_mob_ago = 0;
    if (version >= 14) {
        const u8 hurt = r.u8v();
        if (hurt & ~(record::kPlayerHurtByPlayer | record::kPlayerHurtByMob)) return false;
        if (hurt & record::kPlayerHurtByPlayer) {
            out.hurt_by_player = {r.uuid(), 0, true};
            out.hurt_by_player_time = static_cast<i32>(r.be32());
        }
        if (hurt & record::kPlayerHurtByMob) {
            out.hurt_by_mob = {r.uuid(), 0, true};
            out.hurt_by_mob_ago = static_cast<i32>(r.be32());
        }
        if (!r.ok || out.hurt_by_player_time < 0) return false;
    }
    out.warnings = {};
    if (version >= 15) {  // WardenSpawnTracker.CODEC: three NON_NEGATIVE_INTs
        for (i32* v : {&out.warnings.since, &out.warnings.level, &out.warnings.cooldown}) *v = static_cast<i32>(r.be32());
        if (!r.ok || (out.warnings.since | out.warnings.level | out.warnings.cooldown) < 0) return false;
    }
    out.vehicle.clear();
    if (version >= 16) {
        const std::span<const u8> vehicle = r.bytes(r.varint());
        if (!r.ok) return false;
        out.vehicle.assign(vehicle.begin(), vehicle.end());
    }
    out.has_raid_omen_at = false, out.raid_omen_at = {};
    if (version >= 17) {
        const u8 has = r.u8v();
        if (has > 1) return false;
        out.has_raid_omen_at = has != 0;
        if (has)
            for (i32* v : {&out.raid_omen_at.x, &out.raid_omen_at.y, &out.raid_omen_at.z}) *v = static_cast<i32>(r.be32());
        if (!inside(out.raid_omen_at)) return false;
    }
    for (std::vector<u8>& who : out.shoulders) who.clear();
    if (version >= 17) {
        for (std::vector<u8>& who : out.shoulders) {
            const std::span<const u8> tag = r.bytes(r.varint());
            if (!r.ok) return false;
            if (tag.empty()) continue;
            nbt::Doc doc;  // (a compound, and no byte behind it)
            if (doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone || doc.root().type != nbt::kCompound ||
                doc.size() != tag.size())
                return false;
            base::ByteBuf now;
            const bool other = old && nbt::upgrade::in_bytes(nbt::upgrade::What::kEntity, {}, tag, old->version(), now);
            const std::span<const u8> it = other ? std::span<const u8>{now.data, now.len} : tag;
            who.assign(it.begin(), it.end());
        }
    }
    out.since_rest = 0;
    if (version >= 17) {
        out.since_rest = static_cast<i32>(r.be32());
        if (!r.ok || out.since_rest < 0) return false;
    }
    for (std::vector<u8>* kept : {&out.stats, &out.advancements, &out.recipes}) {
        kept->clear();
        if (version < 18) continue;
        const std::span<const u8> bytes_of = r.bytes(r.varint());  // (what they say is their own classes' to read)
        if (!r.ok) return false;
        kept->assign(bytes_of.begin(), bytes_of.end());
    }
    out.left_for_nether = out.thrown_at = out.impulse = {};
    out.impulse_grace = 0;
    if (version >= 18) {
        const u8 places = r.u8v();
        if (places & ~(record::kPlayerLeftForNether | record::kPlayerThrown | record::kPlayerImpulse)) return false;
        const std::pair<u8, Deeds::Place*> all[] = {{record::kPlayerLeftForNether, &out.left_for_nether},
                                                    {record::kPlayerThrown, &out.thrown_at},
                                                    {record::kPlayerImpulse, &out.impulse}};
        for (const auto& [bit, place] : all) {
            if (!(places & bit)) continue;
            const double x = r.f64(), y = r.f64(), z = r.f64();
            // Where a player stood. (The comparisons are false for a NaN.)
            if (!r.ok || !(std::abs(x) <= kMaxHorizontal && std::abs(z) <= kMaxHorizontal && std::abs(y) <= kMaxVertical))
                return false;
            place->put(x, y, z);
        }
        out.impulse_grace = r.u8v();
    }
    out.tags.clear();
    if (version >= 19) {
        const u32 tags = r.varint();
        if (!r.ok || tags > record::kPlayerTags) return false;
        for (u32 i = 0; i < tags; ++i) {
            const std::span<const u8> tag = r.byte_array(record::kPlayerTagBytes);
            if (!r.ok) return false;
            out.tags.emplace_back(reinterpret_cast<const char*>(tag.data()), tag.size());
        }
    }
    out.post_effects.clear();
    if (version >= 20) {  // Codec.list(Identifier.CODEC)
        const u32 shaders = r.varint();
        if (!r.ok || shaders > r.remaining()) return false;  // (one is a byte at the least)
        for (u32 i = 0; i < shaders; ++i) {
            const std::string_view effect = r.str(~0u);
            if (proto::Identifier id; !r.ok || !proto::parse_identifier(effect, id)) return false;
            out.post_effects.emplace_back(effect);
        }
    }
    out.icon = {};
    if (version >= 21) {
        const u8 has = r.u8v();
        if (has & ~(record::kPlayerIconStyle | record::kPlayerIconColor)) return false;
        if (has & record::kPlayerIconStyle) {
            const std::span<const u8> style = r.bytes(r.varint());
            const std::string_view name(reinterpret_cast<const char*>(style.data()), style.size());
            proto::Identifier id;
            if (!r.ok || style.size() > entity::WaypointIcon::kMostStyle || !proto::parse_identifier(name, id)) return false;
            out.icon.set_style(name);
        }
        out.icon.has_color = (has & record::kPlayerIconColor) != 0;
        if (out.icon.has_color) out.icon.color = static_cast<i32>(r.be32());
    }
    out.died = false, out.death_dimension = 0, out.death_at = {};
    if (version >= 22) {
        const u8 has = r.u8v();
        if (has > 1) return false;
        if (has) {
            const u32 in = dimension_from_file(r.u8v());
            for (i32* v : {&out.death_at.x, &out.death_at.y, &out.death_at.z}) *v = static_cast<i32>(r.be32());
            if (!inside(out.death_at)) return false;
            out.died = in != kNoDimension;
            out.death_dimension = out.died ? static_cast<u8>(in) : u8{0};
        }
    }
    return r.done();
}

u32 player_dimension(std::span<const u8> bytes) {
    if (bytes.size() < 2 || bytes[0] < 12 || bytes[0] > record::kPlayerVersion) return kOverworldDimension;
    return dimension_from_file(bytes[1]);
}

bool player_is_newer(std::span<const u8> bytes) {
    constexpr u8 kSaysDataVersion = 23;  // ...and of no version before
    if (bytes.empty() || bytes[0] < kSaysDataVersion) return false;
    if (bytes[0] > record::kPlayerVersion) return true;
    return bytes.size() >= 4 && (u32{bytes[2]} << 8 | bytes[3]) > u32{proto::gen::kWorldVersion};
}

}  // namespace server
