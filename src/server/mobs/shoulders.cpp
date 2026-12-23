// SPDX-License-Identifier: GPL-3.0-or-later
// Who sits on a player's shoulders (docs/conventions/taming.md, "On a shoulder"), each function by the method it follows (26.3):
//   ShoulderRidingEntity.setEntityOnShoulder, ServerPlayer (setEntityOnShoulder, removeEntitiesOnShoulder,
//   respawnEntityOnShoulder, handleShoulderEntities, playShoulderEntityAmbientSound, setShoulderEntityLeft,
//   setShoulderEntityRight), Player.extractParrotVariant
//
// A parrot that sits there is in no level and has no tick: it is its tag, which the player keeps and is saved with, and the coat
// that tag says, which everybody who sees the player is shown (DATA_SHOULDER_PARROT_LEFT, DATA_SHOULDER_PARROT_RIGHT). It is an
// entity again, of the UUID it had, when anything takes it off: a hit - also one that hurts nobody, in peace -, a fall of more
// than half a block, water, powder snow, flying, a bed, riptide, being a spectator, a death. Not before a second is over since
// the last sat down: whatever would take it off before then does not.
#include "server/game.hpp"

#include "base/log.hpp"
#include "nbt/nbt.hpp"
#include "server/save/tag_values.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;

namespace {

// "tag.read("id", EntityType.CODEC)": world::kNoId, where it names none.
u32 type_in(nbt::Tag tag) {
    const nbt::Tag id = tag.get("id");
    return id.type == nbt::kString ? world::find_entity_type(nbt::to_utf8(id.str())) : world::kNoId;
}

}  // namespace

