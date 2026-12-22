// SPDX-License-Identifier: GPL-3.0-or-later
// Spawn eggs: SpawnEggItem.useOn and use, and the EntityType.spawn / create they call (26.3).
//
// An egg names what it makes in its ENTITY_DATA. Every egg has one of its own ({id:
// "minecraft:pig"}); a stack may name another type, carry more of a tag, or have none - and then
// it makes nothing. What appears is what /summon makes of the same tag (server/save/entity_tags.cpp),
// finished by Game::finalize_spawn (what of Mob.finalizeSpawn and its class's is done there).
//
// What hatches is heard (EntityType.spawn: "mob.playAmbientSound()") - of a type that has a mind here.
//
// Not here: an egg on a trial spawner, whose block entity is the tag it came with; the sound of a mob
// of a type that has no mind (nothing here knows its getAmbientSound); a dispenser's egg. An egg on a
// spawner is server/blocks/spawners.cpp's, an egg on a mob of its own kind server/mobs/interact.cpp's
// (SpawnEggItem.spawnOffspringFromSpawnEgg: EntityType.create, so no sound).
#include <cmath>

#include "base/log.hpp"
#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "nbt/ops.hpp"
#include "server/game.hpp"

#include PROTO_GEN_SPAWNING_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace entity_type = proto::gen::entity_type;

// SpawnEggItem.getType: the type its ENTITY_DATA names - TypedEntityData.streamCodec, the type's
// id and then the rest of its tag. Without one it makes nothing.
Game::EggType Game::egg_type(const ItemStack& held) {
    EggType egg;
    const item::Patches::Found data = item::effective(held, item::component::kEntityData);
    if (data.state != item::Patches::State::kSet) return egg;
    Reader r(data.value);
    egg.type = r.varint();
    egg.rest = r.bytes(r.remaining());
    // EntityType.create: what has no factory (a player) makes nothing; here that is what /summon
    // may not make. (EntityType.canSpawn, which in peace is no monster's: the callers', can_spawn.)
    egg.ok = r.ok && world::summonable(egg.type);
    return egg;
}

// EntityType.canSpawn: "isEnabled(level.enabledFeatures())" - every type is, here - and "isAllowedInPeaceful() ||
// level.getDifficulty() != PEACEFUL". What EntityType.create asks before it makes anything.
bool Game::can_spawn(u32 type) const {
    return (gen::spawning::kTypes[type].flags & gen::spawning::kPeaceful) || difficulty_ != Difficulty::kPeaceful;
}

// SpawnEggItem.useOn: kSuccess when something was made (the arm swings, as for a block placed).
// What vanilla answers FAIL to is kPass here: neither swings, and nothing follows either.
Game::Used Game::use_spawn_egg(u32 pi, const sb::UseItemOn& u, const ItemStack& held) {
    const EggType egg = egg_type(held);
    // "if (type == null || !type.canSpawn(level)) return FAIL": in peace a monster's egg does nothing - on a
    // spawner too, before it is asked whether it is one.
    if (!egg.ok || !can_spawn(egg.type)) return Used::kPass;

    const BlockPos pos = u.pos;
    const BlockState clicked = world_.block(pos.x, pos.y, pos.z);
    const u32 holds = world::block_info_of(clicked).block_entity;
    // A spawner takes the egg's type (BaseSpawner.setEntityId: server/blocks/spawners.cpp). A trial spawner's block
    // entity is the tag it came with, which nothing here reads: nothing happens, rather than a mob beside it.
    if (holds == gen::block_entity_type::kMobSpawner) return use_egg_on_spawner(pi, pos, egg);
    if (holds == gen::block_entity_type::kTrialSpawner) return Used::kPass;

    // Into the clicked block if nothing in it stops a body (getCollisionShape is empty; a shape
    // that depends on who asks asks nobody here), else against the face that was clicked.
    bool dynamic = false;
    const bool into = world::collision_boxes(clicked, dynamic).empty();
    const BlockPos at = into ? pos
                             : BlockPos{pos.x + world::kStepX[u.direction], pos.y + world::kStepY[u.direction],
                                        pos.z + world::kStepZ[u.direction]};
    const bool moved_up = !into && u.direction == world::kUp;

    return hatch_egg(pi, held, egg, at, true, moved_up);
}

