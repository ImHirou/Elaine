// SPDX-License-Identifier: GPL-3.0-or-later
// Spawn eggs: SpawnEggItem.useOn and use, and the EntityType.spawn / create they call (26.3).
//
// An egg names what it makes in its ENTITY_DATA. Every egg has one of its own ({id:
// "minecraft:pig"}); a stack may name another type, carry more of a tag, or have none - and then
// it makes nothing. A mob is made as a new one, finished by Game::finalize_spawn (what of Mob.finalizeSpawn and its
// class's is done there), takes what the stack's components are of (Game::take_stack_components), and is then loaded
// with the egg's tag over what it saves (Game::load_over) - in EntityType.create's order, so that the tag has the last word on
// every key this server reads (docs/architecture.md, "Spawn eggs", names those it does not). What is no mob is what /summon
// makes of the same tag (server/save/entity_tags.cpp).
//
// What hatches is heard (EntityType.spawn: "mob.playAmbientSound()") - of a type that has a mind here.
//
// Not here: the sound of a mob
// of a type that has no mind (nothing here knows its getAmbientSound: but of who goes into a bucket). A dispenser's egg is
// server/redstone/dispense_items.cpp's, and hatches here (Game::hatch). An egg on a
// spawner is server/blocks/spawners.cpp's, on a trial spawner trial_spawners.cpp's, an egg on a mob of its own kind
// server/mobs/interact.cpp's (SpawnEggItem.spawnOffspringFromSpawnEgg: EntityType.create, so no sound).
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
    // A spawner takes the egg's type (BaseSpawner.setEntityId: server/blocks/spawners.cpp), and so does a trial spawner
    // (TrialSpawner.overrideEntityToSpawn: server/blocks/trial_spawners.cpp).
    if (holds == gen::block_entity_type::kMobSpawner) return may_use(pi, held) ? use_egg_on_spawner(pi, pos, egg) : Used::kPass;
    if (holds == gen::block_entity_type::kTrialSpawner)
        return may_use(pi, held) ? use_egg_on_trial_spawner(pi, pos, egg) : Used::kPass;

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

// EntityType.create, "tryMoveDown": how high what is made in the block `at` stands. Set at its middle, one block up, it comes
// down on what that block (and, moved up, the one under it) holds. (EntityType.getYOffset, "level.getCollisions(null, aabb)": who
// is a wall in those cells holds it up as a block does.)
double Game::place_to_hatch(u32 type, BlockPos at, bool moved_up) {
    const entity_type::Info& info = entity_type::kInfo[type];
    const double x = static_cast<double>(at.x) + 0.5, z = static_cast<double>(at.z) + 0.5;
    const world::Aabb box = world::entity_box(x, static_cast<double>(at.y + 1), z, info.width, info.height);
    const world::Aabb cells{
        {static_cast<double>(at.x), static_cast<double>(at.y - (moved_up ? 1 : 0)), static_cast<double>(at.z)},
        {static_cast<double>(at.x + 1), static_cast<double>(at.y + 1), static_cast<double>(at.z + 1)}};
    std::vector<world::Aabb>& walls = phys_scratch_.walls;
    walls.clear();
    walls_in(cells, kNone, &walls);
    return static_cast<double>(at.y) + world::spawn_offset(world_, at.x, at.y, at.z, moved_up, box, phys_scratch_.collide, walls);
}

// SpawnEggItem.spawnMob, of an egg in a hand.
Game::Used Game::hatch_egg(u32 pi, const ItemStack& held, const EggType& egg, BlockPos at, bool try_move_down, bool moved_up) {
    if (!may_use(pi, held)) return Used::kPass;  // (a name, its data, what its tag says: all of it becomes the mob's)
    if (hatch(pi, held, egg, at, try_move_down, moved_up) == kNone) return Used::kPass;
    game_event(events::kEntityPlace, at, pi);
    // (ItemStack.consume is the caller's: a creative player keeps the egg.)
    return Used::kSuccess;
}

