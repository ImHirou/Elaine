// SPDX-License-Identifier: GPL-3.0-or-later
// Who lives in a structure: the entities generation put into a chunk (world::Chunk::made_entities), made when the chunk
// first ticks - the witch and her cat, a village's people and what stands in its pens, a mansion's illagers, the shulkers of
// an end city. A port of ChunkStatusTasks.postLoadProtoChunk -> EntityType.loadEntitiesRecursive(tags, level, LOAD) (26.3):
// each is made of its tag as one that was saved is, and nothing is drawn for it - what finalizeSpawn makes of a mob of a
// structure was made where the structure was placed, and is in the tag (worldgen/mobs.hpp). From then on it is an entity
// like any other, and its chunk's to save; the chunk forgets the tag in the same breath, so that nobody is made twice.
//
// Whatever lives is made: of a type that has no mind here - a witch, an evoker, an elder guardian - a body that
// stands and falls as /summon makes it, with what its class would read of its tag kept for the day there is one
// (entity::Cold::unread). A game rule does not ask about any of them: spawn_mobs is about those who come by themselves.
//
// ...and what hangs on a wall or lies as a cushion does, which is what brings an elytra into the world: the frame in the ship of
// an end city, a tag until there were frames here and made of it as its chunk next begins to tick (server/entities/hanging.cpp).
//
// ...and a mineshaft's cart with its chest, whose loot is rolled when somebody first looks (server/entities/minecarts.cpp).
// Whatever is not made here stays in the chunk as its tag, which is looked at again when the chunk next begins to tick: so the
// cart of a chunk from before there were carts is made too.
#include <string>

#include "base/log.hpp"
#include "nbt/nbt.hpp"
#include "server/game.hpp"
#include "server/save/tag_values.hpp"

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;

// EntityType.loadEntityRecursive, of an entity generation left as a tag, and of who rides it. False: nothing was made of
// it, and it is still to be made. `made`: its slot, where that is wanted.
bool Game::make_generated_entity(nbt::Tag tag, u32* made) {
    const nbt::Tag id = tag.get("id");
    const u32 type = id.type == nbt::kString ? world::find_entity_type(nbt::to_utf8(id.str())) : world::kNoId;
    double at[3] = {};
    // (A player is made of no tag, whatever a file says: EntityTypes.PLAYER is "Builder.createNothing(MobCategory.MISC)".)
    // (Of what does not live, the crystal of a spike of the end is made, a mineshaft's cart with its chest, and what hangs: the
    // elytra's frame in the ship of an end city, an import's. What else there is has no class here.)
    if (type == world::kNoId ||
        !(entity_type::kInfo[type].living || type == entity_type::kEndCrystal || type == entity_type::kChestMinecart ||
          entity::is_attached(type)) ||
        !world::summonable(type) || !place_in_tag(tag, at))
        return false;
    // "EntityType.create(input, level, reason)" gives nobody in peace of a type that is not allowed in it, nor who rides it
    // ("Skipping Entity with id"): gone for good, as from a vanilla world. And who comes riding has made its mount itself
    // (Drowned.finalizeSpawn, a zombie nautilus): where there is no rider there never was a mount.
    if (!can_spawn(type)) return true;
    const nbt::Tag riders = tag.get("Passengers");
    if (riders.type == nbt::kList)
        for (const nbt::Tag rider : riders.elements())
            if (const nbt::Tag who = rider.get("id"); who.type == nbt::kString)
                if (const u32 its = world::find_entity_type(nbt::to_utf8(who.str())); its != world::kNoId && !can_spawn(its))
                    return true;
    if (ents_.full()) return false;
    std::string why;
    // (By the UUID it has, if it was ever saved: an import's.)
    const u32 slot = summon(type, at[0], at[1], at[2], tag, why, 0.0f, true);
    if (slot == kNone && why.empty()) return true;  // "UUID of added entity already exists": passed over
    if (slot == kNone) {
        LOG_DEBUG("a %s that a structure came with is not made: %s", std::string(world::entity_type_name(type)).c_str(),
                  why.c_str());
        return false;
    }
    if (made) *made = slot;
    // What hangs is in the block its tag says, beside which it may stand: a painting two blocks wide does.
    if (i32 pos[3]; entity::hangs(type) && three_ints(tag.get("block_pos"), pos) &&
                    hung_near(pos, {floor_int(at[0]), floor_int(at[1]), floor_int(at[2])})) {
        set_hung_pos(slot, {pos[0], pos[1], pos[2]});
        tracker_.created_as_it_is(ents_.by_slot(slot));
    }
    // "passenger.startRiding(entity, true, false)". (Whom there is no room for any more, or whose tag this server cannot make, is
    // lost with its mount's tag.)
    if (riders.type == nbt::kList && !is_vehicle(ents_.by_slot(slot)))
        for (const nbt::Tag rider : riders.elements())
            if (u32 its = kNone; make_generated_entity(rider, &its) && its != kNone) seat_beside(its, slot, true);
    return true;
}

// Everybody generation put into the chunk. `left`: the records of those who stay to be made, as they were.
void Game::make_generated_entities(const world::Chunk& c, base::ByteBuf& left) {
    const u8* p = c.made_entities.bytes;
    const u8* const end = p + c.made_entities.len;
    nbt::Doc doc;
    while (p != end) {  // (whole records, by whoever wrote them: world::load_chunk looks)
        const u32 len = load_le<u32>(p);
        if (doc.parse({p + 4, len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
            !make_generated_entity(doc.root()))
            left.append(p, 4 + usize{len});
        p += 4 + usize{len};
    }
}

}  // namespace server