// SpawnEggItem.use: the egg used on no block. Where its holder looks - a source of fluid stops
// the look - and only if what is met is a liquid's own block (LiquidBlock: not a block that holds
// water), the egg's mob is made in that block, at its bottom: nothing is moved down or up.
Game::Used Game::use_spawn_egg(u32 pi, const ItemStack& held) {
    const world::ClipHit hit = pov_hit(pi, world::ClipFluid::kSourceOnly);
    if (!hit.hit) return Used::kPass;
    const EggType egg = egg_type(held);
    if (!egg.ok || !can_spawn(egg.type)) return Used::kPass;  // "!type.canSpawn(level)": FAIL
    if (world::block_info_of(world_.block(hit.x, hit.y, hit.z)).kind != gen::block_kind::kLiquid) return Used::kPass;
    // (Level.mayInteract, Player.mayUseItemAt: no spawn protection here, and everyone may build.)
    return hatch_egg(pi, held, egg, {hit.x, hit.y, hit.z}, false, false);
}

// SpawnEggItem.spawnMob -> EntityType.spawn / create.
Game::Used Game::hatch_egg(u32 pi, const ItemStack& held, const EggType& egg, BlockPos at, bool try_move_down, bool moved_up) {
    const u32 type = egg.type;
    const std::span<const u8> rest = egg.rest;
    // EntityType.create: set at the block's middle, one block up, it comes down on what that
    // block (and, moved up, the one under it) holds - if it is to come down at all; it looks a
    // way drawn at random.
    const entity_type::Info& info = entity_type::kInfo[type];
    double x = static_cast<double>(at.x) + 0.5, z = static_cast<double>(at.z) + 0.5;
    double y = static_cast<double>(at.y);
    if (try_move_down) {
        const world::Aabb box = world::entity_box(x, static_cast<double>(at.y + 1), z, info.width, info.height);
        // EntityType.getYOffset, "level.getCollisions(null, aabb)": who is a wall in those cells holds it up as a block does.
        const world::Aabb cells{
            {static_cast<double>(at.x), static_cast<double>(at.y - (moved_up ? 1 : 0)), static_cast<double>(at.z)},
            {static_cast<double>(at.x + 1), static_cast<double>(at.y + 1), static_cast<double>(at.z + 1)}};
        std::vector<world::Aabb>& walls = phys_scratch_.walls;
        walls.clear();
        walls_in(cells, kNone, &walls);
        y = static_cast<double>(at.y) +
            world::spawn_offset(world_, at.x, at.y, at.z, moved_up, box, phys_scratch_.collide, walls);
    }
    const float yaw = wrap_degrees(random_float() * 360.0f);

    // Its tag (updateCustomEntityTag -> TypedEntityData.loadInto): what the new entity would
    // save, the egg's tag merged over it, loaded. Of what a fresh one saves, all that is not
    // what read_entity_tag assumes anyway is what the stack gave it (applyComponentsFromItemStack:
    // Entity's CUSTOM_NAME, CUSTOM_DATA; what its class takes - a variant, a colour - is put on behind
    // finalize_spawn, under the egg's tag: take_stack_components). The egg's own tag counts for
    // an operator only on the types vanilla keeps to them (EntityType.onlyOpCanSetNbt).
    base::ByteBuf given;
    {
        nbt::Writer w(given);
        w.root(nbt::kCompound);
        const item::Patches::Found name = item::effective(held, item::component::kCustomName);
        if (name.state == item::Patches::State::kSet && !name.value.empty())
            w.put_raw("CustomName", static_cast<nbt::Type>(name.value[0]), name.value.subspan(1));
        const item::Patches::Found custom = item::effective(held, item::component::kCustomData);
        if (custom.state == item::Patches::State::kSet && !custom.value.empty())
            w.put_raw("data", nbt::kCompound, custom.value.subspan(1));
        // (NeutralMob.addPersistentAngerSaveData of a fresh one: 0, which read_entity_tag would read as -1 where it
        // is not said - Game::loaded_without_tag.)
        if (neutral_type(type)) w.put_long("anger_end_time", 0);
        // (Vindicator.addAdditionalSaveData of one that the stack's CUSTOM_NAME has just called Johnny.)
        if (type == entity_type::kVindicator && name.state == item::Patches::State::kSet && is_johnny(name.value))
            w.put_byte("Johnny", 1);
        w.end_compound();
    }
    nbt::Doc base_doc, egg_doc, merged_doc, lent_doc;
    if (base_doc.parse({given.data, given.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return Used::kPass;
    nbt::Tag tag = base_doc.root(), egg_tag;
    base::ByteBuf merged;
    if (!rest.empty() && (!info.op_only_data || players_[pi].level > 0) &&
        egg_doc.parse(rest, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone && egg_doc.root().type == nbt::kCompound &&
        egg_doc.root().size() > 0) {
        // What it wears and the chances it drops it by are put over what finalize_spawn made of it, as vanilla puts
        // the whole tag (Game::put_tag_equipment): here the tag lends the rest, and those two wait. (One whose stacks
        // hold what this server does not read is not made, as read_entity_tag would refuse it.)
        nbt::Tag lent = egg_doc.root();
        if (const nbt::Tag worn = lent.get("equipment"); worn.type == nbt::kCompound)
            for (const nbt::Tag e : worn.entries()) {
                ItemStack probe;
                if (e.type == nbt::kCompound && item::stack_from_nbt(e, probe, true) == item::Verdict::kUnsupported) {
                    LOG_DEBUG("%s: a spawn egg of items with components this server does not read", players_[pi].name.c_str());
                    return Used::kPass;
                }
            }
        base::ByteBuf rest_of_it;
        if (lent.get("equipment") || lent.get("drop_chances")) {
            nbt::Writer w(rest_of_it);
            w.root(nbt::kCompound);
            for (const nbt::Tag e : lent.entries())
                if (e.name() != "equipment" && e.name() != "drop_chances") w.put_raw(e.name(), e.type, e.bytes());
            w.end_compound();
            if (lent_doc.parse({rest_of_it.data, rest_of_it.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone)
                return Used::kPass;
            lent = lent_doc.root();
        }
        nbt::Writer(merged).root(nbt::kCompound);
        nbt::merge(tag, lent, merged);
        if (merged_doc.parse({merged.data, merged.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone)
            return Used::kPass;
        tag = merged_doc.root();
        egg_tag = egg_doc.root();
        // Entity.load takes Pos from it too: the egg's tag may put what it makes elsewhere.
        // (One that names no place, or no finite one, vanilla answers with (0, 0, 0) or an
        // exception; nothing is made of it here.)
        if (const nbt::Tag p = tag.get("Pos")) {
            double v[3];
            u32 n = 0;
            if (p.collection() && p.size() == 3)
                for (const nbt::Tag e : p.elements())
                    if (e.numeric() && std::isfinite(v[n] = e.as_double())) ++n;
            if (n != 3) {
                LOG_DEBUG("%s: a spawn egg whose tag puts what it makes nowhere", players_[pi].name.c_str());
                return Used::kPass;
            }
            x = std::clamp(v[0], -3.0000512E7, 3.0000512E7), y = std::clamp(v[1], -2.0E7, 2.0E7);
            z = std::clamp(v[2], -3.0000512E7, 3.0000512E7);
        }
    }
    if (ents_.full()) return Used::kPass;
    std::string why;
    const u32 made = summon(type, x, y, z, tag, why, yaw);
    if (made == kNone) {
        LOG_DEBUG("%s: a spawn egg of what this server cannot make: %s", players_[pi].name.c_str(), why.c_str());
        return Used::kPass;
    }
    // EntityType.create: Mob.finalizeSpawn and its class's, then what its class takes of the stack's components
    // (appendComponentsConfig), then the egg's tag put over all of it (appendCustomEntityStackConfig). Here the tag
    // is read first - but for what it wears - and finalize_spawn then draws what it draws as on a new one, each
    // component is taken where the tag has no key for it (take_stack_components), and what the tag says it wears and
    // drops is put over the rest at the end (put_tag_equipment): vanilla's result, by another way to it.
    finalize_spawn(made);
    if (egg_tag) raider_keys_over(made, egg_tag);
    if (const u32 row = ents_.by_slot(made); row != kNone) take_stack_components(row, held, egg_tag);
    if (egg_tag && !put_tag_equipment(made, egg_tag)) return Used::kSuccess;
    // EntityType.spawn: "level.addFreshEntityWithPassengers(entity); if (entity instanceof Mob mob)
    // mob.playAmbientSound()" - what its class says, of a type that thinks here (of one that does not,
    // nothing is known of its sound: it is silent). A sound at a place, which a client hears whether or
    // not it has been shown the mob yet: vanilla's comes behind the add_entity, this one ahead of it.
    if (const ai::Mind* m = mind_of(made); m && ents_.by_slot(made) != kNone) play_ambient_sound(ents_.by_slot(made), *m);
    // (Level.gameEvent ENTITY_PLACE: there is nothing that listens. ItemStack.consume is the
    // caller's: a creative player keeps the egg.)
    return Used::kSuccess;
}

}  // namespace server