// EntityType.spawn / create: what the egg makes, in the block `at`; its slot, kNone where nothing was made. `pi`: whose egg it is
// - kNone: nobody's, a dispenser's. `turned`: which way it looks, where the caller says it. (An armor stand's item makes one the
// same way: server/entities/armor_stands.cpp. What it costs - may_use, dispenser_may_use - and who is told are the caller's.)
u32 Game::hatch(u32 pi, const ItemStack& held, const EggType& egg, BlockPos at, bool try_move_down, bool moved_up,
                const float* turned) {
    const u32 type = egg.type;
    const std::span<const u8> rest = egg.rest;
    const char* const whose = pi == kNone ? "a dispenser" : players_[pi].name.c_str();
    // EntityType.create: in the block's middle, on what it holds if it is to come down at all; it looks a way drawn at random.
    const entity_type::Info& info = entity_type::kInfo[type];
    const double x = static_cast<double>(at.x) + 0.5, z = static_cast<double>(at.z) + 0.5;
    const double y = try_move_down ? place_to_hatch(type, at, moved_up) : static_cast<double>(at.y);
    float yaw = wrap_degrees(random_float() * 360.0f);
    if (turned) yaw = *turned;  // (a PostSpawnProcessor of the caller's: it has its say before what the stack brings with it)

    // The egg's own tag (its type's id is no part of it). It counts for an operator only on the types vanilla keeps to them
    // (EntityType.onlyOpCanSetNbt).
    nbt::Doc egg_doc;
    nbt::Tag over;
    if (!rest.empty() && (!info.op_only_data || (pi != kNone && players_[pi].level > 0)) &&
        egg_doc.parse(rest, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone && egg_doc.root().type == nbt::kCompound)
        over = egg_doc.root();
    // Entity.load takes Pos from it too: the egg's tag may put what it makes elsewhere.
    double to[3] = {x, y, z};
    if (!place_in_tag(over, to)) {
        LOG_DEBUG("%s: a spawn egg whose tag puts what it makes nowhere", whose);
        return kNone;
    }
    if (ents_.full()) return kNone;
    std::string why;
    u32 made = kNone;
    if (info.mob) {
        // EntityType.create: "mob.finalizeSpawn(level, level.getCurrentDifficultyAt(mob.blockPosition()), reason, null)" where
        // it was set; then postSpawnConfig (createDefaultStackConfig) - "entity.applyComponentsFromItemStack(itemStack)"
        // (appendComponentsConfig), and updateCustomEntityTag -> TypedEntityData.loadInto (appendCustomEntityStackConfig).
        // Nobody has been told of it yet: what a client is shown first is what comes of all three.
        made = summon(type, x, y, z, yaw);
        finalize_spawn(made);
        if (const u32 row = ents_.by_slot(made); row != kNone) {
            take_stack_components(row, held);
            if (!load_over(made, over, why)) remove_entity(made), made = kNone;
        }
    } else {
        // What is no mob has no finalizeSpawn, and what a new one saves is what a tag without the key reads as - but for what
        // the stack gave it, under the egg's tag: Entity's CUSTOM_NAME and CUSTOM_DATA.
        base::ByteBuf given, merged;
        {
            nbt::Writer w(given);
            w.root(nbt::kCompound);
            const item::Patches::Found name = item::effective(held, item::component::kCustomName);
            if (name.state == item::Patches::State::kSet && !name.value.empty())
                w.put_raw("CustomName", static_cast<nbt::Type>(name.value[0]), name.value.subspan(1));
            const item::Patches::Found custom = item::effective(held, item::component::kCustomData);
            if (custom.state == item::Patches::State::kSet && !custom.value.empty())
                w.put_raw("data", nbt::kCompound, custom.value.subspan(1));
            w.end_compound();
        }
        nbt::Doc given_doc, merged_doc;
        if (given_doc.parse({given.data, given.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return kNone;
        nbt::Tag tag = given_doc.root();
        if (over) {
            nbt::Writer(merged).root(nbt::kCompound);
            nbt::merge(tag, over, merged);
            if (merged_doc.parse({merged.data, merged.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone)
                return kNone;
            tag = merged_doc.root();
        }
        made = summon(type, to[0], to[1], to[2], tag, why, yaw);
    }
    if (made == kNone) {
        LOG_DEBUG("%s: a spawn egg of what this server cannot make: %s", whose, why.c_str());
        return kNone;
    }
    // EntityType.spawn: "level.addFreshEntityWithPassengers(entity); if (entity instanceof Mob mob)
    // mob.playAmbientSound()" - what its class says, of a type that thinks here (of one that does not,
    // nothing is known of its sound: it is silent). A sound at a place, which a client hears whether or
    // not it has been shown the mob yet: vanilla's comes behind the add_entity, this one ahead of it.
    if (const ai::Mind* m = mind_of(made); m && ents_.by_slot(made) != kNone) play_ambient_sound(ents_.by_slot(made), *m);
    if (ents_.by_slot(made) != kNone) play_bucketed_ambient(ents_.by_slot(made));  // (...and of who goes into a bucket)
    if (type == entity_type::kEnderDragon && ents_.by_slot(made) != kNone)         // (...and of a dragon, which has none)
        make_sound(ents_.by_slot(made), gen::sound::kEntityEnderDragonAmbient);
    return made;
}

}  // namespace server
