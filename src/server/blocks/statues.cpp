// SPDX-License-Identifier: GPL-3.0-or-later
// Two blocks that are a mob, or become one: the copper golem's statue and the dried ghast.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   CopperGolemStatueBlock (getStateForPlacement, useItemOn, updatePose, getAnalogOutputSignal, getCloneItemStack),
//   WeatheringCopperGolemStatueBlock (useItemOn), CopperGolemStatueBlockEntity (createStatue, removeStatue,
//   initCopperGolem, getItem), CopperGolemStatueBlock.Pose.getNextPose, and of CopperGolem.turnToStatue the block
//   DriedGhastBlock (getStateForPlacement, setPlacedBy, randomTick, tick, tickWaterlogged, spawnGhastling)
//
// A statue's block entity is a Gadget that keeps the components its item had - a name, which the golem an axe
// makes of it has again, and the item it drops as (CopyComponentsFunction; its pose: CopyBlockState). It stays
// through wax, an axe and the weather (Game::set_block: shouldChangedStateKeepBlockEntity), which are the
// honeycomb's, the axe's transformer's and the random tick's, as for any copper.
//
// (What a small happy ghast does from there on: server/mobs/mob_happy_ghast.cpp.)
#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "server/game.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace entity_type = proto::gen::entity_type;
namespace props = proto::gen::props;

namespace {

constexpr u32 kPoses = 4;              // CopperGolemStatueBlock.Pose
constexpr u32 kPoseProperty = 0;       // `copper_golem_pose`, the first of the block's properties
constexpr u32 kMaxHydration = 3;       // DriedGhastBlock.MAX_HYDRATION_LEVEL
constexpr i32 kHydrationDelay = 5000;  // HYDRATION_TICK_DELAY
constexpr i32 kGhastlingAge = -24000;  // AgeableMob.BABY_START_AGE ("ghastling.setBaby(true)")

u32 statue_facing(BlockState state, const BlockInfo& info) {  // facing: north, south, west, east - Direction's own order
    return world::kNorth + (state - info.first_state) / props::golem_statue::kFacingStride % 4;
}
u32 ghast_facing(BlockState state, const BlockInfo& info) {
    return world::kNorth + (state - info.first_state) / props::dried_ghast::kFacingStride;
}
u32 hydration(BlockState state, const BlockInfo& info) {
    return (state - info.first_state) / props::dried_ghast::kHydrationStride % 4;
}

}  // namespace

// ---------------------------------------------------------------------------- the copper golem's statue

// CopperGolemStatueBlock.getStateForPlacement: standing, turned to who places it, wet in a source of water.
BlockState Game::statue_for_placement(u32 pi, const BlockInfo& block, BlockPos at) const {
    const u32 facing = world::opposite(horizontal_direction(ents_.yaw[pi]));
    return static_cast<BlockState>(block.first_state + (facing - world::kNorth) * props::golem_statue::kFacingStride +
                                   (world::holds_water_source(state_for_client(at)) ? 0 : 1));
}

