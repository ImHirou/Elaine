// SPDX-License-Identifier: GPL-3.0-or-later
// Who lives in a structure: the entities generation put into a chunk (world::Chunk::made_entities), made when the chunk
// first ticks - the witch and her cat, a village's people and what stands in its pens, a mansion's illagers, the shulkers of
// an end city. A port of ChunkStatusTasks.postLoadProtoChunk -> EntityType.loadEntitiesRecursive(tags, level, LOAD) (26.3):
// each is made of its tag as one that was saved is, and nothing is drawn for it - what finalizeSpawn makes of a mob of a
// structure was made where the structure was placed, and is in the tag (worldgen/mobs.hpp). From then on it is an entity
// like any other, and its chunk's to save; the chunk forgets the tag in the same breath, so that nobody is made twice.
//
// Whatever lives is made: of a type that has no mind here - a villager, a witch, an evoker, an elder guardian - a body that
// stands and falls as /summon makes it, with what its class would read of its tag kept for the day there is one
// (entity::Cold::unread). A game rule does not ask about any of them: spawn_mobs is about those who come by themselves.
//
// Not here yet: what does not live and has nothing here to answer for it - a minecart with a chest, an item frame, an end
// crystal, a cushion. Made as a thing that only stands there it would lose what it is for: its loot, its elytra, its
// colour. It stays in the chunk as its tag, which is looked at again when the chunk next begins to tick. And nothing rides:
// a drowned that comes on a zombie nautilus stands beside it.
#include <algorithm>
#include <cmath>
#include <string>

#include "base/log.hpp"
#include "nbt/nbt.hpp"
#include "server/game.hpp"

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;

namespace {

// Entity.load's "Pos", held to the world as it is there. False: three finite numbers it is not.
bool place_of(nbt::Tag tag, double (&at)[3]) {
    const nbt::Tag pos = tag.get("Pos");
    if (!pos.collection() || pos.size() != 3) return false;
    u32 i = 0;
    for (const nbt::Tag e : pos.elements()) {
        if (!e.numeric() || !std::isfinite(e.as_double())) return false;
        at[i++] = e.as_double();
    }
    at[0] = std::clamp(at[0], -3.0000512E7, 3.0000512E7), at[2] = std::clamp(at[2], -3.0000512E7, 3.0000512E7);
    at[1] = std::clamp(at[1], -2.0E7, 2.0E7);
    return true;
}

}  // namespace

// EntityType.loadEntityRecursive, of an entity generation left as a tag, and of who rides it. False: nothing was made of
// it, and it is still to be made.
bool Game::make_generated_entity(nbt::Tag tag) {
    const nbt::Tag id = tag.get("id");
    const u32 type = id.type == nbt::kString ? world::find_entity_type(nbt::to_utf8(id.str())) : world::kNoId;
    double at[3];
    if (type == world::kNoId || !entity_type::kInfo[type].living || !place_of(tag, at)) return false;
    // "EntityType.create(input, level, reason)" gives nobody in peace of a type that is not allowed in it, nor who rides it
    // ("Skipping Entity with id"): gone for good, as from a vanilla world.
    if (!can_spawn(type)) return true;
    if (ents_.full()) return false;
    std::string why;
    if (summon(type, at[0], at[1], at[2], tag, why, 0.0f) == kNone) {
        LOG_DEBUG("a %s that a structure came with is not made: %s", std::string(world::entity_type_name(type)).c_str(),
                  why.c_str());
        return false;
    }
    // (Whom there is no room for any more, or whose tag this server cannot make, is lost with its mount's tag.)
    if (const nbt::Tag riders = tag.get("Passengers"); riders.type == nbt::kList)
        for (const nbt::Tag rider : riders.elements()) make_generated_entity(rider);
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