// setShoulderEntityLeft(tag): "shoulderEntityLeft = tag; setShoulderParrotLeft(extractParrotVariant(tag))" - which is the coat of
// a parrot whose tag names one, and nothing else.
void Game::put_on_shoulder(u32 pi, u32 side, std::vector<u8> tag) {
    Player& p = players_[pi];
    Player::Shoulder& s = p.shoulders[side];
    s.tag = std::move(tag);
    s.voice = false;
    u8 shown = 0;
    if (nbt::Doc doc; !s.tag.empty() && doc.parse(s.tag, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone) {
        const nbt::Tag root = doc.root();
        if (type_in(root) == entity_type::kParrot) {
            s.voice = !bool_or(root, "Silent", false);
            // LEGACY_CODEC: "Codec.INT.xmap(Variant::byId, Variant::getId)", whose byId clamps.
            if (const nbt::Tag variant = root.get("Variant"); variant.numeric())
                shown = static_cast<u8>(std::clamp(variant.as_int(), 0, 4) + 1);
        }
    }
    p.shouldered = !p.shoulders[0].tag.empty() || !p.shoulders[1].tag.empty();
    ents_.set_shoulder_parrot(pi, side, shown);
}

// ShoulderRidingEntity.setEntityOnShoulder(player), and ServerPlayer's: "if (isPassenger() || !onGround() || isInWater() ||
// isInPowderSnow) return false" - then the left one, if that is free, else the right. (The mob is the caller's to take out of the
// level: "discard()".)
bool Game::sit_on_shoulder(u32 pi, u32 row) {
    Player& p = players_[pi];
    const phys::Body& body = movers_[ents_.slot[pi]].body;
    if (is_passenger(pi) || !(ents_.flags[pi] & entity::flag::kOnGround) || body.in_water || body.in_powder_snow) return false;
    const u32 side = p.shoulders[0].tag.empty() ? 0 : 1;
    if (!p.shoulders[side].tag.empty()) return false;
    // "saveWithoutId(output); output.putString("id", getEncodeId())"
    base::ByteBuf out;
    nbt::Writer w(out);
    w.root(nbt::kCompound);
    write_saved(row, w, 0);
    w.put_string("id", entity_type::kNames[ents_.type[row]]);
    w.end_compound();
    put_on_shoulder(pi, side, {out.data, out.data + out.len});
    p.shouldered_at = static_cast<i64>(time_);
    return true;
}

// removeEntitiesOnShoulder: "if (timeEntitySatOnShoulder + 20L < level().getGameTime())" - both of them, the left one first.
// `at`: where the player is ("getX(), getY() + 0.7f, getZ()"), if that is not where its client has it.
void Game::empty_shoulders(u32 pi, const double* at) {
    if (LIKELY(!players_[pi].shouldered) || players_[pi].shouldered_at + 20 >= static_cast<i64>(time_)) return;
    for (u32 side = 0; side < 2; ++side) {
        if (players_[pi].shoulders[side].tag.empty()) continue;
        // (Where the level can hold no more they stay where they are. Vanilla knows no such end.)
        if (UNLIKELY(ents_.full())) return;
        const std::vector<u8> tag = std::move(players_[pi].shoulders[side].tag);
        put_on_shoulder(pi, side, {});
        const double here[3] = {ents_.x[pi], ents_.y[pi], ents_.z[pi]};
        respawn_from_shoulder(pi, tag, at ? at : here);
    }
}

// respawnEntityOnShoulder: "EntityType.create(tag, level, LOAD).ifPresent(entity -> { if (entity instanceof TamableAnimal tamed)
// tamed.setOwner(this); entity.setPos(getX(), getY() + 0.7f, getZ()); level.addWithUUID(entity); })". (One whose UUID is in the
// level already is not added, and is nobody from then on: addEntityUuid says so in the log.)
void Game::respawn_from_shoulder(u32 pi, std::span<const u8> bytes, const double at[3]) {
    nbt::Doc doc;
    if (doc.parse(bytes, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return;
    const nbt::Tag tag = doc.root();
    const u32 type = type_in(tag);
    if (type == world::kNoId || !world::summonable(type) || !can_spawn(type)) return;
    std::string why;
    const u32 slot = summon(type, at[0], at[1] + 0.699999988079071, at[2], tag, why, 0.0f, true);
    if (slot == kNone) {
        LOG_WARN("whoever sat on %s's shoulder is not made again: %s", players_[pi].name.c_str(),
                 why.empty() ? "its UUID is in the level already" : why.c_str());
        return;
    }
    const u32 row = ents_.by_slot(slot);
    if (entity::is_tamable(type)) ents_.set_owner(row, refer_to(pi));
}

// handleShoulderEntities, the end of Player.aiStep: what they are heard to say - a draw in two hundred each - and what takes them
// off - from where the player's own travel on the server has just taken it: it is put back where its client is behind this
// (ServerGamePacketListenerImpl.tickPlayer: "doTick(); absSnapTo(firstGoodX, firstGoodY, firstGoodZ, ..)").
void Game::tick_shoulders(u32 pi) {
    for (u32 side = 0; side < 2; ++side) {
        const Player::Shoulder& s = players_[pi].shoulders[side];
        // playShoulderEntityAmbientSound: "if (!tag.isEmpty() && !tag.getBooleanOr("Silent", false)) if (random.nextInt(200) ==
        // 0)", and of a parrot: "if (!Parrot.imitateNearbyMobs(level(), this)) level().playSound(null, getX(), getY(), getZ(),
        // Parrot.getAmbient(level(), random), getSoundSource(), 1.0f, Parrot.getPitch(random))"
        if (LIKELY(!s.voice) || random_int(200) != 0 || imitate_nearby(pi)) continue;
        const u32 sound = parrot_says();
        const float up = random_float(), down = random_float();
        play_sound(sound, cb::Sound::kSourcePlayers, ents_.x[pi], ents_.y[pi], ents_.z[pi], 1.0f, (up - down) * 0.2f + 1.0f);
    }
    const phys::Body& body = movers_[ents_.slot[pi]].body;
    if (body.fall_distance > 0.5 || body.in_water || players_[pi].flying || sleeping(pi) || body.in_powder_snow)
        empty_shoulders(pi, players_[pi].own.at);
}

}  // namespace server