// CopperGolemStatueBlock.useItemOn and WeatheringCopperGolemStatueBlock's - of either hand, an empty one too. An
// axe is left to its own click (it scrapes the weather or the wax off) - but on a statue that has not weathered
// and is not waxed, which it makes the golem of again; so is a honeycomb on one it can wax. Anything else: the
// next pose.
Game::Used Game::use_statue(u32 pi, BlockPos pos, BlockState state, const ItemStack& held, u32 hand) {
    const BlockInfo& info = world::block_info_of(state);
    const bool weathering = info.weather != 0;  // (the waxed ones are no WeatheringCopper)
    if (item::is_axe(held.item())) {
        if (!weathering || info.weather != 1) return Used::kPass;  // "getAge().equals(WeatherState.UNAFFECTED)"
        const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
        if (!ref || (ref->data & kOpaqueBlockEntity)) return Used::kPass;
        // CopperGolemStatueBlockEntity.removeStatue: a golem named as the statue was, in the middle of the block, turned
        // as the statue stood (Direction.toYRot) - and heard (CopperGolem.playSpawnSound). EntityType.create may give none.
        u32 golem = kNone;
        if (!ents_.full()) {
            static constexpr float kYaw[4] = {180.0f, 0.0f, 90.0f, 270.0f};  // north, south, west, east
            const float yaw = kYaw[statue_facing(state, info) - world::kNorth];
            const double x = pos.x + 0.5, y = pos.y, z = pos.z + 0.5;
            base::ByteBuf tag;
            nbt::Writer w(tag);
            w.root(nbt::kCompound);
            nbt::Doc kept;
            if (const nbt::Tag components = kept_entry(gadgets_[ref->data].keep, "components", kept);
                components.type == nbt::kCompound)
                if (const nbt::Tag name = components.get("minecraft:custom_name"))
                    w.put_raw("CustomName", name.type, name.bytes());
            w.end_compound();
            nbt::Doc doc;
            std::string why;
            if (doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
                golem = summon(entity_type::kCopperGolem, x, y, z, doc.root(), why, yaw);
            if (golem == kNone) golem = summon(entity_type::kCopperGolem, x, y, z, yaw);
            // (No tag is read of it there, and what its constructor says stands: setPersistenceRequired.)
            if (const u32 row = golem == kNone ? kNone : ents_.by_slot(golem); row != kNone)
                ents_.make_cold(row).bits |= entity::cold::kPersistent;
            play_sound(gen::sound::kEntityCopperGolemSpawn, cb::Sound::kSourceNeutral, x, y, z, 1.0f, 1.0f);
        }
        hurt_and_break(pi, hand, 1);
        if (golem != kNone) remove_block(pos);  // ("if (copperGolem != null) { addFreshEntity; removeBlock }")
        return Used::kSuccess;
    }
    if (weathering && held.item() == gen::item::kHoneycomb) return Used::kPass;
    // updatePose: heard, and the next of the four (Pose.getNextPose: past the last, the first).
    play_sound(gen::sound::kEntityCopperGolemBecomeStatue, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f,
               1.0f);
    const u32 pose = (state - info.first_state) / props::golem_statue::kCopperGolemPoseStride;
    set_block(pos, static_cast<BlockState>(pose + 1 < kPoses ? state + props::golem_statue::kCopperGolemPoseStride
                                                             : state - pose * props::golem_statue::kCopperGolemPoseStride));
    game_event(events::kBlockChange, pos, pi);
    return Used::kSuccess;
}

// CopperGolem.turnToStatue, of the block: an oxidized statue in the pose, turned as the golem in `row` is ("Direction.fromYRot(
// getYRot())") - set with all of a change's updates - and in it the golem's name (createStatue). False: it did not come to stand
// there, or not with a block entity.
bool Game::golem_stands_still(u32 row, BlockPos pos, u32 pose) {
    const u32 slot = ents_.slot[row], facing = horizontal_direction(ents_.yaw[row]);
    set_block(
        pos, static_cast<BlockState>(gen::block::kOxidizedCopperGolemStatue + pose * props::golem_statue::kCopperGolemPoseStride +
                                     (facing - world::kNorth) * props::golem_statue::kFacingStride));
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    if (world::block_info_of(state).kind != block_kind::kGolemStatue || !world_.block_entity(pos.x, pos.y, pos.z) ||
        (row = ents_.by_slot(slot)) == kNone)
        return false;
    // "setComponents(... .set(DataComponents.CUSTOM_NAME, copperGolem.getCustomName()))": as if it had been placed of a stack
    // that is named so.
    ItemStack as(world::block_info_of(state).item, 1);
    if (const entity::Cold* c = ents_.cold(row); c && !c->name.empty()) {
        item::PatchBuilder named;
        named.set(item::component::kCustomName, c->name);
        item::PatchId id = 0;
        if (named.build(id) == item::Verdict::kOk) as = ItemStack(as.item(), 1, id);
    }
    decor_from_stack(pos, as);
    return true;
}

// CopperGolemStatueBlock.getAnalogOutputSignal: "state.getValue(POSE).ordinal() + 1".
u32 Game::statue_output_signal(BlockState state, const BlockInfo& info) {
    return (state - info.first_state) / props::golem_statue::kCopperGolemPoseStride + 1;
}

// CopperGolemStatueBlock.getCloneItemStack: CopperGolemStatueBlockEntity.getItem - its item with all the block
// entity has (collectComponents), in the pose it stands in.
ItemStack Game::statue_item(BlockPos pos, BlockState state) {
    ItemStack stack(world::block_info_of(state).item, 1);
    std::vector<u16> types;
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    nbt::Doc doc;
    if (ref && !(ref->data & kOpaqueBlockEntity))
        if (const nbt::Tag components = kept_entry(gadgets_[ref->data].keep, "components", doc);
            components.type == nbt::kCompound)
            for (const nbt::Tag e : components.entries())
                if (const u32 type = item::find_component(nbt::to_utf8(e.name())); type != item::kNoComponent)
                    types.push_back(static_cast<u16>(type));
    if (!types.empty()) copy_block_entity_components(stack, pos, types);
    copy_block_state(stack, state, kPoseProperty);
    return stack;
}

// ---------------------------------------------------------------------------- the dried ghast

// DriedGhastBlock.getStateForPlacement: turned to who places it, wet in a source of water.
BlockState Game::dried_ghast_for_placement(u32 pi, const BlockInfo& block, BlockPos at) const {
    const u32 facing = world::opposite(horizontal_direction(ents_.yaw[pi]));
    return static_cast<BlockState>(block.first_state + (facing - world::kNorth) * props::dried_ghast::kFacingStride +
                                   (world::holds_water_source(state_for_client(at)) ? 0 : 1));
}

// DriedGhastBlock.setPlacedBy: heard - beside the sound every block is placed with - by what it was placed in.
void Game::dried_ghast_placed_by(BlockPos pos, BlockState state) {
    play_sound(world::fluid_of(state) ? gen::sound::kBlockDriedGhastPlaceInWater : gen::sound::kBlockDriedGhastPlace,
               cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
}

// DriedGhastBlock.randomTick: one that is in water, or has water in it yet, asks for its tick - if none is on its way.
void Game::random_tick_dried_ghast(BlockState state, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(state);
    if ((world::fluid_of(state) || hydration(state, info) > 0) && !has_scheduled_tick(pos, state))
        schedule_tick(pos, state, kHydrationDelay);
}

// DriedGhastBlock.tick: in water a level wetter, heard - and at the last it is a small happy ghast
// (spawnGhastling); out of water a level drier.
void Game::tick_dried_ghast(BlockState state, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(state);
    const u32 level = hydration(state, info);
    if (!world::fluid_of(state)) {
        if (level == 0) return;
        set_block(pos, static_cast<BlockState>(state - props::dried_ghast::kHydrationStride), kUpdateClients);
        game_event(events::kBlockChange, pos, kNone, state);
        return;
    }
    if (level < kMaxHydration) {
        play_sound(gen::sound::kBlockDriedGhastTransition, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f,
                   1.0f);
        set_block(pos, static_cast<BlockState>(state + props::dried_ghast::kHydrationStride), kUpdateClients);
        game_event(events::kBlockChange, pos, kNone, state);
        return;
    }
    remove_block(pos);
    if (ents_.full()) return;                                        // (EntityType.create gave none)
    static constexpr float kYaw[4] = {180.0f, 0.0f, 90.0f, -90.0f};  // Direction.getYRot: north, south, west, east
    const u32 slot =
        summon(entity_type::kHappyGhast, pos.x + 0.5, pos.y, pos.z + 0.5, kYaw[ghast_facing(state, info) - world::kNorth]);
    set_age(ents_.by_slot(slot), kGhastlingAge);
    // "level.playSound(null, ghastling, GHASTLING_SPAWN, BLOCKS, 1, 1)": a sound that is the entity's.
    entity_sound(slot, gen::sound::kEntityGhastlingSpawn, cb::Sound::kSourceBlocks, 1.0f, 1.0f);
}

// ServerLevel.playSound(except, entity, sound, source, volume, pitch): a sound that goes where the entity goes
// (ClientboundSoundEntityPacket), to who is within its range. A client that has not been told of the entity
// plays nothing: it is sent once the tracker has shown the entity to who sees it (Game::tick).
void Game::entity_sound(u32 slot, u32 sound, u32 source, float volume, float pitch, u32 but) {
    if (UNLIKELY(!may_be_loud())) return;
    entity_sounds_.push_back(
        {ents_.handle(ents_.by_slot(slot)), sound, source, volume, pitch, but == kNone ? 0 : ents_.handle(but)});
}

// ...and of an entity that is about to be gone, at once: to who is within the sound's range and sees it.
void Game::entity_sound_now(u32 row, u32 sound, u32 source, float volume, float pitch) {
    if (UNLIKELY(!may_be_loud())) return;
    scratch_.clear();
    write_packet(scratch_, s_.compression_threshold,
                 cb::SoundEntity{sound, source, static_cast<u32>(ents_.net_id(row)), volume, pitch, random()});
    const double range = volume > 1.0f ? 16.0 * static_cast<double>(volume) : 16.0;
    const u32 n = static_cast<u32>(players_.size());
    for (u32 i = 0; i < n; ++i) {
        const double dx = ents_.x[row] - ents_.x[i], dy = ents_.y[row] - ents_.y[i], dz = ents_.z[row] - ents_.z[i];
        if (dx * dx + dy * dy + dz * dz < range * range && tracker_.sees(i, row)) out(i).append(scratch_.data, scratch_.len);
    }
}

void Game::send_entity_sounds() {
    for (const EntitySound& s : entity_sounds_) {
        const u32 row = ents_.resolve(s.who);
        if (row == kNone) continue;
        scratch_.clear();
        write_packet(scratch_, s_.compression_threshold,
                     cb::SoundEntity{s.sound, s.source, static_cast<u32>(ents_.net_id(row)), s.volume, s.pitch, random()});
        const double range = s.volume > 1.0f ? 16.0 * static_cast<double>(s.volume) : 16.0;
        const u32 n = static_cast<u32>(players_.size());
        const u32 but = s.but ? ents_.resolve(s.but) : kNone;
        for (u32 i = 0; i < n; ++i) {
            if (i == but) continue;
            const double dx = ents_.x[row] - ents_.x[i], dy = ents_.y[row] - ents_.y[i], dz = ents_.z[row] - ents_.z[i];
            if (dx * dx + dy * dy + dz * dz < range * range) out(i).append(scratch_.data, scratch_.len);
        }
    }
    entity_sounds_.clear();
}

}  // namespace server
